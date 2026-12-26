// Replacement textures (texpack.pak next to the exe, made on the player's PC by tools/texpack.py; ini texpack=0 = off). A texture is recognised by a hash of its guest
// texels, so the same picture is replaced wherever the game loads it. The game's own version is shown until a background thread has handed the big one to the driver.
// File: "GT5PTEX1", u32 count, u32 0, count x TPEnt, then BC7 data (all mip levels, largest first). Debug channel: "texexport <folder>" writes every texture in use as RGBA8.
#include <unordered_map>
#include <algorithm>
#include <iterator>
#include <vector>
#pragma pack(push, 1)
struct TPEnt { uint64_t key, off; uint32_t size; uint16_t w, h, mips, fmt; uint32_t zero; };
#pragma pack(pop)
struct TPJob { uint32_t at, fr; Tex* e; uint64_t key; const TPEnt* p; ID3D11Texture2D* t; ID3D11ShaderResourceView* srv; };
static struct { int on = -1; const uint8_t* d; uint64_t size; std::unordered_map<uint64_t, const TPEnt*>* map; CRITICAL_SECTION cs; HANDLE sem; std::vector<TPJob>*todo, *done; volatile LONG nd; uint32_t n, late, nlate; uint64_t sum, head; HANDLE f; CRITICAL_SECTION io; char exp[MAX_PATH]; } TP;
static uint64_t g_tp_budget = 2600ull << 20;   // video memory for replacements and enlarged copies together (vram.inc lowers it when the card is full)
// Reading ahead. A track asks for hundreds of textures in its first picture, far too late for a disk. So the game remembers per place ("scene") which textures came and which parts of the disc
// were read just before (file texpack.use next to the pack: hashes and disc positions only). When three disc parts that belong to one scene only are read again, during the loading
// screen, its textures go to the card at once and wait in TA.ready. --texahead=0 = off.
struct TAScene { uint32_t used; std::vector<uint32_t> part; std::vector<uint64_t> key; uint32_t hits, hitAt, doneAt; };
struct TAReady { ID3D11Texture2D* t; ID3D11ShaderResourceView* srv; uint32_t size, at; };
static struct { bool on, dirty; CRITICAL_SECTION cs; HANDLE ev; std::vector<std::pair<uint32_t, uint32_t>>* reads; std::vector<std::pair<uint32_t, uint64_t>>* asks; std::vector<TAScene>* sc; std::unordered_map<uint64_t, TAReady>* ready;
    uint64_t bytes; uint32_t start, nready, nused, count; int want; char file[MAX_PATH]; } TA;
