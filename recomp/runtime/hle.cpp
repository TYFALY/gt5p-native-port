// Import (PRX library) layer: every imported function slot gets a fake descriptor whose code
// address lies in [HLE_CODE, HLE_CODE + 4*n). Calls there are routed to native handlers here.
#include "ppu.h"
#include "runtime.h"
#include "win_min.h"
#include "hle.h"

struct HleName { uint32_t nid; const char* name; };
extern const HleName g_hle_names[];
extern const size_t g_hle_name_count;

struct Slot { const char* lib; const char* name; uint32_t nid; HleFn fn; uint32_t calls; };
static Slot g_slots[1024];
static int g_nslots = 0;
static const uint32_t HLE_OPD = 0xE0000000u, HLE_CODE = 0xE1000000u;
bool g_hle_trace = true;

// ---- guest heap for runtime-owned allocations (TLS blocks, thread stacks, ...)
static uint32_t g_heap_next = 0x20000000u;
static volatile int g_heap_lock = 0;
uint32_t rt_guest_alloc(uint32_t size, uint32_t align) {
    while (__atomic_exchange_n(&g_heap_lock, 1, __ATOMIC_ACQUIRE)) {}
    uint32_t a = (g_heap_next + align - 1) & ~(align - 1); g_heap_next = a + size;
    __atomic_store_n(&g_heap_lock, 0, __ATOMIC_RELEASE);
    return a;
}
static bool streq(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static void put_args(PPUContext& c, int n) {
    rt_print("("); for (int i = 0; i < n; i++) { if (i) rt_print(", "); rt_print("0x"); rt_print_hex((uint32_t)c.r[3 + i], 8); } rt_print(")");
}

// ---- handlers -------------------------------------------------------------
static void h_sys_initialize_tls(PPUContext& c, uint8_t* m) {
    uint32_t seg = (uint32_t)c.r[4], fsz = (uint32_t)c.r[5], msz = (uint32_t)c.r[6];
    uint32_t blk = rt_guest_alloc(0x30 + msz + 0x100, 0x100);
    __builtin_memset(m + blk, 0, 0x30 + msz);
    __builtin_memcpy(m + blk + 0x30, m + seg, fsz);
    c.r[13] = blk + 0x7030;  // PPC64 ELF TLS ABI: r13 = start of TLS data + 0x7000
    c.r[3] = 0;
}
static void h_sys_process_exit(PPUContext& c, uint8_t*) {
    rt_print("[HLE] sys_process_exit("); rt_print_dec((uint32_t)c.r[3]); rt_print(")\n"); rt_exit_guest((int)c.r[3]);
}
static void h_sys_time_get_system_time(PPUContext& c, uint8_t*) {
    int64_t t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f);
    c.r[3] = (uint64_t)t / (uint64_t)f * 1000000ull + (uint64_t)t % (uint64_t)f * 1000000ull / (uint64_t)f;
}
static void h_ok(PPUContext& c, uint8_t*) { c.r[3] = 0; }
static void h_sys_process_is_stack(PPUContext& c, uint8_t*) { uint32_t a = (uint32_t)c.r[3]; c.r[3] = (a >> 28) == 0xD; }

// Backing memory blocks are bookkeeping only: guest pages commit on first touch.
static uint32_t g_mem_ids = 0x3000;
static void h_sys_mmapper_allocate_memory(PPUContext& c, uint8_t* m) { st32(m, (uint32_t)c.r[5], g_mem_ids++); c.r[3] = 0; }
static void h_sys_mmapper_map_memory(PPUContext& c, uint8_t*) { c.r[3] = 0; }

static const HleReg g_handlers[] = {
    {"sys_mmapper_allocate_memory", h_sys_mmapper_allocate_memory},
    {"sys_mmapper_map_memory", h_sys_mmapper_map_memory}, {"sys_mmapper_free_memory", h_ok}, {"sys_mmapper_unmap_memory", h_ok},
    {"sys_initialize_tls", h_sys_initialize_tls},
    {"sys_process_exit", h_sys_process_exit},
    {"sys_time_get_system_time", h_sys_time_get_system_time},
    {"sys_process_is_stack", h_sys_process_is_stack},
    {"cellSysmoduleLoadModule", h_ok}, {"cellSysmoduleUnloadModule", h_ok},
};

