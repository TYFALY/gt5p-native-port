// gt5p.exe entry: load EMAIN.elf data, wire imports, run the game's _start on a guest thread.
#include "ppu.h"
#include "runtime.h"
#include "win_min.h"
#include "hle.h"

void lv2_report(); void gcm_report();
bool fs_init(const char* iso_path);
void kernel_init();
static const char* DEFAULT_ISO = "..\\..\\Gran Turismo 5 - Prologue (Europe) (En,Fr,De,Es,It,Nl,Pt) (v01.00).iso";
static PPUContext g_main;

extern uint32_t g_tls_vaddr, g_tls_fsize, g_tls_vsize;
// Read from the program's own headers, so that more than one version of the game can be loaded. g_v1 = the v01.00 program: only there do the fixed
// addresses in the runtime mean what they say.
static uint32_t ENTRY_OPD, STUB_BEGIN_FIELD;
bool g_v1; uint32_t GUEST_TOC = 0x1027418;
static uint64_t elf_be(const uint8_t* p, int n) { uint64_t v = 0; while (n--) v = v << 8 | *p++; return v; }
static void elf_places(const uint8_t* e) {
    ENTRY_OPD = (uint32_t)elf_be(e + 24, 8); g_v1 = ENTRY_OPD == 0x00F8D168u;
    const uint8_t* ph = e + elf_be(e + 32, 8);
    for (int i = 0, n = (int)elf_be(e + 56, 2); i < n; i++, ph += 56) if (elf_be(ph, 4) == 0x60000002u) STUB_BEGIN_FIELD = (uint32_t)elf_be(ph + 16, 8);   // the program's library table
    ph = e + elf_be(e + 32, 8);   // the entry descriptor is {function, table pointer}
    for (int i = 0, n = (int)elf_be(e + 56, 2); i < n; i++, ph += 56) if (elf_be(ph, 4) == 1 && ENTRY_OPD - (uint32_t)elf_be(ph + 16, 8) < (uint32_t)elf_be(ph + 32, 8))
        GUEST_TOC = (uint32_t)elf_be(e + elf_be(ph + 8, 8) + (ENTRY_OPD - (uint32_t)elf_be(ph + 16, 8)) + 4, 4);
}

[[noreturn]] void rt_exit_guest(int code) {
    hle_report(); lv2_report(); gcm_report();
    ExitProcess((unsigned)code);
}

extern "C" void gcm_replay(const char*); extern "C" void rt_hits_write(); extern "C" void spu_record_write();
#include "prof.inc"
extern "C" bool g_rt_quiet;
static DWORD WINAPI guest_main(void*) {
    uint8_t* m = g_mem;
    uint32_t stack = rt_guest_alloc(0x100000, 0x10000) ;  // 1 MiB primary stack
    (void)stack;
    __builtin_memset(&g_main, 0, sizeof g_main);
    g_main.thread_id = 0x01000000;
    g_main.r[1] = 0xD0100000u - 0x80;      // primary stack at 0xD0000000..0xD0100000
    g_main.r[2] = ld32(m, ENTRY_OPD + 4);
    // Arguments EBOOT.BIN passes when it spawns EMAIN.SELF from the disc; argv/envp hold 64-bit pointers
    static const char* args[] = {"/dev_bdvd/PS3_GAME/USRDIR/EMAIN.SELF", "boot_from=bdvd", "install_condition=need_nothing"};
    const int argc = 3;
    uint32_t argv = rt_guest_alloc(8 * (argc + 1) + 8, 16), envp = argv + 8 * (argc + 1);
    for (int i = 0; i < argc; i++) {
        uint32_t len = 0; while (args[i][len]) len++;
        uint32_t s = rt_guest_alloc(len + 1, 16);
        __builtin_memcpy(m + s, args[i], len + 1);
        st64(m, argv + 8 * i, s);
    }
    st64(m, argv + 8 * argc, 0); st64(m, envp, 0);
    g_main.r[3] = argc; g_main.r[4] = argv; g_main.r[5] = envp;
    // lv2 loader convention (main thread): r6=0, r7=thread id, r8..r10 = TLS image vaddr, file size, mem size
    g_main.r[7] = g_main.thread_id; g_main.r[8] = g_tls_vaddr; g_main.r[9] = g_tls_fsize; g_main.r[10] = g_tls_vsize;
    PPUFunc entry = rt_lookup(ld32(m, ENTRY_OPD));
    rt_print("[BOOT] entering _start at 0x"); rt_print_hex(ld32(m, ENTRY_OPD), 8); rt_print("\n");
    entry(g_main, m);
    rt_print("[BOOT] _start returned\n");
    return 0;
}

