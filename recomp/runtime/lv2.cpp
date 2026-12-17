// lv2 (PS3 kernel) syscalls issued directly by the game's statically linked libc.
#include "ppu.h"
#include "runtime.h"
#include "win_min.h"
#include "hle.h"

static uint32_t g_user_mem_next = 0x30000000u;   // PS3 user memory area
static uint32_t g_counts[1024];
static uint32_t g_mmap_next = 0x40000000u;  // mmapper address space (backing pages commit lazily)
static uint32_t g_next_id = 0x100;

static void sys_log(PPUContext& c, int n, int nargs) {
    if (++g_counts[n & 1023] > 3) return;
    rt_print("[SYS] "); rt_print_dec(n); rt_print("(");
    for (int i = 0; i < nargs; i++) { if (i) rt_print(", "); rt_print("0x"); rt_print_hex((uint32_t)c.r[3 + i], 8); }
    rt_print(")\n");
}

bool fs_syscall(PPUContext& c, uint8_t* m, int n);
bool kernel_syscall(PPUContext& c, uint8_t* m, int n);

void ppu_syscall(PPUContext& c, uint8_t* m) {
    int n = (int)c.r[11];
    if (n >= 801 && n <= 834 && fs_syscall(c, m, n)) { g_counts[n]++; return; }
    static char names[1024][8];
    char* nm = names[n & 1023]; if (!nm[0]) { nm[0]='s'; nm[1]='c'; nm[2]='0'+(n/100)%10; nm[3]='0'+(n/10)%10; nm[4]='0'+n%10; }
    rt_thread_note(&c, nm, (uint32_t)c.lr);
    bool kh = kernel_syscall(c, m, n);
    rt_thread_note(&c, nullptr, 0);
    if (kh) { g_counts[n & 1023]++; return; }
    switch (n) {
    case 403: {  // sys_tty_write(ch, buf, len, *written)
        uint32_t buf = (uint32_t)c.r[4], len = (uint32_t)c.r[5];
        char tmp[512]; uint32_t k = 0;
        rt_print("[TTY] ");
        for (uint32_t i = 0; i < len; i++) { tmp[k++] = (char)m[buf + i]; if (k == sizeof tmp - 1) { tmp[k] = 0; rt_print(tmp); k = 0; } }
        tmp[k] = 0; rt_print(tmp);
        if (c.r[6]) st32(m, (uint32_t)c.r[6], len);
        c.r[3] = 0; return;
    }
    case 348: {  // sys_memory_allocate(size, flags, *addr)
        uint32_t size = (uint32_t)c.r[3], align = (c.r[4] & 0x200) ? 0x10000u : 0x100000u;
        uint32_t a = (g_user_mem_next + align - 1) & ~(align - 1); g_user_mem_next = a + size;
        st32(m, (uint32_t)c.r[5], a); sys_log(c, n, 3); c.r[3] = 0; return;
    }
    case 349: c.r[3] = 0; return;  // sys_memory_free
    case 330: {  // sys_mmapper_allocate_address(size, flags, alignment, *addr)
        uint32_t size = (uint32_t)c.r[3], align = (uint32_t)c.r[5] ? (uint32_t)c.r[5] : 0x10000000u;
        uint32_t a = (g_mmap_next + align - 1) & ~(align - 1); g_mmap_next = a + size;
        st32(m, (uint32_t)c.r[6], a); sys_log(c, n, 4); c.r[3] = 0; return;
    }
    case 352: {  // sys_memory_get_user_memory_size(*info{total, available})
        st32(m, (uint32_t)c.r[3], 0x0D500000u); st32(m, (uint32_t)c.r[3] + 4, 0x40000000u - g_user_mem_next);
        c.r[3] = 0; return;
    }
    case 341: st32(m, (uint32_t)c.r[3], g_next_id++); c.r[3] = 0; return;  // sys_memory_container_create
    case 147: c.r[3] = 79800000; return;                                     // sys_time_get_timebase_frequency
    case 145: {  // sys_time_get_current_time(*sec, *nsec)
        int64_t t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f);
        st64(m, (uint32_t)c.r[3], (uint64_t)(t / f)); st64(m, (uint32_t)c.r[4], (uint64_t)((t % f) * 1000000000ll / f));
        c.r[3] = 0; return;
    }
    default:
        // creation syscalls write an id through r3; returning OK keeps boot moving while we map what is needed
        sys_log(c, n, 6); c.r[3] = 0; return;
    }
}

void lv2_report() {
    rt_print("[SYS] call counts:");
    for (int i = 0; i < 1024; i++) if (g_counts[i]) { rt_print(" "); rt_print_dec(i); rt_print("x"); rt_print_dec(g_counts[i]); }
    rt_print("\n");
}