// Handler tables of the other HLE modules (gcm.cpp, ...)
extern const HleReg g_gcm_handlers[]; extern const size_t g_gcm_handler_count;
extern const HleReg g_fs_handlers[]; extern const size_t g_fs_handler_count;
extern const HleReg g_audio_handlers[]; extern const size_t g_audio_handler_count;
extern const HleReg g_pad_handlers[]; extern const size_t g_pad_handler_count;
extern const HleReg g_kernel_handlers[]; extern const size_t g_kernel_handler_count;
extern const HleReg g_spurs_handlers[]; extern const size_t g_spurs_handler_count;
extern const HleReg g_savedata_handlers[]; extern const size_t g_savedata_handler_count;
extern const HleReg g_clock_handlers[]; extern const size_t g_clock_handler_count;
static HleFn find_handler(const char* name) {
    for (size_t i = 0; i < g_audio_handler_count; i++) if (streq(g_audio_handlers[i].name, name)) return g_audio_handlers[i].fn;
    for (size_t i = 0; i < g_pad_handler_count; i++) if (streq(g_pad_handlers[i].name, name)) return g_pad_handlers[i].fn;
    for (auto& h : g_handlers) if (streq(h.name, name)) return h.fn;
    for (size_t i = 0; i < g_gcm_handler_count; i++) if (streq(g_gcm_handlers[i].name, name)) return g_gcm_handlers[i].fn;
    for (size_t i = 0; i < g_clock_handler_count; i++) if (streq(g_clock_handlers[i].name, name)) return g_clock_handlers[i].fn;
    for (size_t i = 0; i < g_savedata_handler_count; i++) if (streq(g_savedata_handlers[i].name, name)) return g_savedata_handlers[i].fn;
    for (size_t i = 0; i < g_spurs_handler_count; i++) if (streq(g_spurs_handlers[i].name, name)) return g_spurs_handlers[i].fn;
    for (size_t i = 0; i < g_kernel_handler_count; i++) if (streq(g_kernel_handlers[i].name, name)) return g_kernel_handlers[i].fn;
    for (size_t i = 0; i < g_fs_handler_count; i++) if (streq(g_fs_handlers[i].name, name)) return g_fs_handlers[i].fn;
    return nullptr;
}

// A runtime-owned guest-callable function (e.g. the GCM command buffer callback). Returns its descriptor address.
uint32_t hle_internal(const char* name, HleFn fn) {
    int k = g_nslots++;
    Slot& sl = g_slots[k];
    sl.lib = "runtime"; sl.name = name; sl.nid = 0; sl.fn = fn; sl.calls = 0;
    st32(g_mem, HLE_OPD + 8 * k, HLE_CODE + 4 * k);
    st32(g_mem, HLE_OPD + 8 * k + 4, GUEST_TOC);
    return HLE_OPD + 8 * k;
}

// ---- setup: walk the sceLibStub table named by the sys_proc_prx_param segment
void hle_init(uint8_t* m, uint32_t stub_begin, uint32_t stub_end) {
    for (uint32_t s = stub_begin; s < stub_end; s += m[s]) {
        uint16_t nfunc = ld16(m, s + 6);
        uint32_t lib = ld32(m, s + 0x10), nids = ld32(m, s + 0x14), slots = ld32(m, s + 0x18);
        for (uint32_t i = 0; i < nfunc && g_nslots < 1024; i++) {
            int k = g_nslots++;
            Slot& sl = g_slots[k];
            sl.lib = (const char*)(m + lib); sl.nid = ld32(m, nids + 4 * i); sl.name = nullptr; sl.fn = nullptr; sl.calls = 0;
            for (size_t j = 0; j < g_hle_name_count; j++) if (g_hle_names[j].nid == sl.nid) { sl.name = g_hle_names[j].name; break; }
            if (sl.name) sl.fn = find_handler(sl.name);
            st32(m, HLE_OPD + 8 * k, HLE_CODE + 4 * k);
            st32(m, HLE_OPD + 8 * k + 4, GUEST_TOC);
            st32(m, slots + 4 * i, HLE_OPD + 8 * k);
        }
    }
    rt_print("[HLE] imports wired: "); rt_print_dec(g_nslots); rt_print("\n");
}

bool hle_dispatch(PPUContext& c, uint8_t* m, uint32_t addr) {
    if (addr < HLE_CODE || addr >= HLE_CODE + 4u * g_nslots) return false;
    Slot& sl = g_slots[(addr - HLE_CODE) / 4];
    sl.calls++;
    if (g_hle_trace && sl.calls <= 3) {
        rt_print(sl.fn ? "[HLE] " : "[HLE stub] "); rt_print(sl.lib); rt_print("::");
        if (sl.name) rt_print(sl.name); else { rt_print("nid_"); rt_print_hex(sl.nid, 8); }
        put_args(c, 4); rt_print("\n");
    }
    rt_thread_note(&c, sl.name ? sl.name : sl.lib, (uint32_t)c.lr);
    if (sl.fn) sl.fn(c, m); else c.r[3] = 0;
    rt_thread_note(&c, nullptr, 0);
    return true;
}

void hle_report() {
    rt_print("[HLE] call counts:\n");
    for (int i = 0; i < g_nslots; i++) {
        if (!g_slots[i].calls) continue;
        rt_print("  "); rt_print_dec(g_slots[i].calls); rt_print("  "); rt_print(g_slots[i].lib); rt_print("::");
        if (g_slots[i].name) rt_print(g_slots[i].name); else rt_print_hex(g_slots[i].nid, 8);
        rt_print(g_slots[i].fn ? "\n" : "  (stub)\n");
    }
}