extern "C" void mainCRTStartup() {
    if (!rt_init_memory()) { rt_print("memory reservation failed\n"); ExitProcess(1); }
    uint32_t size = 0; char elfb[300]; const char* ep = rt_option("--elf=", elfb, 300);
    uint8_t* elf = rt_read_file(ep ? ep : "..\\elf\\EMAIN.elf", &size);
    if (!elf || !rt_load_elf(elf, size)) { rt_print("cannot load ..\\elf\\EMAIN.elf\n"); ExitProcess(1); }
    elf_places(elf);
    kernel_init();
    char isob[300]; const char* iso = rt_option("--iso=", isob, 300); if (!iso) iso = DEFAULT_ISO;
    if (!fs_init(iso)) { rt_print("cannot read the game ISO: "); rt_print(iso); rt_print("\n"); ExitProcess(1); }
    // sys_proc_prx_param: libstub table bounds at +0x18 / +0x1C
    hle_init(g_mem, ld32(g_mem, STUB_BEGIN_FIELD + 0x18), ld32(g_mem, STUB_BEGIN_FIELD + 0x1C));
    {   // debug: --watch=XXXXXXXX reports host writers of that guest word
        const char* cl = rt_cmdline(); const char* w = nullptr;
        for (const char* p = cl; *p; p++) if (p[0] == '-' && p[1] == '-' && p[2] == 'w' && p[3] == 'a' && p[4] == 't' && p[5] == 'c' && p[6] == 'h' && p[7] == '=') { w = p + 8; break; }
        if (w) { uint32_t v = 0; for (; *w; w++) { char ch = *w; int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1; if (d < 0) break; v = v * 16 + d; }
                 rt_watch(v); }
    }
    {   // debug: --wrange=XXXXXXXX reports the first host writers into 0x40 bytes at that guest address
        const char* cl = rt_cmdline(); const char* w = nullptr;
        for (const char* p = cl; *p; p++) if (p[0] == '-' && p[1] == '-' && p[2] == 'w' && p[3] == 'r' && p[4] == 'a' && p[5] == 'n' && p[6] == 'g' && p[7] == 'e' && p[8] == '=') { w = p + 9; break; }
        if (w) { uint32_t v = 0; for (; *w; w++) { char ch = *w; int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1; if (d < 0) break; v = v * 16 + d; }
                 rt_watch_range(v, 0x10); }
    }
    {   // debug: --trace=<tid hex> records the last function entries of one guest thread
        const char* cl = rt_cmdline(); const char* w = nullptr;
        for (const char* p = cl; *p; p++) if (p[0] == '-' && p[1] == '-' && p[2] == 't' && p[3] == 'r' && p[4] == 'a' && p[5] == 'c' && p[6] == 'e' && p[7] == '=') { w = p + 8; break; }
        if (w) { uint32_t v = 0; for (; *w; w++) { char ch = *w; int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1; if (d < 0) break; v = v * 16 + d; }
                 g_trace_tid = v; g_ppu_watch = 1; }
    }
    {   // --replay=<capture file>: render one captured frame offline and exit, without running the game
        const char* cl = rt_cmdline();
        for (const char* p = cl; *p; p++) if (p[0] == '-' && p[1] == '-' && p[2] == 'r' && p[3] == 'e' && p[4] == 'p' && p[5] == 'l' && p[6] == 'a' && p[7] == 'y' && p[8] == '=') {
            char path[260]; int n = 0; for (p += 9; *p && *p != ' ' && n < 259; p++) path[n++] = *p; path[n] = 0;
            gcm_replay(path); rt_exit_guest(0); }
    }
    HANDLE t = CreateThread(nullptr, 256u << 20, guest_main, nullptr, 0, nullptr);  // deep guest call chains need a big host stack
    rt_thread_register(&g_main, t);
    uint32_t secs = 60;
    {   const char* cl = rt_cmdline();
        for (const char* p = cl; *p; p++) if (p[0] == '-' && p[1] == '-' && p[2] == 't' && p[3] == 'i' && p[4] == 'm' && p[5] == 'e' && p[6] == '=') {
            secs = 0; for (p += 7; *p >= '0' && *p <= '9'; p++) secs = secs * 10 + (*p - '0'); break; } }
    prof_start();
    for (const char* p = rt_cmdline(); *p; p++) if (p[0] == '-' && p[1] == '-' && p[2] == 'p' && p[3] == 'l' && p[4] == 'a' && p[5] == 'y') g_rt_quiet = true;
    { bool timed = false; for (const char* p = rt_cmdline(); *p; p++) if (p[0] == '-' && p[1] == '-' && p[2] == 't' && p[3] == 'i' && p[4] == 'm' && p[5] == 'e' && p[6] == '=') timed = true;
      if (g_rt_quiet && !timed) { WaitForSingleObject(t, 0xFFFFFFFFu); rt_exit_guest(0); } }   // --play: run until the window is closed, no debug dumps
    if (WaitForSingleObject(t, secs ? secs * 1000 : 0xFFFFFFFFu) == WAIT_TIMEOUT) { rt_print("[BOOT] still running after "); rt_print_dec(secs); rt_print(" s, stopping\n"); rt_trace_dump(4000); rt_hits_write(); spu_record_write(); rt_dump_threads(); { void spurs_dump(); rt_print("[SPURS state]\n"); spurs_dump(); } rt_dump("build/dump_data.bin", 0x01000000, 0x00400000); rt_dump("build/dump_stack.bin", 0xD0000000, 0x00800000); rt_dump("build/dump_heap.bin", 0x40000000, 0x01000000); }
    rt_exit_guest(0);
}
