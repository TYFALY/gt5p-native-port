// SPU interpreter. Registers are kept byte-reversed (see spu.h) so lane operations use native order.
// Local store holds big-endian bytes, like guest main memory, so DMA is a plain copy.
#include "spu.h"
#include "ppu.h"
#include "runtime.h"
#include "win_min.h"
#include <immintrin.h>

typedef void (*SpuOp)(SPUThread& t, uint32_t w);
SpuOp g_ops[2048];
extern "C" { uint8_t g_dma_lock_state; uint32_t g_line_ver[65536]; }  // spinlock and line versions for atomics (ppu.h)
#include "spu_ops.inc"

// ================= stop / channels
static void op_stop(SPUThread& t, uint32_t w) {
    uint32_t code = w & 0x3FFF;
    if (t.on_stop && t.on_stop(t, code)) return;
    t.stop_code = code; t.stop_request = true;
}
static void op_stopd(SPUThread& t, uint32_t w) { t.stop_code = 0x3FFF; t.stop_request = true; }
static void op_illegal(SPUThread& t, uint32_t w) { halt(t, "illegal instruction", w); }

static inline uint64_t tb_now() { return ppu_mftb(); }

static void spin_lock(volatile uint8_t* l) { while (__atomic_exchange_n(l, 1, __ATOMIC_ACQUIRE)) { while (*l) __builtin_ia32_pause(); } }
static void spin_unlock(volatile uint8_t* l) { __atomic_store_n(l, 0, __ATOMIC_RELEASE); }

bool gcm_fifo_offset(uint32_t ea, uint32_t* off); uint32_t cmdline_value(const char* key);
#include "fifo.h"
static void rel_flush(SPUThread& t) {
    if (!t.nrel) return;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    for (uint32_t i = 0; i < t.nrel; i++) __atomic_store_n((uint32_t*)(g_mem + t.rel_ea[i]), t.rel_w[i], __ATOMIC_RELEASE);
    t.nrel = 0;
}
// Last SPU writes into the command buffer (offset, size, first parked jump found or ~0, tsc, SPU id): printed by the RSX thread when it reads garbage (gcm.cpp fifo_report).
FifoPut g_fput[256]; volatile uint32_t g_nfput;
static void fput_note(uint32_t off, uint32_t size, uint32_t jump, uint32_t id) { FifoPut& p = g_fput[__atomic_fetch_add(&g_nfput, 1, __ATOMIC_RELAXED) & 255]; p.off = off; p.size = size; p.jump = jump; p.spu = id; p.tsc = __builtin_ia32_rdtsc(); }
FifoHist g_fhist[65536][8];   // the last 8 SPU puts that touched each 128-byte line of the command buffers: printed for the place where the RSX is parked for good (gcm.cpp rsx_watchdog)
#ifdef SPU_STAT   // DBG=-DSPU_STAT sh devexe.sh spu: how much checking the block dispatcher does (racy counters, good enough for ratios)
static uint32_t g_ss[8];   // blocks run, blocks checked, bytes checked / 4, writes that hit code, new programs, writes near code, identical reloads
#define SSTAT(i, n) (g_ss[i] += (n))
static void ss_print() { static const char* nm[] = {" blocks ", " checked ", " words ", " code hits ", " programs ", " near writes ", " same reloads "}; rt_print("[SSTAT]"); for (int i = 0; i < 7; i++) { rt_print(nm[i]); rt_print_dec(g_ss[i]); g_ss[i] = 0; } rt_print("\n"); }
#else
#define SSTAT(i, n) ((void)0)
#endif
static bool same_bytes(const uint8_t* a, const uint8_t* b, uint32_t n) { uint32_t i = 0;
    for (; i + 32 <= n; i += 32) { __m256i x = _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(a + i)), _mm256_loadu_si256((const __m256i*)(b + i))); if (!_mm256_testz_si256(x, x)) return false; }
    for (; i < n; i++) if (a[i] != b[i]) return false;
    return true; }
