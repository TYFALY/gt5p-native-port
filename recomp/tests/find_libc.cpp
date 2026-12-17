// Validation harness: runs recompiled leaf functions from the game against libc oracles.
// A game function that behaves exactly like strlen/memcpy/memset/strcmp on every probe
// validates the translated instructions it executes.
#include "../runtime/ppu.h"
#include "../runtime/runtime.h"
#include "../runtime/win_min.h"

extern const uint32_t g_leaf_list[];
extern const size_t g_leaf_count;

static const uint32_t BUF = 0x30000000, STACK_TOP = 0xD00FFF00, TLS = 0x31000000;
static PPUFunc g_fn; static PPUContext g_ctx; static bool g_verbose = false;

static DWORD WINAPI worker(void*) { g_sandbox_thread = GetCurrentThreadId(); g_fn(g_ctx, g_mem); return 0; }
static void abort_hook(int code, uint32_t) { ExitThread(100 + code); }

static void reset_ctx(uint64_t a0, uint64_t a1, uint64_t a2) {
    __builtin_memset(&g_ctx, 0, sizeof g_ctx);
    g_ctx.r[1] = STACK_TOP; g_ctx.r[2] = GUEST_TOC; g_ctx.r[13] = TLS + 0x7030;
    g_ctx.r[3] = a0; g_ctx.r[4] = a1; g_ctx.r[5] = a2;
}
// Runs the function; returns false on abort, fault or timeout.
static bool run() {
    HANDLE t = CreateThread(nullptr, 1 << 20, worker, nullptr, 0, nullptr);
    if (WaitForSingleObject(t, 200) == WAIT_TIMEOUT) { TerminateThread(t, 1); CloseHandle(t); return false; }
    DWORD code = 1; GetExitCodeThread(t, &code); CloseHandle(t);
    return code == 0;
}
static void put_str(uint32_t a, const char* s) { while (*s) g_mem[a++] = (uint8_t)*s++; g_mem[a] = 0; }
static void clear_buf() { __builtin_memset(g_mem + BUF, 0xEE, 0x40000); }

static bool t_strlen() {
    struct { const char* s; uint32_t off; uint64_t len; } cases[] = {
        {"Hello, world!", 0, 13}, {"", 0x100, 0}, {"abcdefghijklmnopqrstuvwxyz0123456789", 0x203, 36}, {"x", 0x305, 1}};
    for (auto& k : cases) {
        clear_buf(); put_str(BUF + k.off, k.s); reset_ctx(BUF + k.off, 0, 0);
        if (!run() || g_ctx.r[3] != k.len) return false;
    }
    return true;
}
static bool t_memcpy() {
    uint32_t ns[] = {77, 1000, 1, 16, 0};
    for (uint32_t n : ns) {
        clear_buf(); uint32_t dst = BUF + 0x1001, src = BUF + 0x9003;
        for (uint32_t i = 0; i < n; i++) g_mem[src + i] = (uint8_t)(i * 7 + 3);
        reset_ctx(dst, src, n);
        if (!run() || (uint32_t)g_ctx.r[3] != dst) return false;
        if (g_mem[dst - 1] != 0xEE || g_mem[dst + n] != 0xEE) return false;
        for (uint32_t i = 0; i < n; i++) if (g_mem[dst + i] != (uint8_t)(i * 7 + 3)) return false;
    }
    return true;
}
static bool t_memset() {
    uint32_t ns[] = {99, 1000, 1, 128, 0};
    for (uint32_t n : ns) {
        clear_buf(); uint32_t dst = BUF + 0x2003; reset_ctx(dst, 0x5A, n);
        if (!run() || (uint32_t)g_ctx.r[3] != dst) return false;
        if (g_mem[dst - 1] != 0xEE || g_mem[dst + n] != 0xEE) return false;
        for (uint32_t i = 0; i < n; i++) if (g_mem[dst + i] != 0x5A) return false;
    }
    return true;
}
static bool t_strcmp() {
    struct { const char* a; const char* b; int sign; } cases[] = {
        {"abc", "abd", -1}, {"abd", "abc", 1}, {"hello", "hello", 0}, {"", "a", -1}, {"zz", "z", 1}, {"Same string here", "Same string here", 0}};
    for (auto& k : cases) {
        clear_buf(); put_str(BUF + 0x100, k.a); put_str(BUF + 0x803, k.b); reset_ctx(BUF + 0x100, BUF + 0x803, 0);
        if (!run()) return false;
        int32_t r = (int32_t)g_ctx.r[3]; int s = r < 0 ? -1 : r > 0 ? 1 : 0;
        if (s != k.sign) return false;
    }
    return true;
}

extern "C" void mainCRTStartup() {
    if (!rt_init_memory()) { rt_print("memory reservation failed\n"); ExitProcess(1); }
    uint32_t size = 0; uint8_t* elf = rt_read_file("..\\elf\\EMAIN.elf", &size);
    if (!elf || !rt_load_elf(elf, size)) { rt_print("cannot load ..\\elf\\EMAIN.elf\n"); ExitProcess(1); }
    g_abort_hook = abort_hook;
    for (const char* p = GetCommandLineA(); *p; p++) if (p[0] == '-' && p[1] == 'v') g_verbose = true;
    struct { const char* name; bool (*test)(); int hits; } oracles[] = {
        {"strlen", t_strlen, 0}, {"memcpy", t_memcpy, 0}, {"memset", t_memset, 0}, {"strcmp", t_strcmp, 0}};
    rt_print("candidates: "); rt_print_dec(g_leaf_count); rt_print("\n");
    for (size_t i = 0; i < g_leaf_count; i++) {
        g_fn = rt_lookup(g_leaf_list[i]); if (!g_fn) continue;
        if (g_verbose) { rt_print("."); rt_print_hex(g_leaf_list[i], 8); rt_print("\n"); }
        for (auto& o : oracles) {
            if (o.test()) {
                o.hits++; rt_print("  "); rt_print(o.name); rt_print(" == f_"); rt_print_hex(g_leaf_list[i], 8); rt_print("\n");
            }
            rt_reload_data();
        }
    }
    rt_print("summary:");
    for (auto& o : oracles) { rt_print(" "); rt_print(o.name); rt_print("="); rt_print_dec(o.hits); }
    rt_print("\n");
    ExitProcess(0);
}

[[noreturn]] void rt_exit_guest(int code) { ExitProcess((unsigned)code); }
