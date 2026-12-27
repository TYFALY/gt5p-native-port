// cellAudio: ports are float32 BE ring buffers in guest memory, consumed 256 frames at a time at 48 kHz. A host thread plays the
// role of the audio hardware: mix the running ports to stereo, hand the block to waveOut, clear it, advance the read index and
// wake the game through the event queues it registered. --mute: no device output. --wav: also record to audio.wav in the cwd.
#include "win_min.h"
#include "hle.h"
#include "runtime.h"
#include "debug.h"
extern GtDbg g_dbg;
extern "C" void rt_usleep(uint64_t us);
extern "C" void spu_record_write();
uint32_t kernel_queue_by_key(uint64_t key);
uint32_t kernel_queue_push(uint32_t qid, uint64_t src, uint64_t d1, uint64_t d2, uint64_t d3);
extern "C" __declspec(dllimport) int WINAPI QueryPerformanceCounter(int64_t*);
extern "C" __declspec(dllimport) int WINAPI QueryPerformanceFrequency(int64_t*);
extern "C" __declspec(dllimport) HANDLE WINAPI LoadLibraryA(const char*);
extern "C" __declspec(dllimport) void* WINAPI GetProcAddress(HANDLE, const char*);
extern "C" __declspec(dllimport) int WINAPI SetFilePointerEx(HANDLE, int64_t, int64_t*, DWORD);

