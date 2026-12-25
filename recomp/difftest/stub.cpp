// Runtime stand-in for the differential test of the game code (see difftest.cpp): one copy is linked with each version into a DLL.
#include "ppu.h"
struct Hooks { void (*ind)(PPUContext&, int kind, uint32_t target); void (*stop)(int why); uint64_t* tb; void (*enter)(PPUContext&, uint32_t); };
static Hooks H; extern "C" int _fltused = 0;
volatile uint32_t g_ppu_watch, g_script_on, g_free_pace; volatile uint32_t g_trace_tid; uint32_t* volatile g_hits;
extern "C" uint32_t g_line_ver[65536]; uint32_t g_line_ver[65536];
extern "C" { uint8_t g_dma_lock_state; }
extern "C" void* memset(void* d, int v, size_t n) { __stosb((unsigned char*)d, (unsigned char)v, n); return d; }
extern "C" void* memcpy(void* d, const void* s, size_t n) { __movsb((unsigned char*)d, (const unsigned char*)s, n); return d; }
void rt_watch(PPUContext& c, uint32_t a) { H.enter(c, a); } void rt_trace(PPUContext&, uint32_t) {}
void ppu_call_indirect(PPUContext& c, uint8_t*, uint32_t t) { H.ind(c, 0, t); }
void ppu_syscall(PPUContext& c, uint8_t*) { H.ind(c, 1, (uint32_t)c.r[11]); }
void ppu_trap(PPUContext&, uint8_t*, uint32_t) { H.stop(3); } void ppu_illegal(PPUContext&, uint8_t*, uint32_t, uint32_t) { H.stop(3); }
uint64_t ppu_mftb() { return *H.tb += 1000; }
extern "C" int host_setjmp(void**) { return 0; } void** ppu_host_jmpbuf(uint32_t, bool) { static void* b[64]; return b; } void ppu_longjmp_host(uint32_t) { H.stop(3); }
void rt_vring(uint8_t*) {} void rt_script_frame(PPUContext&, uint8_t*) {} void rt_pace(uint8_t*, uint32_t) {} void ppu_spin_wait() {}
extern "C" __declspec(dllexport) const PPUFuncEntry* dt_init(const Hooks* h, size_t* n) { H = *h; g_ppu_watch = h->enter != 0; *n = g_ppu_func_count; return g_ppu_funcs; }
