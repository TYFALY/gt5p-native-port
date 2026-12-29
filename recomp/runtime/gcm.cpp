void soft_report();
// cellGcmSys / cellVideoOut / basic cellSysutil, plus a null RSX: a host thread that consumes the
// guest's GPU command stream (FIFO), follows jumps/calls and executes the synchronisation methods
// (labels, semaphores, reference, flips) so the CPU side keeps running. Drawing is discarded here;
// the Vulkan/D3D12 backend will plug into rsx_method().
#include "ppu.h"
#include "runtime.h"
#include "debug.h"
extern GtDbg g_dbg; void dbg_init(); void dbg_clock(uint32_t rate); static void (*g_gpu_idle)();
#include <immintrin.h>
#include "win_min.h"
#include "hle.h"

// ---- guest layout owned by the GCM layer
static const uint32_t RSX_LOCAL = 0xC0000000u, RSX_LOCAL_SIZE = 0x0F900000u;
static const uint32_t GCM_AREA  = 0xE2000000u;
static const uint32_t GCM_CTX   = GCM_AREA + 0x000;     // CellGcmContextData {begin, end, current, callback}
static const uint32_t GCM_CTRL  = GCM_AREA + 0x040;     // CellGcmControl {put, get, ref}
static const uint32_t GCM_LABEL = GCM_AREA + 0x10000;   // 256 labels x 16 bytes
static const uint32_t GCM_IOTAB = GCM_AREA + 0x20000;   // ioAddress[4096] (EA MB -> IO MB)
static const uint32_t GCM_EATAB = GCM_AREA + 0x30000;   // eaAddress[512]  (IO MB -> EA MB)

static uint32_t g_io2ea[512];          // IO MB -> EA MB, 0xFFFF = unmapped
static uint16_t g_ea2io[4096];         // EA MB -> IO MB + 1, 0 = unmapped (SPU FIFO puts)
static uint32_t g_io_next = 0, g_io_size = 0;
static volatile uint32_t g_flip_status = 0, g_flips = 0;
uint32_t gcm_flips() { return g_flips; }
static uint32_t g_last_begin = 0;
uint32_t gcm_last_begin() { return g_last_begin; }
static uint32_t g_display[8][5];        // offset, pitch, width, height, valid
static uint32_t g_cmd_cb_desc = 0;

static inline uint32_t ald32(uint32_t a) { uint32_t v = __atomic_load_n((uint32_t*)(g_mem + a), __ATOMIC_ACQUIRE); return __builtin_bswap32(v); }
static inline void ast32(uint32_t a, uint32_t v) { __atomic_store_n((uint32_t*)(g_mem + a), __builtin_bswap32(v), __ATOMIC_RELEASE); }

static void io_map(uint32_t ea, uint32_t io, uint32_t size) {
    for (uint32_t i = 0; i < (size + 0xFFFFF) >> 20; i++) {
        g_io2ea[(io >> 20) + i] = (ea >> 20) + i; g_ea2io[((ea >> 20) + i) & 4095] = (uint16_t)((io >> 20) + i + 1);
        st16(g_mem, GCM_EATAB + 2 * ((io >> 20) + i), (uint16_t)((ea >> 20) + i));
        st16(g_mem, GCM_IOTAB + 2 * ((ea >> 20) + i), (uint16_t)((io >> 20) + i));
    }
}
static uint32_t io_to_ea(uint32_t io) {
    uint32_t e = g_io2ea[(io >> 20) & 511];
    return e == 0xFFFF ? 0 : (e << 20) | (io & 0xFFFFF);
}
static bool ea_to_offset(uint32_t ea, uint32_t* off) {
    if (ea >= RSX_LOCAL && ea < RSX_LOCAL + RSX_LOCAL_SIZE) { *off = ea - RSX_LOCAL; return true; }
    for (uint32_t i = 0; i < 512; i++) if (g_io2ea[i] == (ea >> 20)) { *off = (i << 20) | (ea & 0xFFFFF); return true; }
    return false;
}
// IO offset of a main-memory address the RSX can fetch commands from (SPU puts over the FIFO use it); RSX local memory excluded
bool gcm_fifo_offset(uint32_t ea, uint32_t* off) {
    if (ea >= RSX_LOCAL) return false;
    uint32_t m = g_ea2io[ea >> 20]; if (!m) return false;
    *off = ((m - 1) << 20) | (ea & 0xFFFFF); return true;
}

// ---- display interrupts: vblank / flip / user handlers run on one guest "interrupt" context
PPUContext* kernel_new_context(uint32_t stack);
void kernel_call_guest(PPUContext& c, uint32_t opd, uint64_t a0, uint64_t a1, uint64_t a2 = 0);
static volatile uint32_t g_h_vblank = 0, g_h_flip = 0, g_h_user = 0, g_h_second = 0;
static volatile uint32_t g_flip_pending = 0, g_user_pending = 0, g_user_args[64], g_user_head = 0, g_user_tail = 0;
static volatile uint64_t g_vblank_count = 0;
static SRWLOCK g_user_lock;
static uint32_t cmdline_num(const char* key);
extern "C" void rt_usleep(uint64_t us);
extern "C" void rt_yield();
// Flip and user (cellGcmSetUserCommand) interrupts reach the game at once, as on the console. They used to wait for the next vblank: a picture whose
// RSX work took 17 ms then cost two whole refreshes, one of 34 ms three. --irqvbl=1 = old behaviour (for A/B).
static HANDLE g_irq = nullptr; static bool g_irq_late = false;
static void irq_kick() { if (g_irq && !g_irq_late) SetEvent(g_irq); }
static void irq_deliver(PPUContext* c) {
    while (g_flip_pending) { __atomic_fetch_sub(&g_flip_pending, 1, __ATOMIC_SEQ_CST); if (g_h_flip) kernel_call_guest(*c, g_h_flip, 1, 0); }
    for (;;) {
        uint32_t arg = 0; bool have = false;
        AcquireSRWLockExclusive(&g_user_lock);
        if (g_user_head != g_user_tail) { arg = g_user_args[g_user_tail++ & 63]; have = true; }
        ReleaseSRWLockExclusive(&g_user_lock);
        if (!have) break;
        if (g_h_user) kernel_call_guest(*c, g_h_user, arg, 0);
    }
}
// --maxfps=N: more than 60 pictures per second in a race. The race makes one step per vblank and takes every step for 1/60 s, so a shorter vblank alone makes it run too fast.
// While a race runs (its timer 005A4BA8 was called in the last second) the vblank period, the game's stored step lengths (RACE_DT) and the race clock (50 units of 1/3000 s per step, 005A4BA8, 00590FC0 and per car
// 0057A480, hook in build.sh) all follow the rate. Menus keep 60. The rate must divide 3000 so that the clock stays exact.
static volatile uint32_t g_race_hz = 60, g_race_seen = 0;
// g_race_tick: length of a step now. rt_race_step = the race timer moves (on = it counts: a race is really running, not only its grid page). rt_race_units: steps of one race object
// -> units, each step at the length it had when it was taken (the steps before the start are at 60 per second).
extern "C++" {
volatile uint32_t g_race_tick = 50;
int64_t rt_race_step(uint32_t on) { if (on) g_race_seen = (uint32_t)g_vblank_count | 1; return g_race_tick; }
int64_t rt_race_units(uint32_t obj, uint32_t n) {
    static volatile uint32_t lock = 0; static uint32_t o = 0, last = 0; static int64_t sum = 0;
    while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) __builtin_ia32_pause();
    if (obj != o || n < last) { o = obj; last = 0; sum = 0; }
    sum += (int64_t)(n - last) * g_race_tick; last = n; int64_t r = sum;
    __atomic_store_n(&lock, 0, __ATOMIC_RELEASE); return r; }
int64_t rt_show_tick() { return g_race_tick; }
}
// v03.00: every stored 1/60 its code reads
static const uint32_t RACE_DT3[] = {0x0126B0B4, 0x01270358, 0x01271594, 0x0126DC08, 0x01283BAC, 0x01280620, 0x01280328, 0x0128015C, 0x012829D4, 0x01282954, 0x0128362C, 0x012845DC, 0x01286690, 0x012863EC, 0x01286164, 0x01286E5C, 0x01285BD8, 0x01285B50, 0x01286C6C, 0x01280568, 0x01282C8C, 0x01286964};
static const uint32_t RACE_DT[] = {0x00F69830, 0x00F6C024, 0x00F731F0, 0x00F75A10, 0x00F7D2E8, 0x00F7D454, 0x00F7D678, 0x00F7D7FC, 0x00F7D954, 0x00F7D984, 0x00F7E5D4, 0x00F7E65C, 0x00F7E770, 0x00F7E97C, 0x00F80558, 0x00F80E68, 0x00F81C58, 0x00F81DFC, 0x00F8201C, 0x00F82320, 0x00F826C0, 0x00F827B8, 0x00F828B8, 0x00F8309C, 0x00F831A0};
extern "C" __declspec(dllimport) void* WINAPI LoadLibraryA(const char*);
extern "C" __declspec(dllimport) void* WINAPI GetProcAddress(void*, const char*);
static uint32_t cmdline_opt(const char* key) {   // "--key=5" -> 5, plain "--key" (how key=1 in the ini arrives) -> 1, absent -> 0
    int kl = 0; while (key[kl]) kl++;
    for (const char* p = rt_cmdline(); *p; p++) { int i = 0; while (i < kl && p[i] == key[i]) i++; if (i < kl) continue; p += kl; if (*p == ' ' || !*p) return 1; if (*p != '=') continue; uint32_t v = 0; for (p++; *p >= '0' && *p <= '9'; p++) v = v * 10 + (uint32_t)(*p - '0'); return v; }
    return 0;
}
static uint32_t race_hz_auto() {   // --maxfps=1: the rate of the screen, or half of it when that is still 100 or more (every picture then stays equally long); 120 at most (every step costs processor time)
    int hz = 60; void *u = LoadLibraryA("user32.dll"), *g = LoadLibraryA("gdi32.dll");
    if (u && g) if (auto dc = (void* (WINAPI*)(void*))GetProcAddress(u, "GetDC")) if (auto cap = (int (WINAPI*)(void*, int))GetProcAddress(g, "GetDeviceCaps")) hz = cap(dc(nullptr), 116);   // VREFRESH
    uint32_t w = (uint32_t)(hz > 60 ? hz : 60) + 1; if (w >= 200) w /= 2;
    rt_print("[RACE] screen "); rt_print_dec((uint64_t)hz); rt_print(" Hz, race limit "); rt_print_dec(w > 120 ? 120 : w); rt_print("\n");
    return w > 120 ? 120 : w < 60 ? 60 : w;
}
static uint32_t race_hz_want() {
    static uint32_t opt = 0; if (!opt) { opt = cmdline_opt("--maxfps"); if (opt == 1) opt = race_hz_auto(); if (!opt) opt = 60; }
    uint32_t w = g_dbg.knob[10] ? g_dbg.knob[10] : opt; static const uint8_t R[] = {60, 75, 100, 120, 125, 150, 200, 250}; uint32_t b = 60; for (uint32_t v : R) if (v <= w) b = v; return b;
}
#include "v3map.h"
#include "physics.inc"
#include "smoke.inc"
#include "drive.inc"
bool rt_racing() { return g_race_seen && (int32_t)((uint32_t)g_vblank_count - g_race_seen) < (int32_t)g_race_hz; }   // songs.inc
static void race_rate(uint8_t* m, uint32_t hz) {
    static bool once = false; if (!once) { once = true; g_dbg.smoke = cmdline_opt("--smoke"); float f = 59.94f * (float)race_hz_want() / 60.0f; uint32_t v; __builtin_memcpy(&v, &f, 4); st32(m, v3_at(0x00F801E8u), v); }   // an event's time limit in steps: set before the race starts
    if (hz == g_race_hz) return;
    float dt = 1.0f / (float)hz, dv = 1001.0f / 1000.0f / (float)hz; uint32_t a, b; __builtin_memcpy(&a, &dt, 4); __builtin_memcpy(&b, &dv, 4);
    if (g_v1) for (uint32_t ea : RACE_DT) st32(m, ea, a); else for (uint32_t ea : RACE_DT3) st32(m, ea, a);
    float tk = 3000.0f / (float)hz; uint32_t t; __builtin_memcpy(&t, &tk, 4); st32(m, v3_at(0x00F80400u), t);   // part of a step at which a car crossed the line (005A3730)
    st32(m, v3_at(0x00F84090u), b); st32(m, v3_at(0x00F7D140u), b);
    g_race_tick = 3000 / hz; g_race_hz = hz;
    rt_print("[RACE] "); rt_print_dec(hz); rt_print(" steps per second\n");
}
static DWORD WINAPI vblank_thread(void* p) {
    uint32_t period = cmdline_num("--vbus="); if (!period) period = 16683;
    PPUContext* c = (PPUContext*)p;
    int64_t fq; QueryPerformanceFrequency(&fq);
    auto us = [&]() { int64_t t; QueryPerformanceCounter(&t); return (uint64_t)t / (uint64_t)fq * 1000000ull + (uint64_t)t % (uint64_t)fq * 1000000ull / (uint64_t)fq; };
    uint64_t next = us();   // GetTickCount64 has 15.6 ms steps: far too coarse to pace a 16.7 ms frame
    for (;;) {
        // 59.94 Hz
        if (g_dbg.frozen) { Sleep(1); next = us(); continue; }   // debug pause: no vblanks either
        next += (g_dbg.knob[6] ? g_dbg.knob[6] : period * 60 / g_race_hz) * 100ull / (g_dbg.on && !g_dbg.knob[0] ? g_dbg.speed : 100);
        uint64_t now = us();
        if (now > next + 100000) next = now;
        while (now < next && !g_dbg.frozen) {
            if (WaitForSingleObject(g_irq, next - now > 1500 ? 1 : 0) == 0) irq_deliver(c); else if (next - now <= 1500) Sleep(0);
            now = us(); }
        g_vblank_count++; { uint64_t t = __builtin_ia32_rdtsc(); dbg_tr(g_dbg, 0xB0000003u, 6, 0, t, t); }
        irq_deliver(c);
        if (g_h_vblank) kernel_call_guest(*c, g_h_vblank, 1, 0);
        if (g_h_second) kernel_call_guest(*c, g_h_second, 1, 0);
    }
}
static void vblank_start() {
    static volatile uint32_t started = 0;
    if (__atomic_exchange_n(&started, 1, __ATOMIC_SEQ_CST)) return;
    g_irq_late = cmdline_num("--irqvbl=") != 0; g_irq = CreateEventA(nullptr, 0, 0, nullptr);
    PPUContext* c = kernel_new_context(0x10000);
    rt_thread_register(c, CreateThread(nullptr, 64u << 20, vblank_thread, c, 0x10000, nullptr));
}
static void h_SetVBlankHandler(PPUContext& c, uint8_t*) { g_h_vblank = (uint32_t)c.r[3]; vblank_start(); }
static void h_SetFlipHandler(PPUContext& c, uint8_t*) { g_h_flip = (uint32_t)c.r[3]; vblank_start(); }
static void h_SetUserHandler(PPUContext& c, uint8_t*) { g_h_user = (uint32_t)c.r[3]; vblank_start(); }
static void h_SetSecondVHandler(PPUContext& c, uint8_t*) { g_h_second = (uint32_t)c.r[3]; vblank_start(); }
static void user_command(uint32_t arg) {
    AcquireSRWLockExclusive(&g_user_lock);
    g_user_args[g_user_head++ & 63] = arg;
    ReleaseSRWLockExclusive(&g_user_lock);
    irq_kick();
}