extern "C" __declspec(dllimport) int WINAPI SetThreadPriority(HANDLE, int);
extern "C" __declspec(dllimport) HANDLE WINAPI GetCurrentThread();
namespace {
struct Port { uint32_t state, ch, blocks, addr, idx_addr, cur; float level; uint64_t tag; };   // state: 0 closed, 1 ready, 2 running
Port g_port[8];
uint64_t g_keys[8]; uint32_t g_qid[8];
SRWLOCK g_lock = {nullptr};
struct Lock { Lock() { AcquireSRWLockExclusive(&g_lock); } ~Lock() { ReleaseSRWLockExclusive(&g_lock); } };
uint8_t* g_mem; bool g_started;
int64_t g_t0, g_freq; uint64_t g_ticks;

struct WaveHdr { char* data; DWORD len, recorded; uintptr_t user; DWORD flags, loops; WaveHdr* next; uintptr_t reserved; };
struct WaveFmt { uint16_t tag, ch; uint32_t rate, bps; uint16_t align, bits, extra; };
typedef int (WINAPI* WoOpen)(HANDLE*, unsigned, const WaveFmt*, uintptr_t, uintptr_t, DWORD);
typedef int (WINAPI* WoHdr)(HANDLE, WaveHdr*, unsigned);
HANDLE g_wo; WoHdr g_prepare, g_write;
const int NBUF = 16;
WaveHdr g_hdr[NBUF]; int16_t g_pcm[NBUF][512];
HANDLE g_wav = INVALID_HANDLE_VALUE; uint32_t g_wav_bytes;

bool has_arg(const char* a) {
    for (const char* p = rt_cmdline(); *p; p++) { int i = 0; while (a[i] && p[i] == a[i]) i++; if (!a[i]) return true; }
    return false;
}
uint64_t now_us() { int64_t t; QueryPerformanceCounter(&t); return (uint64_t)((t / g_freq) * 1000000 + (t % g_freq) * 1000000 / g_freq); }

// WASAPI shared mode on the current default playback device (no SDK headers: vtable calls by index). Once a second the mixer
// checks the default device and reopens on a change (headset plugged in, default switched) or after an error. waveOut is the
// fallback when WASAPI cannot be opened at all.
struct Guid { uint32_t a; uint16_t b, c; uint8_t d[8]; };
const Guid CLSID_Enum = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
const Guid IID_Enum = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
const Guid IID_Client = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
const Guid IID_Render = {0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}};
template <class F> F vt(void* o, int i) { return (F)(*(void***)o)[i]; }
typedef long (WINAPI* FnCoInit)(void*, DWORD);
typedef long (WINAPI* FnCoCreate)(const Guid*, void*, DWORD, const Guid*, void**);
typedef void (WINAPI* FnCoFree)(void*);
FnCoCreate g_cocreate; FnCoFree g_cofree;
void* g_enum; void* g_dev; void* g_client; void* g_render; uint32_t g_bufframes; uint16_t g_devid[128];
void com_release(void*& o) { if (o) { vt<unsigned long (WINAPI*)(void*)>(o, 2)(o); o = nullptr; } }
void wasapi_close() { if (g_client) vt<long (WINAPI*)(void*)>(g_client, 11)(g_client); com_release(g_render); com_release(g_client); com_release(g_dev); g_devid[0] = 0; }
bool default_id(uint16_t* out) {   // id of the current default console render device
    void* d = nullptr; uint16_t* id = nullptr; out[0] = 0;
    if (!g_enum || vt<long (WINAPI*)(void*, int, int, void**)>(g_enum, 4)(g_enum, 0, 0, &d) < 0 || !d) return false;
    if (vt<long (WINAPI*)(void*, uint16_t**)>(d, 5)(d, &id) >= 0 && id) {
        int i = 0; for (; id[i] && i < 127; i++) out[i] = id[i]; out[i] = 0; g_cofree(id);
    }
    com_release(d); return out[0] != 0;
}
const Guid PKEY_Name = {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}};   // PKEY_Device_FriendlyName, pid 14
void dev_name(void* d, char* out, int n) {   // UTF-16 -> bytes (non-ASCII becomes '?')
    void* ps = nullptr; out[0] = 0;
    if (vt<long (WINAPI*)(void*, DWORD, void**)>(d, 4)(d, 0, &ps) < 0 || !ps) return;
    struct { Guid g; DWORD pid; } key = {PKEY_Name, 14};
    struct { uint16_t vt, r1, r2, r3; uint16_t* str; uint64_t pad; } pv = {};
    if (vt<long (WINAPI*)(void*, const void*, void*)>(ps, 5)(ps, &key, &pv) >= 0 && pv.vt == 31 && pv.str) {
        int i = 0; for (; pv.str[i] && i < n - 1; i++) out[i] = pv.str[i] < 128 ? (char)pv.str[i] : '?'; out[i] = 0; g_cofree(pv.str);
    }
    com_release(ps);
}
bool contains(const char* h, const char* nd) {   // case-insensitive substring
    for (; *h; h++) { int i = 0; while (nd[i] && h[i] && (h[i] | 32) == (nd[i] | 32)) i++; if (!nd[i]) return true; }
    return false;
}
char g_want[64];   // --audio=<part of a device name>: play there instead of the Windows default
bool g_listed;
void* pick_device() {   // logs the playback devices once; returns the --audio match, else nullptr (= use the default)
    void* coll = nullptr; uint32_t n = 0; void* found = nullptr;
    if (vt<long (WINAPI*)(void*, int, DWORD, void**)>(g_enum, 3)(g_enum, 0, 1, &coll) < 0 || !coll) return nullptr;
    vt<long (WINAPI*)(void*, uint32_t*)>(coll, 3)(coll, &n);
    for (uint32_t i = 0; i < n; i++) {
        void* d = nullptr; char name[128];
        if (vt<long (WINAPI*)(void*, uint32_t, void**)>(coll, 4)(coll, i, &d) < 0 || !d) continue;
        dev_name(d, name, sizeof name);
        if (!g_listed) { rt_print("[AUDIO] playback device: "); rt_print(name); rt_print("\n"); }
        if (!found && g_want[0] && contains(name, g_want)) found = d; else com_release(d);
    }
    g_listed = true; com_release(coll); return found;
}
bool wasapi_open() {
    wasapi_close();
    if (g_enum) g_dev = pick_device();
    if (!g_dev && (!g_enum || vt<long (WINAPI*)(void*, int, int, void**)>(g_enum, 4)(g_enum, 0, 0, &g_dev) < 0 || !g_dev)) { g_dev = nullptr; return false; }
    uint16_t* id = nullptr;
    if (vt<long (WINAPI*)(void*, uint16_t**)>(g_dev, 5)(g_dev, &id) >= 0 && id) {
        int i = 0; for (; id[i] && i < 127; i++) g_devid[i] = id[i]; g_devid[i] = 0; g_cofree(id);
    }
    long hr = vt<long (WINAPI*)(void*, const Guid*, DWORD, void*, void**)>(g_dev, 3)(g_dev, &IID_Client, 0x17, nullptr, &g_client);
    WaveFmt f = {1, 2, 48000, 192000, 4, 16, 0};
    // AUTOCONVERTPCM | SRC_DEFAULT_QUALITY: Windows resamples to the device's own rate and channel layout; 100 ms buffer
    if (hr >= 0) hr = vt<long (WINAPI*)(void*, int, DWORD, int64_t, int64_t, const WaveFmt*, const Guid*)>(g_client, 3)(g_client, 0, 0x88000000u, 1000000, 0, &f, nullptr);
    if (hr >= 0) hr = vt<long (WINAPI*)(void*, uint32_t*)>(g_client, 4)(g_client, &g_bufframes);
    if (hr >= 0) hr = vt<long (WINAPI*)(void*, const Guid*, void**)>(g_client, 14)(g_client, &IID_Render, &g_render);
    if (hr >= 0) hr = vt<long (WINAPI*)(void*)>(g_client, 10)(g_client);
    if (hr < 0) { rt_print("[AUDIO] WASAPI open failed hr="); rt_print_hex((uint32_t)hr, 8); rt_print("\n"); wasapi_close(); return false; }
    char name[128]; dev_name(g_dev, name, sizeof name);
    rt_print("[AUDIO] WASAPI playing on: "); rt_print(name); rt_print(g_want[0] ? "  (--audio)" : "  (Windows default)"); rt_print("\n");
    return true;
}
bool wasapi_write(const int16_t* s) {   // false: device gone, caller reopens
    uint32_t pad = 0; uint8_t* buf = nullptr;
    if (vt<long (WINAPI*)(void*, uint32_t*)>(g_client, 6)(g_client, &pad) < 0) return false;
    if (pad == 0 && g_bufframes >= 256 * 7) {   // underrun: rebuild ~30 ms of cushion
        if (vt<long (WINAPI*)(void*, uint32_t, uint8_t**)>(g_render, 3)(g_render, 256 * 6, &buf) < 0) return false;
        vt<long (WINAPI*)(void*, uint32_t, DWORD)>(g_render, 4)(g_render, 256 * 6, 2);   // AUDCLNT_BUFFERFLAGS_SILENT
        pad = 256 * 6;
    }
    if (pad + 256 > g_bufframes || pad > 256 * 14) return true;   // device clock slower than ours: drop rather than lag
    if (vt<long (WINAPI*)(void*, uint32_t, uint8_t**)>(g_render, 3)(g_render, 256, &buf) < 0) return false;
    __builtin_memcpy(buf, s, 1024);
    return vt<long (WINAPI*)(void*, uint32_t, DWORD)>(g_render, 4)(g_render, 256, 0) >= 0;
}

