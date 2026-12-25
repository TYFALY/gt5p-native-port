// PPU runtime support for recompiled GT5 Prologue code.
// Guest memory: 4 GiB host reservation, big-endian, accessed at m + (uint32_t)ea.
#pragma once
#include <stdint.h>
#include <stddef.h>

struct alignas(16) V128 { uint8_t b[16]; };  // big-endian byte order: b[0] is element 0's MSB

struct PPUContext {
    uint64_t r[32];
    double   f[32];
    V128     v[32];
    uint8_t  cr[32];          // one byte per CR bit (0/1), bit i = CR field i/4, bit i%4 (lt,gt,eq,so)
    uint64_t lr, ctr;
    uint8_t  xer_so, xer_ov, xer_ca;
    uint32_t fpscr, vrsave;
    uint32_t res_addr; uint64_t res_val; bool res_valid;
    uint32_t thread_id;
};

typedef void (*PPUFunc)(PPUContext&, uint8_t*);
struct PPUFuncEntry { uint32_t addr; PPUFunc fn; };
extern const PPUFuncEntry g_ppu_funcs[];
extern const size_t g_ppu_func_count;

// Argument is the bare 8-digit hex address (always starts with a digit): PPU_FUNC(0001ABCD) -> f_0001ABCD
// PPU_FAST (build.sh, generated code only): the register file never overlaps guest memory, so the compiler may keep guest registers in host registers
// between calls. Guest loads and stores are volatile then: other threads and the SPUs see and make every access, in program order, as on the console.
// The asm names keep the plain linker name: the hint would become part of it.
#ifdef PPU_FAST
#define PPU_VOL volatile
#define PPU_DECL(a) void f_##a(PPUContext& __restrict c, uint8_t* m) asm("?f_" #a "@@YAXAEAUPPUContext@@PEAE@Z")
#define PPU_FUNC(a) PPU_DECL(a); void f_##a(PPUContext& __restrict c, uint8_t* m)
#else
#define PPU_VOL
#define PPU_DECL(a) void f_##a(PPUContext& c, uint8_t* m)
#define PPU_FUNC(a) void f_##a(PPUContext& c, uint8_t* m)
#endif
extern volatile uint32_t g_trace_tid; void rt_trace(PPUContext& c, uint32_t addr); void rt_trace_dump(int n);
extern uint32_t* volatile g_hits;   // --hits=N: per-function entry counts from flip N, index (addr - 0x10000) >> 2
extern volatile uint32_t g_ppu_watch;   // 1 while either of the two is in use: a single check per function
#ifdef PPU_FAST
#define PPU_TRACE(a) do { if (__builtin_expect(g_ppu_watch, 0)) rt_watch(c, 0x##a); } while (0)
void rt_watch(PPUContext& c, uint32_t addr);
#else
#define PPU_TRACE(a) do { if (__builtin_expect(c.thread_id == g_trace_tid, 0)) rt_trace(c, 0x##a); uint32_t* h_ = g_hits; if (__builtin_expect(h_ != nullptr, 0)) h_[(0x##a - 0x10000u) >> 2]++; } while (0)
#endif

// runtime entry points (runtime.cpp)
void ppu_call_indirect(PPUContext& c, uint8_t* m, uint32_t addr);
void ppu_syscall(PPUContext& c, uint8_t* m);
[[noreturn]] void ppu_trap(PPUContext& c, uint8_t* m, uint32_t addr);
[[noreturn]] void ppu_illegal(PPUContext& c, uint8_t* m, uint32_t addr, uint32_t word);
uint64_t ppu_mftb();
// guest setjmp/longjmp support: host jump buffer bound to a guest jmp_buf address
void** ppu_host_jmpbuf(uint32_t guest_jb, bool create);
[[noreturn]] void ppu_longjmp_host(uint32_t guest_jb);
extern "C" __attribute__((returns_twice)) int host_setjmp(void** buf);
extern "C" [[noreturn]] void host_longjmp(void** buf, int val);
#ifdef PPU_FAST   // a longjmp must find every guest register in memory, and what follows must read them again
#define host_setjmp(b) do { void** b_ = (b); asm volatile("" : "+m"(c)); host_setjmp(b_); asm volatile("" : "+m"(c)); } while (0)
#endif