// ---- null RSX -------------------------------------------------------------
static uint32_t g_sem_offset_406e = 0, g_sem_offset_4097 = 0;
static uint32_t g_st_draw, g_st_idx, g_st_clear, g_st_begin, g_st_fp, g_st_vp, g_st_tex, g_clear_color;
static bool g_dstat, g_dbgtex, g_dlog; void prof_report(); static void dbg_attrs();
extern "C" void rt_hits_start();
static uint32_t cmdline_num(const char* key) {   // --key=<decimal>; 0 when absent
    const char* cl = rt_cmdline(); int kl = 0; while (key[kl]) kl++;
    for (const char* p = cl; *p; p++) { int i = 0; while (i < kl && p[i] == key[i]) i++; if (i == kl) { uint32_t v = 0; for (p += kl; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0'); return v; } }
    return 0;
}
static uint32_t g_ff = 0xFFFFFFFFu;   // --ff=N: skip all rasterisation until flip N (fast-forward)
uint32_t cmdline_value(const char* key) { return cmdline_num(key); }
static inline bool ff_skip() { if (g_ff == 0xFFFFFFFFu) g_ff = cmdline_num("--ff="); return g_flips < g_ff; }
static uint32_t g_reg[0x2000];   // raw method shadow (index = method/4)
static uint32_t g_tex[16][8];   // offset, format, address, control0, control1, filter, rect, border
static void rsx_method(uint32_t method, uint32_t arg);
static uint32_t g_mcnt[0x800]; uint32_t g_dmeth[0x20];
static uint32_t g_vconst[512 * 4], g_vc_cur = 0;
static uint32_t g_vpmem[512 * 4], g_vp_cur = 0, g_prim = 0, g_logn = 0;
static void draw_log(uint32_t arg) {
    if (g_logn >= 3) return; g_logn++;
    rt_print("[DRAW] prim "); rt_print_hex(g_prim, 2); rt_print(" first "); rt_print_hex(arg & 0xFFFFFF, 6); rt_print(" count "); rt_print_dec((arg >> 24) + 1);
    rt_print(" surf fmt "); rt_print_hex(g_reg[0x208 / 4], 8); rt_print(" pitchA "); rt_print_hex(g_reg[0x20C / 4], 6); rt_print(" colA "); rt_print_hex(g_reg[0x210 / 4], 8);
    rt_print(" clipH "); rt_print_hex(g_reg[0x200 / 4], 8); rt_print(" clipV "); rt_print_hex(g_reg[0x204 / 4], 8);
    rt_print(" vpH "); rt_print_hex(g_reg[0xA00 / 4], 8); rt_print(" vpV "); rt_print_hex(g_reg[0xA04 / 4], 8); rt_print(" fp "); rt_print_hex(g_reg[0x8E4 / 4], 8); rt_print("\n");
    rt_print("   vp off/scale:"); for (int i = 0; i < 8; i++) { rt_print(" "); rt_print_hex(g_reg[0xA20 / 4 + i], 8); } rt_print("\n");
    for (int i = 0; i < 16; i++) { uint32_t f = g_reg[0x1740 / 4 + i]; if ((f & 0xF) == 0 && !(f >> 4)) continue;
        rt_print("   attr "); rt_print_dec(i); rt_print(" off "); rt_print_hex(g_reg[0x1680 / 4 + i], 8); rt_print(" fmt "); rt_print_hex(f, 8); rt_print("\n"); }
    { uint32_t fpo = g_reg[0x8E4 / 4] & ~3u, fea = (g_reg[0x8E4 / 4] & 3) == 1 ? RSX_LOCAL + fpo : io_to_ea(fpo); rt_print("   fp words:");
      for (int i = 0; i < 16 && fea; i++) { rt_print(" "); rt_print_hex(ld32(g_mem, fea + i * 4), 8); } rt_print("\n"); }
    rt_print("   vconst:"); for (int i = 0; i < 24; i++) { rt_print(" "); rt_print_hex(g_vconst[i], 8); } rt_print("\n");
    rt_print("   color regs 1C00+: "); for (int i = 0; i < 16; i++) { rt_print(" "); rt_print_hex(g_reg[0x1C00 / 4 + i], 8); } rt_print("\n");
    rt_print("   vp start "); rt_print_hex(g_reg[0x1EA0 / 4], 4); rt_print(" words:"); for (int i = 0; i < 12; i++) { rt_print(" "); rt_print_hex(g_vpmem[i], 8); } rt_print("\n");
}
static void tex_dump_frame();
static void tex_dump_draw(uint32_t first);
extern "C" void window_present(uint32_t, uint32_t, uint32_t, uint32_t); extern "C" void window_start();
// ---- frame capture (--capture=N) and offline replay (--replay=file)
// The capture holds the RSX state at the start of frame N, every method written during frame N, all of RSX local
// memory and every IO-mapped MB of main memory at the end of the frame. --replay feeds it back through rsx_method.
struct CapState { uint32_t magic, flip, buf, nmeth; uint32_t reg[0x2000]; uint32_t tex[16][8]; uint32_t vconst[512 * 4], vc_cur, vpmem[512 * 4], vp_cur, prim; uint32_t display[8][5]; uint32_t io2ea[512]; };
static CapState* g_cap; static uint32_t* g_cap_stream; static uint32_t g_cap_n, g_cap_flip = 0xFFFFFFFFu; static volatile int g_cap_on;
static const uint32_t CAP_MAX = 64u << 20;   // methods and recorded memory, 8 bytes each (a full race grid needs more than 16M)
static void cap_state(CapState& st) {
    __builtin_memcpy(st.reg, g_reg, sizeof st.reg); __builtin_memcpy(st.tex, g_tex, sizeof st.tex);
    __builtin_memcpy(st.vconst, g_vconst, sizeof st.vconst); st.vc_cur = g_vc_cur; __builtin_memcpy(st.vpmem, g_vpmem, sizeof st.vpmem); st.vp_cur = g_vp_cur; st.prim = g_prim;
    __builtin_memcpy(st.display, g_display, sizeof st.display); __builtin_memcpy(st.io2ea, g_io2ea, sizeof st.io2ea);
}
static void fwrite_all(HANDLE h, const void* p, uint64_t n) {   // 64 KB chunks; uncommitted guest pages are written as zeros
    static uint8_t zero[1u << 16]; const uint8_t* b = (const uint8_t*)p;
    while (n) { DWORD w = n > sizeof zero ? (DWORD)sizeof zero : (DWORD)n, got = 0; if (!WriteFile(h, b, w, &got, nullptr) || got != w) { SetFilePointerEx(h, -(int64_t)got, nullptr, 1); got = 0; WriteFile(h, zero, w, &got, nullptr); if (!got) break; } b += w; n -= w; } }
static void fread_all(HANDLE h, void* p, uint64_t n) { uint8_t* b = (uint8_t*)p; while (n) { DWORD w = n > (1u << 30) ? (1u << 30) : (DWORD)n, got = 0; ReadFile(h, b, w, &got, nullptr); if (!got) break; b += got; n -= got; } }
extern "C" __declspec(dllimport) int WINAPI DeleteFileA(const char*);
static bool dumps_on_fwd();
static void cap_frame_start() {
    if (g_cap_flip == 0xFFFFFFFFu) g_cap_flip = cmdline_num("--capture=");
    if (g_dbg.capture && !g_cap_on) { g_dbg.capture = 0; g_cap_flip = g_flips + 1; }
    if (!g_cap_flip && dumps_on_fwd() && g_flips % 30 == 0 && DeleteFileA("capture.txt")) g_cap_flip = g_flips + 1;   // touch capture.txt to grab the next frame
    if (!g_cap_flip || g_flips + 1 != g_cap_flip || g_cap_on) return;
    if (!g_cap) g_cap = (CapState*)VirtualAlloc(nullptr, sizeof(CapState), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_cap_stream) g_cap_stream = (uint32_t*)VirtualAlloc(nullptr, CAP_MAX * 8, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    cap_state(*g_cap); g_cap_n = 0; g_cap_on = 1;
    rt_print("[CAP] recording frame "); rt_print_dec(g_cap_flip); rt_print("\n");
}
static void cap_frame_end(uint32_t buf) {
    if (!g_cap_on) return;
    g_cap_on = 0;
    if (g_cap_n < 5000) { cap_state(*g_cap); g_cap_n = 0; g_cap_on = 1; g_cap_flip = g_flips + 1; return; }   // flip without a scene: take the next one
    CapState& st = *g_cap; st.magic = 0x50414347; st.flip = g_flips; st.buf = buf; st.nmeth = g_cap_n;
    __builtin_memcpy(st.display, g_display, sizeof st.display); __builtin_memcpy(st.io2ea, g_io2ea, sizeof st.io2ea);
    char nm[32] = "frame0000.cap"; uint32_t f = g_cap_flip; nm[5] = '0' + f / 1000 % 10; nm[6] = '0' + f / 100 % 10; nm[7] = '0' + f / 10 % 10; nm[8] = '0' + f % 10;
    HANDLE h = CreateFileA(nm, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    fwrite_all(h, &st, sizeof st); fwrite_all(h, g_cap_stream, (uint64_t)g_cap_n * 8);
    fwrite_all(h, g_mem + RSX_LOCAL, RSX_LOCAL_SIZE);
    uint32_t nmb = 0; for (uint32_t i = 0; i < 512; i++) if (g_io2ea[i] != 0xFFFF) { fwrite_all(h, g_mem + ((uint64_t)g_io2ea[i] << 20), 1u << 20); nmb++; }
    CloseHandle(h);
    rt_print("[CAP] wrote "); rt_print(nm); rt_print(": "); rt_print_dec(g_cap_n); rt_print(" methods, "); rt_print_dec(nmb); rt_print(" MB main memory\n");
}
static bool gpu_on(); extern void (*g_replay_flip)(uint32_t); extern void (*g_gpu_setdisp)(uint32_t, uint32_t); void (*g_gpu_setdisp)(uint32_t, uint32_t); extern void (*g_gpu_written)(uint32_t); extern void (*g_gpu_sync)(uint32_t, uint32_t);
extern "C" void gcm_replay(const char* path) {
    HANDLE h = CreateFileA(path, GENERIC_READ, 1, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { rt_print("[REPLAY] cannot open capture\n"); return; }
    CapState* st = (CapState*)VirtualAlloc(nullptr, sizeof(CapState), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    fread_all(h, st, sizeof *st);
    uint32_t* stream = (uint32_t*)VirtualAlloc(nullptr, (uint64_t)st->nmeth * 8 + 8, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    fread_all(h, stream, (uint64_t)st->nmeth * 8);
    VirtualAlloc(g_mem + RSX_LOCAL, RSX_LOCAL_SIZE, MEM_COMMIT, PAGE_READWRITE);
    fread_all(h, g_mem + RSX_LOCAL, RSX_LOCAL_SIZE);
    for (uint32_t i = 0; i < 512; i++) if (st->io2ea[i] != 0xFFFF) { uint8_t* p = g_mem + ((uint64_t)st->io2ea[i] << 20); VirtualAlloc(p, 1u << 20, MEM_COMMIT, PAGE_READWRITE); fread_all(h, p, 1u << 20); }
    CloseHandle(h);
    __builtin_memcpy(g_reg, st->reg, sizeof g_reg); __builtin_memcpy(g_tex, st->tex, sizeof g_tex);
    __builtin_memcpy(g_vconst, st->vconst, sizeof g_vconst); g_vc_cur = st->vc_cur; __builtin_memcpy(g_vpmem, st->vpmem, sizeof g_vpmem); g_vp_cur = st->vp_cur; g_prim = st->prim;
    __builtin_memcpy(g_display, st->display, sizeof g_display); __builtin_memcpy(g_io2ea, st->io2ea, sizeof g_io2ea);
    g_flips = st->flip; g_ff = 0;
    gpu_on();
    uint32_t loops = cmdline_num("--loops="); if (!loops) loops = 1;
    for (uint32_t it = 0; it < loops; it++) {
    __builtin_memcpy(g_reg, st->reg, sizeof g_reg); __builtin_memcpy(g_tex, st->tex, sizeof g_tex);
    __builtin_memcpy(g_vconst, st->vconst, sizeof g_vconst); g_vc_cur = st->vc_cur; __builtin_memcpy(g_vpmem, st->vpmem, sizeof g_vpmem); g_vp_cur = st->vp_cur; g_prim = st->prim;
    uint64_t t0 = GetTickCount64();
    uint32_t upto = cmdline_num("--upto="), nend = 0; g_dstat = cmdline_num("--dstat=") != 0; g_dbgtex = cmdline_num("--dbgtex=") != 0; g_dlog = cmdline_num("--dlog=") != 0;   // --upto=K: stop after the K-th BEGIN_END(0) and dump that draw's colour target
    for (uint32_t i = 0; i < st->nmeth; i++) { uint32_t m = stream[2 * i], a = stream[2 * i + 1]; if (m == 0xFEAC) continue;
        if (m == 0xFEAD) { uint32_t nw = stream[2 * i + 3]; __builtin_memcpy(g_mem + a, stream + 2 * i + 4, (uint64_t)nw * 8); i += 1 + nw; continue; }   // memory a draw read (cap_mem)
        rsx_method(m, a);
        { static uint32_t dm = 0xFFFFFFFF; if (dm == 0xFFFFFFFF) dm = cmdline_num("--dlogm="); if (dm && nend + 1 == dm) { rt_print("[DM] "); rt_print_hex(m, 4); rt_print(" "); rt_print_hex(a, 8); rt_print("\n"); } }
        if (g_dlog && ((m >= 0x1C30 && m < 0x1C40) || m == 0x174C || m == 0x168C || m == 0x1FF0 || m == 0x1FF4 || m == 0x1E9C || m == 0x1EF8)) { static int nw = 0; if (nw++ < 3000) { rt_print("[DW] d"); rt_print_dec(nend); rt_print(" m "); rt_print_hex(m, 4); rt_print(" = "); rt_print_hex(a, 8); rt_print("\n"); } }
        if (m == 0x1808 && !a && g_dlog) {   // --dlog=1: one line per draw (index, target, fp, blend, stencil, colour mask, imm attr3)
            float* v = (float*)&g_reg[0x1C00 / 4 + 3 * 4]; rt_print("[DL] "); rt_print_dec(nend + 1); rt_print(" col "); rt_print_hex(g_reg[0x210 / 4], 8); rt_print(" fp "); rt_print_hex(g_reg[0x8E4 / 4], 8);
            rt_print(" bl "); rt_print_hex(g_reg[0x310 / 4], 1); rt_print(" "); rt_print_hex(g_reg[0x314 / 4], 8); rt_print(" "); rt_print_hex(g_reg[0x318 / 4], 8);
            rt_print(" st "); for (uint32_t r = 0x328; r <= 0x344; r += 4) { rt_print_hex(g_reg[r / 4], 8); rt_print(","); }
            rt_print(" cm "); rt_print_hex(g_reg[0x324 / 4], 8); rt_print(" z "); rt_print_hex(g_reg[0xA74 / 4], 1); rt_print(" zeta "); rt_print_hex(g_reg[0x214 / 4], 8);
            rt_print(" a3 "); for (int k = 0; k < 4; k++) { rt_print_dec((uint64_t)(int64_t)(v[k] * 1000)); rt_print(" "); } rt_print("\n"); }
        if (m == 0x1808 && !a && ++nend == upto) {
            uint32_t pitch = g_reg[0x20C / 4] & 0xFFFF, h = g_reg[0x204 / 4] >> 16, off = g_reg[0x210 / 4] & 0x0FFFFFFF, sf = g_reg[0x208 / 4];
            uint32_t bytes = ((sf >> 8) & 0xF) == 2 ? (4u << ((sf >> 16) & 0xFF) << ((sf >> 24) & 0xFF)) : pitch * h;
            if (g_replay_flip) g_replay_flip(off);   // GPU renderer: read the target back first
            rt_dump("replay_tgt.bin", RSX_LOCAL + off, bytes);
            rt_print("[REPLAY] stopped after draw "); rt_print_dec(upto); rt_print(" target "); rt_print_hex(off, 8); rt_print(" sfmt "); rt_print_hex(sf, 8); rt_print(" pitch "); rt_print_hex(pitch, 4); rt_print(" clip "); rt_print_dec(g_reg[0x200 / 4] >> 16); rt_print("x"); rt_print_dec(h); rt_print(" fp "); rt_print_hex(g_reg[0x8E4 / 4], 8); rt_print(" stencil"); for (uint32_t m = 0x328; m <= 0x348; m += 4) { rt_print(" "); rt_print_hex(g_reg[m / 4], 8); } rt_print(" zeta "); rt_print_hex(g_reg[0x214 / 4], 8); rt_print(" ztest "); rt_print_hex(g_reg[0xA74 / 4], 8);
            for (int u = 0; u < 4; u++) if (g_tex[u][3] & 0x80000000u) { rt_print(" t"); rt_print_dec(u); rt_print(" "); rt_print_hex(g_tex[u][0], 8); rt_print("/"); rt_print_hex(g_tex[u][1], 8); rt_print(" "); rt_print_hex(g_tex[u][6], 8); rt_print(" rm "); rt_print_hex(g_tex[u][4], 8); }
            rt_print("\n[REPLAY] attrs:"); for (int i = 0; i < 16; i++) { uint32_t f = g_reg[0x1740 / 4 + i]; if (f & 0xF0) { rt_print(" a"); rt_print_dec(i); rt_print("="); rt_print_hex(f, 8); rt_print("@"); rt_print_hex(g_reg[0x1680 / 4 + i], 8); } }
            dbg_attrs();
            rt_print("\n"); break; } }
    rt_print("[REPLAY] draws (BEGIN_END) "); rt_print_dec(nend); rt_print("\n");
    uint32_t b = st->buf < 8 ? st->buf : 0;
    if (g_replay_flip) g_replay_flip(g_display[b][0]);
    uint32_t ms = (uint32_t)(GetTickCount64() - t0);
    if (cmdline_num("--dumploc=")) rt_dump("replay_loc.bin", RSX_LOCAL + cmdline_num("--dumploc="), cmdline_num("--dumplen=") ? cmdline_num("--dumplen=") : 0x100000);   // raw local memory
    if (cmdline_num("--dump=") && g_replay_flip) g_replay_flip(cmdline_num("--dump=") * 0x10000u);
    if (cmdline_num("--dump=")) rt_dump("replay_dump.bin", RSX_LOCAL + cmdline_num("--dump=") * 0x10000u, 0x2800u * 1080);   // --dump=N: local offset N*64K, 2560x1080 ARGB
    rt_dump("replay_out.bin", RSX_LOCAL + g_display[b][0], g_display[b][1] * g_display[b][3]);
    rt_print("[REPLAY] frame "); rt_print_dec(st->flip); rt_print(": "); rt_print_dec(st->nmeth); rt_print(" methods in "); rt_print_dec(ms); rt_print(" ms -> replay_out.bin (display buffer "); rt_print_dec(b); rt_print(")\n"); prof_report();
    }
}
static uint32_t g_fdraws, g_fpxs, g_fprog[8], g_nfprog;
static bool dumps_on() {   // debug frame dumps are off in --play runs
    static int on = -1;
    if (on < 0) { on = 1; for (const char* p = rt_cmdline(); *p; p++) if (p[0] == '-' && p[1] == '-' && p[2] == 'p' && p[3] == 'l' && p[4] == 'a' && p[5] == 'y') on = 0; }
    return on == 1;
}
static bool dumps_on_fwd() { return dumps_on(); }
// cellGcmSetPrepareFlip only queues a buffer; the flip itself is the cellGcmSetFlipImmediate(id) that follows. The picture is shown when the RSX reaches
// the queued command (its content is complete there); the later call then only reports the flip. Treating both as flips doubled every fps figure and
// ran the post-processing twice per picture, the second time from the game's thread.
static volatile uint32_t g_prepared[8];
static void flip_report() { g_flip_status = 0; __atomic_fetch_add(&g_flip_pending, 1, __ATOMIC_SEQ_CST); irq_kick(); }
static void flip_done(uint32_t buf, bool report = true) {
    if (buf < 8 && g_replay_flip) { if (g_gpu_setdisp) g_gpu_setdisp(g_display[buf][2], g_display[buf][3]); g_replay_flip(g_display[buf][0]); }
    cap_frame_end(buf);
    if (false && g_flips >= 960) { static uint64_t t0 = 0; uint64_t t = GetTickCount64(); rt_print("[FRAME] "); rt_print_dec(g_flips); rt_print(" ms "); rt_print_dec((uint32_t)(t - t0)); rt_print(" draws "); rt_print_dec(g_fdraws); rt_print(" px "); rt_print_dec(g_fpxs); rt_print(" fps:"); for (uint32_t k = 0; k < g_nfprog; k++) { rt_print(" "); rt_print_hex(g_fprog[k], 8); } rt_print("\n"); t0 = t; }
    g_fdraws = 0; g_fpxs = 0; g_nfprog = 0;
    if (g_flips % 300 == 0) {
        rt_print("[RSX] frame "); rt_print_dec(g_flips); rt_print(": begin "); rt_print_dec(g_st_begin); rt_print(" drawArrays ");
        rt_print_dec(g_st_draw); rt_print(" drawIndexed "); rt_print_dec(g_st_idx); rt_print(" clears "); rt_print_dec(g_st_clear);
        rt_print(" fp "); rt_print_dec(g_st_fp); rt_print(" vpload "); rt_print_dec(g_st_vp); rt_print(" tex "); rt_print_dec(g_st_tex);
        rt_print(" clearcolor "); rt_print_hex(g_clear_color, 8); rt_print("\n");
    }
    g_last_begin = g_st_begin;
    { static uint32_t w; if (g_dbg.knob[14] != w) { w = g_dbg.knob[14]; if (w) rt_watch(w); } }   // `gt5.py knob 14 <address>`: log every writer of that word ([WATCH])
    { static uint32_t hf = 0xFFFFFFFFu; if (hf == 0xFFFFFFFFu) hf = cmdline_num("--hits="); if (hf && g_flips >= hf) rt_hits_start(); }
    cap_frame_start();
    g_st_draw = g_st_idx = g_st_clear = g_st_begin = g_st_fp = g_st_vp = g_st_tex = 0;
    if (dumps_on() && g_flips >= 600 && g_flips % 300 == 0 && g_flips <= 4200 && buf < 8) { char nm[24] = "shot_0000.bin"; uint32_t f = g_flips; nm[5] = '0' + f / 1000 % 10; nm[6] = '0' + f / 100 % 10; nm[7] = '0' + f / 10 % 10; nm[8] = '0'; rt_dump(nm, RSX_LOCAL + g_display[buf][0], g_display[buf][1] * g_display[buf][3]); if (g_flips == 900) rt_dump("zeta.bin", RSX_LOCAL + 0x1100000, 0x2000 * 1080); }
    if (dumps_on() && g_flips % 10 == 0 && buf < 8) rt_dump("last.bin", RSX_LOCAL + g_display[buf][0], g_display[buf][1] * g_display[buf][3]);
    if (dumps_on() && g_flips == 700) tex_dump_frame();
    if (dumps_on() && g_flips == 900) { soft_report(); if (buf < 8) { rt_dump("disp.bin", RSX_LOCAL + g_display[buf][0], g_display[buf][1] * g_display[buf][3]);
        rt_print("[DISP] buf "); rt_print_dec(buf); rt_print(" off "); rt_print_hex(g_display[buf][0], 8); rt_print(" pitch "); rt_print_hex(g_display[buf][1], 6); rt_print(" "); rt_print_dec(g_display[buf][2]); rt_print("x"); rt_print_dec(g_display[buf][3]); rt_print("\n"); }
        rt_dump("surf0.bin", RSX_LOCAL, 0x2000 * 1080); rt_dump("tgt.bin", RSX_LOCAL + 0x1100000, 1920 * 4 * 1080); rt_dump("offs.bin", RSX_LOCAL + 0x3B80000, 0x7FC00 * 6); }
    window_start(); if (buf < 8 && g_display[buf][4]) window_present(RSX_LOCAL + g_display[buf][0], g_display[buf][1], g_display[buf][2], g_display[buf][3]);
    { uint64_t t = __builtin_ia32_rdtsc(); dbg_tr(g_dbg, 0xB0000001u, 5, g_flips, t, t); }
    g_flips++; if (report) flip_report();
    if (g_dbg.on) {   // debug menu: pause, single step, game speed
        g_dbg.flips = g_flips; static uint32_t rate = 100;
        if (g_dbg.paused) { if (g_dbg.step) __atomic_fetch_sub(&g_dbg.step, 1, __ATOMIC_SEQ_CST);
            if (!g_dbg.step) { g_dbg.frozen = 1; dbg_clock(0); while (g_dbg.paused && !g_dbg.step) { if (g_gpu_idle) g_gpu_idle(); Sleep(15); } rate = 0; g_dbg.frozen = 0; } }
        if (rate != g_dbg.speed) { rate = g_dbg.speed; dbg_clock(rate); }
    }
    if (g_flips <= 3 || g_flips % 300 == 0) { rt_print("[RSX] flip #"); rt_print_dec(g_flips); rt_print(" buffer "); rt_print_dec(buf); rt_print("\n"); }
}
static void tex_dump_frame() {
    for (int i = 0; i < 16; i++) {
        if (!g_tex[i][1]) continue;
        uint32_t ea; uint32_t loc = g_tex[i][1] & 3; uint32_t off = g_tex[i][0];
        ea = (loc == 1) ? RSX_LOCAL + off : io_to_ea(off);
        rt_print("[TEX] unit "); rt_print_dec(i); rt_print(" off "); rt_print_hex(off, 8); rt_print(" fmt "); rt_print_hex(g_tex[i][1], 8);
        rt_print(" rect "); rt_print_hex(g_tex[i][6], 8); rt_print(" ea "); rt_print_hex(ea, 8); rt_print("\n");
        char nm[64] = "tex_u00.bin"; nm[5] = '0' + i / 10; nm[6] = '0' + i % 10;
        uint32_t w = g_tex[i][6] >> 16, h = g_tex[i][6] & 0xFFFF;
        if (ea && w && h && w <= 2048 && h <= 2048) rt_dump(nm, ea, w * h * 4 > 0x400000 ? 0x400000 : w * h * 4);
    }
}
static void tex_dump_draw(uint32_t first) {
    static uint32_t last = 0xFFFFFFFF, n = 0;
    uint32_t off = g_tex[0][0]; if (off == last || !g_tex[0][1]) return; last = off;
    uint32_t loc = g_tex[0][1] & 3, ea = (loc == 1) ? RSX_LOCAL + off : io_to_ea(off);
    uint32_t w = g_tex[0][6] >> 16, h = g_tex[0][6] & 0xFFFF;
    rt_print("[TEX] #"); rt_print_dec(n); rt_print(" off "); rt_print_hex(off, 8); rt_print(" fmt "); rt_print_hex(g_tex[0][1], 8);
    rt_print(" rect "); rt_print_hex(g_tex[0][6], 8); rt_print(" ea "); rt_print_hex(ea, 8); rt_print(" ctl1 "); rt_print_hex(g_tex[0][4], 8); rt_print("\n");
    char nm[32] = "tex_00.bin"; nm[4] = '0' + n / 10; nm[5] = '0' + n % 10; n++;
    if (ea && w && h && w <= 2048 && h <= 2048) rt_dump(nm, ea, w * h * 4);
}
static void draw_state_log(uint32_t arg) {
    static uint32_t lastfp = 0, lasttex = 0, n = 0; uint32_t fp = g_reg[0x8E4 / 4], tx = g_tex[0][0] ^ g_tex[0][1] ^ g_tex[0][6];
    if (fp == lastfp && tx == lasttex) return; lastfp = fp; lasttex = tx; if (n++ > 40) return;
    uint32_t fo = fp & ~3u, fea = (fp & 3) == 1 ? RSX_LOCAL + fo : io_to_ea(fo);
    rt_print("[D900] prim "); rt_print_hex(g_prim, 2); rt_print(" n "); rt_print_dec((arg >> 24) + 1); rt_print(" fp "); rt_print_hex(fp, 8); rt_print(" w:");
    for (int i = 0; i < 80 && fea; i++) { rt_print(" "); rt_print_hex(ld32(g_mem, fea + i * 4), 8); }
    rt_print(" | tex0 fmt "); rt_print_hex(g_tex[0][1], 8); rt_print(" rect "); rt_print_hex(g_tex[0][6], 8); rt_print(" ctl1 "); rt_print_hex(g_tex[0][4], 8);
    rt_print(" colA "); rt_print_hex(g_reg[0x210 / 4], 8); rt_print(" pitch "); rt_print_hex(g_reg[0x20C / 4], 8); rt_print(" clip "); rt_print_hex(g_reg[0x200 / 4], 8); rt_print(" tex1 "); rt_print_hex(g_tex[1][1], 8); rt_print(" t0off "); rt_print_hex(g_tex[0][0], 8); rt_print(" t1off "); rt_print_hex(g_tex[1][0], 8); rt_print(" t1ctl "); rt_print_hex(g_tex[1][4], 8); rt_print(" fpctl "); rt_print_hex(g_reg[0x1D60 / 4], 8);
    rt_print(" blend "); rt_print_hex(g_reg[0x304 / 4], 2); rt_print(" sf "); rt_print_hex(g_reg[0x310 / 4], 8); rt_print(" df "); rt_print_hex(g_reg[0x314 / 4], 8); rt_print("\n");
}
// ---- D3D11 backend (gt5p_gpu.dll); --soft keeps the CPU rasterizer
extern "C" __declspec(dllimport) void* WINAPI LoadLibraryA(const char*);
extern "C" __declspec(dllimport) void* WINAPI GetProcAddress(void*, const char*);
static void (*p_gpu_draw)(const void*, uint32_t, const uint32_t*, uint32_t, const void*, int);
static void (*p_gpu_clear)(uint32_t);
static void (*p_gpu_flip)(uint32_t);
static uint32_t (*p_gpu_vp)(); static void* (*p_gpu_verts)(uint32_t);
static void* (*p_mesh_new)(const void*, uint32_t, int); static void (*p_mesh_free)(void*);   // meshcache.inc
static void (*p_gpu_draw2)(const void*, uint32_t, void*, int, void*, const uint32_t*, uint32_t, const void*, int);
void (*g_replay_flip)(uint32_t);
void (*g_gpu_written)(uint32_t);
void (*g_gpu_sync)(uint32_t, uint32_t);   // read back GPU surfaces overlapping [ea, ea+bytes) before the CPU side reads them
static int g_gpu = -1;
static bool rt_option_has(const char* k) { for (const char* p = rt_cmdline(); *p; p++) { int i = 0; while (k[i] && p[i] == k[i]) i++; if (!k[i]) return true; } return false; }
static bool gpu_on() {
    if (g_gpu < 0) {
        g_gpu = 0;
        bool soft = false; for (const char* p = rt_cmdline(); *p; p++) { const char* k = "--soft"; int i = 0; while (k[i] && p[i] == k[i]) i++; if (!k[i]) soft = true; }
        void* h = soft ? nullptr : LoadLibraryA("gt5p_gpu.dll");
        if (h) {
            if (auto so = (void (*)(const char*))GetProcAddress(h, "gpu_options")) so(rt_cmdline());   // command line + gt5p.ini
            dbg_init(); if (auto db = (void (*)(GtDbg*))GetProcAddress(h, "gpu_debug")) db(&g_dbg); g_gpu_idle = (void (*)())GetProcAddress(h, "gpu_idle"); { extern void (*g_mp_shown)(); g_mp_shown = (void (*)())GetProcAddress(h, "gpu_mypage"); extern void (*g_mp_left)(); g_mp_left = (void (*)())GetProcAddress(h, "gpu_mypage_left"); } { extern void (*g_disc_read)(uint64_t, uint32_t); g_disc_read = (void (*)(uint64_t, uint32_t))GetProcAddress(h, "gpu_disc_read"); }
            auto init = (int (*)(uint8_t*, uint32_t*, uint32_t*, uint32_t*, uint32_t*, uint32_t*))GetProcAddress(h, "gpu_init");
            p_gpu_draw = (decltype(p_gpu_draw))GetProcAddress(h, "gpu_draw"); p_mesh_new = (decltype(p_mesh_new))GetProcAddress(h, "gpu_mesh_new"); p_mesh_free = (decltype(p_mesh_free))GetProcAddress(h, "gpu_mesh_free"); p_gpu_draw2 = (decltype(p_gpu_draw2))GetProcAddress(h, "gpu_draw2"); p_gpu_clear = (decltype(p_gpu_clear))GetProcAddress(h, "gpu_clear"); p_gpu_flip = (decltype(p_gpu_flip))GetProcAddress(h, "gpu_flip"); p_gpu_vp = (decltype(p_gpu_vp))GetProcAddress(h, "gpu_vp");
            if (init && p_gpu_draw && p_gpu_clear && p_gpu_flip && p_gpu_vp && init(g_mem, g_reg, &g_tex[0][0], g_io2ea, g_vpmem, g_vconst)) { g_gpu = 1; if (!rt_option_has("--replay=")) if (auto th = (int (*)(uint32_t*, uint32_t*, uint32_t*))GetProcAddress(h, "gpu_thread")) if (th(g_reg, &g_tex[0][0], g_vconst)) p_gpu_verts = (void* (*)(uint32_t))GetProcAddress(h, "gpu_verts");
                g_replay_flip = p_gpu_flip; g_gpu_setdisp = (void (*)(uint32_t, uint32_t))GetProcAddress(h, "gpu_set_display"); g_gpu_written = (void (*)(uint32_t))GetProcAddress(h, "gpu_written"); g_gpu_sync = (void (*)(uint32_t, uint32_t))GetProcAddress(h, "gpu_sync"); auto as = (void (*)(int))GetProcAddress(h, "gpu_async"); bool off = false; for (const char* p = rt_cmdline(); *p; p++) if (p[0] == '-' && p[1] == '-' && ((p[2] == 'r' && p[3] == 'e' && p[4] == 'p' && p[5] == 'l') || (p[2] == 'c' && p[3] == 'a' && p[4] == 'p' && p[5] == 't'))) off = true; if (off && cmdline_num("--capasync=")) off = false; if (as && !off) as(1); }
        }
        rt_print(g_gpu ? "[GPU] using D3D11 renderer\n" : "[GPU] using CPU renderer\n");
    }
    return g_gpu == 1;
}
#include "rsx_soft.inc"
static void imm_flush() { static uint32_t ix[IMM_MAX]; for (uint32_t i = 0; i < g_nimm; i++) ix[i] = i; g_imm_on = true; soft_draw(g_prim, ix, g_nimm); g_imm_on = false; g_nimm = 0; }
static void dbg_attrs() {
            for (uint32_t vi = 0; vi < 6; vi++) { rt_print("\n[REPLAY] v"); rt_print_dec(vi); for (int i = 0; i < 16; i++) if (g_reg[0x1740 / 4 + i] & 0xF0) { V4 q = fetch_attr(i, vi * 17); rt_print(" a"); rt_print_dec(i); rt_print("=(");
                float c4[4] = {q.x, q.y, q.z, q.w}; for (int k = 0; k < 4; k++) { int32_t m = (int32_t)(c4[k] * 1000.f); if (m < 0) { rt_print("-"); m = -m; } rt_print_dec((uint32_t)m); rt_print(k < 3 ? "," : ")"); } } }
}


static const uint32_t EL_MAX = 1u << 18; static uint32_t g_el[EL_MAX], g_nel = 0;
static uint64_t g_prof_sem; static void fifo_report(const char* why);
static void rsx_method(uint32_t method, uint32_t arg) {
    if (g_cap_on && g_cap_n < CAP_MAX) { g_cap_stream[2 * g_cap_n] = method; g_cap_stream[2 * g_cap_n + 1] = arg; g_cap_n++; }
    { static int st = 0, nl = 0; if (g_flips == 990 && method == 0x210 && st == 0 && (arg & 0x0FFFFFFF) == 0x1980000) st = 1;
      if (st == 1 && nl < 400000) { nl++; rt_print("[MS] "); rt_print_hex(method, 4); rt_print(" "); rt_print_hex(arg, 8); rt_print("\n"); if (method == 0x210 && (arg & 0x0FFFFFFF) != 0x1980000) st = 2; } }
    if (method < 0x2000) { g_reg[method / 4] = arg; if (g_flips == 900) g_mcnt[method / 4]++; }
    {   // --capsum=1: a checksum of the drawing state per draw while recording and while replaying; the first line that differs shows what a capture lost
        static int on = -1; static uint32_t dn; if (on < 0) on = cmdline_num("--capsum=") != 0;
        if (on && method == 0x1808 && !arg && (g_cap_on || rt_option_has("--replay="))) {
            if (g_cap_on && g_cap_n < 400) dn = 0;
            auto hs = [](const void* p, uint32_t n) { uint32_t h = 2166136261u; const uint32_t* w = (const uint32_t*)p; for (uint32_t i = 0; i < n; i++) h = (h ^ w[i]) * 16777619u; return h; };
            uint32_t loc = g_reg[0x1680 / 4], ea = (loc >> 31) ? io_to_ea(loc & 0x0FFFFFFF) : RSX_LOCAL + (loc & 0x0FFFFFFF);
            rt_print("[CS] "); rt_print_dec(dn++); rt_print(" k "); rt_print_hex(hs(g_vconst, 2048), 8); rt_print(" p "); rt_print_hex(hs(g_vpmem, 2048), 8); rt_print(" r "); rt_print_hex(hs(g_reg + 0x1680 / 4, 48), 8);
            rt_print(" v "); rt_print_hex(ea ? hs(g_mem + ea, 64) : 0, 8); rt_print(" va "); rt_print_hex(loc, 8); rt_print(" tgt "); rt_print_hex(g_reg[0x210 / 4], 8); rt_print(" b "); rt_print_hex(g_reg[0x1EA0 / 4], 4); rt_print(" "); rt_print_hex(g_reg[0x1FF8 / 4], 8); rt_print("\n");
        }
    }
    {   // immediate (constant) vertex attributes -> canonical 4F registers at 0x1C00
        auto setc = [&](uint32_t i, int k, float v) { float f = v; uint32_t u; __builtin_memcpy(&u, &f, 4); g_reg[0x1C00 / 4 + i * 4 + k] = u; };
        auto fl = [&](uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; };
        // VERTEX_DATA3F_M: 16-byte slot per attribute (three floats + a hole). With a 12-byte stride the exposure pass's white
        // attribute 3 (0x1530) landed in attribute 4 and the pass kept the previous draw's colour as its weight.
        if (method >= 0x1500 && method < 0x1600) { uint32_t i = (method - 0x1500) / 16, k = ((method - 0x1500) % 16) / 4; if (k < 3) setc(i, k, fl(arg)); if (k == 2) setc(i, 3, 1.f); }
        else if (method >= 0x1880 && method < 0x1900) { uint32_t i = (method - 0x1880) / 8, k = ((method - 0x1880) % 8) / 4; setc(i, k, fl(arg)); if (k == 1) { setc(i, 2, 0.f); setc(i, 3, 1.f); } }
        else if (method >= 0x1940 && method < 0x1980) { uint32_t i = (method - 0x1940) / 4; for (int k = 0; k < 4; k++) setc(i, k, ((arg >> (8 * k)) & 0xFF) / 255.f); }
        else if (method >= 0x1900 && method < 0x1940) { uint32_t i = (method - 0x1900) / 4; setc(i, 0, (float)(int16_t)(arg & 0xFFFF)); setc(i, 1, (float)(int16_t)(arg >> 16)); setc(i, 2, 0.f); setc(i, 3, 1.f); }
        else if (method >= 0x1980 && method < 0x1A00) { uint32_t i = (method - 0x1980) / 8, k = ((method - 0x1980) % 8) / 4; setc(i, k * 2, (float)(int16_t)(arg & 0xFFFF)); setc(i, k * 2 + 1, (float)(int16_t)(arg >> 16)); }
        else if (method >= 0x1E40 && method < 0x1E80) { uint32_t i = (method - 0x1E40) / 4; setc(i, 0, fl(arg)); setc(i, 1, 0.f); setc(i, 2, 0.f); setc(i, 3, 1.f); }
        if (g_dlog && ((method >= 0x1530 && method < 0x1540) || (method == 0x194C) || (method >= 0x1C30 && method < 0x1C40) || (method >= 0x1900 && method < 0x1940 && (method - 0x1900) / 4 == 3) || (method >= 0x1980 && method < 0x1A00 && (method - 0x1980) / 8 == 3) || method == 0x1E4C)) { static int nl = 0; if (nl++ < 400000) { rt_print("[A3W] "); rt_print_hex(method, 4); rt_print(" "); rt_print_hex(arg, 8); rt_print(g_in_begin ? " inbegin\n" : "\n"); } }
        // the write that completes attribute 0 emits an immediate-mode vertex
        bool emit = g_in_begin && (method == 0x1508 || method == 0x1884 || method == 0x1940 || method == 0x1900 || method == 0x1984 || method == 0x1E40 || method == 0x1C0C);
        if (emit) {
            if (g_nimm == IMM_MAX && (g_prim == 1 || g_prim == 2 || g_prim == 5 || g_prim == 8)) imm_flush();   // lists can be drawn in parts
            if (g_nimm < IMM_MAX) __builtin_memcpy(g_imm[g_nimm++], &g_reg[0x1C00 / 4], 64 * 4);
        }
    }
    if (method >= 0x1800 && method < 0x1840) g_dmeth[(method - 0x1800) / 4]++;
    if (method == 0x0CA4 || method == 0x0A74 || method == 0x0A70 || method == 0x0A6C || method == 0x0CAC || method == 0x0CC0 || method == 0x0CC4 || method == 0x1830 || method == 0x183C || method == 0x0324 || method == 0x0CA8 || method == 0x1FEC) {
        static uint32_t lastv[0x2000 / 4]; static uint32_t cnt[0x2000 / 4]; if (lastv[method / 4] != arg + 1 && cnt[method / 4]++ < 12) { lastv[method / 4] = arg + 1; rt_print("[STATE] "); rt_print_hex(method, 4); rt_print(" = "); rt_print_hex(arg, 8); rt_print(" flip "); rt_print_dec(g_flips); rt_print("\n"); } }
    // NV0039 memory-to-memory format (subchannel 1, libgcm cellGcmSetTransferData): copies LINE_COUNT lines of LINE_LENGTH bytes between
    // local and main memory. GT5 uses it when it defragments its texture heap: the texture's offset moves at once and the data follows
    // by this copy; without it a moved texture shows another texture's data (gt5-recomp issue 14, wrong sponsor banners/scrambled fences).
    // 0x2184/0x2188 dma in/out (0xFEED0000 local, 0xFEED0001 main), 0x230C/0x2310 offsets, 0x2314/0x2318 pitches, 0x231C length,
    // 0x2320 lines, 0x2324 format (in stride | out stride << 8), 0x2328 buffer notify = go.
    { static uint32_t m_din = 0xFEED0000u, m_dout = 0xFEED0000u, m_oin, m_oout, m_pin, m_pout, m_len, m_lines, m_fmt = 0x101;
      switch (method) {
      case 0x2184: m_din = arg; break;   case 0x2188: m_dout = arg; break;
      case 0x230C: m_oin = arg; break;   case 0x2310: m_oout = arg; break;
      case 0x2314: m_pin = arg; break;   case 0x2318: m_pout = arg; break;
      case 0x231C: m_len = arg; break;   case 0x2320: m_lines = arg; break;
      case 0x2324: m_fmt = arg; break;
      case 0x2328: {
          if (!m_len || !m_lines) break;
          uint32_t sbase = m_din == 0xFEED0001u ? 0 : RSX_LOCAL, dbase = m_dout == 0xFEED0001u ? 0 : RSX_LOCAL;
          uint32_t istr = m_fmt & 0xFF, ostr = (m_fmt >> 8) & 0xFF; if (!istr) istr = 1; if (!ostr) ostr = 1;
          int32_t pin = (int32_t)m_pin, pout = (int32_t)m_pout;
          auto at = [&](uint32_t base, uint32_t off, int64_t line, int32_t pitch, uint32_t x) -> uint32_t {
              uint32_t o = (uint32_t)(off + line * pitch) + x; return base ? RSX_LOCAL + o : io_to_ea(o); };
          static int nl; if (nl++ < 20) { rt_print("[M2MF] "); rt_print_dec(m_lines); rt_print(" x "); rt_print_hex(m_len, 1); rt_print(" in "); rt_print_hex(m_din, 8); rt_print(":"); rt_print_hex(m_oin, 8); rt_print(" out "); rt_print_hex(m_dout, 8); rt_print(":"); rt_print_hex(m_oout, 8); rt_print(" pitch "); rt_print_hex(m_pin, 8); rt_print("/"); rt_print_hex(m_pout, 8); rt_print(" fmt "); rt_print_hex(m_fmt, 4); rt_print("\n"); }
          bool contig = m_lines == 1 || ((int32_t)m_len == pin && (int32_t)m_len == pout);
          if (g_gpu_sync && m_lines) {   // the source may be a GPU-rendered surface whose pixels are only on the D3D side
              uint32_t a = at(sbase, m_oin, 0, pin, 0), b = at(sbase, m_oin, (int64_t)m_lines - 1, pin, 0);
              if (a && b) { uint32_t lo = a < b ? a : b, hi = (a < b ? b : a) + m_len * istr; g_gpu_sync(lo, hi - lo); } }
          if (istr == 1 && ostr == 1 && contig) {
              uint32_t n = m_len * m_lines, s = at(sbase, m_oin, 0, 0, 0), d = at(dbase, m_oout, 0, 0, 0);
              if (s && d) { __builtin_memmove(g_mem + d, g_mem + s, n); if (g_gpu_written) for (uint32_t pg = d >> 12; pg <= (d + n - 1) >> 12; pg++) g_gpu_written(pg << 12); }
          } else {
              bool rev = at(dbase, m_oout, 0, 0, 0) > at(sbase, m_oin, 0, 0, 0);   // copy in the order that never reads an overwritten line
              for (uint32_t k = 0; k < m_lines; k++) {
                  uint32_t y = rev ? m_lines - 1 - k : k;
                  if (istr == 1 && ostr == 1) {
                      uint32_t s = at(sbase, m_oin, y, pin, 0), d = at(dbase, m_oout, y, pout, 0);
                      if (s && d) { __builtin_memmove(g_mem + d, g_mem + s, m_len); if (g_gpu_written) for (uint32_t pg = d >> 12; pg <= (d + m_len - 1) >> 12; pg++) g_gpu_written(pg << 12); }
                  } else for (uint32_t x = 0; x < m_len; x++) {
                      uint32_t s = at(sbase, m_oin, y, pin, x * istr), d = at(dbase, m_oout, y, pout, x * ostr);
                      if (s && d) g_mem[d] = g_mem[s];
                  }
              }
          }
      } break; } }
    // NV3062 surface2D (subchannel 3) + NV308A image-from-CPU (subchannel 5): used by the game to patch
    // fragment-program constants in place. Write each data word to dst + y*pitch + (x+i)*4.
    { static uint32_t s2d_dma, s2d_pitch, s2d_dst, ifc_x, ifc_y, ifc_w, ifc_i;
      if (method == 0x6188) s2d_dma = arg;
      else if (method == 0x6304) s2d_pitch = arg >> 16;
      else if (method == 0x630C) s2d_dst = arg;
      else if (method == 0xA304) { ifc_x = arg & 0xFFFF; ifc_y = arg >> 16; }
      else if (method == 0xA308) { ifc_w = arg & 0xFFFF; ifc_i = 0; }
      else if (method >= 0xA400 && method < 0xA400 + 0x700 * 4) {
          uint32_t i = ifc_i++, x = ifc_x + (ifc_w ? i % ifc_w : i), y = ifc_y + (ifc_w ? i / ifc_w : 0);
          uint32_t off = s2d_dst + y * s2d_pitch + x * 4;
          uint32_t ea = (s2d_dma == 0xFEED0001) ? io_to_ea(off) : RSX_LOCAL + off;
          if (ea) { st32(g_mem, ea, arg); if (g_gpu_written) g_gpu_written(ea); }
      }
      // NV3089 scaled image (subchannel 6, 0xC000 + method): GPU-side blit into the NV3062 surface. The game uses it for the
      // auto-exposure readout (16x8 luminance block) and to build mip chains of render targets (reflection maps).
      static uint32_t sif[0x110];   // 0xC000..0xC43F
      if (method >= 0xC100 && method < 0xC440) sif[(method - 0xC000) / 4] = arg;
      static uint32_t s2d_fmt; if (method == 0x6300) s2d_fmt = arg;
      if (method == 0xC40C) {
          auto R = [&](uint32_t m) { return sif[(m - 0xC000) / 4]; };
          uint32_t cfmt = R(0xC300), clx = R(0xC308) & 0xFFFF, cly = R(0xC308) >> 16, clw = R(0xC30C) & 0xFFFF, clh = R(0xC30C) >> 16;
          uint32_t ox = R(0xC310) & 0xFFFF, oy = R(0xC310) >> 16, ow = R(0xC314) & 0xFFFF, oh = R(0xC314) >> 16;
          uint32_t dsdx = R(0xC318), dtdy = R(0xC31C), iw = R(0xC400) & 0xFFFF, ih = R(0xC400) >> 16;
          uint32_t ipitch = R(0xC404) & 0xFFFF, interp = R(0xC404) >> 24, ioff = R(0xC408), u0 = arg & 0xFFFF, v0 = arg >> 16;
          uint32_t sbpp = (cfmt == 1 || cfmt == 2 || cfmt == 7) ? 2 : 4, dbpp = (s2d_fmt == 4 || s2d_fmt == 1 || s2d_fmt == 2 || s2d_fmt == 3) ? 2 : 4;
          uint32_t sbase = R(0xC184) == 0xFEED0001 ? io_to_ea(ioff) : RSX_LOCAL + ioff;
          static int nlog; if (nlog++ < 40) { rt_print("[SIFM] in "); rt_print_hex(ioff, 8); rt_print(" "); rt_print_dec(iw); rt_print("x"); rt_print_dec(ih); rt_print(" pitch "); rt_print_hex(ipitch, 4);
              rt_print(" -> "); rt_print_hex(s2d_dst, 8); rt_print(" pitch "); rt_print_hex(s2d_pitch, 4); rt_print(" fmt "); rt_print_dec(cfmt); rt_print("/"); rt_print_dec(s2d_fmt);
              rt_print(" out "); rt_print_dec(ow); rt_print("x"); rt_print_dec(oh); rt_print(" ds "); rt_print_hex(dsdx, 8); rt_print(" interp "); rt_print_dec(interp); rt_print("\n"); }
          if (sbase && dsdx && dtdy && iw && ih && ipitch && s2d_pitch && sbpp == dbpp) {
              if (g_gpu_sync) {   // only the rows the copy reads: the size given for the source is often far too large (car reflection map: 1024 rows given, 128 used)
                  uint64_t r0 = v0 / 16, r1 = r0 + (((uint64_t)oh * dtdy) >> 20) + 2; if (r1 > ih) r1 = ih; if (r0 > r1) r0 = 0;
                  g_gpu_sync(sbase + (uint32_t)r0 * ipitch, (uint32_t)(r1 - r0) * ipitch); }
              uint32_t x0 = ox > clx ? ox : clx, y0 = oy > cly ? oy : cly, x1 = ox + ow < clx + clw ? ox + ow : clx + clw, y1 = oy + oh < cly + clh ? oy + oh : cly + clh;
              uint32_t dbase = (s2d_dma == 0xFEED0001) ? io_to_ea(s2d_dst) : RSX_LOCAL + s2d_dst;
              if (dbase && x1 > x0 && y1 > y0) {
                  if (g_gpu_sync) g_gpu_sync(dbase + y0 * s2d_pitch, (y1 - y0) * s2d_pitch);
                  double sx = dsdx / 1048576.0, sy = dtdy / 1048576.0, fu = u0 / 16.0, fv = v0 / 16.0;
                  for (uint32_t y = y0; y < y1; y++) {
                      double v = fv + (y - oy + 0.5) * sy;
                      for (uint32_t x = x0; x < x1; x++) {
                          double u = fu + (x - ox + 0.5) * sx; uint8_t* d = g_mem + dbase + y * s2d_pitch + x * dbpp;
                          if (interp == 1 && sbpp == 4) {   // first-order hold: bilinear on the 4 bytes
                              double uu = u - 0.5, vv = v - 0.5; int xa = (int)__builtin_floor(uu), ya = (int)__builtin_floor(vv); double fx = uu - xa, fy = vv - ya;
                              auto cl = [](int q, uint32_t n) { return (uint32_t)(q < 0 ? 0 : q >= (int)n ? (int)n - 1 : q); };
                              const uint8_t* p00 = g_mem + sbase + cl(ya, ih) * ipitch + cl(xa, iw) * 4; const uint8_t* p01 = g_mem + sbase + cl(ya, ih) * ipitch + cl(xa + 1, iw) * 4;
                              const uint8_t* p10 = g_mem + sbase + cl(ya + 1, ih) * ipitch + cl(xa, iw) * 4; const uint8_t* p11 = g_mem + sbase + cl(ya + 1, ih) * ipitch + cl(xa + 1, iw) * 4;
                              for (int k = 0; k < 4; k++) d[k] = (uint8_t)((p00[k] * (1 - fx) + p01[k] * fx) * (1 - fy) + (p10[k] * (1 - fx) + p11[k] * fx) * fy + 0.5);
                          } else {
                              uint32_t sx_ = (uint32_t)u, sy_ = (uint32_t)v; if (sx_ >= iw) sx_ = iw - 1; if (sy_ >= ih) sy_ = ih - 1;
                              __builtin_memcpy(d, g_mem + sbase + sy_ * ipitch + sx_ * sbpp, dbpp);
                          }
                      }
                  }
                  static int nlum; static uint32_t lfl; if (ow * oh <= 128 && (nlum < 12 || g_flips >= lfl + 60) && nlum < 400) { nlum++; lfl = g_flips; uint32_t sum = 0; for (uint32_t y = y0; y < y1; y++) for (uint32_t x = x0; x < x1; x++) sum += g_mem[dbase + y * s2d_pitch + x * 4 + 2]; rt_print("[SIFMPX] flip "); rt_print_dec(g_flips); rt_print(" avgG*100 "); rt_print_dec(sum * 100 / ((y1 - y0) * (x1 - x0))); rt_print(" row0:"); for (uint32_t x = x0; x < x0 + 4; x++) { rt_print(" "); rt_print_hex(*(uint32_t*)(g_mem + dbase + y0 * s2d_pitch + x * 4), 8); } rt_print("\n"); }
                  if (g_gpu_written) for (uint32_t pg = (dbase + y0 * s2d_pitch) >> 12; pg <= (dbase + y1 * s2d_pitch - 1) >> 12; pg++) g_gpu_written(pg << 12);
              }
          }
      } }
    if (g_flips >= 960 && method >= 0x2000 && method != 0xFEAC && method != 0xEB00 && !(method >= 0xA300 && method < 0xAC00) && !(method >= 0x6180 && method < 0x6310)) { static int ns = 0; if (ns++ < 700) { rt_print("[2D] flip "); rt_print_dec(g_flips); rt_print(" m "); rt_print_hex(method, 4); rt_print(" a "); rt_print_hex(arg, 8); rt_print("\n"); } }
    else if (false && method != 0xFEAC && method != 0xEB00) { static uint32_t hist[256][2]; static int nh = 0; int k = 0; for (; k < nh; k++) if (hist[k][0] == method) break; if (k == nh && nh < 256) { hist[nh][0] = method; hist[nh][1] = 0; nh++; } if (k < 256) hist[k][1]++;
        if (k < 256 && hist[k][1] < 3) { rt_print("[SUB] method "); rt_print_hex(method, 4); rt_print(" arg "); rt_print_hex(arg, 8); rt_print("\n"); } }
    if (method >= 0x0B80 && method < 0x0C00) { g_vpmem[g_vp_cur++ & 2047] = arg; }
    if (method == 0x1E9C) g_vp_cur = arg * 4;
    if (method == 0x1EFC) g_vc_cur = arg * 4;
    if (method >= 0x1F00 && method < 0x1F80) g_vconst[g_vc_cur++ & 2047] = arg;
    if (method == 0x1808 && arg) g_prim = arg;
    if (method >= 0x1A00 && method < 0x1A00 + 16 * 0x20) { uint32_t u = (method - 0x1A00) >> 5, r = ((method - 0x1A00) & 0x1F) >> 2; g_tex[u][r < 3 ? (r ? r : 0) : r] = arg; }
    switch (method) {
    case 0x0050: ast32(GCM_CTRL + 8, arg); break;                                  // NV406E_SET_REFERENCE
    case 0x0064: g_sem_offset_406e = arg; break;                                    // NV406E_SEMAPHORE_OFFSET
    case 0x0068: {                                                                  // NV406E_SEMAPHORE_ACQUIRE
        int64_t fq = 0; uint64_t t0 = 0; struct SemT { uint64_t& t0; ~SemT() { if (t0) g_prof_sem += prof_now() - t0; } } semt{t0};
        while (ald32(GCM_LABEL + g_sem_offset_406e) != arg) {
            if (!t0) { QueryPerformanceFrequency(&fq); t0 = prof_now(); }
            if (prof_now() - t0 > (uint64_t)fq * 2) { static uint64_t said; static int nl; if (said != t0 && nl < 50) { said = t0; nl++; rt_print("[RSX] waiting over 2 s for semaphore +"); rt_print_hex(g_sem_offset_406e, 4); rt_print(" want "); rt_print_hex(arg, 8); rt_print(" have "); rt_print_hex(ald32(GCM_LABEL + g_sem_offset_406e), 8); rt_print(" flip "); rt_print_dec(g_flips); rt_print("\n"); fifo_report("semaphore"); } }
            if (prof_now() - t0 > (uint64_t)fq * 30) { rt_print("[RSX] semaphore acquire timeout\n"); break; }
            rt_usleep(100);
        }
        break;
    }
    case 0x006C: ast32(GCM_LABEL + g_sem_offset_406e, arg); break;                  // NV406E_SEMAPHORE_RELEASE
    case 0x1D6C: g_sem_offset_4097 = arg; break;                                    // NV4097_SET_SEMAPHORE_OFFSET
    case 0x1D70:                                                                    // NV4097_BACK_END_WRITE_SEMAPHORE_RELEASE
        ast32(GCM_LABEL + g_sem_offset_4097, (arg & 0xFF00FF00u) | ((arg & 0xFF) << 16) | ((arg >> 16) & 0xFF)); break;
    case 0x1D74: ast32(GCM_LABEL + g_sem_offset_4097, arg); break;                  // NV4097_TEXTURE_READ_SEMAPHORE_RELEASE
    case 0xFEAC: if (arg & 0x100) { flip_done(arg & 0xFF, false); __atomic_store_n(&g_prepared[arg & 7], 1, __ATOMIC_RELEASE); } else flip_done(arg); break;                                             // GCM_FLIP_COMMAND
    case 0xEB00: user_command(arg); break;                                          // GCM user command -> user handler
    case 0x1808: if (arg) { g_st_begin++; g_nel = 0; g_nbat = 0; g_ndargs = 0; g_nimm = 0; g_in_begin = true; }
        else { g_in_begin = false;
               // NV40: after an array draw, an attribute's current value (VERTEX_DATA register) holds the last vertex fetched from its
               // array. Later draws that read the attribute without an array see that value (cockpit auto-exposure weight, NOTES).
               { static int lat = -1; if (lat < 0) lat = cmdline_num("--latch=") ? 1 : 0;   // off: breaks Ahrweiler/Kyoto menu scenes, so not real HW behaviour
                 if (lat && g_ndargs) bat_expand(); if (lat && g_nbat) { uint32_t last = g_bat[g_nbat - 1]; for (int i = 0; i < 16; i++) if ((g_reg[0x1740 / 4 + i] >> 4) & 0xF) {
                     V4 q = fetch_attr(i, last); __builtin_memcpy(&g_reg[0x1C00 / 4 + i * 4], &q, 16); } } }
               soft_flush(); if (g_nel) { soft_draw(g_prim, g_el, g_nel); g_nel = 0; }
               if (g_nimm) { uint32_t nv = g_nimm; imm_flush(); g_nimm = nv;
                             { static int nl = 0; static uint32_t lf; if ((g_reg[0x8E4 / 4] & ~3u) == 0x0F8FFD40u && (nl < 6 || g_flips >= lf + 60) && nl < 400) { nl++; lf = g_flips; rt_print("[LUMV] flip "); rt_print_dec(g_flips); for (int a = 0; a < 16; a++) { float* v = (float*)&g_imm[0][a * 4]; if (v[0] != 0 || v[1] != 0 || v[2] != 0 || v[3] != 0) { rt_print(" a"); rt_print_dec(a); rt_print("="); for (int k = 0; k < 4; k++) { rt_print(" "); rt_print_dec((int)(v[k] * 1000)); } } } rt_print("\n"); } }
                             static int ni = 0; if (ni++ < 10) { rt_print("[IMM] draw prim "); rt_print_dec(g_prim); rt_print(" verts "); rt_print_dec(g_nimm); rt_print(" colA "); rt_print_hex(g_reg[0x210 / 4], 8); rt_print(" tex0 "); rt_print_hex(g_tex[0][0], 8); rt_print(" flip "); rt_print_dec(g_flips); rt_print("\n"); } g_nimm = 0; } } break;   // SET_BEGIN_END (end flushes immediate-mode elements)
    case 0x1800: if (g_nel + 2 <= EL_MAX) { g_el[g_nel++] = arg & 0xFFFF; g_el[g_nel++] = arg >> 16; } break;          // ARRAY_ELEMENT16 (two indices)
    case 0x1804: if (g_nel < EL_MAX) g_el[g_nel++] = arg; break;                                                    // ARRAY_ELEMENT32
    case 0x1814: { static uint32_t lc = 0xFFFFFFFF; if (g_reg[0x210 / 4] != lc) { lc = g_reg[0x210 / 4]; rt_print("[SURF] flip "); rt_print_dec(g_flips); rt_print(" colA "); rt_print_hex(lc, 8); rt_print(" fmt "); rt_print_hex(g_reg[0x208 / 4], 8); rt_print(" pitch "); rt_print_hex(g_reg[0x20C / 4], 8); rt_print(" clip "); rt_print_hex(g_reg[0x200 / 4], 8); rt_print("/"); rt_print_hex(g_reg[0x204 / 4], 8); rt_print("\n"); } }
 soft_draw_arrays(arg); g_st_draw++; if (g_flips == 700) { tex_dump_draw(arg); draw_log(arg); } break;                                                // DRAW_ARRAYS
    case 0x1824: soft_draw_indexed(arg); g_st_idx++; break;                                                 // DRAW_INDEX_ARRAY
    case 0x1D94: soft_clear(arg); g_st_clear++; break;                                               // CLEAR_SURFACE
    case 0x1D90: g_clear_color = arg; break;                                        // COLOR_CLEAR_VALUE
    case 0x08E4: g_st_fp++; break;                                                  // SHADER_PROGRAM
    case 0x1E9C: g_st_vp++; break;                                                  // TRANSFORM_PROGRAM_LOAD
    case 0x1A00: g_st_tex++; break;                                                 // TEXTURE_OFFSET(0)
    default: break;
    }
}
static void rsx_prof(uint64_t idle) {
    static uint64_t last, idle_acc, vp0, sem0, dr0; static int n;
    idle_acc += idle; if (idle && g_dbg.trace_on) { int64_t q; QueryPerformanceFrequency(&q); uint64_t t = __builtin_ia32_rdtsc(); dbg_tr(g_dbg, 0xB0000001u, 3, 0, t - idle * (3700000000ull / (uint64_t)q), t); } int64_t f; QueryPerformanceFrequency(&f); uint64_t now = prof_now();
    if (now - last < (uint64_t)f * 2) return;
    if (last && n++ < 600) { rt_print("[RPROF] rsx idle "); rt_print_dec((uint32_t)(idle_acc * 100 / (now - last))); rt_print("% vertex "); rt_print_dec((uint32_t)((g_prof_vp - vp0) * 100 / (now - last))); rt_print("% semaphore-wait "); rt_print_dec((uint32_t)((g_prof_sem - sem0) * 100 / (now - last))); rt_print("% draw "); rt_print_dec((uint32_t)((g_prof_rs[0] + g_prof_rs[1] + g_prof_rs[2] - dr0) * 100 / (now - last))); rt_print("%\n"); }
    last = now; idle_acc = 0; vp0 = g_prof_vp; sem0 = g_prof_sem; dr0 = g_prof_rs[0] + g_prof_rs[1] + g_prof_rs[2];
}
// the game's double-buffered SPU job queue (FUN_0099AEA0 / FUN_0097B5E4 wait on it): counters for stall reports
static void jobq_report() {
    uint32_t base = ald32(v3_at(0x0102233Cu));
    if (base < 0x10000 || base > 0x50000000u) return;
    rt_print("[JOBQ] base "); rt_print_hex(base, 8); rt_print(" idx "); rt_print_hex(ald32(base + 0x838), 8); rt_print("\n");
    for (int i = 0; i < 2; i++) {
        uint32_t q = base + i * 0x54 + 0x708;
        rt_print("  q"); rt_print_dec(i); rt_print(" @"); rt_print_hex(q, 8); rt_print(":");
        for (int k = 0; k < 0x54; k += 4) { rt_print(" "); rt_print_hex(ald32(q + k), 8); }
        uint32_t h = ald32(q);
        if (h > 0x10000 && h < 0x50000000u) { rt_print("\n    hdr:"); for (int k = 0; k < 0x80; k += 4) { rt_print(" "); rt_print_hex(ald32(h + k), 8); } }
        rt_print("\n");
    }
}
#include "fifo.h"
static void rsx_watchdog(uint32_t get, uint32_t put) {   // one report per stall of 5 s without a flip
    static uint32_t flips, n; static uint64_t t0; static bool said;
    if (++n & 63) return;
    uint64_t now = GetTickCount64();
    if (g_flips != flips || !t0) { flips = g_flips; t0 = now; said = false; return; }
    if (said || now - t0 < 5000 || g_flips < 600) return;
    said = true; static int reports; if (reports++ > 8) return;
    rt_print("[STALL] flip "); rt_print_dec(g_flips); rt_print(" get "); rt_print_hex(get, 8); rt_print(" put "); rt_print_hex(put, 8);
    uint32_t ea = io_to_ea(get);
    if (ea) for (int i = -8; i < 12; i++) { rt_print(i ? " " : " >"); rt_print_hex(ald32(ea + 4 * i), 8); }
    rt_print("  sem_off "); rt_print_hex(g_sem_offset_406e, 4); rt_print(" label "); rt_print_hex(ald32(GCM_LABEL + g_sem_offset_406e), 8); rt_print("\n");
    { uint64_t t = __builtin_ia32_rdtsc(); for (uint32_t l = (get >> 7) - 1; l != (get >> 7) + 3; l++) for (uint32_t k = 0; k < 8; k++) { FifoHist& h = g_fhist[l & 65535][k]; if (!h.size || (h.off >> 7) > l || ((h.off + h.size - 1) >> 7) < l) continue;   // (other lines share the slot)
          // who wrote there last?
        rt_print("[STALL] line "); rt_print_hex(l << 7, 8); rt_print(" put "); rt_print_hex(h.off, 8); rt_print("+"); rt_print_hex(h.size, 4); rt_print(" first "); rt_print_hex(__builtin_bswap32(h.first), 8); rt_print(" spu "); rt_print_hex(h.spu, 3); rt_print(" "); rt_print_dec((uint32_t)((t - h.tsc) / 3700000)); rt_print(" ms ago\n"); } }
    jobq_report();
}
// The RSX thread read something that is not a command: print how it got there and what the SPUs wrote around that place (once or twice per run).
struct FifoCmd { uint32_t get, cmd, arg; uint64_t tsc; }; static FifoCmd g_fcmd[256]; static uint32_t g_nfcmd;
static void fifo_report(const char* why) {
    static int n; if (n++ >= 2) return; uint64_t now = __builtin_ia32_rdtsc(); auto us = [&](uint64_t t) { rt_print(" -"); rt_print_dec((uint32_t)((now - t) / 3700)); rt_print("us"); };
    rt_print("[FIFO?] "); rt_print(why); rt_print(" flip "); rt_print_dec(g_flips); rt_print("\n");
    for (uint32_t k = 0; k < 120; k++) { FifoCmd& c = g_fcmd[(g_nfcmd - 120 + k) & 255]; rt_print("[FIFO?] get "); rt_print_hex(c.get, 8); rt_print(" cmd "); rt_print_hex(c.cmd, 8); rt_print(" arg "); rt_print_hex(c.arg, 8);
        uint32_t e = io_to_ea(c.get); if (e) { rt_print(" now "); rt_print_hex(ald32(e), 8); if (ald32(e) != c.cmd) rt_print(" CHANGED"); } us(c.tsc); rt_print("\n"); }
    uint32_t p = g_nfput; for (uint32_t k = 0; k < 256; k++) { FifoPut& q = g_fput[(p - 256 + k) & 255]; if (!q.size) continue; rt_print("[FIFO?] put "); rt_print_hex(q.off, 8); rt_print("+"); rt_print_hex(q.size, 4); rt_print(" jump "); rt_print_hex(q.jump, 4); rt_print(" spu "); rt_print_hex(q.spu, 3); us(q.tsc); rt_print("\n"); }
}
extern "C++" void rt_thread_name(const char* n);
static DWORD WINAPI rsx_thread(void*) {
    rt_thread_name("gt-rsx");
    uint32_t call_stack[8]; int csp = 0; uint32_t hist_get[16] = {}, hist_cmd[16] = {}; uint32_t hn = 0;
    for (uint32_t it = 0;; it++) {
        uint32_t put = ald32(GCM_CTRL), get = ald32(GCM_CTRL + 4);
        rsx_watchdog(get, put);
        if (get == put) { uint64_t t0 = prof_now(); rt_usleep(250); rsx_prof(prof_now() - t0); continue; }
        if (!(it & 4095)) rsx_prof(0);
        uint32_t ea = io_to_ea(get);
        if (!ea) { static int once = 0; static int logged; if (logged++ < 40) rt_print("[RSX] get outside IO map: "); if (logged < 40) rt_print_hex(get, 8); rt_print("\n");
            if (!once) { uint32_t pe = io_to_ea(hist_get[(hn - 1) & 15]); rt_print("   last ea "); rt_print_hex(pe, 8); rt_print("\n"); rt_dump("build_calltgt.bin", (pe & ~0xFFFu) - 0x1000, 0x3000); uint32_t ce = io_to_ea(hist_get[(hn - 2) & 15]); rt_dump("build_caller.bin", (ce & ~0xFFFu) - 0x1000, 0x3000); }
            if (!once++) for (uint32_t k = 0; k < 16; k++) { uint32_t j = (hn + k) & 15; rt_print("   prev get "); rt_print_hex(hist_get[j], 8); rt_print(" cmd "); rt_print_hex(hist_cmd[j], 8); rt_print("\n"); }
            Sleep(20);   // desynced (stale words parsed as a jump): drop the rest of this batch and resume at put
            if (!io_to_ea(ald32(GCM_CTRL + 4))) { csp = 0; ast32(GCM_CTRL + 4, ald32(GCM_CTRL)); }
            continue; }
        uint32_t cmd = ald32(ea);
        {   // a jump to itself is how the game parks the RSX until more commands are ready: that is waiting on the game
            static uint64_t park;
            bool self = ((cmd & 0xE0000003u) == 0x20000000u && (cmd & 0x1FFFFFFCu) == get) || ((cmd & 3) == 1 && (cmd & ~3u) == get);
            if (self) { static uint64_t since; if (!park) park = since = prof_now();
                int64_t f; QueryPerformanceFrequency(&f); uint64_t t = prof_now();
                if (t - since > (uint64_t)f / 2000) rt_usleep(t - since > (uint64_t)f / 20 ? 2000 : 200); else for (int k = 0; k < 32; k++) __builtin_ia32_pause();   // spin 0.5 ms, then give the core back
                if (t - park > (uint64_t)f / 4) { rsx_prof(t - park); park = t; } continue; }
            if (park) { rsx_prof(prof_now() - park); park = 0; }
        }
        hist_get[hn & 15] = get; hist_cmd[hn & 15] = cmd; hn++;
        { FifoCmd& q = g_fcmd[g_nfcmd++ & 255]; q.get = get; q.cmd = cmd; q.arg = ald32(ea + 4); q.tsc = __builtin_ia32_rdtsc(); }
        if ((cmd & 0xA0030003u) && (cmd & 0xE0000003u) != 0x20000000u && (cmd & 3) == 0 && cmd != 0x00020000u && ((cmd >> 18) & 0x7FF)) fifo_report("invalid header");   // a word with count 0 does nothing (London has 00010004 padding)
        if ((cmd & 0xE0000003u) == 0x20000000u) { ast32(GCM_CTRL + 4, cmd & 0x1FFFFFFCu); continue; }   // old jump
        if ((cmd & 3) == 1) { ast32(GCM_CTRL + 4, cmd & ~3u); continue; }                                // new jump
        if ((cmd & 3) == 2) { if (csp < 8) call_stack[csp++] = get + 4; ast32(GCM_CTRL + 4, cmd & ~3u); continue; }
        if (cmd == 0x00020000u) { ast32(GCM_CTRL + 4, csp ? call_stack[--csp] : get + 4); continue; }  // return
        uint32_t count = (cmd >> 18) & 0x7FF, method = cmd & 0xFFFC;
        bool noinc = (cmd & 0x40000000u) != 0;
        // A vertex program upload may be longer than its 32-register window: the hardware keeps streaming into program memory.
        uint32_t wrap = !noinc && method >= 0x0B80 && method < 0x0C00 ? 31 : 0;
        // Most of the stream is plain state, vertex constants and program words: store those directly instead of going through every special case of rsx_method.
        static uint8_t plain[0x2000 / 4]; static bool pinit;
        if (!pinit) { pinit = true; for (uint32_t k = 0; k < 0x2000 / 4; k++) { uint32_t q = k * 4;
            bool sp = q < 0x100 || (q >= 0x0B80 && q < 0x0C00) || (q >= 0x1500 && q < 0x1600) || (q >= 0x1800 && q < 0x1D00) || (q >= 0x1E40 && q < 0x1E80) || (q >= 0x1F00 && q < 0x1F80) || q == 0x1E9C || q == 0x1EFC
                || q == 0x1D6C || q == 0x1D70 || q == 0x1D74 || q == 0x1D90 || q == 0x1D94 || q == 0x08E4 || q == 0x0CA4 || q == 0x0A74 || q == 0x0A70 || q == 0x0A6C || q == 0x0CAC || q == 0x0CC0 || q == 0x0CC4 || q == 0x0324 || q == 0x0CA8 || q == 0x1FEC || q == 0x0210;
            plain[k] = !sp; } }
        if (!g_cap_on && !g_dlog && count && g_flips > 1000) {
            const uint32_t* src = (const uint32_t*)(g_mem + ea + 4); bool done = true;
            if (!noinc && method >= 0x1F00 && method + 4 * count <= 0x1F80) { for (uint32_t i = 0; i < count; i++) { uint32_t v = __builtin_bswap32(src[i]); g_reg[method / 4 + i] = v; g_vconst[g_vc_cur++ & 2047] = v; } }
            else if (wrap) { for (uint32_t i = 0; i < count; i++) { uint32_t v = __builtin_bswap32(src[i]); g_reg[0x0B80 / 4 + (i & 31)] = v; g_vpmem[g_vp_cur++ & 2047] = v; } }
            else if (count == 1 && method < 0x2000 && plain[method / 4]) g_reg[method / 4] = __builtin_bswap32(src[0]);
            else if (!noinc && method + 4 * count <= 0x2000 && plain[method / 4] && plain[method / 4 + count - 1]) for (uint32_t i = 0; i < count; i++) { if (plain[method / 4 + i]) g_reg[method / 4 + i] = __builtin_bswap32(src[i]); else rsx_method(method + 4 * i, __builtin_bswap32(src[i])); }
            else done = false;
            if (done) { ast32(GCM_CTRL + 4, get + 4 + 4 * count); continue; }
        }
        for (uint32_t i = 0; i < count; i++) rsx_method(noinc ? method : wrap ? 0x0B80 + 4 * (i & wrap) : method + 4 * i, ald32(ea + 4 + 4 * i));
        ast32(GCM_CTRL + 4, get + 4 + 4 * count);
    }
}

// ---- command buffer callback: the game's FIFO segment is full -> wrap to its start
static void gcm_callback(PPUContext& c, uint8_t* m) {
    uint32_t ctx = (uint32_t)c.r[3];
    uint32_t begin = ld32(m, ctx), current = ld32(m, ctx + 8), off_cur = 0, off_begin = 0;
    ea_to_offset(current, &off_cur); ea_to_offset(begin, &off_begin);
    st32(m, current, 0x20000000u | off_begin);       // jump back to the start of the segment
    ast32(GCM_CTRL, off_cur);                          // let the RSX drain everything before the jump
    while (ald32(GCM_CTRL + 4) != off_cur) rt_yield();
    ast32(GCM_CTRL, off_begin);                        // execute the jump
    while (ald32(GCM_CTRL + 4) != off_begin) rt_yield();
    st32(m, ctx + 8, begin);
    c.r[3] = 0;
}

// ---- cellGcmSys -----------------------------------------------------------
static void h_InitBody(PPUContext& c, uint8_t* m) {
    uint32_t pctx = (uint32_t)c.r[3], cmd_size = (uint32_t)c.r[4], io_size = (uint32_t)c.r[5], io_addr = (uint32_t)c.r[6];
    for (auto& e : g_io2ea) e = 0xFFFF;
    for (uint32_t i = 0; i < 4096; i++) st16(m, GCM_IOTAB + 2 * i, 0xFFFF);
    for (uint32_t i = 0; i < 512; i++) st16(m, GCM_EATAB + 2 * i, 0xFFFF);
    io_map(io_addr, 0, io_size); g_io_next = (io_size + 0xFFFFF) & ~0xFFFFFu; g_io_size = io_size;
    g_cmd_cb_desc = hle_internal("gcm_command_buffer_callback", gcm_callback);
    st32(m, GCM_CTX + 0, io_addr + 0x1000);              // first 4 KiB are reserved by libgcm
    st32(m, GCM_CTX + 4, io_addr + cmd_size - 4);
    st32(m, GCM_CTX + 8, io_addr + 0x1000);
    st32(m, GCM_CTX + 12, g_cmd_cb_desc);
    st32(m, pctx, GCM_CTX);
    ast32(GCM_CTRL, 0x1000); ast32(GCM_CTRL + 4, 0x1000); ast32(GCM_CTRL + 8, 0xFFFFFFFFu);
    CreateThread(nullptr, 1 << 20, rsx_thread, nullptr, 0, nullptr);
    rt_print("[GCM] init: cmd "); rt_print_hex(cmd_size, 8); rt_print(" io "); rt_print_hex(io_addr, 8); rt_print("+"); rt_print_hex(io_size, 8); rt_print("\n");
    c.r[3] = 0;
}
static void h_GetConfiguration(PPUContext& c, uint8_t* m) {
    uint32_t p = (uint32_t)c.r[3];
    st32(m, p + 0, RSX_LOCAL); st32(m, p + 4, io_to_ea(0)); st32(m, p + 8, RSX_LOCAL_SIZE); st32(m, p + 12, g_io_size);
    st32(m, p + 16, 650000000); st32(m, p + 20, 500000000);
}
static void h_GetLabelAddress(PPUContext& c, uint8_t*) { c.r[3] = GCM_LABEL + 0x10 * (uint32_t)(c.r[3] & 0xFF); }
static void h_GetControlRegister(PPUContext& c, uint8_t*) { c.r[3] = GCM_CTRL; }
static void h_GetOffsetTable(PPUContext& c, uint8_t* m) { st32(m, (uint32_t)c.r[3], GCM_IOTAB); st32(m, (uint32_t)c.r[3] + 4, GCM_EATAB); c.r[3] = 0; }
static void h_AddressToOffset(PPUContext& c, uint8_t* m) {
    uint32_t off;
    if (ea_to_offset((uint32_t)c.r[3], &off)) { st32(m, (uint32_t)c.r[4], off); c.r[3] = 0; } else c.r[3] = 0x802100FFu;
}
static const uint32_t VRING_EA = 0x4EE00000u, VRING_EACH = 0x340000u; static uint32_t g_vring;
static void h_MapMainMemory(PPUContext& c, uint8_t* m) {
    uint32_t ea = (uint32_t)c.r[3], size = (uint32_t)c.r[4];
    io_map(ea, g_io_next, size); st32(m, (uint32_t)c.r[5], g_io_next);
    g_io_next += (size + 0xFFFFF) & ~0xFFFFFu; c.r[3] = 0;
    if (ea == 0x40000000u && ea + size <= VRING_EA && cmdline_num("--ringbig=")) { io_map(VRING_EA, g_io_next, VRING_EACH * 5); g_io_next += VRING_EACH * 5; g_vring = VRING_EA; }
}
// Test option --ringbig=1: 3.25 MB instead of 1 MB per geometry ring, in memory the game does not use, directly behind its own and still inside the
// RSX's 28-bit offsets. Made while hunting the rare freeze; full rings were not its cause (NOTES am), so it is off.
// Called at the start of the game's per-frame setup 0099B240, before it resets the labels and before 0099B0D0 fills the ring table, both from this record {label, base, ?, size}.
extern "C++" void rt_vring(uint8_t* m) {
    if (!g_vring) return;
    for (uint32_t i = 0, r = v3_at(0x0119CAA0u); i < 2; i++, r += 0x180) if (ld32(m, r + 12) == 0x100000u && ld32(m, r + 4)) { uint32_t kb = cmdline_num("--ringkb="); st32(m, r + 4, g_vring); st32(m, r + 12, kb ? kb << 10 : VRING_EACH);   /* --ringkb=300: small rings, freezes at once (test) */ static int n; if (n++ < 2) rt_print("[RING] geometry rings enlarged\n"); }
}
// Frame pacing. The game asks for one picture per two vblanks (30 fps) in show scenes: grid cameras, replays, demos. After one slow picture it also sleeps
// so that the next four take as long as the slowest. Its clock follows real time, so neither is needed here. --ps3pace=1 = as on the console.
extern "C++" { volatile uint32_t g_free_pace = 1; }
extern "C" __declspec(dllimport) HANDLE WINAPI GetCurrentThread();
// Thread names for tools (tools/livelab.py finds threads by them)
extern "C++" void rt_thread_name(const char* n) {
    void* h = LoadLibraryA("kernelbase.dll"); auto f = (long (WINAPI*)(void*, const wchar_t*))GetProcAddress(h, "SetThreadDescription"); if (!f) return;
    wchar_t w[32]; int i = 0; for (; n[i] && i < 31; i++) w[i] = n[i]; w[i] = 0; f(GetCurrentThread(), w);
}
extern "C++" void rt_pace(uint8_t* m, uint32_t app) {
    static bool once = false; if (!once) { once = true; rt_thread_name("gt-main"); g_free_pace = cmdline_num("--ps3pace=") ? 0 : 1; }
    if (g_free_pace && ld32(m, app + 0x1C) == 2) st32(m, app + 0x1C, 1);
    race_rate(m, g_race_seen && (int32_t)((uint32_t)g_vblank_count - g_race_seen) < (int32_t)g_race_hz ? race_hz_want() : 60);
}
static void h_SetDisplayBuffer(PPUContext& c, uint8_t*) {
    uint32_t id = (uint32_t)c.r[3] & 7;
    for (int i = 0; i < 4; i++) g_display[id][i] = (uint32_t)c.r[4 + i];
    g_display[id][4] = 1; c.r[3] = 0;
}
static void h_GetFlipStatus(PPUContext& c, uint8_t*) { c.r[3] = g_flip_status; }
static void h_ResetFlipStatus(PPUContext& c, uint8_t*) { g_flip_status = 1; }
static void h_SetFlipImmediate(PPUContext& c, uint8_t*) {
    // The PPU-side flip must not complete before the RSX has consumed everything queued so far: the game
    // recycles its per-frame command/vertex ring once the flip is reported.
    for (uint64_t t0 = GetTickCount64(); ald32(GCM_CTRL + 4) != ald32(GCM_CTRL) && GetTickCount64() - t0 < 60000;) rt_usleep(200);   // shader compiles can stall the RSX for seconds: never report the flip early
    uint32_t id = (uint32_t)c.r[3];
    if (id < 8 && __atomic_exchange_n(&g_prepared[id], 0, __ATOMIC_ACQ_REL)) flip_report(); else flip_done(id);
    c.r[3] = 0;
}
static void flip_command(PPUContext& c, uint8_t* m, uint32_t flag) {
    // Writes GCM_FLIP_COMMAND into the caller's context buffer; wraps through the callback if needed.
    uint32_t ctx = (uint32_t)c.r[3], id = (uint32_t)c.r[4];
    if (ld32(m, ctx + 8) + 8 > ld32(m, ctx + 4)) { PPUContext t = c; t.r[3] = ctx; t.r[4] = 2; gcm_callback(t, m); }
    uint32_t cur = ld32(m, ctx + 8);
    st32(m, cur, 0x0004FEACu); st32(m, cur + 4, id | flag); st32(m, ctx + 8, cur + 8);
    c.r[3] = id;
}
static void h_SetPrepareFlip(PPUContext& c, uint8_t* m) { flip_command(c, m, 0x100); }
static void h_SetFlipCommand(PPUContext& c, uint8_t* m) { flip_command(c, m, 0); c.r[3] = 0; }
static void h_ok(PPUContext& c, uint8_t*) { c.r[3] = 0; }

// ---- cellVideoOut / cellSysutil ---------------------------------------------
static uint8_t video_res_id() {   // the game renders 1080p natively when the display says so; --720 keeps the old mode
    static int id = -1;
    if (id < 0) { id = 1; for (const char* p = rt_cmdline(); *p; p++) if (p[0] == '-' && p[1] == '-' && p[2] == '7' && p[3] == '2' && p[4] == '0') id = 2; }
    return (uint8_t)id;
}
static void h_VideoOutGetState(PPUContext& c, uint8_t* m) {
    uint32_t p = (uint32_t)c.r[5];
    __builtin_memset(m + p, 0, 16);
    m[p + 0] = 0; m[p + 1] = 1;                       // enabled, RGB
    m[p + 8] = video_res_id(); m[p + 9] = 1; m[p + 10] = 0; m[p + 11] = 2;  // 1080p or 720p, progressive, no conversion, 16:9
    st16(m, p + 14, 1);                                // 59.94 Hz
    c.r[3] = 0;
}
static void h_VideoOutGetResolution(PPUContext& c, uint8_t* m) {
    static const uint16_t res[][2] = {{0, 0}, {1920, 1080}, {1280, 720}, {0, 0}, {720, 480}, {720, 576}};
    uint32_t id = (uint32_t)c.r[3]; if (id > 5) id = 2;
    st16(m, (uint32_t)c.r[4], res[id][0]); st16(m, (uint32_t)c.r[4] + 2, res[id][1]); c.r[3] = 0;
}
static void h_VideoOutGetDeviceInfo(PPUContext& c, uint8_t* m) {
    uint32_t p = (uint32_t)c.r[5]; __builtin_memset(m + p, 0, 0x40);
    m[p + 0] = 2; m[p + 2] = 1; m[p + 3] = 1;          // HDMI, available, 1 mode
    m[p + 8] = video_res_id(); m[p + 9] = 1; m[p + 11] = 2; st16(m, p + 14, 1);
    c.r[3] = 0;
}
static void h_one(PPUContext& c, uint8_t*) { c.r[3] = 1; }
static void h_GetSystemParamInt(PPUContext& c, uint8_t* m) {
    uint32_t id = (uint32_t)c.r[3], v = 0;
    if (id == 0x111) v = 1;        // language: English (UK/US)
    if (id == 0x112) v = 1;        // enter button: cross
    st32(m, (uint32_t)c.r[4], v); c.r[3] = 0;
}
static void h_GetSystemParamString(PPUContext& c, uint8_t* m) {
    const char* s = "Player"; uint32_t p = (uint32_t)c.r[4];
    for (int i = 0; s[i]; i++, p++) m[p] = (uint8_t)s[i]; m[p] = 0; c.r[3] = 0;
}
static void h_AudioOutGetSoundAvailability(PPUContext& c, uint8_t*) { c.r[3] = 2; }
// audio out: one LPCM 2ch 48 kHz device (CellAudioOutConfiguration / DeviceInfo / State layouts from cellAudioOut.h)
static void h_AudioOutGetConfiguration(PPUContext& c, uint8_t* m) {
    uint32_t p = (uint32_t)c.r[4]; for (int i = 0; i < 16; i++) m[p + i] = 0;
    m[p] = 2; m[p + 1] = 0; st32(m, p + 12, 0); c.r[3] = 0;                 // channel 2, encoder LPCM, downMixer none
}
static void h_AudioOutGetDeviceInfo(PPUContext& c, uint8_t* m) {
    uint32_t p = (uint32_t)c.r[5]; for (int i = 0; i < 8 + 8 * 16; i++) m[p + i] = 0;
    m[p] = 0; m[p + 1] = 1; m[p + 2] = 2;                                   // portType HDMI, 1 mode, state available
    m[p + 8] = 0; m[p + 9] = 2; m[p + 10] = 0x04; st32(m, p + 12, 1); c.r[3] = 0;   // LPCM, 2ch, 48 kHz, layout 2CH
}
static void h_AudioOutGetState(PPUContext& c, uint8_t* m) {
    uint32_t p = (uint32_t)c.r[5]; for (int i = 0; i < 20; i++) m[p + i] = 0;
    m[p] = 2; m[p + 12] = 0; m[p + 13] = 2; m[p + 14] = 0x04; st32(m, p + 16, 1); c.r[3] = 0;   // enabled, LPCM 2ch 48 kHz
}
// network: always offline, so the game takes its own "not signed in" paths instead of waiting on stack garbage
// movies: only the online GT-TV player (0x66C2E0) uses Pamf/Dmux/Vdec/Adec and no offline path reaches it, so the decoders
// refuse to open (the game then skips the movie) instead of "succeeding" with garbage handles
static void h_PamfFail(PPUContext& c, uint8_t*) { c.r[3] = 0x80610501; }   // CELL_PAMF_ERROR_STREAM_NOT_FOUND-class
static void h_DmuxFail(PPUContext& c, uint8_t*) { c.r[3] = 0x80610205; }   // CELL_DMUX_ERROR_FATAL
static void h_VdecFail(PPUContext& c, uint8_t*) { c.r[3] = 0x80610180; }   // CELL_VDEC_ERROR_FATAL
static void h_AdecFail(PPUContext& c, uint8_t*) { c.r[3] = 0x80610004; }   // CELL_ADEC_ERROR_FATAL
static void h_NetCtlGetState(PPUContext& c, uint8_t* m) { st32(m, (uint32_t)c.r[3], 0); c.r[3] = 0; }      // CELL_NET_CTL_STATE_Disconnected
static void h_NetCtlGetInfo(PPUContext& c, uint8_t*) { c.r[3] = 0x80130108; }                             // CELL_NET_CTL_ERROR_NOT_CONNECTED
// sysutil callbacks: events queued by HLE (net start dialog) and delivered on the game's own cellSysutilCheckCallback thread
static uint32_t g_su_func[4], g_su_user[4];
static uint32_t g_su_q[16]; static volatile uint32_t g_su_head, g_su_tail; static volatile int g_su_lock;
static void su_post(uint32_t ev) {
    while (__atomic_exchange_n(&g_su_lock, 1, __ATOMIC_ACQUIRE)) {}
    if (g_su_tail - g_su_head < 16) g_su_q[g_su_tail++ & 15] = ev;
    __atomic_store_n(&g_su_lock, 0, __ATOMIC_RELEASE);
}
static void h_SysutilRegisterCallback(PPUContext& c, uint8_t*) {
    uint32_t k = (uint32_t)c.r[3]; if (k < 4) { g_su_func[k] = (uint32_t)c.r[4]; g_su_user[k] = (uint32_t)c.r[5]; } c.r[3] = k < 4 ? 0 : 0x8002B101;
}
static void h_SysutilUnregisterCallback(PPUContext& c, uint8_t*) { uint32_t k = (uint32_t)c.r[3]; if (k < 4) g_su_func[k] = 0; c.r[3] = 0; }
static void h_SysutilCheckCallback(PPUContext& c, uint8_t*) {
    for (int n = 0; n < 16; n++) {
        while (__atomic_exchange_n(&g_su_lock, 1, __ATOMIC_ACQUIRE)) {}
        bool any = g_su_head != g_su_tail; uint32_t ev = any ? g_su_q[g_su_head++ & 15] : 0;
        __atomic_store_n(&g_su_lock, 0, __ATOMIC_RELEASE);
        if (!any) break;
        for (int k = 0; k < 4; k++) if (g_su_func[k]) kernel_call_guest(c, g_su_func[k], ev, 0, g_su_user[k]);
    }
    c.r[3] = 0;
}
// "connect to network" system dialog: offline, so it loads, finishes at once and reports "canceled" on unload
static void h_NetStartDialogLoad(PPUContext& c, uint8_t*) { su_post(0x0801); su_post(0x0802); c.r[3] = 0; }   // NETSTART_LOADED, _FINISHED
static void h_NetStartDialogUnload(PPUContext& c, uint8_t* m) {
    uint32_t p = (uint32_t)c.r[3]; if (p) st32(m, p + 4, 0x80130190);                                  // result: CELL_NET_CTL_ERROR_DIALOG_CANCELED
    su_post(0x0803); c.r[3] = 0;                                                                           // NETSTART_UNLOADED
}
static void h_NpGetStatus(PPUContext& c, uint8_t* m) { st32(m, (uint32_t)c.r[3], 0xFFFFFFFF); c.r[3] = 0; } // SCE_NP_MANAGER_STATUS_OFFLINE

void gcm_report() { rt_print("[RSX] flips: "); rt_print_dec(g_flips); rt_print("\n"); }

extern const HleReg g_gcm_handlers[] = {
    {"_cellGcmInitBody", h_InitBody}, {"cellGcmGetConfiguration", h_GetConfiguration},
    {"cellGcmGetLabelAddress", h_GetLabelAddress}, {"cellGcmGetControlRegister", h_GetControlRegister},
    {"cellGcmGetOffsetTable", h_GetOffsetTable}, {"cellGcmAddressToOffset", h_AddressToOffset},
    {"cellGcmMapMainMemory", h_MapMainMemory}, {"cellGcmSetDisplayBuffer", h_SetDisplayBuffer},
    {"cellGcmGetFlipStatus", h_GetFlipStatus}, {"cellGcmResetFlipStatus", h_ResetFlipStatus},
    {"cellGcmSetFlipImmediate", h_SetFlipImmediate}, {"cellGcmSetPrepareFlip", h_SetPrepareFlip},
    {"_cellGcmSetFlipCommand", h_SetFlipCommand},
    {"cellGcmSetFlipMode", h_ok}, {"cellGcmSetTile", h_ok}, {"cellGcmSetZcull", h_ok}, {"cellGcmSetInvalidateTile", h_ok},
    {"cellGcmSetDebugOutputLevel", h_ok}, {"cellGcmSetFlipHandler", h_SetFlipHandler}, {"cellGcmSetVBlankHandler", h_SetVBlankHandler},
    {"cellGcmSetSecondVHandler", h_SetSecondVHandler}, {"cellGcmSetGraphicsHandler", h_ok}, {"cellGcmSetUserHandler", h_SetUserHandler},
    {"cellGcmSetQueueHandler", h_ok}, {"cellGcmUnmapIoAddress", h_ok}, {"cellGcmSortRemapEaIoAddress", h_ok},
    {"cellVideoOutGetState", h_VideoOutGetState}, {"cellVideoOutGetResolution", h_VideoOutGetResolution},
    {"cellVideoOutGetDeviceInfo", h_VideoOutGetDeviceInfo}, {"cellVideoOutGetNumberOfDevice", h_one},
    {"cellVideoOutGetResolutionAvailability", h_one}, {"cellVideoOutConfigure", h_ok},
    {"cellSysutilRegisterCallback", h_SysutilRegisterCallback}, {"cellSysutilUnregisterCallback", h_SysutilUnregisterCallback},
    {"cellSysutilCheckCallback", h_SysutilCheckCallback},
    {"cellSysutilGetSystemParamInt", h_GetSystemParamInt}, {"cellSysutilGetSystemParamString", h_GetSystemParamString},
    {"cellAudioOutGetSoundAvailability", h_AudioOutGetSoundAvailability}, {"cellAudioOutConfigure", h_ok},
    {"cellAudioOutSetCopyControl", h_ok},
    {"cellAudioOutGetConfiguration", h_AudioOutGetConfiguration}, {"cellAudioOutGetDeviceInfo", h_AudioOutGetDeviceInfo},
    {"cellAudioOutGetState", h_AudioOutGetState},
    {"cellPamfVerify", h_PamfFail}, {"cellPamfReaderInitialize", h_PamfFail}, {"cellDmuxQueryAttr", h_DmuxFail}, {"cellDmuxOpenEx", h_DmuxFail},
    {"cellVdecQueryAttrEx", h_VdecFail}, {"cellVdecOpenEx", h_VdecFail}, {"cellAdecQueryAttr", h_AdecFail}, {"cellAdecOpenEx", h_AdecFail},
    {"cellNetCtlGetState", h_NetCtlGetState}, {"cellNetCtlGetInfo", h_NetCtlGetInfo}, {"sceNpManagerGetStatus", h_NpGetStatus},
    {"cellNetCtlNetStartDialogLoadAsync", h_NetStartDialogLoad}, {"cellNetCtlNetStartDialogUnloadAsync", h_NetStartDialogUnload},
};
extern const size_t g_gcm_handler_count = sizeof(g_gcm_handlers) / sizeof(g_gcm_handlers[0]);