void out_open() {
    if (has_arg("--wav")) g_wav = CreateFileA("audio.wav", GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0x80, nullptr);
    if (has_arg("--mute")) return;
    if (!has_arg("--waveout")) if (HANDLE ole = LoadLibraryA("ole32.dll")) {
        FnCoInit coinit = (FnCoInit)GetProcAddress(ole, "CoInitializeEx");
        g_cocreate = (FnCoCreate)GetProcAddress(ole, "CoCreateInstance"); g_cofree = (FnCoFree)GetProcAddress(ole, "CoTaskMemFree");
        if (coinit && g_cocreate && g_cofree) {
            coinit(nullptr, 0);
            if (g_cocreate(&CLSID_Enum, nullptr, 0x17, &IID_Enum, &g_enum) < 0) g_enum = nullptr;
            for (const char* p = rt_cmdline(); *p; p++) if (!__builtin_memcmp(p, "--audio=", 8)) {
                const char* v = p + 8; bool q = p > rt_cmdline() && p[-1] == '"';   // "--audio=Some Device"
                if (*v == '"') { q = true; v++; }                                       // --audio="Some Device"
                int i = 0; while (v[i] && i < 63 && (q ? v[i] != '"' : v[i] != ' ')) { g_want[i] = v[i]; i++; } g_want[i] = 0; break;
            }
            if (g_enum) { wasapi_open(); return; }   // no device right now is fine: the once-a-second check picks one up later
        }
    }
    HANDLE mm = LoadLibraryA("winmm.dll"); if (!mm) return;
    WoOpen open = (WoOpen)GetProcAddress(mm, "waveOutOpen");
    g_prepare = (WoHdr)GetProcAddress(mm, "waveOutPrepareHeader"); g_write = (WoHdr)GetProcAddress(mm, "waveOutWrite");
    WaveFmt f = {1, 2, 48000, 192000, 4, 16, 0};
    if (!open || !g_prepare || !g_write || open(&g_wo, ~0u, &f, 0, 0, 0) != 0) { g_wo = nullptr; rt_print("[AUDIO] no output device\n"); return; }
    rt_print("[AUDIO] waveOut playing on the default device\n");
    for (int i = 0; i < NBUF; i++) { g_hdr[i].data = (char*)g_pcm[i]; g_hdr[i].len = 1024; g_prepare(g_wo, &g_hdr[i], sizeof(WaveHdr)); }
}
void out_block(const int16_t* s) {
    if (g_wav != INVALID_HANDLE_VALUE) {
        DWORD w;
        if (g_ticks % 94 == 0) {   // refresh the header about twice a second, so the file is valid even if the process is killed
            uint32_t h[11] = {0x46464952, 36 + g_wav_bytes, 0x45564157, 0x20746D66, 16, 0x00020001, 48000, 192000, 0x00100004, 0x61746164, g_wav_bytes};
            SetFilePointerEx(g_wav, 0, nullptr, 0); WriteFile(g_wav, h, 44, &w, nullptr); SetFilePointerEx(g_wav, 0, nullptr, 2);
        }
        WriteFile(g_wav, s, 1024, &w, nullptr); g_wav_bytes += 1024;
    }
    if (g_enum) {
        bool ok = !g_client || wasapi_write(s);
        if (!ok) { rt_print("[AUDIO] device lost, reopening\n"); wasapi_close(); }
        if (g_want[0]) { if (!g_client && g_ticks % 188 == 0) wasapi_open(); return; }   // fixed device: retry until it is there
        if (!ok || g_ticks % 188 == 0) {   // about once a second, or right away on an error: follow the default device
            uint16_t id[128]; bool have = default_id(id), same = have && g_client;
            for (int i = 0; same && (id[i] || g_devid[i]); i++) same = id[i] == g_devid[i];
            if (!same && (have || g_client)) { if (have) rt_print("[AUDIO] default device changed\n"); if (!have || !wasapi_open()) wasapi_close(); }
        }
        return;
    }
    if (!g_wo) return;
    int queued = 0; for (int i = 0; i < NBUF; i++) if (g_hdr[i].flags & 0x10) queued++;
    auto put = [](const int16_t* src) {
        for (int i = 0; i < NBUF; i++) if (!(g_hdr[i].flags & 0x10)) {
            if (src) __builtin_memcpy(g_pcm[i], src, 1024); else __builtin_memset(g_pcm[i], 0, 1024);
            g_write(g_wo, &g_hdr[i], sizeof(WaveHdr)); return; }
    };
    if (queued == 0) for (int i = 0; i < 6; i++) put(nullptr);   // after an underrun, rebuild ~30 ms of cushion
    if (queued < 14) put(s);                                     // device clock slower than ours: drop rather than lag
}
float ldf(uint32_t a) { uint32_t v = ld32(g_mem, a); float f; __builtin_memcpy(&f, &v, 4); return f == f ? f : 0.f; }

