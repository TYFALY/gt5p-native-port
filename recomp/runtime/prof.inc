// --prof=S: from second S, sample every thread of the process for 15 s (2 ms period) into prof.txt
// (per-thread CPU time and RIP histogram, plus first in-image return address). tools/prof.py resolves it.
extern "C" __declspec(dllimport) HANDLE WINAPI CreateToolhelp32Snapshot(DWORD, DWORD);
extern "C" __declspec(dllimport) int WINAPI Thread32First(HANDLE, void*);
extern "C" __declspec(dllimport) int WINAPI Thread32Next(HANDLE, void*);
extern "C" __declspec(dllimport) HANDLE WINAPI OpenThread(DWORD, int, DWORD);
extern "C" __declspec(dllimport) int WINAPI GetThreadTimes(HANDLE, uint64_t*, uint64_t*, uint64_t*, uint64_t*);
extern "C" __declspec(dllimport) DWORD WINAPI ResumeThread(HANDLE);
extern "C" __declspec(dllimport) DWORD WINAPI GetCurrentProcessId();
extern "C" __declspec(dllimport) int WINAPI SetProcessAffinityMask(HANDLE, uint64_t);
extern "C" __declspec(dllimport) HANDLE WINAPI GetCurrentProcess();
extern "C" char __ImageBase;
struct ProfThread { DWORD id; HANDLE h; uint64_t cpu0, n; };
struct ProfSlot { uint64_t key, n; uint32_t th, kind; };
static ProfThread g_pt[256]; static uint32_t g_npt; static ProfSlot* g_ps;
static uint32_t prof_arg(const char* key) {
    const char* cl = GetCommandLineA(); int kl = 0; while (key[kl]) kl++;
    for (const char* p = cl; *p; p++) { int i = 0; while (i < kl && p[i] == key[i]) i++; if (i == kl) { uint32_t v = 0; for (p += kl; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0'); return v; } }
    return 0;
}
static void prof_add(uint32_t th, uint32_t kind, uint64_t key) {
    uint32_t h = (uint32_t)((key * 11400714819323198485ull + th * 2654435761u + kind) >> 44);
    for (uint32_t k = 0; k < 64; k++) { ProfSlot& s = g_ps[(h + k) & 0xFFFFF];
        if (!s.n) { s.key = key; s.th = th; s.kind = kind; s.n = 1; return; }
        if (s.key == key && s.th == th && s.kind == kind) { s.n++; return; } }
}
static uint64_t prof_cpu(HANDLE h) { uint64_t a, b, k = 0, u = 0; GetThreadTimes(h, &a, &b, &k, &u); return k + u; }
static DWORD WINAPI prof_thread(void* arg) {
    uint32_t start = (uint32_t)(uintptr_t)arg;
    Sleep(start * 1000);
    g_ps = (ProfSlot*)VirtualAlloc(nullptr, sizeof(ProfSlot) << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t te[7]; te[0] = 28;
    HANDLE snap = CreateToolhelp32Snapshot(4, 0);
    DWORD me = GetCurrentThreadId(), pid = GetCurrentProcessId();
    for (int ok = Thread32First(snap, te); ok; ok = Thread32Next(snap, te))
        if (te[3] == pid && te[2] != me && g_npt < 256) { HANDLE h = OpenThread(0x1FFFFF, 0, te[2]);
            if (h) { g_pt[g_npt] = {te[2], h, prof_cpu(h), 0}; g_npt++; } }
    rt_print("[PROF] sampling\n");
    alignas(16) static uint8_t ctx[1232];
    uint64_t t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 15000) {
        for (uint32_t i = 0; i < g_npt; i++) {
            HANDLE h = g_pt[i].h;
            if (SuspendThread(h) == 0xFFFFFFFFu) continue;
            __builtin_memset(ctx, 0, sizeof ctx); *(uint32_t*)(ctx + 0x30) = 0x10000B;
            uint64_t rip = 0, ret = 0;
            if (GetThreadContext(h, ctx)) {
                rip = *(uint64_t*)(ctx + 0xF8); uint64_t rsp = *(uint64_t*)(ctx + 0x98);
                uint64_t base = (uint64_t)&__ImageBase;
                if (rip - base >= 0x10000000ull) {
                    for (int k = 0; k < 400 && ((rsp + 8 * k + 8) & 0xFFF) != 0; k++) { uint64_t r = ((uint64_t*)rsp)[k] - base;
                        if (r < 0x10000000ull && r > 0x1000) { ret = r + 0x140000000ull; break; } }
                } else rip = rip - base + 0x140000000ull;
            }
            ResumeThread(h);
            if (rip) { g_pt[i].n++; if (ret) prof_add(i, 1, ret); else prof_add(i, 0, rip); }
        }
        Sleep(2);
    }
    uint64_t ms = GetTickCount64() - t0;
    HANDLE f = CreateFileA("prof.txt", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    static char buf[1 << 16]; uint32_t o = 0;
    auto flush = [&]() { DWORD w; WriteFile(f, buf, o, &w, nullptr); o = 0; };
    auto num = [&](uint64_t v) { char b[24]; int i = 23; b[i] = ' '; do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v); while (i <= 23) buf[o++] = b[i++]; if (o > 60000) flush(); };
    for (uint32_t i = 0; i < g_npt; i++) { buf[o++] = 'T'; buf[o++] = ' '; num(i); num(g_pt[i].id); num((prof_cpu(g_pt[i].h) - g_pt[i].cpu0) / 10000); num(ms); num(g_pt[i].n); buf[o++] = '\n'; }
    for (uint32_t i = 0; i < (1u << 20); i++) if (g_ps[i].n) { buf[o++] = 'S'; buf[o++] = ' '; num(g_ps[i].th); num(g_ps[i].kind); num(g_ps[i].key); num(g_ps[i].n); buf[o++] = '\n'; }
    flush(); CloseHandle(f);
    rt_print("[PROF] wrote prof.txt\n");
    return 0;
}
static void prof_start() {
    uint32_t cores = prof_arg("--cores=");   // simulate a smaller CPU
    if (cores) SetProcessAffinityMask(GetCurrentProcess(), (1ull << cores) - 1);
    uint32_t s = prof_arg("--prof=");
    if (s) CreateThread(nullptr, 1 << 20, prof_thread, (void*)(uintptr_t)s, 0, nullptr);
}
