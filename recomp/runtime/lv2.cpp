// lv2 (PS3 kernel) syscalls issued directly by the game's statically linked libc.
#include "ppu.h"
#include "runtime.h"
#include "win_min.h"
#include "hle.h"

static uint32_t g_user_mem_next = 0x30000000u;   // PS3 user memory area
static uint32_t g_counts[1024];
static uint32_t g_mmap_next = 0x40000000u;  // mmapper address space (backing pages commit lazily)
static uint32_t g_next_id = 0x100;

// The clock: microseconds since 1970 (UTC). Read from Windows once, then carried on by the performance counter, so it never jumps back.
struct WinDate { uint16_t year, month, wday, day, hour, minute, second, ms; };
extern "C" __declspec(dllimport) void __stdcall GetLocalTime(WinDate*); extern "C" __declspec(dllimport) void __stdcall GetSystemTime(WinDate*);
static int64_t day_number(int64_t y, int mo, int d) { y -= mo <= 2; int64_t e = (y >= 0 ? y : y - 399) / 400; uint32_t q = (uint32_t)(y - e * 400), n = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1; return e * 146097 + (int64_t)(q * 365 + q / 4 - q / 100 + n) - 719468; }   // days since 1970
static int64_t date_us(const WinDate& d) { return ((day_number(d.year, d.month, d.day) * 24 + d.hour) * 3600 + d.minute * 60 + d.second) * 1000000ll + d.ms * 1000; }
static int64_t clock_us() {
    static volatile int64_t base; int64_t t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); int64_t up = t / f * 1000000 + t % f * 1000000 / f;
    if (!base) { WinDate d; GetSystemTime(&d); base = date_us(d) - up; } return base + up;
}
static int clock_zone() { WinDate l, u; GetSystemTime(&u); GetLocalTime(&l); int64_t s = (date_us(l) - date_us(u)) / 1000000; return (int)((s + (s < 0 ? -450 : 450)) / 900) * 15; }   // minutes east of UTC, summer time included
// cellRtc: a tick is a microsecond, counted from 1 January of the year 1
static const int64_t RTC_1970 = 62135596800000000ll;
static void h_RtcNow(PPUContext& c, uint8_t* m) { st64(m, (uint32_t)c.r[3], (uint64_t)(clock_us() + RTC_1970)); c.r[3] = 0; }
static void h_RtcLocal(PPUContext& c, uint8_t* m) { st64(m, (uint32_t)c.r[4], ld64(m, (uint32_t)c.r[3]) + (int64_t)clock_zone() * 60000000ll); c.r[3] = 0; }
static void h_RtcMinutes(PPUContext& c, uint8_t* m) { st64(m, (uint32_t)c.r[3], ld64(m, (uint32_t)c.r[4]) + (int64_t)c.r[5] * 60000000ll); c.r[3] = 0; }
static void h_RtcDays(PPUContext& c, uint8_t* m) { st64(m, (uint32_t)c.r[3], ld64(m, (uint32_t)c.r[4]) + (int64_t)(int32_t)c.r[5] * 86400000000ll); c.r[3] = 0; }
static void h_RtcSetTick(PPUContext& c, uint8_t* m) {   // tick -> date {year, month, day, hour, minute, second (16 bits each), microsecond}
    uint32_t o = (uint32_t)c.r[3]; int64_t t = (int64_t)ld64(m, (uint32_t)c.r[4]), days = t / 86400000000ll, us = t % 86400000000ll, z = days - 719162 + 719468, e = z / 146097;
    uint32_t q = (uint32_t)(z - e * 146097), y = (q - q / 1460 + q / 36524 - q / 146096) / 365, n = q - (365 * y + y / 4 - y / 100), k = (5 * n + 2) / 153, mo = k < 10 ? k + 3 : k - 9; int64_t yr = y + e * 400 + (mo <= 2);
    uint32_t sec = (uint32_t)(us / 1000000); st16(m, o, (uint16_t)yr); st16(m, o + 2, (uint16_t)mo); st16(m, o + 4, (uint16_t)(n - (153 * k + 2) / 5 + 1)); st16(m, o + 6, (uint16_t)(sec / 3600)); st16(m, o + 8, (uint16_t)(sec / 60 % 60)); st16(m, o + 10, (uint16_t)(sec % 60)); st32(m, o + 12, (uint32_t)(us % 1000000)); c.r[3] = 0;
}
extern const HleReg g_clock_handlers[] = {{"cellRtcGetCurrentTick", h_RtcNow}, {"cellRtcConvertUtcToLocalTime", h_RtcLocal}, {"cellRtcTickAddMinutes", h_RtcMinutes}, {"cellRtcTickAddDays", h_RtcDays}, {"cellRtcSetTick", h_RtcSetTick}};
extern const size_t g_clock_handler_count = sizeof(g_clock_handlers) / sizeof(g_clock_handlers[0]);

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
    case 144: st32(m, (uint32_t)c.r[3], (uint32_t)clock_zone()); st32(m, (uint32_t)c.r[4], 0); c.r[3] = 0; return;   // sys_time_get_timezone(*minutes, *summertime)
    case 145: { int64_t t = clock_us(); st64(m, (uint32_t)c.r[3], (uint64_t)(t / 1000000)); st64(m, (uint32_t)c.r[4], (uint64_t)(t % 1000000 * 1000)); c.r[3] = 0; return; }   // sys_time_get_current_time(*sec, *nsec)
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