DWORD WINAPI mixer(void*) {
    // Windows rounds timed waits up to 15.6 ms by default; the game's mixer has 5.3 ms per block
    if (auto wm = LoadLibraryA("winmm.dll")) if (auto tbp = (unsigned (WINAPI*)(unsigned))GetProcAddress(wm, "timeBeginPeriod")) tbp(1);
    out_open();
    SetThreadPriority(GetCurrentThread(), 15);   // TIME_CRITICAL: this thread is the audio hardware clock
    uint64_t start = now_us(), n = 0, last = 0; uint32_t film = has_arg("--filmsound") ? 100 : 0, rate = film;   // --filmsound: the sound clock follows the game speed, so --wav is in step with a film made in slow motion
    for (;;) {
        if (film && g_dbg.speed && g_dbg.speed != rate) { rate = g_dbg.speed; start = now_us(); n = 0; }
        uint64_t due = start + (film ? (n + 1) * 1600000 / 3 / rate : (n + 1) * 16000 / 3), t = now_us();   // 256 frames = 16000/3 us
        if (t < due) { rt_usleep(due - t); continue; }
        if (t < last + 3500) { rt_usleep(last + 3500 - t); continue; }   // catching up: the game still needs time to mix each block
        if (t > due + 60000) { start = t; n = 0; }                   // stalled for long: drop the backlog
        last = t; n++;
        float mix[512]; for (int i = 0; i < 512; i++) mix[i] = 0.f;
        uint64_t keys[8]; uint32_t qid[8];
        {
            Lock l;
            for (Port& p : g_port) if (p.state == 2) {
                // Play behind the index the game sees. It mixes 2 blocks ahead of that index, which is all the slack real hardware
                // gives it; our SPU code is slower and jittery, so give it up to 10 more blocks (53 ms) to finish each one.
                uint32_t lag = p.blocks > 6 ? (p.blocks - 6 < 10 ? p.blocks - 6 : 10) : 0;
                uint32_t base = p.addr + (p.cur + p.blocks - lag) % p.blocks * p.ch * 1024;
                for (uint32_t s = 0; s < 256; s++) {
                    uint32_t a = base + s * p.ch * 4;
                    float L = ldf(a), R = ldf(a + 4);
                    if (p.ch == 8) {   // L R C LFE Ls Rs Le Re
                        float c = ldf(a + 8) * 0.707f;
                        L += c + (ldf(a + 16) + ldf(a + 24)) * 0.707f; R += c + (ldf(a + 20) + ldf(a + 28)) * 0.707f;
                    }
                    mix[2 * s] += L * p.level; mix[2 * s + 1] += R * p.level;
                }
                __builtin_memset(g_mem + base, 0, p.ch * 1024);
                p.cur = (p.cur + 1) % p.blocks; p.tag++;
                st64(g_mem, p.idx_addr, p.cur);
            }
            g_ticks++;
            for (int i = 0; i < 8; i++) { keys[i] = g_keys[i]; qid[i] = g_qid[i]; }
        }
        for (int i = 0; i < 8; i++) if (keys[i]) {
            if (!qid[i]) { qid[i] = kernel_queue_by_key(keys[i]); Lock l; g_qid[i] = qid[i]; }
            if (qid[i] && kernel_queue_push(qid[i], 0, 0, 0, 0) == 0x80010005u) { Lock l; g_qid[i] = 0; }   // ESRCH: queue was recreated
        }
        int16_t pcm[512];
        for (int i = 0; i < 512; i++) { float v = mix[i] * 32767.f; pcm[i] = (int16_t)(v > 32767.f ? 32767.f : v < -32768.f ? -32768.f : v); }
        out_block(pcm);
        if (g_ticks % 1500 == 0) spu_record_write();   // --spurec: save as we go, test runs get killed
    }
}
Port* port(uint64_t n) { return (uint32_t)n < 8 && g_port[(uint32_t)n].state ? &g_port[(uint32_t)n] : nullptr; }
const uint64_t E_PORT_OPEN = 0x80310706u, E_PARAM = 0x80310704u, E_FULL = 0x80310705u;