// ---- memory
typedef uint16_t __attribute__((aligned(1), may_alias)) pu16; typedef uint32_t __attribute__((aligned(1), may_alias)) pu32; typedef uint64_t __attribute__((aligned(1), may_alias)) pu64;
static inline uint8_t  ld8 (uint8_t* m, uint32_t a) { return *(PPU_VOL uint8_t*)(m + a); }
static inline uint16_t ld16(uint8_t* m, uint32_t a) { return __builtin_bswap16(*(PPU_VOL pu16*)(m + a)); }
static inline uint32_t ld32(uint8_t* m, uint32_t a) { return __builtin_bswap32(*(PPU_VOL pu32*)(m + a)); }
static inline uint64_t ld64(uint8_t* m, uint32_t a) { return __builtin_bswap64(*(PPU_VOL pu64*)(m + a)); }
static inline uint16_t ld16le(uint8_t* m, uint32_t a) { return *(PPU_VOL pu16*)(m + a); }
static inline uint32_t ld32le(uint8_t* m, uint32_t a) { return *(PPU_VOL pu32*)(m + a); }
static inline void st8 (uint8_t* m, uint32_t a, uint64_t v) { *(PPU_VOL uint8_t*)(m + a) = (uint8_t)v; }
static inline void st16(uint8_t* m, uint32_t a, uint64_t v) { *(PPU_VOL pu16*)(m + a) = __builtin_bswap16((uint16_t)v); }
static inline void st32(uint8_t* m, uint32_t a, uint64_t v) { *(PPU_VOL pu32*)(m + a) = __builtin_bswap32((uint32_t)v); }
static inline void st64(uint8_t* m, uint32_t a, uint64_t v) { *(PPU_VOL pu64*)(m + a) = __builtin_bswap64(v); }
static inline void st16le(uint8_t* m, uint32_t a, uint16_t v) { *(PPU_VOL pu16*)(m + a) = v; }
static inline void st32le(uint8_t* m, uint32_t a, uint32_t v) { *(PPU_VOL pu32*)(m + a) = v; }

static inline uint64_t ppu_f2u(double d) { uint64_t u; __builtin_memcpy(&u, &d, 8); return u; }
static inline double   ppu_u2f(uint64_t u) { double d; __builtin_memcpy(&d, &u, 8); return d; }
static inline double ldf32(uint8_t* m, uint32_t a) { uint32_t u = ld32(m, a); float f; __builtin_memcpy(&f, &u, 4); return f; }
static inline double ldf64(uint8_t* m, uint32_t a) { return ppu_u2f(ld64(m, a)); }
static inline void stf32(uint8_t* m, uint32_t a, double d) { float f = (float)d; uint32_t u; __builtin_memcpy(&u, &f, 4); st32(m, a, u); }
static inline void stf64(uint8_t* m, uint32_t a, double d) { st64(m, a, ppu_f2u(d)); }
static inline double ppu_round_s(double d) { return (double)(float)d; }