static bool ta_has(const std::vector<uint32_t>& v, uint32_t x) { return std::binary_search(v.begin(), v.end(), x); }
extern "C" __declspec(dllexport) void gpu_disc_read(uint64_t off, uint32_t n) {   // game threads, before every read from the disc image
    if (!TA.on) return; uint32_t now = GetTickCount(); EnterCriticalSection(&TA.cs);
    for (uint32_t p = (uint32_t)(off >> 16), e = (uint32_t)((off + (n ? n - 1 : 0)) >> 16); p <= e; p++) {
        bool seen = false; for (size_t i = TA.reads->size(); i-- > 0 && !seen;) { if (now - (*TA.reads)[i].first > 20000) break; seen = (*TA.reads)[i].second == p; } if (seen) continue;
        if (TA.reads->size() > 20000) TA.reads->erase(TA.reads->begin(), TA.reads->begin() + 10000); TA.reads->push_back({now, p});
        int who = -1, k = 0; for (size_t i = 0; i < TA.sc->size(); i++) if (ta_has((*TA.sc)[i].part, p)) { who = (int)i; k++; }
        if (k == 1) { TAScene& s = (*TA.sc)[who]; if (now - s.hitAt > 30000) s.hits = 0; s.hits++; s.hitAt = now; if (s.hits == 3 && (!s.doneAt || now - s.doneAt > 60000)) { s.doneAt = now; TA.want = who; SetEvent(TA.ev); } } }
    LeaveCriticalSection(&TA.cs);
}
static uint64_t tp_key(uint64_t hs, uint32_t w, uint32_t h, uint32_t f) { uint64_t k = (hs ^ ((uint64_t)w << 40 | (uint64_t)h << 20 | (f & 0x9F))) * 0x9E3779B97F4A7C15ull; return k ^ k >> 31; }
static ID3D11Texture2D* tp_make(const TPEnt* p, const uint8_t* q, ID3D11ShaderResourceView** srv) {
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = p->w; d.Height = p->h; d.MipLevels = p->mips; d.ArraySize = 1; d.Format = (DXGI_FORMAT)p->fmt; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd[16]; uint32_t w = d.Width, h = d.Height; ID3D11Texture2D* t = NULL; *srv = NULL;
    for (uint32_t i = 0; i < d.MipLevels; i++) { uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4; sd[i].pSysMem = q; sd[i].SysMemPitch = bw * 16; sd[i].SysMemSlicePitch = 0; q += (size_t)bw * bh * 16; w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; }
    if (SUCCEEDED(dev->CreateTexture2D(&d, sd, &t)) && FAILED(dev->CreateShaderResourceView(t, NULL, srv))) { t->Release(); t = NULL; } return t;
}
// One texture = one read, one read at a time and in the order of the file: through the mapping Windows fetched small pieces for two threads at once, which a hard disk answers at a crawl.
static DWORD WINAPI tp_worker(void*) {
    uint8_t* buf = NULL; uint32_t cap = 0;
    for (;;) {
        WaitForSingleObject(TP.sem, INFINITE); EnterCriticalSection(&TP.io); EnterCriticalSection(&TP.cs); size_t b = 0; uint64_t bd = ~0ull;
        for (size_t i = 0; i < TP.todo->size(); i++) { uint64_t d = (*TP.todo)[i].p->off - TP.head; if (d < bd) { bd = d; b = i; } }   // the next one behind the disk head; wraps round to the first
        TPJob j = (*TP.todo)[b]; TP.todo->erase(TP.todo->begin() + b); TP.head = j.p->off + j.p->size; LeaveCriticalSection(&TP.cs);
        if (cap < j.p->size) { if (buf) VirtualFree(buf, 0, MEM_RELEASE); cap = (j.p->size + 0xFFFFF) & ~0xFFFFFu; buf = (uint8_t*)VirtualAlloc(NULL, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); if (!buf) cap = 0; }
        OVERLAPPED ov; memset(&ov, 0, sizeof ov); ov.Offset = (DWORD)j.p->off; ov.OffsetHigh = (DWORD)(j.p->off >> 32); DWORD got = 0; const bool rd = buf && ReadFile(TP.f, buf, j.p->size, &got, &ov) && got == j.p->size; LeaveCriticalSection(&TP.io);
        j.t = tp_make(j.p, rd ? buf : TP.d + j.p->off, &j.srv);
        EnterCriticalSection(&TP.cs); TP.done->push_back(j); LeaveCriticalSection(&TP.cs); InterlockedIncrement(&TP.nd);
    }
}
static void ta_load() {
    HANDLE f = CreateFileA(TA.file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL); if (f == INVALID_HANDLE_VALUE) return; DWORD g; uint32_t h[3];
    if (ReadFile(f, h, 12, &g, NULL) && g == 12 && h[0] == 0x31415347 && h[2] <= 64) for (uint32_t i = 0; i < h[2]; i++) { uint32_t c[3]; if (!ReadFile(f, c, 12, &g, NULL) || g != 12 || c[1] > 20000 || c[2] > 4000) break;
        TAScene s = {}; s.used = c[0]; s.part.resize(c[1]); s.key.resize(c[2]); if (!ReadFile(f, s.part.data(), c[1] * 4, &g, NULL) || g != c[1] * 4 || !ReadFile(f, s.key.data(), c[2] * 8, &g, NULL) || g != c[2] * 8) break; std::sort(s.part.begin(), s.part.end()); TA.sc->push_back(s); }
    TA.count = h[1]; CloseHandle(f);
}
static void ta_save(const std::vector<TAScene>& v, uint32_t count) {
    HANDLE f = CreateFileA(TA.file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); if (f == INVALID_HANDLE_VALUE) return; DWORD g; uint32_t h[3] = {0x31415347, count, (uint32_t)v.size()}; WriteFile(f, h, 12, &g, NULL);
    for (auto& s : v) { uint32_t c[3] = {s.used, (uint32_t)s.part.size(), (uint32_t)s.key.size()}; WriteFile(f, c, 12, &g, NULL); WriteFile(f, s.part.data(), c[1] * 4, &g, NULL); WriteFile(f, s.key.data(), c[2] * 8, &g, NULL); } CloseHandle(f);
}
static DWORD WINAPI ta_thread(void*) {
    std::vector<uint8_t> buf; SetThreadPriority(GetCurrentThread(), 0x00010000 /* THREAD_MODE_BACKGROUND_BEGIN: the game's own reads go first */);
    for (;;) {
        WaitForSingleObject(TA.ev, INFINITE); EnterCriticalSection(&TA.cs); int w = TA.want; TA.want = -1; std::vector<uint64_t> K; std::vector<TAScene> sv; uint32_t cnt = TA.count; bool save = TA.dirty; TA.dirty = false; if (save) sv = *TA.sc; if (w >= 0 && w < (int)TA.sc->size()) K = (*TA.sc)[w].key; LeaveCriticalSection(&TA.cs);
        if (save) ta_save(sv, cnt); if (K.empty()) continue;
        std::vector<const TPEnt*> E; for (uint64_t k : K) { auto it = TP.map->find(k); if (it != TP.map->end()) E.push_back(it->second); } std::sort(E.begin(), E.end(), [](const TPEnt* a, const TPEnt* b) { return a->off < b->off; });
        uint32_t t0 = GetTickCount(), n = 0; uint64_t mb = 0;
        for (const TPEnt* p : E) {
            EnterCriticalSection(&TP.cs); bool have = TA.ready->count(p->key) != 0; LeaveCriticalSection(&TP.cs); if (have || TU.bytes + TA.bytes + p->size > g_tp_budget) continue;
            if (buf.size() < p->size) buf.resize(p->size); OVERLAPPED ov; memset(&ov, 0, sizeof ov); ov.Offset = (DWORD)p->off; ov.OffsetHigh = (DWORD)(p->off >> 32); DWORD got = 0; EnterCriticalSection(&TP.io); bool ok = ReadFile(TP.f, buf.data(), p->size, &got, &ov) && got == p->size; TP.head = p->off + p->size; LeaveCriticalSection(&TP.io); if (!ok) continue;
            TAReady r; r.t = tp_make(p, buf.data(), &r.srv); if (!r.t) continue; r.size = p->size; r.at = GetTickCount(); n++; mb += p->size; EnterCriticalSection(&TP.cs); (*TA.ready)[p->key] = r; TA.bytes += p->size; TA.nready++; LeaveCriticalSection(&TP.cs); }
        static int nl; if (nl++ < 40) logf_("[TEXPACK] place %d recognised: %u textures (%u MB) ready after %u ms\n", w, n, (unsigned)(mb >> 20), GetTickCount() - t0); }
}
static void ta_tick() {   // renderer thread, a few times a second: learn, and give back what nobody asked for
    uint32_t now = GetTickCount(); EnterCriticalSection(&TP.cs); for (auto it = TA.ready->begin(); it != TA.ready->end();) if (now - it->second.at > 90000) { it->second.srv->Release(); it->second.t->Release(); TA.bytes -= it->second.size; it = TA.ready->erase(it); } else ++it; LeaveCriticalSection(&TP.cs);
    EnterCriticalSection(&TA.cs); auto& A = *TA.asks;
    if (!TA.start) { size_t i = 0; while (i < A.size() && now - A[i].first > 6000) i++; A.erase(A.begin(), A.begin() + i); if (A.size() >= 80) TA.start = A[0].first ? A[0].first : 1; }
    else if (now - TA.start > 20000) {
        TAScene s = {}; for (auto& r : *TA.reads) if ((int32_t)(r.first - (TA.start - 45000)) > 0 && (int32_t)(r.first - (TA.start + 1000)) < 0) s.part.push_back(r.second); for (auto& a : A) s.key.push_back(a.second);
        std::sort(s.part.begin(), s.part.end()); s.part.erase(std::unique(s.part.begin(), s.part.end()), s.part.end()); std::sort(s.key.begin(), s.key.end()); s.key.erase(std::unique(s.key.begin(), s.key.end()), s.key.end()); A.clear(); TA.start = 0;
        TAScene* best = NULL; size_t bn = 0; for (auto& o : *TA.sc) { size_t c = 0; for (uint64_t k : o.key) c += std::binary_search(s.key.begin(), s.key.end(), k); if (c > bn && c * 2 > (o.key.size() < s.key.size() ? o.key.size() : s.key.size())) { bn = c; best = &o; } }
        if (best) { std::vector<uint32_t> c; std::set_intersection(s.part.begin(), s.part.end(), best->part.begin(), best->part.end(), std::back_inserter(c)); if (c.size() >= 12) best->part = c; if (best->key.size() < 1200) { best->key.insert(best->key.end(), s.key.begin(), s.key.end()); std::sort(best->key.begin(), best->key.end()); best->key.erase(std::unique(best->key.begin(), best->key.end()), best->key.end()); } best->used = ++TA.count; }
        else if (s.part.size() >= 12) { if (TA.sc->size() >= 24) { size_t o = 0; for (size_t i = 1; i < TA.sc->size(); i++) if ((*TA.sc)[i].used < (*TA.sc)[o].used) o = i; TA.sc->erase(TA.sc->begin() + o); } s.used = ++TA.count; s.doneAt = now; TA.sc->push_back(s); }
        static int nl; if (nl++ < 40) logf_("[TEXPACK] learned a place: %u textures, %u disc parts (%s), %u places\n", (unsigned)s.key.size(), (unsigned)s.part.size(), best ? "known" : "new", (unsigned)TA.sc->size()); TA.dirty = true; SetEvent(TA.ev); }
    LeaveCriticalSection(&TA.cs);
}
static void ta_init(const char* pack) {
    if (strstr(opts(), "--texahead=0") || strstr(opts(), "--notexahead")) return; snprintf(TA.file, sizeof TA.file, "%s", pack); char* d = strrchr(TA.file, '.'); if (!d || d - TA.file > MAX_PATH - 8) return; strcpy(d, ".use");
    InitializeCriticalSection(&TA.cs); TA.ev = CreateEventA(NULL, FALSE, FALSE, NULL); TA.want = -1; TA.reads = new std::vector<std::pair<uint32_t, uint32_t>>(); TA.asks = new std::vector<std::pair<uint32_t, uint64_t>>(); TA.sc = new std::vector<TAScene>(); TA.ready = new std::unordered_map<uint64_t, TAReady>(); ta_load();
    HANDLE t = CreateThread(NULL, 0, ta_thread, NULL, 0, NULL); if (!t) return; SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(t); TA.on = true;
}
static int tp_on() {
    if (TP.on >= 0) return TP.on;
    TP.on = !strstr(opts(), "--texpack=0") && !strstr(opts(), "--notexpack") && !strstr(opts(), "--replay="); InitializeCriticalSection(&TP.cs); TP.map = new std::unordered_map<uint64_t, const TPEnt*>();
    char p[MAX_PATH]; GetModuleFileNameA(NULL, p, MAX_PATH - 32); char* q = strrchr(p, '\\'); strcpy(q ? q + 1 : p, "texpack.pak");
    HANDLE f = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL); if (f == INVALID_HANDLE_VALUE) return TP.on;
    LARGE_INTEGER sz; GetFileSizeEx(f, &sz); HANDLE m = CreateFileMappingA(f, NULL, PAGE_READONLY, 0, 0, NULL); TP.d = m ? (const uint8_t*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : NULL; TP.size = sz.QuadPart; if (m) CloseHandle(m); TP.f = f; InitializeCriticalSection(&TP.io);
    if (!TP.d || TP.size < 16 || memcmp(TP.d, "GT5PTEX1", 8)) { logf_("[TEXPACK] %s is not a texture pack\n", p); TP.d = NULL; return TP.on; }
    uint32_t n; memcpy(&n, TP.d + 8, 4); const TPEnt* e = (const TPEnt*)(TP.d + 16); uint32_t bad = 0; if (16 + (uint64_t)n * sizeof(TPEnt) > TP.size) n = 0;
    for (uint32_t i = 0; i < n; i++) {   // nothing outside the file is ever read, whatever the table says
        uint64_t need = 0; uint32_t w = e[i].w, h = e[i].h; bool ok = w && h && !(w & 3) && !(h & 3) && w <= 8192 && h <= 8192 && e[i].fmt == DXGI_FORMAT_BC7_UNORM && e[i].mips >= 1 && e[i].mips <= ilog2u(w > h ? w : h) + 1;
        if (ok) for (uint32_t k = 0; k < e[i].mips; k++) { need += (uint64_t)((w + 3) / 4) * ((h + 3) / 4) * 16; w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; }
        if (!ok || need != e[i].size || e[i].off > TP.size || e[i].size > TP.size - e[i].off) { bad++; continue; } (*TP.map)[e[i].key] = &e[i]; }
    TP.todo = new std::vector<TPJob>(); TP.done = new std::vector<TPJob>(); TP.sem = CreateSemaphoreA(NULL, 0, 1 << 20, NULL);
    for (int i = 0; i < 3; i++) { HANDLE t = CreateThread(NULL, 0, tp_worker, NULL, 0, NULL); if (t) { SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(t); } }
    ta_init(p); logf_("[TEXPACK] %u replacement textures, %u MB, %u bad entries\n", (unsigned)TP.map->size(), (unsigned)(TP.size >> 20), bad); return TP.on;
}
// after a decode: asks for the replacement of this texture; true = there is one, so the enlarger need not run
static bool tp_ask(Tex* e, uint64_t hs) {
    e->tp = 0; if (!tp_on() || !TP.d || g_noup) return false; uint64_t k = tp_key(hs, e->w, e->h, e->fmt); auto it = TP.map->find(k); if (it == TP.map->end() || TU.bytes + it->second->size > g_tp_budget) return false;
    e->tp = k; TPJob j = {GetTickCount(), (uint32_t)g_frame, e, k, it->second, NULL, NULL};
    if (TA.on) { EnterCriticalSection(&TA.cs); if (TA.asks->size() < 4000) TA.asks->push_back({j.at, k}); LeaveCriticalSection(&TA.cs);
        EnterCriticalSection(&TP.cs); auto r = TA.ready->find(k); if (r != TA.ready->end()) { j.t = r->second.t; j.srv = r->second.srv; TA.bytes -= r->second.size; TA.ready->erase(r); TA.nused++; TP.done->push_back(j); InterlockedIncrement(&TP.nd); LeaveCriticalSection(&TP.cs); return true; } LeaveCriticalSection(&TP.cs); }
    EnterCriticalSection(&TP.cs); TP.todo->push_back(j); LeaveCriticalSection(&TP.cs); ReleaseSemaphore(TP.sem, 1, NULL); return true;
}
static void tp_tick() {   // end of gpu_flip, renderer thread
    if (TA.on && g_frame % 16 == 0) ta_tick();
    // big copies nothing has drawn for 10 s (the last track's) make room once half of the budget is taken; they come back when they are needed again
    if (TU.bytes > g_tp_budget / 2 && g_frame % 64 == 0) { uint32_t n = 0; uint64_t b = TU.bytes; for (auto& e : g_tc) if (e.srv && e.up && g_frame - e.checked > 600) { tex_drop(&e); e.decoded = 0; e.tp = 0; if (++n == 24) break; }
        static int nl; if (n && nl++ < 40) logf_("[TEXPACK] %u unused big textures freed, %u MB\n", n, (unsigned)((b - TU.bytes) >> 20)); }
    if (!TP.nd) return; std::vector<TPJob> v; EnterCriticalSection(&TP.cs); v.swap(*TP.done); TP.nd = 0; LeaveCriticalSection(&TP.cs);
    for (auto& j : v) { Tex* e = j.e; if (!j.t) continue; if (!e->srv || e->tp != j.key || e->up || !TP.on) { j.srv->Release(); j.t->Release(); continue; }   // the slot has another texture by now
        tex_drop(e); e->t = j.t; e->srv = j.srv; e->up = j.p->size; TU.bytes += e->up; TP.n++; uint32_t ms = GetTickCount() - j.at; if (ms > TP.late) TP.late = ms; if ((uint32_t)g_frame - j.fr > 2) TP.nlate++; TP.sum += ms; }
}
static void tp_export(uint64_t hs, uint32_t w, uint32_t h, uint32_t f, int u, const uint8_t* px) {
    char n[MAX_PATH + 64]; unsigned long long k = tp_key(hs, w, h, f); snprintf(n, sizeof n, "%s\\%016llx_%ux%u.rgba", TP.exp, k, w, h);
    HANDLE g = CreateFileA(n, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL); if (g == INVALID_HANDLE_VALUE) return; DWORD wr; WriteFile(g, px, w * h * 4, &wr, NULL); CloseHandle(g);
    snprintf(n, sizeof n, "%s\\index.txt", TP.exp); g = CreateFileA(n, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL); if (g == INVALID_HANDLE_VALUE) return;
    uint32_t A = g_reg[(0x1A08 + 0x20 * u) / 4], R = g_reg[(0x1A10 + 0x20 * u) / 4]; int c = snprintf(n, sizeof n, "%016llx %u %u %02x unit %d gamma %x wrap %x remap %08x\n", k, w, h, f, u, (A >> 20) & 15, A & 0xF0F, R); WriteFile(g, n, c, &wr, NULL); CloseHandle(g);
}
