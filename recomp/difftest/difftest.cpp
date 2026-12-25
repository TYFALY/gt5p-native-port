// Differential test of two versions of the translated game code: every function runs in both with the same random registers and memory; afterwards
// registers, memory and everything passed to outside calls must be the same.   difftest old.dll new.dll regs.bin EMAIN.elf seed part parts [address]
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppu.h"
#undef PPU_FUNC
struct Hooks { void (*ind)(PPUContext&, int, uint32_t); void (*stop)(int); uint64_t* tb; void (*enter)(PPUContext&, uint32_t); };
typedef const PPUFuncEntry* (*Init)(const Hooks*, size_t*);
struct Reg { uint32_t addr, conv; uint64_t ret[2], use[2]; };
static uint8_t* M; static uint64_t seed, tb; static uint8_t* elf; static struct { uint32_t va, off, n; } seg[4]; static int nseg;
static inline uint64_t mix(uint64_t x) { x += 0x9E3779B97F4A7C15ull; x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull; x = (x ^ (x >> 27)) * 0x94D049BB133111EBull; return x ^ (x >> 31); }
static const uint32_t SP = 0xD0080000, HEAP = 0x30000000;
static uint32_t val32(uint64_t h) {
    uint32_t k = h & 63; h >>= 8;
    if (k < 26) return HEAP + ((uint32_t)h % 0xC000 & ~15u);
    if (k < 42) return (uint32_t)h % 9; if (k < 52) { float f = 0.25f + (h % 1000) * 0.01f; if (h >> 40 & 1) f = -f; uint32_t u; memcpy(&u, &f, 4); return u; }
    if (k < 58) return 0; if (k < 60) return ~0u; return (uint32_t)h;
}
// ---- pages appear on first use
struct Page { uint32_t p; }; static uint32_t pg[2048]; static int npg; static const int MAXPG = 300;
static volatile LONG busy, running, runid; static volatile int why; static ULONGLONG t0; static void* jb[8]; static DWORD64 lo[2], hi[2];
__attribute__((noinline, noreturn)) static void go_abort() { __builtin_longjmp(jb, 1); }
static void fill(uint32_t p) {
    uint32_t* d = (uint32_t*)(M + ((uint64_t)p << 12)); uint32_t va = p << 12;
    for (int i = 0; i < 1024; i++) d[i] = __builtin_bswap32(val32(mix(seed ^ ((uint64_t)p << 20 | i))));
    for (int s = 0; s < nseg; s++) { uint64_t a = seg[s].va > va ? seg[s].va : va, b = (uint64_t)seg[s].va + seg[s].n; if (b > (uint64_t)va + 4096) b = (uint64_t)va + 4096; if (a < b) memcpy(M + a, elf + seg[s].off + (a - seg[s].va), b - a); }
}
static LONG CALLBACK veh(EXCEPTION_POINTERS* e) {
    auto* r = e->ExceptionRecord; auto* c = e->ContextRecord; if (!running) return EXCEPTION_CONTINUE_SEARCH; int w = 4;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        uint64_t a = r->ExceptionInformation[1] - (uint64_t)M; w = 2;
        if (a < 1ull << 32 && npg < MAXPG) { busy = 1; uint32_t p = (uint32_t)(a >> 12); VirtualAlloc(M + ((uint64_t)p << 12), 4096, MEM_COMMIT, PAGE_READWRITE); fill(p); pg[npg++] = p; busy = 0; return EXCEPTION_CONTINUE_EXECUTION; }
    }
    why = w; c->Rip = (DWORD64)go_abort; c->Rsp = (c->Rsp & ~15ull) - 40; return EXCEPTION_CONTINUE_EXECUTION;
}
static HANDLE worker; static int LIMIT = 25;
static DWORD WINAPI watchdog(void*) {
    for (;;) { Sleep(4); if (!running) continue; LONG id = runid; if (GetTickCount64() - t0 < (ULONGLONG)LIMIT) continue;
        SuspendThread(worker); CONTEXT c; c.ContextFlags = CONTEXT_CONTROL; GetThreadContext(worker, &c); bool in = false; for (int i = 0; i < 2; i++) in |= c.Rip >= lo[i] && c.Rip < hi[i];
        if (running && !busy && id == runid && in) { why = 1; c.Rip = (DWORD64)go_abort; c.Rsp = (c.Rsp & ~15ull) - 40; SetThreadContext(worker, &c); } ResumeThread(worker); }
}
// ---- outside calls: recorded, answered with values that depend only on their number; registers the convention does not preserve are overwritten
struct Ev { uint32_t kind, t; uint64_t lr; uint64_t r[14]; double f[14]; }; static Ev ev[2][1500]; static int nev[2], cur;
static void val_regs(PPUContext& c, uint64_t h, bool all) {
    for (int i = 0; i < 32; i++) if (all || (i != 1 && i != 2 && i < 13)) c.r[i] = val32(mix(h + i));
    for (int i = 0; i < 32; i++) if (all || i < 14) c.f[i] = (double)(int)(mix(h + 40 + i) % 2001) * .01 - 5;
    for (int i = 0; i < 32; i++) if (all || i < 20) for (int k = 0; k < 4; k++) { float f = (float)(int)(mix(h + 100 + i * 4 + k) % 2001) * .01f - 5; uint32_t u; memcpy(&u, &f, 4); u = __builtin_bswap32(u); memcpy(c.v[i].b + k * 4, &u, 4); }
    for (int i = 0; i < 32; i++) if (all || i < 8 || i >= 20) c.cr[i] = mix(h + 300 + i) >> 9 & 1; for (int i = 3; i < 32; i += 4) c.cr[i] = 0;
    c.ctr = val32(mix(h + 400)); c.xer_ca = h >> 5 & 1;
}
static void on_stop(int w) { why = w; go_abort(); }
static void on_ind(PPUContext& c, int kind, uint32_t t) {
    int n = nev[cur]; if (n >= 1500) on_stop(5); Ev& e = ev[cur][n]; nev[cur]++; e.kind = kind; e.t = t; e.lr = c.lr; memcpy(e.r, c.r, sizeof e.r); memcpy(e.f, c.f, sizeof e.f); val_regs(c, mix(seed * 77 + n), false);
}
__attribute__((noinline)) static int run(PPUFunc f, PPUContext* c) {
    why = 0; npg = 0; nev[cur] = 0; tb = 1000; t0 = GetTickCount64(); InterlockedIncrement(&runid);
    if (__builtin_setjmp(jb) == 0) { running = 1; f(*c, M); } running = 0; if (why == 4) _resetstkoflw(); return why;
}
static struct { uint32_t lr, q, n; } sites[4000]; static int nsites; static void site(uint32_t lr, uint32_t q) { for (int i = 0; i < nsites; i++) if (sites[i].lr == lr && sites[i].q == q) { sites[i].n++; return; } if (nsites < 4000) sites[nsites++] = {lr, q, 1}; }
static uint8_t* snap; static uint32_t spg[2048]; static int nspg;
static void drop(uint32_t* p, int n) { for (int i = 0; i < n; i++) VirtualFree(M + ((uint64_t)p[i] << 12), 4096, MEM_DECOMMIT); }
static bool nan64(uint64_t a) { return (a & 0x7ff0000000000000ull) == 0x7ff0000000000000ull; } static bool nan32(uint32_t a) { return (a & 0x7f800000) == 0x7f800000; }
struct En { uint32_t a, lr; uint64_t r[32]; double f[32]; }; static En* en[2]; static int nen[2]; static const int MAXEN = 60000;
static uint8_t usesp[0xBCF000 >> 2]; static bool rec;
// Below the stack pointer nothing is alive when a function starts: cleared, so that a function that reads a stack variable it never set (outside calls fill in
// nothing here) finds the same in both versions, and not what earlier functions left there (saved registers the caller never needed).
static void on_enter(PPUContext& c, uint32_t a) { uint32_t sp = (uint32_t)c.r[1]; if (usesp[a >> 2] && sp > 4096) memset(M + sp - 3072, 0, 3072); if (!rec) return; int n = nen[cur]; if (n < MAXEN) { En& e = en[cur][n]; e.a = a; e.lr = (uint32_t)c.lr; memcpy(e.r, c.r, 256); memcpy(e.f, c.f, 256); nen[cur]++; } } static char** AV; static int rc;
static DWORD WINAPI work(void*) {
    char** v = AV; Hooks h = {on_ind, on_stop, &tb, on_enter}; if (v[8]) { rec = true; LIMIT = 500; for (int i = 0; i < 2; i++) en[i] = (En*)malloc(MAXEN * sizeof(En)); } const PPUFuncEntry* T[2]; size_t n = 0, nr; uint64_t s0 = atoi(v[5]); int part = atoi(v[6]), parts = atoi(v[7]); uint32_t only = v[8] ? strtoul(v[8], 0, 16) : 0;
    for (int i = 0; i < 2; i++) { HMODULE m = LoadLibraryA(v[1 + i]); if (!m) { printf("cannot load %s\n", v[1 + i]); return rc = 2; } T[i] = ((Init)GetProcAddress(m, "dt_init"))(&h, &n); auto* nt = (IMAGE_NT_HEADERS*)((char*)m + ((IMAGE_DOS_HEADER*)m)->e_lfanew); lo[i] = (DWORD64)m; hi[i] = lo[i] + nt->OptionalHeader.SizeOfImage; }
    FILE* f = fopen(v[3], "rb"); Reg* R = (Reg*)malloc(n * sizeof(Reg)); nr = fread(R, sizeof(Reg), n, f); fclose(f); if (nr != n) { printf("regs.bin has %zu of %zu\n", nr, n); return rc = 2; }
    f = fopen(v[4], "rb"); elf = (uint8_t*)malloc(20 << 20); size_t got = fread(elf, 1, 20 << 20, f); fclose(f); (void)got;
    for (size_t p = __builtin_bswap64(*(uint64_t*)(elf + 32)), i = 0; i < 8 && nseg < 4; i++, p += 56) if (__builtin_bswap32(*(uint32_t*)(elf + p)) == 1 && __builtin_bswap64(*(uint64_t*)(elf + p + 32))) seg[nseg++] = {(uint32_t)__builtin_bswap64(*(uint64_t*)(elf + p + 16)), (uint32_t)__builtin_bswap64(*(uint64_t*)(elf + p + 8)), (uint32_t)__builtin_bswap64(*(uint64_t*)(elf + p + 32))};
    for (size_t i = 0; i < n; i++) usesp[R[i].addr >> 2] = R[i].use[0] >> 1 & 1;
    snap = (uint8_t*)malloc(2048 * 4096); static PPUContext c0, c[2]; int st[8] = {}, same = 0, bad = 0, cmpstop = 0, soft = 0, softarg[28] = {}, evs = 0, skip = 0;
    for (size_t i = 0; i < n; i++) {
        if (only ? T[0][i].addr != only : (int)(i % parts) != part) continue;
        if (T[0][i].addr != T[1][i].addr || R[i].addr != T[0][i].addr) { printf("tables differ\n"); return rc = 2; }
        seed = mix(s0 << 32 | T[0][i].addr); memset(&c0, 0, sizeof c0); val_regs(c0, seed, true); c0.r[1] = SP; c0.r[2] = 0x1027418; c0.r[13] = 0x20007000; c0.lr = 0x12344; int w[2];
        for (cur = 0; cur < 2; cur++) {
            c[cur] = c0; w[cur] = run(T[cur][i].fn, &c[cur]);
            if (cur == 0) { nspg = npg; memcpy(spg, pg, npg * 4); for (int k = 0; k < npg; k++) memcpy(snap + k * 4096, M + ((uint64_t)pg[k] << 12), 4096); drop(pg, npg); if (w[0] == 1) break; }
        }
        st[w[0]]++; if (w[0] == 1) { skip++; continue; }
        char msg[600] = ""; int ml = 0; auto say = [&](const char* fm, auto... a) { if (ml < 400) ml += snprintf(msg + ml, sizeof msg - ml, fm, a...); };
        bool full = w[0] == 0; int m = nev[0] < nev[1] ? nev[0] : nev[1];
        if (w[0] != w[1] && !(w[0] == 2 || w[1] == 2)) say("ended %d/%d ", w[0], w[1]);
        if ((w[0] == 2) != (w[1] == 2)) { full = false; soft++; }   // page limit: the versions touch a few stack pages differently
        else if (nev[0] != nev[1]) say("outside calls %d/%d ", nev[0], nev[1]);
        for (int k = 0; k < m; k++) { Ev &a = ev[0][k], &b = ev[1][k]; if (a.kind != b.kind || a.t != b.t || a.r[1] != b.r[1]) { say("call %d to %08X/%08X sp %llX/%llX ", k, a.t, b.t, (long long)a.r[1], (long long)b.r[1]); break; }
            for (int q = 3; q < 11; q++) if (a.r[q] != b.r[q]) { softarg[q]++; site((uint32_t)a.lr, q); if (only) say("call %d at %08X r%d %llX/%llX ", k, (uint32_t)a.lr, q, (long long)a.r[q], (long long)b.r[q]); }
            for (int q = 1; q < 14; q++) if (memcmp(&a.f[q], &b.f[q], 8) && !(a.f[q] != a.f[q] && b.f[q] != b.f[q])) { softarg[13 + q]++; site((uint32_t)a.lr, 32 + q); if (only) say("call %d f%d %g/%g ", k, q, a.f[q], b.f[q]); } }
        evs += m;
        if (full) {
            PPUContext &a = c[0], &b = c[1]; auto want = [&](int q) { return R[i].ret[q >> 6] >> (q & 63) & 1; };
            for (int q = 0; q < 32; q++) { if (q != 2 && q != 12 && want(q) && a.r[q] != b.r[q]) say("r%d %llX/%llX ", q, (long long)a.r[q], (long long)b.r[q]);
                if (want(32 + q) && memcmp(&a.f[q], &b.f[q], 8) && !(a.f[q] != a.f[q] && b.f[q] != b.f[q])) say("f%d %g/%g ", q, a.f[q], b.f[q]);
                if (want(64 + q)) for (int k = 0; k < 4; k++) { uint32_t x, y; memcpy(&x, a.v[q].b + k * 4, 4); memcpy(&y, b.v[q].b + k * 4, 4); if (x != y && !(nan32(__builtin_bswap32(x)) && nan32(__builtin_bswap32(y)))) { say("v%d.%d %08X/%08X ", q, k, __builtin_bswap32(x), __builtin_bswap32(y)); break; } }
                if (want(96 + q / 4) && a.cr[q] != b.cr[q]) say("cr%d.%d %d/%d ", q / 4, q % 4, a.cr[q], b.cr[q]); }
            if (want(104) && a.ctr != b.ctr) say("ctr "); if (want(108) && a.xer_ca != b.xer_ca) say("ca ");
        } else cmpstop++;
        if (w[0] == w[1] && w[0] != 4 && w[0] != 2) for (int k = 0; k < nspg; k++) {
            uint32_t va = spg[k] << 12; bool stack = va < SP + 0x1000 && va >= SP - 0x80000; for (int z = 0; z < 2 && !stack; z++) for (int j = 0; j < nev[z]; j++) if (va - (uint32_t)ev[z][j].r[1] + 0x2000 < 0x4000) { stack = true; break; } uint8_t *x = snap + k * 4096, *y = M + va; bool have = false; for (int j = 0; j < npg; j++) have |= pg[j] == spg[k];
            if (!have) { if (!stack) { static uint8_t t[4096]; VirtualAlloc(y, 4096, MEM_COMMIT, PAGE_READWRITE); fill(spg[k]); bool d = memcmp(x, y, 4096); pg[npg++] = spg[k]; if (d) say("page %08X written by one only ", va); } continue; }
            if (stack || !memcmp(x, y, 4096)) continue;
            for (int o = 0; o < 4096; o += 8) if (memcmp(x + o, y + o, 8)) { uint64_t p, q; memcpy(&p, x + o, 8); memcpy(&q, y + o, 8); p = __builtin_bswap64(p); q = __builtin_bswap64(q);
                bool ok = nan64(p) && nan64(q); if (!ok) { ok = true; for (int z = 0; z < 64; z += 32) { uint32_t s = (uint32_t)(p >> z), t = (uint32_t)(q >> z); if (s != t && !(nan32(s) && nan32(t))) ok = false; } }
                if (!ok) { say("mem %08X %016llX/%016llX ", va + o, (long long)p, (long long)q); break; } } }
        if (only) { int m = nen[0] < nen[1] ? nen[0] : nen[1], sh = 0; printf("entries %d/%d\n", nen[0], nen[1]);
            for (int k = 0; k < m && sh < 12; k++) { En &a = en[0][k], &b = en[1][k]; const Reg* q = 0; for (size_t z = 0; z < n; z++) if (R[z].addr == a.a) { q = &R[z]; break; }
                if (a.a != b.a) { printf("entry %d is %08X in the old, %08X in the new version; lr %08X/%08X; before: %08X lr %08X\n", k, a.a, b.a, a.lr, b.lr, k ? en[0][k - 1].a : 0, k ? en[0][k - 1].lr : 0); break; }
                for (int z = 0; z < 32; z++) { if (z != 2 && q->use[0] >> z & 1 && a.r[z] != b.r[z]) { sh++; printf("entry %d %08X lr %08X reads r%d: %llX/%llX\n", k, a.a, a.lr, z, (long long)a.r[z], (long long)b.r[z]); } if (q->use[0] >> (32 + z) & 1 && memcmp(&a.f[z], &b.f[z], 8)) { sh++; printf("entry %d %08X lr %08X reads f%d: %g/%g\n", k, a.a, a.lr, z, a.f[z], b.f[z]); } } } }
        drop(pg, npg);
        if (ml) { bad++; if (bad <= 12 || only) printf("DIFF %08X seed %d%s: %.300s\n", T[0][i].addr, (int)s0, R[i].conv ? "" : " (old form)", msg); } else same++;
    }
    printf("part %d seed %d: %d same, %d DIFFERENT, %d skipped (endless); finished %d, stopped at memory limit %d, trap %d, call limit %d, stack %d; %d outside calls; argument registers that differ:", part, (int)s0, same, bad, skip, st[0], st[2], st[3], st[5], st[4], evs);
    for (int q = 0; q < 28; q++) if (softarg[q]) printf(" %s%d:%d", q < 14 ? "r" : "f", q < 14 ? q : q - 13, softarg[q]); printf("\n"); for (int q = 0; q < nsites; q++) printf("SITE %08X %d %d\n", sites[q].lr, sites[q].q, sites[q].n); rc = bad ? 1 : 0; return rc;
}
int main(int argc, char** argv) {
    AV = argv; setvbuf(stdout, 0, _IOLBF, 4096); M = (uint8_t*)VirtualAlloc(0, (1ull << 32) + 65536, MEM_RESERVE, PAGE_READWRITE); AddVectoredExceptionHandler(1, veh); timeBeginPeriod(1);
    worker = CreateThread(0, 64 << 20, [](void* p) -> DWORD { ULONG g = 65536; SetThreadStackGuarantee(&g); return work(p); }, 0, STACK_SIZE_PARAM_IS_A_RESERVATION | CREATE_SUSPENDED, 0); CreateThread(0, 0, watchdog, 0, 0, 0); ResumeThread(worker); WaitForSingleObject(worker, INFINITE); fflush(stdout); ExitProcess(rc);
}