void h_Init(PPUContext& c, uint8_t* m) {
    Lock l;
    if (!g_started) { g_started = true; g_mem = m; QueryPerformanceFrequency(&g_freq); g_t0 = (int64_t)now_us();
        CreateThread(nullptr, 1 << 17, mixer, nullptr, 0, nullptr); }
    c.r[3] = 0;
}
void h_Ok(PPUContext& c, uint8_t*) { c.r[3] = 0; }
void h_PortOpen(PPUContext& c, uint8_t* m) {
    uint32_t a = (uint32_t)c.r[3], ch = (uint32_t)ld64(m, a), nb = (uint32_t)ld64(m, a + 8);
    if ((ch != 2 && ch != 8) || !nb || nb > 32) { c.r[3] = E_PARAM; return; }
    Lock l;
    for (int i = 0; i < 8; i++) if (!g_port[i].state) {
        static uint32_t buf[8], idx[8];
        if (!buf[i]) { buf[i] = rt_guest_alloc(32 * 8 * 1024, 0x10000); idx[i] = rt_guest_alloc(16, 16); }
        Port& p = g_port[i]; p = {1, ch, nb, buf[i], idx[i], 0, 1.f, 0};
        uint32_t lv = ld32(m, a + 24); float f; __builtin_memcpy(&f, &lv, 4);
        if ((ld64(m, a + 16) & 0x1000) && f >= 0.f && f <= 16.f) p.level = f;   // CELL_AUDIO_PORTATTR_INITLEVEL
        __builtin_memset(m + p.addr, 0, ch * nb * 1024); st64(m, p.idx_addr, 0);
        st32(m, (uint32_t)c.r[4], i); c.r[3] = 0; return;
    }
    c.r[3] = E_FULL;
}
void h_GetPortConfig(PPUContext& c, uint8_t* m) {
    Lock l; Port* p = port(c.r[3]); if (!p) { c.r[3] = E_PORT_OPEN; return; }
    uint32_t o = (uint32_t)c.r[4];
    st32(m, o, p->idx_addr); st32(m, o + 4, p->state); st64(m, o + 8, p->ch); st64(m, o + 16, p->blocks);
    st32(m, o + 24, p->ch * p->blocks * 1024); st32(m, o + 28, p->addr); c.r[3] = 0;
}
void h_PortStart(PPUContext& c, uint8_t*) { Lock l; Port* p = port(c.r[3]); if (p) p->state = 2; c.r[3] = p ? 0 : E_PORT_OPEN; }
void h_PortStop(PPUContext& c, uint8_t*) { Lock l; Port* p = port(c.r[3]); if (p) p->state = 1; c.r[3] = p ? 0 : E_PORT_OPEN; }
void h_PortClose(PPUContext& c, uint8_t*) { Lock l; Port* p = port(c.r[3]); if (p) p->state = 0; c.r[3] = p ? 0 : E_PORT_OPEN; }
void h_SetLevel(PPUContext& c, uint8_t*) { Lock l; Port* p = port(c.r[3]); if (p) p->level = (float)c.f[1]; c.r[3] = p ? 0 : E_PORT_OPEN; }
void h_SetQueue(PPUContext& c, uint8_t*) {
    Lock l; uint64_t k = c.r[3]; c.r[3] = 0;
    for (uint64_t& s : g_keys) if (s == k) return;
    for (int i = 0; i < 8; i++) if (!g_keys[i]) { g_keys[i] = k; g_qid[i] = 0; return; }
}
void h_RemoveQueue(PPUContext& c, uint8_t*) { Lock l; for (uint64_t& s : g_keys) if (s == c.r[3]) s = 0; c.r[3] = 0; }
void h_BlockTag(PPUContext& c, uint8_t* m) {
    Lock l; Port* p = port(c.r[3]); if (!p) { c.r[3] = E_PORT_OPEN; return; }
    st64(m, (uint32_t)c.r[5], p->tag + ((uint32_t)c.r[4] + p->blocks - p->cur) % p->blocks); c.r[3] = 0;
}
void h_Timestamp(PPUContext& c, uint8_t* m) {
    Lock l; Port* p = port(c.r[3]); if (!p) { c.r[3] = E_PORT_OPEN; return; }
    int64_t dt = (int64_t)(c.r[4] - p->tag) * 16000 / 3;
    st64(m, (uint32_t)c.r[5], now_us() + dt); c.r[3] = 0;
}
}
extern const HleReg g_audio_handlers[] = {
    {"cellAudioInit", h_Init}, {"cellAudioQuit", h_Ok}, {"cellAudioPortOpen", h_PortOpen}, {"cellAudioGetPortConfig", h_GetPortConfig},
    {"cellAudioPortStart", h_PortStart}, {"cellAudioPortStop", h_PortStop}, {"cellAudioPortClose", h_PortClose},
    {"cellAudioSetPortLevel", h_SetLevel}, {"cellAudioSetNotifyEventQueue", h_SetQueue}, {"cellAudioRemoveNotifyEventQueue", h_RemoveQueue},
    {"cellAudioGetPortBlockTag", h_BlockTag}, {"cellAudioGetPortTimestamp", h_Timestamp},
};
extern const size_t g_audio_handler_count = sizeof(g_audio_handlers) / sizeof(g_audio_handlers[0]);