// ---- condition register
static inline void ppu_setcr(PPUContext& c, int f, bool lt, bool gt, bool eq) {
    c.cr[f * 4 + 0] = lt; c.cr[f * 4 + 1] = gt; c.cr[f * 4 + 2] = eq; c.cr[f * 4 + 3] = c.xer_so;
}
static inline void ppu_cmp_s(PPUContext& c, int f, int64_t a, int64_t b) { ppu_setcr(c, f, a < b, a > b, a == b); }
static inline void ppu_cmp_u(PPUContext& c, int f, uint64_t a, uint64_t b) { ppu_setcr(c, f, a < b, a > b, a == b); }
static inline void ppu_cr0(PPUContext& c, int64_t v) { ppu_cmp_s(c, 0, v, 0); }
static inline void ppu_cr1(PPUContext& c) { for (int i = 0; i < 4; i++) c.cr[4 + i] = (c.fpscr >> (31 - i)) & 1; }
static inline void ppu_fcmp(PPUContext& c, int f, double a, double b) {
    bool un = __builtin_isnan(a) || __builtin_isnan(b);
    c.cr[f * 4 + 0] = !un && a < b; c.cr[f * 4 + 1] = !un && a > b; c.cr[f * 4 + 2] = !un && a == b; c.cr[f * 4 + 3] = un;
}
static inline uint64_t ppu_get_cr(PPUContext& c) {
    uint32_t v = 0; for (int i = 0; i < 32; i++) v |= (uint32_t)c.cr[i] << (31 - i); return v;
}
static inline uint64_t ppu_get_cr24(PPUContext& c) { uint32_t v = 0; for (int i = 8; i < 20; i++) v |= (uint32_t)c.cr[i] << (31 - i); return v; }   // only the preserved fields
static inline void ppu_crcopy(PPUContext& a, const PPUContext& b, int f) { a.cr[f * 4] = b.cr[f * 4]; a.cr[f * 4 + 1] = b.cr[f * 4 + 1]; a.cr[f * 4 + 2] = b.cr[f * 4 + 2]; a.cr[f * 4 + 3] = b.cr[f * 4 + 3]; }
static inline void ppu_set_cr(PPUContext& c, uint32_t v, uint32_t fxm) {
    for (int f = 0; f < 8; f++) if (fxm & (0x80 >> f)) for (int i = 0; i < 4; i++) c.cr[f * 4 + i] = (v >> (31 - (f * 4 + i))) & 1;
}
static inline uint64_t ppu_get_xer(PPUContext& c) { return ((uint64_t)c.xer_so << 31) | ((uint64_t)c.xer_ov << 30) | ((uint64_t)c.xer_ca << 29); }
static inline void ppu_set_xer(PPUContext& c, uint64_t v) { c.xer_so = (v >> 31) & 1; c.xer_ov = (v >> 30) & 1; c.xer_ca = (v >> 29) & 1; }

// ---- integer helpers
static inline uint64_t ppu_addc(PPUContext& c, uint64_t a, uint64_t b, uint64_t cin) {
    unsigned __int128 r = (unsigned __int128)a + b + cin; c.xer_ca = (uint8_t)(r >> 64); return (uint64_t)r;
}
static inline uint64_t ppu_rotl64(uint64_t x, int n) { n &= 63; return n ? (x << n) | (x >> (64 - n)) : x; }
static inline uint64_t ppu_rotl32(uint64_t x, int n) { uint64_t d = (x & 0xffffffffull) | (x << 32); return ppu_rotl64(d, n & 31); }
static inline uint64_t ppu_cntlzw(uint64_t x) { uint32_t v = (uint32_t)x; return v ? __builtin_clz(v) : 32; }
static inline uint64_t ppu_cntlzd(uint64_t x) { return x ? __builtin_clzll(x) : 64; }
static inline uint64_t ppu_slw(uint64_t s, uint64_t b) { unsigned n = b & 63; return n > 31 ? 0 : (uint32_t)((uint32_t)s << n); }
static inline uint64_t ppu_srw(uint64_t s, uint64_t b) { unsigned n = b & 63; return n > 31 ? 0 : ((uint32_t)s >> n); }
static inline uint64_t ppu_sld(uint64_t s, uint64_t b) { unsigned n = b & 127; return n > 63 ? 0 : s << n; }
static inline uint64_t ppu_srd(uint64_t s, uint64_t b) { unsigned n = b & 127; return n > 63 ? 0 : s >> n; }
static inline uint64_t ppu_sraw(PPUContext& c, uint64_t s, int n) {
    int32_t v = (int32_t)s;
    if (n > 31) { c.xer_ca = v < 0; return (uint64_t)(int64_t)(v < 0 ? -1 : 0); }
    c.xer_ca = v < 0 && n && ((uint32_t)v & ((1u << n) - 1)); return (uint64_t)(int64_t)(v >> n);
}
static inline uint64_t ppu_srad(PPUContext& c, uint64_t s, int n) {
    int64_t v = (int64_t)s;
    if (n > 63) { c.xer_ca = v < 0; return v < 0 ? ~0ull : 0; }
    c.xer_ca = v < 0 && n && (s & ((1ull << n) - 1)); return (uint64_t)(v >> n);
}
static inline uint64_t ppu_mulhd(uint64_t a, uint64_t b) { return (uint64_t)(((__int128)(int64_t)a * (int64_t)b) >> 64); }
static inline uint64_t ppu_mulhdu(uint64_t a, uint64_t b) { return (uint64_t)(((unsigned __int128)a * b) >> 64); }
static inline uint64_t ppu_divw(uint64_t a, uint64_t b) {
    int32_t x = (int32_t)a, y = (int32_t)b; if (!y || (x == INT32_MIN && y == -1)) return 0; return (uint64_t)(uint32_t)(x / y);
}
static inline uint64_t ppu_divwu(uint64_t a, uint64_t b) { uint32_t y = (uint32_t)b; return y ? (uint32_t)a / y : 0; }
static inline uint64_t ppu_divd(uint64_t a, uint64_t b) {
    int64_t x = (int64_t)a, y = (int64_t)b; if (!y || (x == INT64_MIN && y == -1)) return 0; return (uint64_t)(x / y);
}
static inline uint64_t ppu_divdu(uint64_t a, uint64_t b) { return b ? a / b : 0; }
static inline bool ppu_trap_cond(int to, uint64_t a, uint64_t b) {
    return ((to & 16) && (int64_t)a < (int64_t)b) || ((to & 8) && (int64_t)a > (int64_t)b) || ((to & 4) && a == b) ||
           ((to & 2) && a < b) || ((to & 1) && a > b);
}