static void fhist_note(uint32_t off, uint32_t size, uint32_t first, uint32_t id) {
    uint64_t now = __builtin_ia32_rdtsc();
    for (uint32_t l = off >> 7; l <= (off + size - 1) >> 7; l++) { FifoHist* h = g_fhist[l & 65535]; uint32_t k = __atomic_fetch_add(&h[0].n, 1, __ATOMIC_RELAXED) & 7; h[k].off = off; h[k].size = size; h[k].first = first; h[k].spu = id; h[k].tsc = now; }
}
extern "C" void spu_watch(SPUThread& t, uint32_t ea, uint32_t size);
static void dma_one(SPUThread& t, uint32_t cmd, uint32_t lsa, uint32_t ea, uint32_t size) {
    if (!size) return;
    { static uint32_t st = ~0u; if (st == ~0u) st = cmdline_value("--starve="); static uint32_t sn = ~0u; if (sn == ~0u) sn = cmdline_value("--starven="); if (__builtin_expect(st && t.id <= 0x103 && t.id >= 0x103 - sn && t.id >= 0x100, 0)) { static uint32_t k; if (++k % st == 0) Sleep(1); } }   // test: hold one geometry thread back (NOTES am)
    lsa &= 0x3FFFF;
    if (lsa + size > 0x40000) { rt_print("[SPU] DMA past local store end\n"); size = 0x40000 - lsa; }
    uint8_t* g = g_mem + ea;
    if ((cmd & 0x20) && ea >= 0x80000000u) { static volatile int n = 0; if (n < 40) { n++; rt_print("[SPU->RSX] put ea "); rt_print_hex(ea, 8); rt_print(" size "); rt_print_hex(size, 6); rt_print(" thread "); rt_print_hex(t.id, 4); rt_print("\n"); } }
    if (cmd & 0x20) {                                             // PUT family
        // The game releases a parked RSX by DMA-ing over its jump-to-self: that word goes last, after the commands behind it.
        // The jump can sit anywhere in the transfer (not only its first word); a plain memcpy then lets the RSX thread read the
        // new header before its arguments, which desynced the FIFO when a preempted copy stalled half way (--cores=4).
        uint32_t off, off2; static int old = -1; if (old < 0) old = cmdline_value("--fifoold=");   // --fifoold=1: transfers across a 1 MB boundary unprotected, as before (test)
        if (size > 4 && !(ea & 3) && !(size & 3) && gcm_fifo_offset(ea, &off) && gcm_fifo_offset(ea + size - 4, &off2) && off2 == off + size - 4) {
            bool cross = (off >> 20) != (off2 >> 20);
            uint32_t jw[8], nj = 0;
            for (uint32_t k = 0; k < size && nj < 8; k += 4) {
                uint32_t w = __builtin_bswap32(*(volatile uint32_t*)(g + k)), o = off + k;
                if (((w & 0xE0000003u) == 0x20000000u && (w & 0x1FFFFFFCu) == o) || ((w & 3) == 1 && (w & ~3u) == o)) jw[nj++] = k;
            }
            fput_note(off, size, nj ? jw[0] : ~0u, t.id);
            fhist_note(off, size, *(uint32_t*)(t.ls + lsa), t.id);
            if (nj && cross) { static volatile int nl = 0; if (nl < 20) { nl++; rt_print("[SPU->FIFO] parked jump in a put across a 1 MB boundary: off "); rt_print_hex(off, 8); rt_print(" size "); rt_print_hex(size, 4); rt_print(" jump +"); rt_print_hex(jw[0], 4); rt_print("\n"); } }
            // Test of this fix: a thread losing its core in the middle of the copy, made certain. 2 = as before the fix (desyncs), 3 = with the fix (must not)
            auto lose_core = [] { uint64_t t0 = __builtin_ia32_rdtsc(); while (__builtin_ia32_rdtsc() - t0 < 4000000) __builtin_ia32_pause(); };   // ~1 ms
            if (nj && cross && old == 2) { __builtin_memcpy(g, t.ls + lsa, jw[0] + 4); lose_core(); }
            if (nj && !(cross && old && old != 3)) {
                uint32_t from = 0;
                for (uint32_t i = 0; i < nj; i++) { if (jw[i] > from) __builtin_memcpy(g + from, t.ls + lsa + from, jw[i] - from); from = jw[i] + 4; }
                if (from < size) __builtin_memcpy(g + from, t.ls + lsa + from, size - from);
                if (cross && old == 3) lose_core();
                __atomic_thread_fence(__ATOMIC_SEQ_CST);
                // a command buffer over 16 KB arrives in several puts (or list elements): hold the release until the SPU waits
                // for its DMA (tag status), issues another kind of command, or the list ends - then the rest is in memory too
                for (uint32_t i = 0; i < nj; i++) {
                    if (t.nrel == 16) rel_flush(t);
                    t.rel_ea[t.nrel] = ea + jw[i]; t.rel_w[t.nrel] = *(uint32_t*)(t.ls + lsa + jw[i]); t.nrel++;
                }
                if (jw[0]) { static volatile int nl = 0; if (nl < 5) { nl++; rt_print("[SPU->FIFO] parked jump at +"); rt_print_hex(jw[0], 4); rt_print(" of a "); rt_print_hex(size, 4); rt_print("-byte put, written last\n"); } }
                for (uint32_t l = ea & ~127u; l < ea + size; l += 128) __atomic_fetch_add(line_ver(l), 1, __ATOMIC_RELEASE);
                return;
            }
        }
        if (size <= 128) { atom_lock(); __builtin_memcpy(g, t.ls + lsa, size); ++*line_ver(ea); atom_unlock(); return; }
        else __builtin_memcpy(g, t.ls + lsa, size);
        for (uint32_t l = ea & ~127u; l < ea + size; l += 128) __atomic_fetch_add(line_ver(l), 1, __ATOMIC_RELEASE);
    }
    else { if (__builtin_expect(t.poll >= 200, 0)) spu_watch(t, ea, size);
        if (lsa < t.code_hi && lsa + size > t.code_lo && same_bytes(t.ls + lsa, g, size)) { SSTAT(6, 1); return; }   // the same code loaded again: the checked blocks stay valid
        __builtin_memcpy(t.ls + lsa, g, size); spu_ls_written(t, lsa, size); }   // GET family
}
// Runs list elements from index i; an element with the stall-and-notify bit suspends the list
// after its transfer until the tag is acknowledged on MFC_WrListStallAck (channel 26).
static void dma_list(SPUThread& t, uint32_t dir, uint32_t lsa, uint32_t list, uint32_t n, uint32_t i, uint32_t tag) {
    for (; i < n; i++) {
        uint32_t w0 = __builtin_bswap32(*(uint32_t*)(t.ls + list + 8 * i));
        uint32_t w1 = __builtin_bswap32(*(uint32_t*)(t.ls + list + 8 * i + 4));
        uint32_t sz = w0 & 0x7FFF;
        uint32_t l = sz < 16 ? ((lsa & 0x3FFF0) | (w1 & 0xF)) : lsa;
        dma_one(t, dir, l, w1, sz);
        lsa += (sz + 15) & ~15u;
        if (w0 & 0x80000000u) {
            t.stall[tag] = {dir, lsa, list, n, i + 1, true};
            t.stall_stat |= 1u << tag; t.event_stat |= 2;
            rel_flush(t); return;
        }
    }
    t.stall[tag].active = false;
    rel_flush(t);
}
// Called where SPU code polls for work (unchanged reservation line, decrementer read, selectWorkload). Real SPUs
// spin for free; here a spinning SPU thread takes a core from the threads that have work, so back off.
extern "C" __declspec(dllimport) int WINAPI GetProcessAffinityMask(HANDLE, uint64_t*, uint64_t*);
extern "C" __declspec(dllimport) HANDLE WINAPI GetCurrentProcess();
static bool spu_few_cores() {   // only give up the time slice for a whole ms when cores are scarce; it costs fps otherwise
    static int v = -1;
    if (v < 0) { uint64_t pm = 0, sm = 0; GetProcessAffinityMask(GetCurrentProcess(), &pm, &sm); v = __builtin_popcountll(pm) < 8 || cmdline_value("--fewcores=") == 2; }
    return v;
}
extern "C" void rt_yield();
#include "debug.h"
extern GtDbg g_dbg;
extern "C" __declspec(dllimport) void* __stdcall LoadLibraryA(const char*);
extern "C" __declspec(dllimport) void* __stdcall GetProcAddress(void*, const char*);
// Parking idle workers. The game's worker sets take turns, one per picture, so half of the SPU threads have nothing to do for a whole picture. Polling with
// Sleep(0) they used 3 of 6 cores and slowed the threads that had work. Now a worker that found nothing for 0.3 ms goes to sleep, and ONE watcher thread looks
// at the memory all the sleepers were polling and wakes them the moment it changes (the game posts work with plain stores, which nothing else can catch).
//  1. note every line the worker reads during 64 polls   2. copy those lines   3. if 64 more polls read the same lines, unchanged: sleep (at most 2 ms).
// --spupark=2: old way.
static int (WINAPI* p_wait)(volatile void*, void*, uint64_t, uint32_t); static void (WINAPI* p_wake)(void*);
struct SpuPark { volatile uint32_t asleep; uint32_t phase, cnt, n; bool bad, changed; uint64_t t0; uint32_t ea[12]; uint8_t snap[12][128]; };
static SpuPark g_park[320]; static volatile uint32_t g_parked, g_park_hi;
extern uint32_t cmdline_value(const char* key);
extern "C" __declspec(dllimport) int WINAPI SetThreadPriority(HANDLE, int);
extern "C" __declspec(dllimport) HANDLE WINAPI GetCurrentThread();
void rt_thread_name(const char*);
extern "C" void rt_usleep(uint64_t us);
static DWORD WINAPI park_watch(void*) {
    rt_thread_name("gt-watch");
    SetThreadPriority(GetCurrentThread(), 1);
    for (;;) {
        uint32_t zero = 0; if (!g_parked) { p_wait(&g_parked, &zero, 4, 50); continue; }
        for (uint32_t i = 0; i < g_park_hi; i++) { SpuPark& q = g_park[i]; if (!__atomic_load_n(&q.asleep, __ATOMIC_ACQUIRE)) continue;
            for (uint32_t k = 0; k < q.n; k++) if (__builtin_memcmp(g_mem + q.ea[k], q.snap[k], 128)) { q.changed = true; __atomic_store_n(&q.asleep, 0, __ATOMIC_RELEASE); p_wake((void*)&q.asleep); break; } }
        for (int k = 0; k < 8; k++) __builtin_ia32_pause();
    }
}
static bool spu_park_init() {
    static int on = -1; if (on >= 0) return on;
    static volatile uint32_t lk; if (__atomic_exchange_n(&lk, 1, __ATOMIC_SEQ_CST)) return false;
    void* h = LoadLibraryA("kernelbase.dll"); int ok = 0;
    if (h && cmdline_value("--spupark=") != 2) { p_wait = (decltype(p_wait))GetProcAddress(h, "WaitOnAddress"); p_wake = (decltype(p_wake))GetProcAddress(h, "WakeByAddressAll"); ok = p_wait && p_wake; }
    if (ok) CreateThread(nullptr, 1 << 20, park_watch, nullptr, 0, nullptr);
    return on = ok;
}
extern "C" void spu_watch(SPUThread& t, uint32_t ea, uint32_t size) {   // the worker has just read this memory while looking for work
    uint32_t id = t.id; if (id >= 320) return; SpuPark& q = g_park[id];
    for (uint32_t l = ea & ~127u; l < ea + size; l += 128) {
        uint32_t k = 0; while (k < q.n && q.ea[k] != l) k++;
        if (k < q.n) continue;
        if (q.n >= 12) { q.bad = true; return; }
        q.ea[q.n++] = l; q.phase = 0; q.cnt = 0;
    }
}
extern "C" void spu_idle_poll(SPUThread& t) {
    uint32_t n = ++t.poll; if (g_dbg.trace_on) dbg_tr(g_dbg, 0xA0000000u | t.id, 12, n, __builtin_ia32_rdtsc(), 0);
    if (n < 32) __builtin_ia32_pause();
    else if (n < 200) { if (!(n & 7)) Sleep(0); else __builtin_ia32_pause(); }
    else {
        if (spu_few_cores()) {   // A quarter of a millisecond on a high-resolution timer. Sleep(1) woke the workers so late that a 4-core London start ran at 15 fps (with this: 50). --fewcores=1: the old way.
            static int fc = -1; if (fc < 0) fc = (int)cmdline_value("--fewcores=");
            if (fc == 1) Sleep(1); else rt_usleep(250); t.poll = 192; return; }
        if (t.id >= 320) { Sleep(0); t.poll = 192; return; }
        SpuPark& q = g_park[t.id]; uint64_t now = __builtin_ia32_rdtsc();
        if (n == 200) { q.t0 = now; q.n = 0; q.phase = q.cnt = 0; q.bad = false; }
        t.poll = 200;   // stay in this branch
        if (now - q.t0 < 1100000 || q.bad || !spu_park_init()) { Sleep(0); return; }
        if (++q.cnt < 64) { __builtin_ia32_pause(); return; }
        q.cnt = 0;
        if (q.phase == 0) { for (uint32_t k = 0; k < q.n; k++) __builtin_memcpy(q.snap[k], g_mem + q.ea[k], 128); q.phase = q.n ? 1 : 0; return; }
        q.phase = 0; for (uint32_t k = 0; k < q.n; k++) if (__builtin_memcmp(q.snap[k], g_mem + q.ea[k], 128)) return;
        for (uint32_t h = g_park_hi; h <= t.id && !__atomic_compare_exchange_n(&g_park_hi, &h, t.id + 1, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);) {}
        uint32_t one = 1; q.changed = false; __atomic_store_n(&q.asleep, 1, __ATOMIC_SEQ_CST); if (!__atomic_fetch_add(&g_parked, 1, __ATOMIC_SEQ_CST)) p_wake((void*)&g_parked);
        uint64_t tp0 = __builtin_ia32_rdtsc(); p_wait(&q.asleep, &one, 4, 2); if (g_dbg.trace_on) dbg_tr(g_dbg, 0xA0000000u | t.id, 15, q.changed, tp0, __builtin_ia32_rdtsc()); __atomic_store_n(&q.asleep, 0, __ATOMIC_SEQ_CST); __atomic_fetch_sub(&g_parked, 1, __ATOMIC_SEQ_CST);
        if (q.changed) q.t0 = __builtin_ia32_rdtsc();
    }
}
// The store half of PUTLLC. A plain PPU store to the same line does not take the lock, so it can land between the compare and
// the copy; writing all 128 bytes back would undo it (that lost job queue entries: the rare freeze, NOTES am). Only the
// doublewords the SPU changed are written, each with a compare-and-swap; if the first one already changed, the PUTLLC fails.
// Test: --atomgap=N holds the gap open for N ticks and logs stores that land in it, --atomold=1 = whole-line copy as before.
extern uint32_t cmdline_value(const char* key);
static bool line_commit(SPUThread& t, uint32_t a, const uint8_t* src) {
    static uint32_t gap = ~0u, old = 0; if (gap == ~0u) { old = cmdline_value("--atomold="); gap = cmdline_value("--atomgap="); }
    if (__builtin_expect(gap != 0, 0)) {
        uint64_t t0 = __builtin_ia32_rdtsc(); while (__builtin_ia32_rdtsc() - t0 < gap) __builtin_ia32_pause();
        for (int i = 0; i < 16; i++) { uint64_t now = ((volatile uint64_t*)(g_mem + a))[i];
            if (now != ((uint64_t*)t.res_data)[i]) { static uint32_t seen[64]; static volatile int nl = 0; bool f = false; for (int k = 0; k < nl && k < 64; k++) if (seen[k] == a + 8 * i) f = true; if (!f && nl < 64) { seen[nl] = a + 8 * i; nl++; rt_print("[ATOM] store into the gap at "); rt_print_hex(a + 8 * i, 8); rt_print(" value "); rt_print_hex(__builtin_bswap64(now), 16); rt_print(old ? " LOST\n" : " kept\n"); } } }
    }
    if (__builtin_expect(old != 0, 0)) { __builtin_memcpy(g_mem + a, src, 128); return true; }
    bool first = true;
    for (int i = 0; i < 16; i++) {
        uint64_t was = ((uint64_t*)t.res_data)[i], v = ((const uint64_t*)src)[i];
        if (v == was) continue;
        if (!__atomic_compare_exchange_n((uint64_t*)(g_mem + a) + i, &was, v, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            if (first) return false;
            __atomic_store_n((uint64_t*)(g_mem + a) + i, v, __ATOMIC_SEQ_CST);
        }
        first = false;
    }
    return true;
}
static int g_mfc_trace = 0;
static void mfc_cmd(SPUThread& t, uint32_t cmd) {
    uint32_t lsa = t.mfc_lsa, ea = t.mfc_eal, size = t.mfc_size;
    if (t.id >= 0x100 && g_mfc_trace > 0) { g_mfc_trace--; rt_print("[MFC] "); rt_print_hex(t.id, 3); rt_print(" pc "); rt_print_hex(t.pc, 5);
        rt_print(" cmd "); rt_print_hex(cmd, 2); rt_print(" lsa "); rt_print_hex(lsa, 5); rt_print(" ea "); rt_print_hex(ea, 8); rt_print(" size "); rt_print_hex(size, 4); rt_print("\n"); }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (!((cmd & 0x20) && !(cmd & 0x40) && cmd < 0x38)) rel_flush(t);   // anything but a PUT/PUTL: the held FIFO release goes first
    switch (cmd) {
    case 0x20: case 0x21: case 0x22: case 0x40: case 0x41: case 0x42:
    case 0x28: case 0x29: case 0x2A: case 0x48: case 0x49: case 0x4A:   // with SPU start (ignored)
    case 0x30: case 0x31: case 0x32:                                     // PUTR*
        if (!(cmd & 0x40)) t.poll = 0; dma_one(t, cmd & 0x40 ? 0x40 : 0x20, lsa, ea, size); break;
    case 0x24: case 0x25: case 0x26: case 0x44: case 0x45: case 0x46: case 0x34: case 0x35: case 0x36:
        if (!(cmd & 0x40)) t.poll = 0; dma_list(t, cmd & 0x40 ? 0x40 : 0x20, lsa, ea & 0x3FFF8, size / 8, 0, t.mfc_tag & 31); break;
    case 0xD0: {   // GETLLAR
        uint32_t a = ea & ~127u; if (__builtin_expect(t.poll >= 200, 0)) spu_watch(t, a, 128);
        if (a == t.res_ea && !__builtin_memcmp(t.res_data, g_mem + a, 128)) {   // polling an unchanged line: let other threads run
            spu_idle_poll(t);
        }
        atom_lock();
        __builtin_memcpy(t.res_data, g_mem + a, 128); t.res_ver = *line_ver(a);
        atom_unlock();
        __builtin_memcpy(t.ls + (lsa & 0x3FF80), t.res_data, 128); spu_ls_written(t, lsa & 0x3FF80, 128);
        t.res_valid = true; t.res_ea = a; t.atomic_stat = 4; t.atomic_pending = true; break; }
    case 0xB4: {   // PUTLLC
        uint32_t a = ea & ~127u; bool ok = false;
        if (t.res_valid && t.res_ea == a) {
            spin_lock(&g_dma_lock_state);
            if (*line_ver(a) == t.res_ver && __builtin_memcmp(g_mem + a, t.res_data, 128) == 0) ok = line_commit(t, a, t.ls + (lsa & 0x3FF80));
            if (ok) ++*line_ver(a);
            spin_unlock(&g_dma_lock_state);
        }
        t.res_valid = false; t.atomic_stat = ok ? 0 : 1; t.atomic_pending = true; break; }
    case 0xB0: case 0xB8: {   // PUTLLUC / PUTQLLUC
        uint32_t a = ea & ~127u;
        spin_lock(&g_dma_lock_state); __builtin_memcpy(g_mem + a, t.ls + (lsa & 0x3FF80), 128); ++*line_ver(a); spin_unlock(&g_dma_lock_state);
        t.atomic_stat = 2; t.atomic_pending = true; break; }
    case 0xA0: case 0xA1: case 0xA2:   // SNDSIG
        if (t.on_sndsig) t.on_sndsig(t, ea, __builtin_bswap32(*(uint32_t*)(t.ls + (lsa & 0x3FFFC)))); break;
    case 0xC0: case 0xC8: case 0xCC: break;   // barrier, eieio, sync
    default:
        rt_print("[SPU] unknown MFC command "); rt_print_hex(cmd, 2); rt_print("\n"); break;
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static uint32_t pending_events(SPUThread& t) {
    uint32_t ev = t.event_stat;
    if ((t.event_mask & 0x400) && t.res_valid && (*line_ver(t.res_ea) != t.res_ver || __builtin_memcmp(g_mem + t.res_ea, t.res_data, 128) != 0)) ev |= 0x400;  // LLR lost
    if (t.snr1_valid) ev |= 0x200; if (t.snr2_valid) ev |= 0x100;
    t.event_stat = ev;
    return ev & t.event_mask;
}

static uint32_t rdch(SPUThread& t, uint32_t ch) {
    switch (ch) {
    case 0: {   // SPU_RdEventStat (blocks)
        uint32_t ev; int spins = 0;
        while (!(ev = pending_events(t))) { if (t.stop_request) return 0; if (++spins > 64) rt_yield(); else __builtin_ia32_pause(); }
        return ev; }
    case 3: { while (!t.snr1_valid) { if (t.stop_request) return 0; rt_yield(); } t.snr1_valid = false; uint32_t v = t.snr1; t.snr1 = 0; return v; }
    case 4: { while (!t.snr2_valid) { if (t.stop_request) return 0; rt_yield(); } t.snr2_valid = false; uint32_t v = t.snr2; t.snr2 = 0; return v; }
    case 8: spu_idle_poll(t); return t.dec_value - (uint32_t)(tb_now() - t.dec_start_tb);
    case 11: return t.event_mask;
    case 13: return 0;
    case 15: return t.srr0;
    case 24: {   // all DMA completes synchronously, except lists suspended at a stall-and-notify element
        rel_flush(t);
        uint32_t busy = 0; for (int i = 0; i < 32; i++) if (t.stall[i].active) busy |= 1u << i;
        return t.tag_mask & ~busy; }
    case 25: { uint32_t v = t.stall_stat; t.stall_stat = 0; return v; }
    case 27: t.atomic_pending = false; return t.atomic_stat;
    case 29: {
        if (t.in_mbox_count == 0 && t.on_read_inmbox) return t.on_read_inmbox(t);
        while (t.in_mbox_count == 0) { if (t.stop_request) return 0; rt_yield(); }
        uint32_t v = t.in_mbox[0]; for (int i = 1; i < t.in_mbox_count; i++) t.in_mbox[i - 1] = t.in_mbox[i];
        t.in_mbox_count--; return v; }
    default:
        rt_print("[SPU] read of channel "); rt_print_dec(ch); rt_print("\n"); return 0;
    }
}
static uint32_t rchcnt(SPUThread& t, uint32_t ch) {
    switch (ch) {
    case 0: return pending_events(t) ? 1 : 0;
    case 3: return t.snr1_valid ? 1 : 0;
    case 4: return t.snr2_valid ? 1 : 0;
    case 21: return 16;   // MFC command queue free slots
    case 23: case 24: return 1;
    case 25: return t.stall_stat ? 1 : 0;
    case 27: return t.atomic_pending ? 1 : 0;
    case 28: return t.out_mbox_valid ? 0 : 1;
    case 29: return t.in_mbox_count;
    case 30: return 1;
    default: return 1;
    }
}
static void wrch(SPUThread& t, uint32_t ch, uint32_t v) {
    switch (ch) {
    case 1: t.event_mask = v;
#ifdef SPU_EDGE
        { static uint32_t seen[32][2]; static volatile int ns; int k = 0; while (k < ns && !(seen[k][0] == v && seen[k][1] == t.id >> 3)) k++; if (k == ns && ns < 32) { seen[k][0] = v; seen[k][1] = t.id >> 3; ns++; rt_print("[EVMASK] "); rt_print_hex(v, 8); rt_print(" id "); rt_print_hex(t.id, 4); rt_print(" pc "); rt_print_hex(t.pc, 5); rt_print("\n"); } }
#endif
        break;
    case 2: t.event_stat &= ~v; break;
    case 7: t.dec_value = v; t.dec_start_tb = tb_now(); break;
    case 9: break;
    case 14: t.srr0 = v; break;
    case 16: t.mfc_lsa = v; break;
    case 17: t.mfc_eah = v; break;
    case 18: t.mfc_eal = v; break;
    case 19: t.mfc_size = v; break;
    case 20: t.mfc_tag = v; break;
    case 21: mfc_cmd(t, v & 0xFF); break;
    case 22: t.tag_mask = v; break;
    case 23: break;
    case 26: {   // MFC_WrListStallAck: resume the suspended list of this tag
        uint32_t tag = v & 31;
        if (t.stall[tag].active) { auto st = t.stall[tag]; dma_list(t, st.cmd, st.lsa, st.list, st.n, st.i, tag); }
        break; }
    case 28: t.out_mbox = v; t.out_mbox_valid = true; break;
    case 30:
        if (t.on_intr_mbox) t.on_intr_mbox(t, v);
        else { rt_print("[SPU] interrupt mailbox write "); rt_print_hex(v, 8); rt_print("\n"); }
        break;
    default:
        rt_print("[SPU] write of channel "); rt_print_dec(ch); rt_print(" = "); rt_print_hex(v, 8); rt_print("\n"); break;
    }
}
static void op_rdch(SPUThread& t, uint32_t w) { uint32_t v = rdch(t, RA(w)); SPUReg& d = R(RT(w)); d.w[0] = d.w[1] = d.w[2] = 0; d.w[3] = v; }
static void op_rchcnt(SPUThread& t, uint32_t w) { uint32_t v = rchcnt(t, RA(w)); SPUReg& d = R(RT(w)); d.w[0] = d.w[1] = d.w[2] = 0; d.w[3] = v; }
static void op_wrch(SPUThread& t, uint32_t w) { wrch(t, RA(w), pref(R(RT(w)))); }

// ================= decode tables
static void put(int bits, uint32_t opcode, SpuOp f) {
    int shift = 11 - bits;
    for (uint32_t i = 0; i < (1u << shift); i++) g_ops[(opcode << shift) | i] = f;
}
void spu_tables_init() {
    for (int i = 0; i < 2048; i++) g_ops[i] = op_illegal;
    put(4, 0x8, op_selb); put(4, 0xB, op_shufb); put(4, 0xC, op_mpya); put(4, 0xD, op_fnms); put(4, 0xE, op_fma); put(4, 0xF, op_fms);
    put(7, 0x21, op_ila); put(7, 0x08, op_hint); put(7, 0x09, op_hint);
    struct { uint32_t op; SpuOp f; } ri10[] = {
        {0x24, op_stqd}, {0x34, op_lqd}, {0x1C, op_ai}, {0x1D, op_ahi}, {0x0C, op_sfi}, {0x0D, op_sfhi}, {0x14, op_andi},
        {0x15, op_andhi}, {0x16, op_andbi}, {0x04, op_ori}, {0x05, op_orhi}, {0x06, op_orbi}, {0x44, op_xori}, {0x45, op_xorhi},
        {0x46, op_xorbi}, {0x7C, op_ceqi}, {0x7D, op_ceqhi}, {0x7E, op_ceqbi}, {0x4C, op_cgti}, {0x4D, op_cgthi}, {0x4E, op_cgtbi},
        {0x5C, op_clgti}, {0x5D, op_clgthi}, {0x5E, op_clgtbi}, {0x74, op_mpyi}, {0x75, op_mpyui}, {0x7F, op_heqi}, {0x4F, op_hgti},
        {0x5F, op_hlgti}};
    for (auto& e : ri10) put(8, e.op, e.f);
    struct { uint32_t op; SpuOp f; } ri16[] = {
        {0x064, op_br}, {0x060, op_bra}, {0x066, op_brsl}, {0x062, op_brasl}, {0x042, op_brnz}, {0x040, op_brz}, {0x046, op_brhnz},
        {0x044, op_brhz}, {0x081, op_il}, {0x083, op_ilh}, {0x082, op_ilhu}, {0x0C1, op_iohl}, {0x065, op_fsmbi}, {0x061, op_lqa},
        {0x067, op_lqr}, {0x041, op_stqa}, {0x047, op_stqr}};
    for (auto& e : ri16) put(9, e.op, e.f);
    put(10, 0x1D8, op_cflts); put(10, 0x1D9, op_cfltu); put(10, 0x1DA, op_csflt); put(10, 0x1DB, op_cuflt);
    struct { uint32_t op; SpuOp f; } rr[] = {
        {0x0C0, op_a}, {0x0C8, op_ah}, {0x040, op_sf}, {0x048, op_sfh}, {0x0C2, op_cg}, {0x042, op_bg}, {0x340, op_addx},
        {0x341, op_sfx}, {0x342, op_cgx}, {0x343, op_bgx}, {0x3C4, op_mpy}, {0x3CC, op_mpyu}, {0x3C5, op_mpyh}, {0x3C7, op_mpys},
        {0x3C6, op_mpyhh}, {0x346, op_mpyhha}, {0x3CE, op_mpyhhu}, {0x34E, op_mpyhhau}, {0x2A5, op_clz}, {0x2B4, op_cntb},
        {0x1B6, op_fsmb}, {0x1B5, op_fsmh}, {0x1B4, op_fsm}, {0x1B2, op_gbb}, {0x1B1, op_gbh}, {0x1B0, op_gb}, {0x0D3, op_avgb},
        {0x053, op_absdb}, {0x253, op_sumb}, {0x2B6, op_xsbh}, {0x2AE, op_xshw}, {0x2A6, op_xswd}, {0x0C1, op_and},
        {0x2C1, op_andc}, {0x041, op_or}, {0x2C9, op_orc}, {0x1F0, op_orx}, {0x241, op_xor}, {0x0C9, op_nand}, {0x049, op_nor},
        {0x249, op_eqv}, {0x05F, op_shlh}, {0x07F, op_shlhi}, {0x05B, op_shl}, {0x07B, op_shli}, {0x1DB, op_shlqbi},
        {0x1FB, op_shlqbii}, {0x1DF, op_shlqby}, {0x1FF, op_shlqbyi}, {0x1CF, op_shlqbybi}, {0x05C, op_roth}, {0x07C, op_rothi},
        {0x058, op_rot}, {0x078, op_roti}, {0x1DC, op_rotqby}, {0x1FC, op_rotqbyi}, {0x1CC, op_rotqbybi}, {0x1D8, op_rotqbi},
        {0x1F8, op_rotqbii}, {0x05D, op_rothm}, {0x07D, op_rothmi}, {0x059, op_rotm}, {0x079, op_rotmi}, {0x1DD, op_rotqmby},
        {0x1FD, op_rotqmbyi}, {0x1CD, op_rotqmbybi}, {0x1D9, op_rotqmbi}, {0x1F9, op_rotqmbii}, {0x05E, op_rotmah},
        {0x07E, op_rotmahi}, {0x05A, op_rotma}, {0x07A, op_rotmai}, {0x3D8, op_heq}, {0x258, op_hgt}, {0x2D8, op_hlgt},
        {0x3D0, op_ceqb}, {0x3C8, op_ceqh}, {0x3C0, op_ceq}, {0x250, op_cgtb}, {0x248, op_cgth}, {0x240, op_cgt},
        {0x2D0, op_clgtb}, {0x2C8, op_clgth}, {0x2C0, op_clgt}, {0x1A8, op_bi}, {0x1AA, op_iret}, {0x1AB, op_bisled},
        {0x1A9, op_bisl}, {0x128, op_biz}, {0x129, op_binz}, {0x12A, op_bihz}, {0x12B, op_bihnz}, {0x1AC, op_hint},
        {0x1C4, op_lqx}, {0x144, op_stqx}, {0x1F4, op_cbd}, {0x1D4, op_cbx}, {0x1F5, op_chd}, {0x1D5, op_chx}, {0x1F6, op_cwd},
        {0x1D6, op_cwx}, {0x1F7, op_cdd}, {0x1D7, op_cdx}, {0x2C4, op_fa}, {0x2CC, op_dfa}, {0x2C5, op_fs}, {0x2CD, op_dfs},
        {0x2C6, op_fm}, {0x2CE, op_dfm}, {0x35C, op_dfma}, {0x35E, op_dfnms}, {0x35D, op_dfms}, {0x35F, op_dfnma},
        {0x1B8, op_frest}, {0x1B9, op_frsqest}, {0x3D4, op_fi}, {0x3B9, op_frds}, {0x3B8, op_fesd}, {0x3C3, op_dfceq},
        {0x3CB, op_dfcmeq}, {0x2C3, op_dfcgt}, {0x2CB, op_dfcmgt}, {0x3BF, op_dftsv}, {0x3C2, op_fceq}, {0x3CA, op_fcmeq},
        {0x2C2, op_fcgt}, {0x2CA, op_fcmgt}, {0x3BA, op_nop}, {0x398, op_fscrrd}, {0x000, op_stop}, {0x140, op_stopd},
        {0x001, op_nop}, {0x201, op_nop}, {0x002, op_nop}, {0x003, op_nop}, {0x00C, op_mfspr}, {0x10C, op_nop},
        {0x00D, op_rdch}, {0x00F, op_rchcnt}, {0x10D, op_wrch}};
    for (auto& e : rr) put(11, e.op, e.f);
}

static volatile uint32_t g_code_epoch;   // 0 is never handed out: a fresh cache entry is invalid
static uint32_t g_blk_back = 40;   // how many 16-byte pieces before a write a block that reaches into it can start (set from the longest block)
void spu_code_written(SPUThread& t, uint32_t a, uint32_t size) { SSTAT(5, 1);
    uint32_t i = (a & 0x3FFFF) >> 4, e = i + ((a & 15) + size + 15) / 16, from = ~0u; if (e > 16384) e = 16384;
    for (; i < e; i++) if (t.code_map[i]) {
        if (from == ~0u) { SSTAT(3, 1); from = i > g_blk_back ? i - g_blk_back : 0; for (; from < i; from++) for (int k = 0; k < 4; k++) t.bcache[from * 4 + k].epoch = 0; }
        t.code_map[i] = 0; for (int k = 0; k < 4; k++) t.bcache[i * 4 + k].epoch = 0; }
}
void spu_code_store(SPUThread& t, uint32_t a, __m128i v) {   // SPU stores rewrite 16 bytes even for one word: data right behind code must not drop it
    uint32_t same = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(v, _mm_load_si128((const __m128i*)(t.ls + a)))));
    if (t.code_map[a >> 4] & ~same) spu_code_written(t, a, 16); else SSTAT(5, 1);
}
void spu_code_dirty(SPUThread& t) {
    if (t.code_map) __builtin_memset(t.code_map, 0, 16384);
    t.code_epoch = __atomic_add_fetch(&g_code_epoch, 1, __ATOMIC_RELAXED); t.code_lo = ~0u; t.code_hi = 0;
}
void spu_init_thread(SPUThread& t) {
    uint8_t* ls = t.ls; SpuBlockCache* bc = t.bcache; uint8_t* cm = t.code_map;
    __builtin_memset(&t, 0, sizeof(t));
    t.ls = ls; t.bcache = bc; t.code_map = cm; SSTAT(4, 1);
    spu_code_dirty(t);
}

// ---- recompiled blocks (tools/spugen.py): looked up by pc, verified against the local store before use
extern "C" { extern const SpuBlockDef* const g_spu_block_tables[]; extern const uint32_t g_spu_block_counts[]; extern const uint32_t g_spu_table_count; }
struct SpuBlk { const SpuBlockDef* def; SpuBlk* next; };
static SpuBlk* g_blk[65536];
static SpuBlk* g_blk_last[65536];   // last variant that matched at this pc: job binaries share addresses, so chains get long
static int g_spu_mode = -1;   // bit0: use recompiled blocks, bit1: record missing blocks (--spurec)
static uint8_t* g_rec; static uint32_t g_rec_n, g_rec_cap; static uint8_t g_rec_lock; static uint64_t* g_rec_set;
static bool cl_has(const char* k) {
    for (const char* p = rt_cmdline(); *p; p++) { int i = 0; while (k[i] && p[i] == k[i]) i++; if (!k[i]) return true; }
    return false;
}
// The blocks exist twice: for every x64 processor with AVX2, and for AVX-512 with VBMI (Zen 4 and newer, Ice Lake and newer), where the SPU's byte shuffle
// is one instruction and the 32 registers hold more of the SPU's 128. --spuavx512=0 = never use the second set.
extern "C" { extern const SpuBlockDef* const g_spu4_block_tables[]; extern const uint32_t g_spu4_block_counts[]; extern const uint32_t g_spu4_table_count; }
static bool cpu_avx512() {
    uint32_t a, b, c, d; __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0)); if (a < 7) return false;
    __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0)); if (!(c >> 27 & 1)) return false;
    uint32_t x, y; __asm__("xgetbv" : "=a"(x), "=d"(y) : "c"(0)); if ((x & 0xE6) != 0xE6) return false;   // Windows saves the registers
    __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7), "c"(0)); const uint32_t need = 1u << 16 | 1u << 17 | 1u << 28 | 1u << 30 | 1u << 31; return (b & need) == need && (c & 2);   // F DQ CD BW VL, VBMI
}
static void spu_blocks_init() {
    static uint8_t lock; spin_lock(&lock);
    if (g_spu_mode < 0) {
        uint32_t total = 0, k = 0; const bool v4 = !cl_has("--spuavx512=0") && cpu_avx512(); const SpuBlockDef* const* g_spu_block_tables = v4 ? g_spu4_block_tables : ::g_spu_block_tables;
        const uint32_t* g_spu_block_counts = v4 ? g_spu4_block_counts : ::g_spu_block_counts; rt_print(v4 ? "[SPU] AVX-512 blocks\n" : "[SPU] AVX2 blocks\n");
        for (uint32_t i = 0; i < g_spu_table_count; i++) total += g_spu_block_counts[i];
        if (total) {
            SpuBlk* nodes = (SpuBlk*)VirtualAlloc(nullptr, total * sizeof(SpuBlk), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            for (uint32_t i = 0; i < g_spu_table_count; i++) for (uint32_t j = 0; j < g_spu_block_counts[i]; j++) {
                const SpuBlockDef* d = &g_spu_block_tables[i][j];
                if (d->len / 4 + 2 > g_blk_back) g_blk_back = d->len / 4 + 2;
                nodes[k] = {d, g_blk[d->pc >> 2]}; g_blk[d->pc >> 2] = &nodes[k]; k++; }
        }
        int mode = cl_has("--spuinterp") ? 0 : 1;
        if (cl_has("--spurec")) { mode |= 2; g_rec_cap = 256u << 20;
            g_rec = (uint8_t*)VirtualAlloc(nullptr, g_rec_cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            g_rec_set = (uint64_t*)VirtualAlloc(nullptr, 8u << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }
        rt_print("[SPU] recompiled blocks: "); rt_print_dec(total); rt_print("\n");
        g_spu_mode = mode;
    }
    spin_unlock(&lock);
}
static bool spu_terminator(SpuOp f) {
    return f == op_br || f == op_bra || f == op_brsl || f == op_brasl || f == op_bi || f == op_bisl || f == op_bisled || f == op_iret
        || f == op_stop || f == op_stopd || f == op_rdch || f == op_wrch || f == op_rchcnt;
}
static void __attribute__((noinline)) spu_record(SPUThread& t, uint32_t pc) {
    uint32_t n = 0; uint64_t h = 1469598103934665603ull ^ pc;
    while (n < 160 && pc + n * 4 < 0x40000) {
        uint32_t raw = *(uint32_t*)(t.ls + pc + n * 4); SpuOp f = g_ops[__builtin_bswap32(raw) >> 21];
        if (f == op_illegal) break;
        h = (h ^ raw) * 1099511628211ull; n++;
        if (spu_terminator(f)) break;
    }
    if (!n) return;
    spin_lock(&g_rec_lock);
    uint32_t s = (uint32_t)(h >> 44);
    while (g_rec_set[s] && g_rec_set[s] != h) s = (s + 1) & 0xFFFFF;
    if (!g_rec_set[s] && g_rec_n + 8 + n * 4 < g_rec_cap) {
        g_rec_set[s] = h;
        *(uint32_t*)(g_rec + g_rec_n) = pc; *(uint32_t*)(g_rec + g_rec_n + 4) = n;
        __builtin_memcpy(g_rec + g_rec_n + 8, t.ls + pc, n * 4); g_rec_n += 8 + n * 4;
    }
    spin_unlock(&g_rec_lock);
}
extern "C" void spu_record_write() {
    if (g_spu_mode < 0 || !(g_spu_mode & 2)) return;
    HANDLE f = CreateFileA("spublocks.bin", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD w; WriteFile(f, g_rec, g_rec_n, &w, nullptr); CloseHandle(f);
    rt_print("[SPU] wrote spublocks.bin, "); rt_print_dec(g_rec_n); rt_print(" bytes\n");
}
static inline bool code_matches(const uint8_t* ls, const uint32_t* code, uint32_t n) {
    uint32_t i = 0;
    for (; i + 8 <= n; i += 8) {
        __m256i x = _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(ls + 4 * i)), _mm256_loadu_si256((const __m256i*)(code + i)));
        if (!_mm256_testz_si256(x, x)) return false; }
    for (; i < n; i++) if (((const uint32_t*)ls)[i] != code[i]) return false;
    return true;
}

// SPU single precision has no denormals (inputs and results are flushed to zero). x86 keeps them and takes a ~100x slow path,
// which starves the audio job chain when a filter's state decays towards zero.
struct SpuFtz { unsigned old; SpuFtz() : old(_mm_getcsr()) { _mm_setcsr(old | 0x8040); } ~SpuFtz() { _mm_setcsr(old); } };
#ifdef SPU_EDGE
struct SpuEdge { const SpuBlockDef *a, *b; uint64_t n; }; static SpuEdge* g_edge[1024]; static const SpuBlockDef* g_eprev[1024];   // one table per worker: a shared one stops the game
void spu_edge(SPUThread& t, const SpuBlockDef* d) {
    const uint32_t M = 65535; static volatile uint32_t done; uint32_t st = g_dbg.knob[15], id = t.id & 1023; const SpuBlockDef*& p = g_eprev[id]; const SpuBlockDef* a = p; p = d; if (st == 0 || t.id < 0x100) return;
    if (st == 2) { if (done || __atomic_exchange_n(&done, 1, __ATOMIC_SEQ_CST)) return; HANDLE f = CreateFileA("spuedge.bin", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); DWORD w; static uint32_t r[65536][6];
        for (uint32_t k = 0; k < 1024; k++) if (SpuEdge* e = g_edge[k]) { uint32_t n = 0; for (uint32_t i = 0; i <= M; i++) if (e[i].n) { uint32_t* q = r[n++]; q[0] = e[i].a ? e[i].a->pc : 0; q[1] = e[i].a ? e[i].a->len : 0; q[2] = e[i].b->pc; q[3] = e[i].b->len; q[4] = (uint32_t)e[i].n; q[5] = k; } WriteFile(f, r, n * 24, &w, nullptr); }
        CloseHandle(f); rt_print("[EDGE] written\n"); return; }
    SpuEdge*& T = g_edge[id]; if (!T) T = (SpuEdge*)VirtualAlloc(nullptr, sizeof(SpuEdge) * (M + 1), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t h = (uint32_t)(((uint64_t)a * 0x9E3779B97F4A7C15ull ^ (uint64_t)d * 0xC2B2AE3D27D4EB4Full) >> 48);
    for (int k = 0; k < 256; k++, h = (h + 1) & M) { SpuEdge& e = T[h]; if (e.a == a && e.b == d) { e.n++; return; } if (!e.b) { e.a = a; e.b = d; e.n = 1; return; } }
}
#endif
uint32_t spu_run(SPUThread& t) {
    SpuFtz ftz;
    if (g_spu_mode < 0) spu_blocks_init();
    if (!t.bcache) { t.bcache = (SpuBlockCache*)VirtualAlloc(nullptr, (sizeof(SpuBlockCache) << 16) + 16384, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); t.code_map = (uint8_t*)(t.bcache + 65536); }
    if (!t.code_epoch) spu_code_dirty(t);
    const int mode = g_spu_mode;
    t.stop_request = false; t.noloop = g_dbg.knob[7];
    bool head = true;   // at the start of a basic block
    uint32_t run = 0;   // instructions interpreted since the last block head
    while (!t.stop_request) {
        uint32_t pc = t.pc & 0x3FFFC;
        if (run == 160) head = true;   // recorded blocks are capped at 160: long straight-line code continues in the next one
        if (head && mode) {
            run = 0;
            const SpuBlockDef* def = nullptr;
            if (mode & 1) {
                SpuBlockCache& bc = t.bcache[pc >> 2];
                if (bc.epoch == t.code_epoch) def = bc.def;   // checked earlier in this epoch: the code there is unchanged
                else {
                    SpuBlk* e = __atomic_load_n(&g_blk_last[pc >> 2], __ATOMIC_RELAXED);
                    if (!(e && code_matches(t.ls + pc, e->def->code, e->def->len))) {
                        for (e = g_blk[pc >> 2]; e; e = e->next) if (code_matches(t.ls + pc, e->def->code, e->def->len)) {
                            __atomic_store_n(&g_blk_last[pc >> 2], e, __ATOMIC_RELAXED); break; }
                    }
                    if (e) {
                        SSTAT(1, 1); SSTAT(2, e->def->len); def = e->def; bc.def = def; bc.epoch = t.code_epoch;
                        for (uint32_t q = pc >> 2; q < (pc >> 2) + def->len; q++) t.code_map[q >> 2] |= (uint8_t)(1u << (q & 3));
                        if (pc < t.code_lo) t.code_lo = pc;
                        if (pc + 4 * def->len > t.code_hi) t.code_hi = pc + 4 * def->len;
                    }
                }
            }
            if (def) { SSTAT(0, 1);
#ifdef SPU_EDGE   // DBG=-DSPU_EDGE: which block follows which, written to spuedge.bin after `knob 15 1` (from pc, from def, to def, count, instructions)
                extern void spu_edge(SPUThread& t, const SpuBlockDef* d); spu_edge(t, def);
#endif
#ifdef SPU_STAT
                if (g_ss[0] >= 100000000u) { static uint8_t lk; if (!__atomic_exchange_n(&lk, 1, __ATOMIC_ACQUIRE)) { if (g_ss[0] >= 100000000u) ss_print(); __atomic_store_n(&lk, 0, __ATOMIC_RELEASE); } }
#endif
                t.insn_count += def->fn(t);
                if (t.ie && t.event_mask && (t.event_mask == 2 ? t.event_stat & 2 : pending_events(t))) { t.srr0 = t.pc; t.ie = false; t.pc = 0; }   // 2 = DMA list stalled, set by our own dma_list: the only one the jobs use
                continue;
            }
            if (mode & 2) spu_record(t, pc);
        }
        uint32_t w = __builtin_bswap32(*(uint32_t*)(t.ls + pc));
        t.pc = pc; t.npc = pc + 4;
        SpuOp f = g_ops[w >> 21];
        f(t, w);
        head = t.npc != pc + 4 || spu_terminator(f);
        t.pc = t.npc & 0x3FFFC;
        t.insn_count++; run++;
        if (t.ie && t.event_mask && pending_events(t)) { t.srr0 = t.pc; t.ie = false; t.pc = 0; head = true; }   // SPU interrupt
    }
    return t.stop_code;
}
