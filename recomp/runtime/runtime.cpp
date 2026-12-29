// Core runtime: guest memory, ELF loading, indirect-call dispatch, fault hooks.
#include "ppu.h"
#include "win_min.h"
#include "runtime.h"
#include "debug.h"
extern GtDbg g_dbg; extern uint32_t* volatile g_hits;
#include "hle.h"

uint8_t* g_mem = nullptr; bool g_mem_watched = false;
extern "C" { bool g_rt_quiet = false; }   // --play: no console logging except [FPS] and crashes
static const uint64_t GUEST_SIZE = 0x100000000ull;
void (*g_abort_hook)(int code, uint32_t addr) = nullptr;

DWORD g_sandbox_thread = 0;  // when set, faults on this thread end the thread instead of the process

// Debug write watch on one guest word (rt_watch): the page is made read-only, writes to the word are
// reported with the host RIP (resolve with build/gt5p.map), other writes are single-stepped through.
extern "C" char __ImageBase;
static uint32_t g_watch_ea; static volatile DWORD g_watch_step_thread;
static uint8_t* watch_page() { return g_mem + (g_watch_ea & ~0xFFFu); }
void rt_watch(uint32_t ea) {
    g_watch_ea = ea; DWORD old; VirtualAlloc(g_mem + (ea & ~0xFFFFu), 0x10000, MEM_COMMIT, PAGE_READWRITE);
    VirtualProtect(watch_page(), 0x1000, 0x02 /*PAGE_READONLY*/, &old);
}
static uint32_t g_wr_lo, g_wr_hi; static volatile int g_wr_reports = 0;
void rt_watch_range(uint32_t ea, uint32_t size) {
    VirtualAlloc(g_mem + (ea & ~0xFFFFu), ((size + (ea & 0xFFFF) + 0xFFFF) & ~0xFFFFu), MEM_COMMIT, PAGE_READWRITE);
    g_wr_lo = ea; g_wr_hi = ea + size; DWORD old; VirtualProtect(g_mem + ea, size, 0x02, &old);
}
extern "C" __declspec(dllimport) int __stdcall GetModuleHandleExA(unsigned long, const char*, void**); extern "C" __declspec(dllimport) DWORD __stdcall GetModuleFileNameA(void*, char*, DWORD);
static int crash_where(const char* what, uint64_t a) {
    void* m = nullptr; if (a < 0x10000 || !GetModuleHandleExA(6, (const char*)a, &m) || m == (void*)&__ImageBase) return 0;
    char f[260]; unsigned long n = GetModuleFileNameA(m, f, 259); f[n] = 0; while (n && f[n - 1] != '\\') n--;
    rt_print(what); rt_print(f + n); rt_print(" +"); rt_print_hex(a - (uint64_t)m, 8); rt_print("\n"); return 1;
}
static long WINAPI guest_fault_handler(EXCEPTION_POINTERS* ep) {
    if (g_wr_hi && ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->ExceptionInformation[0] == 1) {
        uint8_t* p = (uint8_t*)ep->ExceptionRecord->ExceptionInformation[1];
        if (p >= g_mem + g_wr_lo && p < g_mem + g_wr_hi) {
            uint8_t* cx = (uint8_t*)ep->ContextRecord;
            if (g_wr_reports < 6) { g_wr_reports++; rt_print("[WRITE] "); rt_print_hex((uint32_t)(p - g_mem), 8); rt_print(" rip "); rt_print_hex(*(uint64_t*)(cx + 0xF8) - (uint64_t)&__ImageBase + 0x140000000ull, 12); rt_print(" thread "); rt_print_hex(GetCurrentThreadId(), 4);
                uint64_t rsp = *(uint64_t*)(cx + 0x98); rt_print(" stack"); for (int i = 0; i < 40; i++) { uint64_t v = ((uint64_t*)rsp)[i]; uint64_t r = v - (uint64_t)&__ImageBase; if (r < 0x10000000ull) { rt_print(" "); rt_print_hex(r + 0x140000000ull, 9); } } rt_print("\n"); }
            DWORD old; VirtualProtect((void*)((uintptr_t)p & ~(uintptr_t)0xFFF), 0x1000, PAGE_READWRITE, &old); return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    // Commit guest pages lazily: the whole 4 GiB is reserved, pages appear on first touch.
    EXCEPTION_RECORD* er = ep->ExceptionRecord;
    uint8_t* ctx = (uint8_t*)ep->ContextRecord;
    if (g_watch_ea && er->ExceptionCode == 0x80000004u && g_watch_step_thread == GetCurrentThreadId()) {
        DWORD old; VirtualProtect(watch_page(), 0x1000, 0x02, &old); g_watch_step_thread = 0;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (g_watch_ea && er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->ExceptionInformation[0] == 1) {
        uint8_t* p = (uint8_t*)er->ExceptionInformation[1];
        if (p >= watch_page() && p < watch_page() + 0x1000) {
            if (p >= g_mem + g_watch_ea - 7 && p < g_mem + g_watch_ea + 4) {
                rt_print("[WATCH] write to "); rt_print_hex((uint32_t)(p - g_mem), 8); rt_print(" rip ");
                rt_print_hex(*(uint64_t*)(ctx + 0xF8) - (uint64_t)&__ImageBase + 0x140000000ull, 12); rt_print(" thread "); rt_print_hex(GetCurrentThreadId(), 4);
                uint64_t rsp = *(uint64_t*)(ctx + 0x98);
                rt_print(" stack"); for (int i = 0; i < 160; i++) { uint64_t v = ((uint64_t*)rsp)[i];
                    uint64_t r = v - (uint64_t)&__ImageBase; if (r < 0x10000000ull) { rt_print(" "); rt_print_hex(r + 0x140000000ull, 9); } }
                rt_print("\n");
            }
            DWORD old; VirtualProtect(watch_page(), 0x1000, PAGE_READWRITE, &old);
            g_watch_step_thread = GetCurrentThreadId();
            *(DWORD*)(ctx + 0x44) |= 0x100;   // EFlags.TF
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2) {
        uint8_t* p = (uint8_t*)er->ExceptionInformation[1];
        if (p >= g_mem && p < g_mem + GUEST_SIZE) {
            uintptr_t page = (uintptr_t)p & ~(uintptr_t)0xFFFF;
            if (VirtualAlloc((void*)page, 0x10000, MEM_COMMIT, PAGE_READWRITE)) return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    if (g_sandbox_thread && GetCurrentThreadId() == g_sandbox_thread) ExitThread(200);
    if ((er->ExceptionCode & 0xF0000000u) == 0xC0000000u) {
        g_rt_quiet = false; rt_print("[CRASH] code "); rt_print_hex(er->ExceptionCode, 8); rt_print(" rip ");
        rt_print_hex(*(uint64_t*)(ctx + 0xF8) - (uint64_t)&__ImageBase + 0x140000000ull, 9);
        if (er->NumberParameters >= 2) { rt_print(" addr "); rt_print_hex(er->ExceptionInformation[1] - (uint64_t)g_mem, 9); }
        rt_print(" thread "); rt_print_hex(GetCurrentThreadId(), 4);
        uint64_t rsp = *(uint64_t*)(ctx + 0x98);
        rt_print(" stack"); for (int i = 0; i < 64; i++) { uint64_t v = ((uint64_t*)rsp)[i];
            uint64_t r = v - (uint64_t)&__ImageBase; if (r < 0x10000000ull && r > 0x1000) { rt_print(" "); rt_print_hex(r + 0x140000000ull, 9); } }
        rt_print("\n");
        crash_where("[CRASH] in ", *(uint64_t*)(ctx + 0xF8));   // a crash in the renderer, the driver or Windows: which file and where (llvm-addr2line on a SYM=1 build)
        for (int i = 0, n = 0; i < 400 && n < 24; i++) n += crash_where("[CRASH]   ", ((uint64_t*)rsp)[i]);
        ExitProcess(7);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

bool rt_init_memory() {
    g_mem = (uint8_t*)VirtualAlloc(nullptr, GUEST_SIZE, MEM_RESERVE | 0x00200000 /* MEM_WRITE_WATCH, for meshcache.inc */, PAGE_READWRITE); g_mem_watched = g_mem != nullptr;
    if (!g_mem) g_mem = (uint8_t*)VirtualAlloc(nullptr, GUEST_SIZE, MEM_RESERVE, PAGE_READWRITE);
    if (!g_mem) return false;
    AddVectoredExceptionHandler(1, guest_fault_handler);
    return true;
}

// ---- console
void rt_print(const char* s) {
    if (g_rt_quiet && !(s[0] == '[' && (s[1] == 'F' || s[1] == 'C') && (s[2] == 'P' || s[2] == 'R'))) return;
    DWORD n = 0, len = 0; while (s[len]) len++;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), s, len, &n, nullptr);
}
void rt_print_hex(uint64_t v, int digits) {
    char b[20]; for (int i = digits - 1; i >= 0; i--) { b[i] = "0123456789ABCDEF"[v & 15]; v >>= 4; } b[digits] = 0; rt_print(b);
}
void rt_print_dec(uint64_t v) {
    char b[24]; int i = 23; b[i] = 0; do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v); rt_print(b + i);
}

// ---- files
uint8_t* rt_read_file(const char* path, uint32_t* size) {
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    DWORD sz = GetFileSize(h, nullptr);
    uint8_t* buf = (uint8_t*)VirtualAlloc(nullptr, sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    DWORD got = 0, total = 0;
    while (total < sz && ReadFile(h, buf + total, sz - total, &got, nullptr) && got) total += got;
    CloseHandle(h); *size = total; return buf;
}

// ---- ELF loading: copy PT_LOAD file images to their guest addresses
static uint64_t be64(const uint8_t* p) { uint64_t v; __builtin_memcpy(&v, p, 8); return __builtin_bswap64(v); }
static uint32_t be32(const uint8_t* p) { uint32_t v; __builtin_memcpy(&v, p, 4); return __builtin_bswap32(v); }
static uint16_t be16(const uint8_t* p) { uint16_t v; __builtin_memcpy(&v, p, 2); return __builtin_bswap16(v); }

static const uint8_t* g_elf = nullptr;
uint32_t g_tls_vaddr, g_tls_fsize, g_tls_vsize;
bool rt_load_elf(const uint8_t* elf, uint32_t size) {
    if (size < 64 || be32(elf) != 0x7F454C46) return false;
    g_elf = elf;
    uint64_t phoff = be64(elf + 32); uint16_t phnum = be16(elf + 56);
    for (int i = 0; i < phnum; i++) {
        const uint8_t* ph = elf + phoff + i * 56;
        if (be32(ph) == 7) { g_tls_vaddr = (uint32_t)be64(ph + 16); g_tls_fsize = (uint32_t)be64(ph + 32); g_tls_vsize = (uint32_t)be64(ph + 40); }
        if (be32(ph) != 1) continue;
        uint64_t off = be64(ph + 8), va = be64(ph + 16), fsz = be64(ph + 32), msz = be64(ph + 40);
        if (!msz) continue;
        VirtualAlloc(g_mem + (va & ~0xFFFFull), ((va & 0xFFFF) + msz + 0xFFFF) & ~0xFFFFull, MEM_COMMIT, PAGE_READWRITE);
        __builtin_memcpy(g_mem + va, elf + off, fsz);
        __builtin_memset(g_mem + va + fsz, 0, msz - fsz);
    }
    return true;
}
// Restore writable data segment (used between isolated test runs)
void rt_reload_data() {
    uint64_t phoff = be64(g_elf + 32); uint16_t phnum = be16(g_elf + 56);
    for (int i = 0; i < phnum; i++) {
        const uint8_t* ph = g_elf + phoff + i * 56;
        if (be32(ph) != 1 || !(be32(ph + 4) & 2)) continue;
        uint64_t off = be64(ph + 8), va = be64(ph + 16), fsz = be64(ph + 32), msz = be64(ph + 40);
        if (!msz) continue;
        __builtin_memcpy(g_mem + va, g_elf + off, fsz);
        __builtin_memset(g_mem + va + fsz, 0, msz - fsz);
    }
}

// ---- dispatch
PPUFunc rt_lookup(uint32_t addr) {
    size_t lo = 0, hi = g_ppu_func_count;
    while (lo < hi) { size_t mid = (lo + hi) / 2; if (g_ppu_funcs[mid].addr < addr) lo = mid + 1; else hi = mid; }
    return (lo < g_ppu_func_count && g_ppu_funcs[lo].addr == addr) ? g_ppu_funcs[lo].fn : nullptr;
}

// ---- thread registry
struct RtThread { PPUContext* c; void* h; const char* what; uint32_t lr; uint64_t since; };
static RtThread g_rtt[128]; static volatile uint32_t g_rtt_n;
void rt_thread_register(PPUContext* c, void* h) {
    uint32_t i = __atomic_fetch_add(&g_rtt_n, 1, __ATOMIC_SEQ_CST);
    if (i < 128) { g_rtt[i].h = h; g_rtt[i].c = c; }
}
// Called on the way in and out of every system call: the thread's slot is remembered, not searched for (searching cost half of the main thread, NOTES by).
void rt_thread_note(PPUContext* c, const char* what, uint32_t lr) {
    static struct { PPUContext* c; uint32_t i; } cache[512];
    uint32_t h = (uint32_t)(((uintptr_t)c >> 4) * 2654435761u >> 23) & 511, i = cache[h].i;
    if (__builtin_expect(cache[h].c != c || (i < 128 && g_rtt[i].c != c), 0)) {
        for (i = 0; i < g_rtt_n && i < 128 && g_rtt[i].c != c; i++) {}
        if (i >= g_rtt_n) i = 128;
        cache[h].i = i; cache[h].c = c; }
    if (i < 128) { g_rtt[i].what = what; g_rtt[i].lr = lr; if (what) g_rtt[i].since = GetTickCount64(); }
}
void rt_dump_threads() {
    rt_print("[THREADS]\n");
    alignas(16) static uint8_t ctx[1232];
    for (uint32_t i = 0; i < g_rtt_n && i < 128; i++) {
        RtThread& t = g_rtt[i];
        rt_print("  tid "); rt_print_hex(t.c->thread_id, 8);
        const char* what = *(const char* volatile*)&t.what; uint32_t wlr = t.lr; uint64_t since = t.since;
        if (what) { rt_print(" in "); rt_print(what); rt_print(" lr "); rt_print_hex(wlr, 8);
                    rt_print(" for "); rt_print_dec((uint32_t)(GetTickCount64() - since)); rt_print(" ms"); }
        {   // guest back chain: [sp] = caller sp, [sp+16] = saved lr
            rt_print(" r26-31"); for (int k = 26; k < 32; k++) { rt_print(" "); rt_print_hex((uint32_t)t.c->r[k], 8); }
            rt_print(" guest");
            uint32_t sp = (uint32_t)t.c->r[1];
            for (int k = 0; k < 12 && sp && sp < 0xF0000000u; k++) {
                uint32_t nsp = (uint32_t)ld64(g_mem, sp); if (!nsp || nsp <= sp) break;
                rt_print(" "); rt_print_hex((uint32_t)ld64(g_mem, nsp + 16), 8); sp = nsp;
            }
        }
        if (SuspendThread(t.h) != 0xFFFFFFFFu) {
            __builtin_memset(ctx, 0, sizeof ctx); *(uint32_t*)(ctx + 0x30) = 0x10000B;
            if (GetThreadContext(t.h, ctx)) {
                uint64_t rip = *(uint64_t*)(ctx + 0xF8), rsp = *(uint64_t*)(ctx + 0x98);
                rt_print(" rip "); rt_print_hex(rip - (uint64_t)&__ImageBase + 0x140000000ull, 9); rt_print(" stack");
                int n = 0;
                for (int k = 0; k < 96 && n < 14 && ((rsp + 8 * k + 8) & 0xFFF) != 0; k++) { uint64_t v = ((uint64_t*)rsp)[k], r = v - (uint64_t)&__ImageBase;
                    if (r < 0x10000000ull && r > 0x1000) { rt_print(" "); rt_print_hex(r + 0x140000000ull, 9); n++; } }
            }
        }
        rt_print("\n");
    }
}
// ---- guest setjmp/longjmp: a host __builtin_setjmp buffer per guest jmp_buf
struct HostJmp { uint32_t key; alignas(16) void* buf[32]; };
static HostJmp g_jmps[1024]; static volatile uint8_t g_jmp_lock;
void** ppu_host_jmpbuf(uint32_t jb, bool create) {
    while (__atomic_exchange_n(&g_jmp_lock, 1, __ATOMIC_ACQUIRE)) {}
    uint32_t h = (jb >> 4) * 2654435761u >> 22, free_slot = 0xFFFFFFFF;
    void** r = nullptr;
    for (uint32_t i = 0; i < 1024; i++) {
        HostJmp& e = g_jmps[(h + i) & 1023];
        if (e.key == jb) { r = e.buf; break; }
        if (!e.key) { if (free_slot == 0xFFFFFFFF) free_slot = (h + i) & 1023; break; }
    }
    if (!r && create && free_slot != 0xFFFFFFFF) { g_jmps[free_slot].key = jb; r = g_jmps[free_slot].buf; }
    __atomic_store_n(&g_jmp_lock, 0, __ATOMIC_RELEASE);
    return r;
}
void ppu_longjmp_host(uint32_t jb) {
    void** b = ppu_host_jmpbuf(jb, false);
    if (!b) { rt_print("longjmp to unknown jmp_buf "); rt_print_hex(jb, 8); rt_print("\n"); ExitProcess(6); }
    host_longjmp(b, 1);
}
// Windows x64 setjmp/longjmp over all callee-saved state: rbx rbp rdi rsi r12-r15, rsp, rip, xmm6-15.
extern "C" __attribute__((naked, returns_twice)) int host_setjmp(void** buf) {
    __asm__ volatile(
        "movq %rbx, 0(%rcx)\n movq %rbp, 8(%rcx)\n movq %rdi, 16(%rcx)\n movq %rsi, 24(%rcx)\n"
        "movq %r12, 32(%rcx)\n movq %r13, 40(%rcx)\n movq %r14, 48(%rcx)\n movq %r15, 56(%rcx)\n"
        "leaq 8(%rsp), %rdx\n movq %rdx, 64(%rcx)\n movq (%rsp), %rdx\n movq %rdx, 72(%rcx)\n"
        "movdqu %xmm6, 80(%rcx)\n movdqu %xmm7, 96(%rcx)\n movdqu %xmm8, 112(%rcx)\n movdqu %xmm9, 128(%rcx)\n"
        "movdqu %xmm10, 144(%rcx)\n movdqu %xmm11, 160(%rcx)\n movdqu %xmm12, 176(%rcx)\n movdqu %xmm13, 192(%rcx)\n"
        "movdqu %xmm14, 208(%rcx)\n movdqu %xmm15, 224(%rcx)\n"
        "xorl %eax, %eax\n ret\n");
}
extern "C" __attribute__((naked, noreturn)) void host_longjmp(void** buf, int val) {
    __asm__ volatile(
        "movq 0(%rcx), %rbx\n movq 8(%rcx), %rbp\n movq 16(%rcx), %rdi\n movq 24(%rcx), %rsi\n"
        "movq 32(%rcx), %r12\n movq 40(%rcx), %r13\n movq 48(%rcx), %r14\n movq 56(%rcx), %r15\n"
        "movdqu 80(%rcx), %xmm6\n movdqu 96(%rcx), %xmm7\n movdqu 112(%rcx), %xmm8\n movdqu 128(%rcx), %xmm9\n"
        "movdqu 144(%rcx), %xmm10\n movdqu 160(%rcx), %xmm11\n movdqu 176(%rcx), %xmm12\n movdqu 192(%rcx), %xmm13\n"
        "movdqu 208(%rcx), %xmm14\n movdqu 224(%rcx), %xmm15\n"
        "movq 64(%rcx), %rsp\n movl %edx, %eax\n jmpq *72(%rcx)\n");
}
void rt_dump(const char* path, uint32_t ea, uint32_t size) {
    HANDLE h = CreateFileA(path, 0x40000000 /*GENERIC_WRITE*/, 0, nullptr, 2 /*CREATE_ALWAYS*/, 0x80, nullptr);
    if (h == (HANDLE)(intptr_t)-1) return;
    for (uint32_t o = 0; o < size; o += 0x1000) (void)*(volatile uint8_t*)(g_mem + ea + o);   // commit lazily mapped pages
    DWORD n; WriteFile(h, g_mem + ea, size, &n, nullptr); CloseHandle(h);
}
#include "v3map.h"
#include "script.inc"
// Functions already found, by address: the search through the 40,000 functions of the game took 3 % of the main thread. Filled as the calls come (a pointer is written in one go,
// two threads can only write the same one), so only the pages of functions that are really called take memory.
static PPUFunc* g_fast_fn; static const uint32_t FAST_LO = 0x10000, FAST_N = (0x00F40000u - FAST_LO) >> 2;
#include "mypage.inc"
void ppu_call_indirect(PPUContext& c, uint8_t* m, uint32_t addr) {
    if (__builtin_expect(g_script_on, 0) && c.thread_id == g_sctid) sc_frame(c, m, addr);
    if (__builtin_expect(g_script_on, 0) && ((uint32_t)c.lr == sc_here(0x007E7370u) || (uint32_t)c.lr == sc_here(0x007E6B68u))) sc_event(c, m, addr);
    const uint32_t slot = (addr - FAST_LO) >> 2; const bool in = !(addr & 3) && slot < FAST_N && g_fast_fn && !g_dbg.knob[9];
    if (in) if (PPUFunc q = __atomic_load_n(&g_fast_fn[slot], __ATOMIC_RELAXED)) { q(c, m); return; }
    if (hle_dispatch(c, m, addr)) return;
    PPUFunc f = rt_lookup(addr); if (f && in) __atomic_store_n(&g_fast_fn[slot], f, __ATOMIC_RELAXED);
    if (!f) { if (g_abort_hook) g_abort_hook(RT_ABORT_INDIRECT, addr); rt_print("unresolved indirect call to "); rt_print_hex(addr, 8); rt_print(" from lr "); rt_print_hex(c.lr, 8); rt_print(" r11 "); rt_print_hex(c.r[11], 8); rt_print(" r31 "); rt_print_hex(c.r[31], 8); rt_print(" r12 "); rt_print_hex(c.r[12], 8); rt_print(" thread "); rt_print_hex(GetCurrentThreadId(), 4); for (int k = 6; k <= 12; k++) { rt_print(" r"); rt_print_dec(k); rt_print("="); rt_print_hex(c.r[k], 16); } rt_print(" cr7 "); rt_print_dec(c.cr[28]); rt_print_dec(c.cr[29]); rt_print_dec(c.cr[30]); rt_print("\n"); { uint32_t sp = (uint32_t)c.r[1]; rt_print("backtrace:"); for (int k = 0; k < 12 && sp; k++) { rt_print(" "); rt_print_hex(ld32(m, sp + 0x14) , 8); sp = ld32(m, sp + 4); } rt_print("\n"); } rt_dump("build/text_crash.bin", 0x00010000, 0x00FF0000); ExitProcess(3); }
    f(c, m);
}
void ppu_trap(PPUContext&, uint8_t*, uint32_t addr) {
    if (g_abort_hook) g_abort_hook(RT_ABORT_TRAP, addr);
    rt_print("trap at "); rt_print_hex(addr, 8); rt_print("\n"); ExitProcess(5);
}
void ppu_illegal(PPUContext&, uint8_t*, uint32_t addr, uint32_t) {
    if (g_abort_hook) g_abort_hook(RT_ABORT_ILLEGAL, addr);
    rt_print("illegal instruction at "); rt_print_hex(addr, 8); rt_print("\n"); ExitProcess(6);
}
extern "C" void rt_yield();
// A queue poller of the game that never really sleeps (v03.00, 009135C0, NOTES by): on the PS3 it ran below everything else, here it took a whole core.
extern "C" void rt_usleep(uint64_t us);
void ppu_poll_sleep() { rt_usleep(500); }
void ppu_spin_wait() {
    static volatile uint32_t n;
    if (__builtin_expect(g_dbg.trace_on, 0)) {   // trace kind 14: one record per wait for SPU jobs (calls less than 10 us apart belong together)
        static uint64_t st, last; uint64_t t = __builtin_ia32_rdtsc(); if (t - last > 37000) { if (last > st) dbg_tr(g_dbg, 0x01000015u, 14, 0, st, last); st = t; } last = t; }
    if ((++n & 63) == 0) rt_yield(); else for (int k = 0; k < 16; k++) __builtin_ia32_pause();
}
// Debug block (debug.h): with --debug the guest clock can be stopped or scaled. dbg_clock(percent) is called at pause / resume / speed changes.
// Readers never write: the clock is read very often from every thread, a lock holder losing its core would stall them all. seq is odd while it changes.
static struct { volatile uint32_t seq; volatile int64_t q0, v0; volatile uint32_t rate; } g_clk = {0, 0, 0, 100};
static int64_t clk_scale(int64_t q) {
    for (;;) {
        uint32_t s = __atomic_load_n(&g_clk.seq, __ATOMIC_ACQUIRE); if (s & 1) { __builtin_ia32_pause(); continue; }
        int64_t v = g_clk.v0 + (q - g_clk.q0) * g_clk.rate / 100;
        __atomic_thread_fence(__ATOMIC_ACQUIRE); if (__atomic_load_n(&g_clk.seq, __ATOMIC_RELAXED) == s) return v;
    }
}
void dbg_clock(uint32_t rate) {   // RSX thread only
    int64_t q; QueryPerformanceCounter(&q); int64_t v = clk_scale(q);
    __atomic_store_n(&g_clk.seq, g_clk.seq + 1, __ATOMIC_SEQ_CST);
    g_clk.q0 = q; g_clk.v0 = v; g_clk.rate = rate;
    __atomic_store_n(&g_clk.seq, g_clk.seq + 1, __ATOMIC_SEQ_CST);
}
uint64_t ppu_mftb() {
    int64_t t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); if (__builtin_expect(g_dbg.on, 0)) t = clk_scale(t);
    uint64_t ut = (uint64_t)t, uf = (uint64_t)f;  // PS3 timebase: 79.8 MHz
    return (ut / uf) * 79800000ull + (ut % uf) * 79800000ull / uf;
}

static int dbg_threads(char* o, int cap) {   // one line per guest thread: call it waits in, how long, first arguments, guest back chain
    int n = 0; auto ch = [&](char c) { if (n < cap) o[n++] = c; }; auto st = [&](const char* s) { while (*s) ch(*s++); }; auto hex = [&](uint32_t v) { for (int i = 28; i >= 0; i -= 4) ch("0123456789ABCDEF"[v >> i & 15]); };
    auto dec = [&](uint64_t v) { char b[24]; int k = 0; do b[k++] = '0' + v % 10; while (v /= 10); while (k) ch(b[--k]); };
    for (uint32_t i = 0; i < g_rtt_n && i < 128; i++) { RtThread& t = g_rtt[i]; if (!t.c) continue; const char* w = *(const char* volatile*)&t.what;
        hex(t.c->thread_id); ch(' '); st(w ? w : "running"); if (w) { st(" for "); dec(GetTickCount64() - t.since); st(" ms"); } st(" args"); for (int k = 3; k < 7; k++) { ch(' '); hex((uint32_t)t.c->r[k]); } st(" chain");
        uint32_t sp = (uint32_t)t.c->r[1]; for (int k = 0; k < 12 && sp && sp < 0xE0000000u; k++) { uint32_t ns = (uint32_t)ld64(g_mem, sp); if (ns <= sp || ns >= 0xE0000000u) break; ch(' '); hex((uint32_t)ld64(g_mem, ns + 16)); sp = ns; } ch('\n'); }
    return n;
}
extern "C" void rt_hits_start();
GtDbg g_dbg;
void dbg_init() {
    g_fast_fn = (PPUFunc*)VirtualAlloc(nullptr, (size_t)FAST_N * 8, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); mp_init();
    for (const char* p = rt_cmdline(); *p; p++) { const char* k = "--debug"; int i = 0; while (k[i] && p[i] == k[i]) i++; if (!k[i]) g_dbg.on = 1; }
    g_dbg.size = sizeof g_dbg; g_dbg.speed = 100; g_dbg.mem = g_mem; g_dbg.hits = &g_hits; g_dbg.hits_start = rt_hits_start; g_dbg.threads = dbg_threads; g_dbg.script = sc_cmd; g_script_on = g_dbg.on;
}

// ---- function hit counts (--hits=N, armed from gcm flip_done, written at exit as hits.bin: u32 per 4-byte code slot)
uint32_t* volatile g_hits = nullptr; static const uint32_t HITS_N = (0x00F40000u - 0x10000u) >> 2;
extern "C" void rt_hits_start() { if (!g_hits) g_hits = (uint32_t*)VirtualAlloc(nullptr, HITS_N * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); g_ppu_watch = 1; }
extern "C" void rt_hits_write() { uint32_t* h = g_hits; if (!h) return; HANDLE f = CreateFileA("hits.bin", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); DWORD w; WriteFile(f, h, HITS_N * 4, &w, nullptr); CloseHandle(f); rt_print("[HITS] wrote hits.bin\n"); }
// ---- call tracer: ring buffer of the last function entries of one guest thread (--trace=<tid hex>)
volatile uint32_t g_trace_tid = 0xFFFFFFFFu; volatile uint32_t g_ppu_watch = 0;
void rt_watch(PPUContext& c, uint32_t addr) { if (c.thread_id == g_trace_tid) rt_trace(c, addr); uint32_t* h = g_hits; if (h) h[(addr - 0x10000u) >> 2]++; }
static uint32_t g_trace_ring[4096]; static volatile uint32_t g_trace_pos = 0;
void rt_trace(PPUContext& c, uint32_t addr) { (void)c; g_trace_ring[(g_trace_pos++) & 4095] = addr; }
void rt_trace_dump(int n) {
    uint32_t end = g_trace_pos; if (g_trace_tid == 0xFFFFFFFFu) return;
    static char buf[4096 * 9 + 16]; uint32_t o = 0;
    for (uint32_t i = end > (uint32_t)n ? end - n : 0; i < end; i++) {
        uint32_t a = g_trace_ring[i & 4095];
        for (int k = 7; k >= 0; k--) buf[o++] = "0123456789ABCDEF"[(a >> (k * 4)) & 15];
        buf[o++] = '\n';
    }
    HANDLE h = CreateFileA("trace.txt", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD w; WriteFile(h, buf, o, &w, nullptr); CloseHandle(h);
}


// Command line + gt5p.ini (next to the exe, else in the cwd). Each "key=value" line becomes an option after the real command
// line, so options typed on the command line win: 1/true/on -> --key, 0/false/off -> --nokey, anything else -> "--key=value".
extern "C" __declspec(dllimport) DWORD __stdcall GetModuleFileNameA(void*, char*, DWORD);
extern "C" const char* rt_cmdline() {
    static char* cl = nullptr; if (cl) return cl;
    const char* base = GetCommandLineA(); uint32_t bl = 0; while (base[bl]) bl++;
    char path[300]; DWORD n = GetModuleFileNameA(nullptr, path, 260); while (n && path[n - 1] != '\\' && path[n - 1] != '/') n--;
    const char* nm = "gt5p.ini"; for (int i = 0; nm[i]; i++) path[n + i] = nm[i]; path[n + 8] = 0;
    uint32_t sz = 0; uint8_t* ini = rt_read_file(path, &sz); if (!ini) ini = rt_read_file("gt5p.ini", &sz);
    char* out = (char*)VirtualAlloc(nullptr, bl + 2 * sz + 64, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); uint32_t o = 0;
    for (uint32_t i = 0; i < bl; i++) out[o++] = base[i];
    for (uint32_t i = 0; ini && i < sz;) {
        uint32_t e = i; while (e < sz && ini[e] != '\n') e++;
        uint32_t a = i, b = e; i = e + 1;
        while (a < b && (ini[a] == ' ' || ini[a] == '\t')) a++;
        while (b > a && (ini[b - 1] == '\r' || ini[b - 1] == ' ' || ini[b - 1] == '\t')) b--;
        if (a >= b || ini[a] == ';' || ini[a] == '#' || ini[a] == '[') continue;
        uint32_t eq = a; while (eq < b && ini[eq] != '=') eq++; if (eq >= b) continue;
        uint32_t ke = eq; while (ke > a && (ini[ke - 1] == ' ' || ini[ke - 1] == '\t')) ke--;
        uint32_t v = eq + 1; while (v < b && (ini[v] == ' ' || ini[v] == '\t')) v++;
        if (v >= b) continue;                                                          // empty value: keep the default
        auto is = [&](const char* w) { uint32_t k = 0; for (; w[k]; k++) if (v + k >= b || (ini[v + k] | 32) != w[k]) return false; return v + k == b; };
        bool on = is("1") || is("true") || is("on") || is("yes"), off = is("0") || is("false") || is("off") || is("no");
        out[o++] = ' '; if (!on && !off) out[o++] = '"';
        out[o++] = '-'; out[o++] = '-'; if (off) { out[o++] = 'n'; out[o++] = 'o'; }
        for (uint32_t k = a; k < ke; k++) out[o++] = (char)ini[k];
        if (!on && !off) { out[o++] = '='; for (uint32_t k = v; k < b; k++) out[o++] = (char)ini[k]; out[o++] = '"'; }
    }
    out[o] = 0; cl = out; return cl;
}
// value of a "--key=" option (quoted or not) into buf, or nullptr
extern "C" const char* rt_option(const char* key, char* buf, int cap) {
    int kl = 0; while (key[kl]) kl++;
    const char* c = rt_cmdline();
    for (const char* p = c; *p; p++) { int i = 0; while (i < kl && p[i] == key[i]) i++; if (i < kl) continue;
        bool q = p > c && p[-1] == '"'; const char* v = p + kl; int n = 0;
        while (*v && n < cap - 1 && (q ? *v != '"' : *v != ' ')) buf[n++] = *v++; buf[n] = 0; return buf; }
    return nullptr;
}