// ---- floating point conversions (round to nearest for fctiw/fctid)
static inline int32_t ppu_sat32(double d) { if (__builtin_isnan(d) || d <= -2147483648.0) return INT32_MIN; if (d >= 2147483647.0) return INT32_MAX; return (int32_t)d; }
static inline int64_t ppu_sat64(double d) { if (__builtin_isnan(d) || d <= -9223372036854775808.0) return INT64_MIN; if (d >= 9223372036854775807.0) return INT64_MAX; return (int64_t)d; }
static inline int32_t ppu_fctiwz(double d) { return ppu_sat32(__builtin_trunc(d)); }
static inline int32_t ppu_fctiw(double d) { return ppu_sat32(__builtin_nearbyint(d)); }
static inline int64_t ppu_fctidz(double d) { return ppu_sat64(__builtin_trunc(d)); }
static inline int64_t ppu_fctid(double d) { return ppu_sat64(__builtin_nearbyint(d)); }

// ---- atomics (lwarx/stwcx. as compare-and-swap on the reserved value). Every atomic writer of guest memory, PPU or
// SPU, holds g_dma_lock_state and bumps the version of the 128-byte line: without the lock a stwcx. can land between
// a PUTLLC's compare and its copy and be overwritten, and without the version a PUTLLC succeeds on an ABA'd line.
extern "C" uint8_t g_dma_lock_state;
extern "C" uint32_t g_line_ver[65536];
static inline uint32_t* line_ver(uint32_t ea) { return &g_line_ver[(ea >> 7) & 0xFFFF]; }
static inline void atom_lock() {
    while (__atomic_exchange_n(&g_dma_lock_state, 1, __ATOMIC_ACQUIRE)) { while (*(volatile uint8_t*)&g_dma_lock_state) __builtin_ia32_pause(); }
}
static inline void atom_unlock() { __atomic_store_n(&g_dma_lock_state, 0, __ATOMIC_RELEASE); }
static inline uint64_t ppu_lwarx(PPUContext& c, uint8_t* m, uint32_t a) {
    c.res_addr = a; c.res_val = ld32(m, a); c.res_valid = true; return c.res_val;
}
static inline uint64_t ppu_ldarx(PPUContext& c, uint8_t* m, uint32_t a) {
    c.res_addr = a; c.res_val = ld64(m, a); c.res_valid = true; return c.res_val;
}
static inline void ppu_stwcx(PPUContext& c, uint8_t* m, uint32_t a, uint32_t v) {
    bool ok = false;
    if (c.res_valid && c.res_addr == a) {
        uint32_t expect = __builtin_bswap32((uint32_t)c.res_val);
        atom_lock();
        ok = __atomic_compare_exchange_n((uint32_t*)(m + a), &expect, __builtin_bswap32(v), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        if (ok) ++*line_ver(a);
        atom_unlock();
    }
    c.res_valid = false; ppu_setcr(c, 0, false, false, ok);
}
static inline void ppu_stdcx(PPUContext& c, uint8_t* m, uint32_t a, uint64_t v) {
    bool ok = false;
    if (c.res_valid && c.res_addr == a) {
        uint64_t expect = __builtin_bswap64(c.res_val);
        atom_lock();
        ok = __atomic_compare_exchange_n((uint64_t*)(m + a), &expect, __builtin_bswap64(v), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        if (ok) ++*line_ver(a);
        atom_unlock();
    }
    c.res_valid = false; ppu_setcr(c, 0, false, false, ok);
}
// For code with the registers in local variables (ppulocal.py): the reservation stays in the thread's context C, the result goes to the local cr0.
static inline void ppu_stwcx_l(PPUContext& C, PPUContext& c, uint8_t* m, uint32_t a, uint32_t v) { ppu_stwcx(C, m, a, v); __builtin_memcpy(&c.cr[0], &C.cr[0], 4); }
static inline void ppu_stdcx_l(PPUContext& C, PPUContext& c, uint8_t* m, uint32_t a, uint64_t v) { ppu_stdcx(C, m, a, v); __builtin_memcpy(&c.cr[0], &C.cr[0], 4); }
static inline void ppu_fence() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static inline void ppu_dcbz(uint8_t* m, uint32_t a) { __builtin_memset(m + (a & ~127u), 0, 128); }  // Cell PPU cache line = 128 bytes
static inline void ppu_lswi(PPUContext& c, uint8_t* m, int rt, uint32_t ea, int nb) {
    int r = rt - 1, i = 0;
    while (nb > 0) { if (i == 0) { r = (r + 1) & 31; c.r[r] = 0; } c.r[r] |= (uint64_t)m[ea++] << (24 - i); i = (i + 8) & 31; nb--; }
}
static inline void ppu_stswi(PPUContext& c, uint8_t* m, int rs, uint32_t ea, int nb) {
    int r = rs - 1, i = 0;
    while (nb > 0) { if (i == 0) r = (r + 1) & 31; m[ea++] = (uint8_t)(c.r[r] >> (24 - i)); i = (i + 8) & 31; nb--; }
}

// ---- VMX (element order is big-endian: word 0 = bytes 0..3)
static inline uint32_t vw(const V128& v, int i) { uint32_t x; __builtin_memcpy(&x, v.b + 4 * i, 4); return __builtin_bswap32(x); }
static inline void vsw(V128& v, int i, uint32_t x) { x = __builtin_bswap32(x); __builtin_memcpy(v.b + 4 * i, &x, 4); }
static inline float vf(const V128& v, int i) { uint32_t u = vw(v, i); float f; __builtin_memcpy(&f, &u, 4); return f; }
static inline void vsf(V128& v, int i, float f) { uint32_t u; __builtin_memcpy(&u, &f, 4); vsw(v, i, u); }
#define VLOOP4(expr) do { V128 r_; for (int i = 0; i < 4; i++) { expr; } c.v[d] = r_; } while (0)
static inline void ppu_lvx(PPUContext& c, uint8_t* m, int d, uint32_t ea) { __builtin_memcpy(c.v[d].b, m + (ea & ~15u), 16); }
static inline void ppu_stvx(PPUContext& c, uint8_t* m, int s, uint32_t ea) { __builtin_memcpy(m + (ea & ~15u), c.v[s].b, 16); }
static inline void ppu_lvlx(PPUContext& c, uint8_t* m, int d, uint32_t ea) {
    V128 r{}; unsigned n = 16 - (ea & 15); __builtin_memcpy(r.b, m + ea, n); c.v[d] = r;
}
static inline void ppu_lvrx(PPUContext& c, uint8_t* m, int d, uint32_t ea) {
    V128 r{}; unsigned n = ea & 15; if (n) __builtin_memcpy(r.b + 16 - n, m + (ea & ~15u), n); c.v[d] = r;
}
static inline void ppu_stvlx(PPUContext& c, uint8_t* m, int s, uint32_t ea) { unsigned n = 16 - (ea & 15); __builtin_memcpy(m + ea, c.v[s].b, n); }
static inline void ppu_stvrx(PPUContext& c, uint8_t* m, int s, uint32_t ea) { unsigned n = ea & 15; if (n) __builtin_memcpy(m + (ea & ~15u), c.v[s].b + 16 - n, n); }
static inline void ppu_lvsl(PPUContext& c, uint8_t*, int d, uint32_t ea) { for (int i = 0; i < 16; i++) c.v[d].b[i] = (uint8_t)((ea & 15) + i); }
static inline void ppu_lvsr(PPUContext& c, uint8_t*, int d, uint32_t ea) { for (int i = 0; i < 16; i++) c.v[d].b[i] = (uint8_t)(16 - (ea & 15) + i); }
static inline void ppu_lvebx(PPUContext& c, uint8_t* m, int d, uint32_t ea) { c.v[d].b[ea & 15] = m[ea]; }
static inline void ppu_lvehx(PPUContext& c, uint8_t* m, int d, uint32_t ea) { ea &= ~1u; __builtin_memcpy(c.v[d].b + (ea & 15), m + ea, 2); }
static inline void ppu_lvewx(PPUContext& c, uint8_t* m, int d, uint32_t ea) { ea &= ~3u; __builtin_memcpy(c.v[d].b + (ea & 15), m + ea, 4); }
static inline void ppu_stvebx(PPUContext& c, uint8_t* m, int s, uint32_t ea) { m[ea] = c.v[s].b[ea & 15]; }
static inline void ppu_stvehx(PPUContext& c, uint8_t* m, int s, uint32_t ea) { ea &= ~1u; __builtin_memcpy(m + ea, c.v[s].b + (ea & 15), 2); }
static inline void ppu_stvewx(PPUContext& c, uint8_t* m, int s, uint32_t ea) { ea &= ~3u; __builtin_memcpy(m + ea, c.v[s].b + (ea & 15), 4); }

static inline void ppu_vmaddfp(PPUContext& c, int d, int a, int cc, int b) { VLOOP4(vsf(r_, i, __builtin_fmaf(vf(c.v[a], i), vf(c.v[cc], i), vf(c.v[b], i)))); }
static inline void ppu_vnmsubfp(PPUContext& c, int d, int a, int cc, int b) { VLOOP4(vsf(r_, i, -__builtin_fmaf(vf(c.v[a], i), vf(c.v[cc], i), -vf(c.v[b], i)))); }
static inline void ppu_vaddfp(PPUContext& c, int d, int a, int b) { VLOOP4(vsf(r_, i, vf(c.v[a], i) + vf(c.v[b], i))); }
static inline void ppu_vsubfp(PPUContext& c, int d, int a, int b) { VLOOP4(vsf(r_, i, vf(c.v[a], i) - vf(c.v[b], i))); }
static inline void ppu_vmaxfp(PPUContext& c, int d, int a, int b) { VLOOP4(vsf(r_, i, __builtin_fmax(vf(c.v[a], i), vf(c.v[b], i)))); }
static inline void ppu_vminfp(PPUContext& c, int d, int a, int b) { VLOOP4(vsf(r_, i, __builtin_fmin(vf(c.v[a], i), vf(c.v[b], i)))); }
static inline void ppu_vrefp(PPUContext& c, int d, int b) { VLOOP4(vsf(r_, i, 1.0f / vf(c.v[b], i))); }
static inline void ppu_vrsqrtefp(PPUContext& c, int d, int b) { VLOOP4(vsf(r_, i, 1.0f / __builtin_sqrt(vf(c.v[b], i)))); }
static inline void ppu_vrfiz(PPUContext& c, int d, int b) { VLOOP4(vsf(r_, i, __builtin_trunc(vf(c.v[b], i)))); }
static inline void ppu_vrfin(PPUContext& c, int d, int b) { VLOOP4(vsf(r_, i, __builtin_nearbyint(vf(c.v[b], i)))); }
static inline void ppu_vand(PPUContext& c, int d, int a, int b) { VLOOP4(vsw(r_, i, vw(c.v[a], i) & vw(c.v[b], i))); }
static inline void ppu_vandc(PPUContext& c, int d, int a, int b) { VLOOP4(vsw(r_, i, vw(c.v[a], i) & ~vw(c.v[b], i))); }
static inline void ppu_vor(PPUContext& c, int d, int a, int b) { VLOOP4(vsw(r_, i, vw(c.v[a], i) | vw(c.v[b], i))); }
static inline void ppu_vxor(PPUContext& c, int d, int a, int b) { VLOOP4(vsw(r_, i, vw(c.v[a], i) ^ vw(c.v[b], i))); }
static inline void ppu_vnor(PPUContext& c, int d, int a, int b) { VLOOP4(vsw(r_, i, ~(vw(c.v[a], i) | vw(c.v[b], i)))); }
static inline void ppu_vslw(PPUContext& c, int d, int a, int b) { VLOOP4(vsw(r_, i, vw(c.v[a], i) << (vw(c.v[b], i) & 31))); }
static inline void ppu_vsrw(PPUContext& c, int d, int a, int b) { VLOOP4(vsw(r_, i, vw(c.v[a], i) >> (vw(c.v[b], i) & 31))); }
static inline void ppu_vsraw(PPUContext& c, int d, int a, int b) { VLOOP4(vsw(r_, i, (uint32_t)((int32_t)vw(c.v[a], i) >> (vw(c.v[b], i) & 31)))); }
static inline void ppu_vadduwm(PPUContext& c, int d, int a, int b) { VLOOP4(vsw(r_, i, vw(c.v[a], i) + vw(c.v[b], i))); }
static inline void ppu_vsubuwm(PPUContext& c, int d, int a, int b) { VLOOP4(vsw(r_, i, vw(c.v[a], i) - vw(c.v[b], i))); }
static inline void ppu_vmrghw(PPUContext& c, int d, int a, int b) { V128 r; vsw(r, 0, vw(c.v[a], 0)); vsw(r, 1, vw(c.v[b], 0)); vsw(r, 2, vw(c.v[a], 1)); vsw(r, 3, vw(c.v[b], 1)); c.v[d] = r; }
static inline void ppu_vmrglw(PPUContext& c, int d, int a, int b) { V128 r; vsw(r, 0, vw(c.v[a], 2)); vsw(r, 1, vw(c.v[b], 2)); vsw(r, 2, vw(c.v[a], 3)); vsw(r, 3, vw(c.v[b], 3)); c.v[d] = r; }
static inline void ppu_vspltw(PPUContext& c, int d, int b, int u) { uint32_t x = vw(c.v[b], u & 3); VLOOP4(vsw(r_, i, x)); }
static inline void ppu_vsplth(PPUContext& c, int d, int b, int u) { V128 r; for (int i = 0; i < 8; i++) { r.b[2 * i] = c.v[b].b[2 * (u & 7)]; r.b[2 * i + 1] = c.v[b].b[2 * (u & 7) + 1]; } c.v[d] = r; }
static inline void ppu_vspltb(PPUContext& c, int d, int b, int u) { V128 r; __builtin_memset(r.b, c.v[b].b[u & 15], 16); c.v[d] = r; }
static inline void ppu_vspltisb(PPUContext& c, int d, int s) { __builtin_memset(c.v[d].b, (int8_t)s, 16); }
static inline void ppu_vspltish(PPUContext& c, int d, int s) { for (int i = 0; i < 8; i++) { c.v[d].b[2 * i] = (uint8_t)((int16_t)s >> 8); c.v[d].b[2 * i + 1] = (uint8_t)s; } }
static inline void ppu_vspltisw(PPUContext& c, int d, int s) { VLOOP4(vsw(r_, i, (uint32_t)s)); }
static inline void ppu_vcfsx(PPUContext& c, int d, int b, int u) { VLOOP4(vsf(r_, i, __builtin_ldexp((float)(int32_t)vw(c.v[b], i), -u))); }
static inline void ppu_vcfux(PPUContext& c, int d, int b, int u) { VLOOP4(vsf(r_, i, __builtin_ldexp((float)vw(c.v[b], i), -u))); }
static inline void ppu_vctsxs(PPUContext& c, int d, int b, int u) { VLOOP4(vsw(r_, i, (uint32_t)ppu_sat32(__builtin_trunc(__builtin_ldexp((double)vf(c.v[b], i), u))))); }
static inline void ppu_vctuxs(PPUContext& c, int d, int b, int u) {
    VLOOP4(double x = __builtin_trunc(__builtin_ldexp((double)vf(c.v[b], i), u)); vsw(r_, i, __builtin_isnan(x) || x <= 0 ? 0u : x >= 4294967295.0 ? 0xffffffffu : (uint32_t)x));
}
static inline void ppu_vperm(PPUContext& c, int d, int a, int b, int cc) {
    uint8_t src[32]; __builtin_memcpy(src, c.v[a].b, 16); __builtin_memcpy(src + 16, c.v[b].b, 16);
    V128 r; for (int i = 0; i < 16; i++) r.b[i] = src[c.v[cc].b[i] & 31]; c.v[d] = r;
}
static inline void ppu_vsel(PPUContext& c, int d, int a, int b, int cc) { V128 r; for (int i = 0; i < 16; i++) r.b[i] = (c.v[b].b[i] & c.v[cc].b[i]) | (c.v[a].b[i] & ~c.v[cc].b[i]); c.v[d] = r; }
static inline void ppu_vsldoi(PPUContext& c, int d, int a, int b, int sh) {
    uint8_t src[32]; __builtin_memcpy(src, c.v[a].b, 16); __builtin_memcpy(src + 16, c.v[b].b, 16); __builtin_memcpy(c.v[d].b, src + sh, 16);
}
static inline void ppu_vsum4sbs(PPUContext& c, int d, int a, int b) {
    VLOOP4(int64_t s = (int32_t)vw(c.v[b], i); for (int k = 0; k < 4; k++) s += (int8_t)c.v[a].b[4 * i + k];
           vsw(r_, i, (uint32_t)(s > INT32_MAX ? INT32_MAX : s < INT32_MIN ? INT32_MIN : s)));
}
static inline void ppu_vsumsws(PPUContext& c, int d, int a, int b) {
    int64_t s = (int32_t)vw(c.v[b], 3); for (int k = 0; k < 4; k++) s += (int32_t)vw(c.v[a], k);
    V128 r{}; vsw(r, 3, (uint32_t)(s > INT32_MAX ? INT32_MAX : s < INT32_MIN ? INT32_MIN : s)); c.v[d] = r;
}
static inline void ppu_vcmp_cr6(PPUContext& c, const V128& r) {
    bool all = true, none = true; for (int i = 0; i < 16; i++) { all &= r.b[i] == 0xff; none &= r.b[i] == 0; }
    c.cr[24] = all; c.cr[25] = 0; c.cr[26] = none; c.cr[27] = 0;
}
#define VCMPW(name, cond) static inline void ppu_##name(PPUContext& c, int d, int a, int b, bool rc) { \
    V128 r; for (int i = 0; i < 4; i++) vsw(r, i, (cond) ? 0xffffffffu : 0u); c.v[d] = r; if (rc) ppu_vcmp_cr6(c, r); }
VCMPW(vcmpeqfp, vf(c.v[a], i) == vf(c.v[b], i))
VCMPW(vcmpgefp, vf(c.v[a], i) >= vf(c.v[b], i))
VCMPW(vcmpgtfp, vf(c.v[a], i) > vf(c.v[b], i))
VCMPW(vcmpequw, vw(c.v[a], i) == vw(c.v[b], i))
VCMPW(vcmpgtsw, (int32_t)vw(c.v[a], i) > (int32_t)vw(c.v[b], i))
static inline void ppu_vcmpbfp(PPUContext& c, int d, int a, int b, bool rc) {
    V128 r; bool inb = true;
    for (int i = 0; i < 4; i++) {
        float x = vf(c.v[a], i), y = vf(c.v[b], i); uint32_t v = 0;
        if (!(x <= y)) v |= 0x80000000u; if (!(x >= -y)) v |= 0x40000000u; inb &= v == 0; vsw(r, i, v);
    }
    c.v[d] = r; if (rc) { c.cr[24] = 0; c.cr[25] = 0; c.cr[26] = inb; c.cr[27] = 0; }
}
static inline void ppu_vcmpgtub(PPUContext& c, int d, int a, int b, bool rc) {
    V128 r; for (int i = 0; i < 16; i++) r.b[i] = c.v[a].b[i] > c.v[b].b[i] ? 0xff : 0; c.v[d] = r; if (rc) ppu_vcmp_cr6(c, r);
}
static inline void ppu_mfvscr(PPUContext& c, int d) { __builtin_memset(c.v[d].b, 0, 16); }
