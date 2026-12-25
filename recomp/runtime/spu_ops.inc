// SPU instruction semantics, shared by the interpreter (spu.cpp) and the recompiled blocks (gen_spu/*.cpp).
#define SPUOP static inline __attribute__((always_inline))

static inline uint32_t RT(uint32_t w) { return w & 127; }
static inline uint32_t RA(uint32_t w) { return (w >> 7) & 127; }
static inline uint32_t RB(uint32_t w) { return (w >> 14) & 127; }
static inline uint32_t RC(uint32_t w) { return w & 127; }          // RRR: rc in low bits
static inline uint32_t RT4(uint32_t w) { return (w >> 21) & 127; } // RRR: rt
static inline int32_t I7(uint32_t w) { int32_t v = (w >> 14) & 127; return v & 64 ? v - 128 : v; }
static inline int32_t I10(uint32_t w) { int32_t v = (w >> 14) & 1023; return v & 512 ? v - 1024 : v; }
static inline int32_t I16(uint32_t w) { int32_t v = (w >> 7) & 0xFFFF; return v & 0x8000 ? v - 0x10000 : v; }
static inline uint32_t U16(uint32_t w) { return (w >> 7) & 0xFFFF; }
static inline uint32_t I18(uint32_t w) { return (w >> 7) & 0x3FFFF; }

#ifdef SPU_LOCAL_REGS   // recompiled blocks: registers live in a local array of the block function (rf), written back on exit
#define SPU_RFA , SPUReg* rf
#define SPU_RFP , rf
#define R(n) rf[n]
#else
#define SPU_RFA
#define SPU_RFP
#define R(n) t.gpr[n]
#endif
static inline uint32_t pref(const SPUReg& r) { return r.w[3]; }

static inline __m128i VI(const SPUReg& r) { return _mm_load_si128((const __m128i*)&r); }
static inline __m128 VF(const SPUReg& r) { return _mm_load_ps(r.f); }
static inline void SVI(SPUReg& r, __m128i v) { _mm_store_si128((__m128i*)&r, v); }
static inline void SVF(SPUReg& r, __m128 v) { _mm_store_ps(r.f, v); }
static inline __m128i bswap128(__m128i v) { return _mm_shuffle_epi8(v, _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15)); }
// ---- local store access
static inline void ls_load(SPUThread& t, SPUReg& r, uint32_t a) {
    a &= 0x3FFF0;
    SVI(r, bswap128(_mm_load_si128((const __m128i*)(t.ls + a))));
}
static inline void ls_store(SPUThread& t, const SPUReg& r, uint32_t a) {
    a &= 0x3FFF0;
    const __m128i v = bswap128(VI(r));
    if (__builtin_expect(t.code_map[a >> 4], 0)) spu_code_store(t, a, v);   // before the store: only a changed code word matters
    _mm_store_si128((__m128i*)(t.ls + a), v);
}
// BE byte i of a register
static inline uint8_t& BB(SPUReg& r, int i) { return r.b[15 - i]; }

static void __attribute__((noinline)) halt(SPUThread& t, const char* why, uint32_t w) {
    rt_print("[SPU] "); rt_print(why); rt_print(" at "); rt_print_hex(t.pc, 5); rt_print(" word "); rt_print_hex(w, 8);
    rt_print("\n");
    t.stop_request = true; t.stop_code = 0xFFFFFFFF;
}

// ================= RRR
SPUOP void op_selb(SPUThread& t SPU_RFA, uint32_t w) { __m128i a = VI(R(RA(w))), b = VI(R(RB(w))), c = VI(R(RC(w)));
#ifdef __AVX512VL__
    SVI(R(RT4(w)), _mm_ternarylogic_epi64(c, b, a, 0xCA)); }
#else
    SVI(R(RT4(w)), _mm_or_si128(_mm_and_si128(c, b), _mm_andnot_si128(c, a))); }
#endif
SPUOP void op_shufb(SPUThread& t SPU_RFA, uint32_t w) {
    __m128i a = _mm_load_si128((const __m128i*)&R(RA(w))), b = _mm_load_si128((const __m128i*)&R(RB(w))), c = _mm_load_si128((const __m128i*)&R(RC(w)));
#ifdef __AVX512VBMI__   // one instruction picks from both registers; control bytes 80.. (rare: constants 00, FF, 80) are filled in from a table
    __m128i sel = _mm_xor_si128(c, _mm_set1_epi8(15)), spec = _mm_shuffle_epi8(_mm_set_epi8((char)0x80, (char)0x80, -1, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0), _mm_and_si128(_mm_srli_epi16(c, 4), _mm_set1_epi8(15)));
    _mm_store_si128((__m128i*)&R(RT4(w)), _mm_mask_mov_epi8(_mm_permutex2var_epi8(a, sel, b), _mm_movepi8_mask(c), spec)); return;
#endif
    __m128i idx = _mm_andnot_si128(c, _mm_set1_epi8(15));
    __m128i r = _mm_blendv_epi8(_mm_shuffle_epi8(a, idx), _mm_shuffle_epi8(b, idx), _mm_slli_epi16(c, 3));
    __m128i top = _mm_and_si128(c, _mm_set1_epi8((char)0xE0));
    r = _mm_andnot_si128(_mm_cmpgt_epi8(_mm_setzero_si128(), c), r);
    r = _mm_or_si128(r, _mm_cmpeq_epi8(top, _mm_set1_epi8((char)0xC0)));
    r = _mm_or_si128(r, _mm_and_si128(_mm_cmpeq_epi8(top, _mm_set1_epi8((char)0xE0)), _mm_set1_epi8((char)0x80)));
    _mm_store_si128((__m128i*)&R(RT4(w)), r);
}
// Written with intrinsics on purpose: the same as loops over the lanes came out of the compiler as one lane after the other, compares and conversions above all.
static inline __m128i v32(int32_t x) { return _mm_set1_epi32(x); }
static inline __m128i v16(int32_t x) { return _mm_set1_epi16((int16_t)x); }
static inline __m128i v8(int32_t x) { return _mm_set1_epi8((int8_t)x); }
static inline __m128i lo16(__m128i x) { return _mm_and_si128(x, _mm_set1_epi32(0xFFFF)); }
static inline __m128i muls16(__m128i x, __m128i y) { return _mm_madd_epi16(lo16(x), lo16(y)); }        // signed low halves
static inline __m128i mulu16(__m128i x, __m128i y) { return _mm_mullo_epi32(lo16(x), lo16(y)); }        // unsigned low halves
static inline __m128i gtu32(__m128i x, __m128i y) { const __m128i s = v32((int32_t)0x80000000); return _mm_cmpgt_epi32(_mm_xor_si128(x, s), _mm_xor_si128(y, s)); }
static inline __m128i gtu16(__m128i x, __m128i y) { const __m128i s = v16(0x8000); return _mm_cmpgt_epi16(_mm_xor_si128(x, s), _mm_xor_si128(y, s)); }
static inline __m128i gtu8(__m128i x, __m128i y) { const __m128i s = v8(0x80); return _mm_cmpgt_epi8(_mm_xor_si128(x, s), _mm_xor_si128(y, s)); }
static inline __m128i in_pref(uint32_t v) { return _mm_slli_si128(_mm_cvtsi32_si128((int)v), 12); }     // v in the preferred slot, the rest 0
SPUOP void op_mpya(SPUThread& t SPU_RFA, uint32_t w) { SVI(R(RT4(w)), _mm_add_epi32(muls16(VI(R(RA(w))), VI(R(RB(w)))), VI(R(RC(w))))); }
SPUOP void op_fma(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)), c = R(RC(w)); SPUReg& d = R(RT4(w));
    SVF(d, _mm_fmadd_ps(VF(a), VF(b), VF(c))); }
SPUOP void op_fms(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)), c = R(RC(w)); SPUReg& d = R(RT4(w));
    SVF(d, _mm_fmsub_ps(VF(a), VF(b), VF(c))); }
SPUOP void op_fnms(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)), c = R(RC(w)); SPUReg& d = R(RT4(w));
    SVF(d, _mm_fnmadd_ps(VF(a), VF(b), VF(c))); }

// ================= RI18
SPUOP void op_ila(SPUThread& t SPU_RFA, uint32_t w) { SVI(R(RT(w)), v32((int32_t)I18(w))); }
SPUOP void op_hint(SPUThread& t SPU_RFA, uint32_t) {}

// ================= RI10
SPUOP void op_lqd(SPUThread& t SPU_RFA, uint32_t w) { ls_load(t, R(RT(w)), pref(R(RA(w))) + (I10(w) << 4)); }
SPUOP void op_stqd(SPUThread& t SPU_RFA, uint32_t w) { ls_store(t, R(RT(w)), pref(R(RA(w))) + (I10(w) << 4)); }
#define W_IMM(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { const __m128i x = VI(R(RA(w))), m = v32(I10(w)); SVI(R(RT(w)), (expr)); }
#define H_IMM(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { const __m128i x = VI(R(RA(w))), m = v16(I10(w)); SVI(R(RT(w)), (expr)); }
#define B_IMM(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { const __m128i x = VI(R(RA(w))), m = v8(I10(w)); SVI(R(RT(w)), (expr)); }
W_IMM(op_ai, _mm_add_epi32(x, m)) H_IMM(op_ahi, _mm_add_epi16(x, m))
W_IMM(op_sfi, _mm_sub_epi32(m, x)) H_IMM(op_sfhi, _mm_sub_epi16(m, x))
W_IMM(op_andi, _mm_and_si128(x, m)) H_IMM(op_andhi, _mm_and_si128(x, m)) B_IMM(op_andbi, _mm_and_si128(x, m))
W_IMM(op_ori, _mm_or_si128(x, m)) H_IMM(op_orhi, _mm_or_si128(x, m)) B_IMM(op_orbi, _mm_or_si128(x, m))
W_IMM(op_xori, _mm_xor_si128(x, m)) H_IMM(op_xorhi, _mm_xor_si128(x, m)) B_IMM(op_xorbi, _mm_xor_si128(x, m))
W_IMM(op_ceqi, _mm_cmpeq_epi32(x, m)) H_IMM(op_ceqhi, _mm_cmpeq_epi16(x, m)) B_IMM(op_ceqbi, _mm_cmpeq_epi8(x, m))
W_IMM(op_cgti, _mm_cmpgt_epi32(x, m)) H_IMM(op_cgthi, _mm_cmpgt_epi16(x, m)) B_IMM(op_cgtbi, _mm_cmpgt_epi8(x, m))
W_IMM(op_clgti, gtu32(x, m)) H_IMM(op_clgthi, gtu16(x, m)) B_IMM(op_clgtbi, gtu8(x, m))
W_IMM(op_mpyi, muls16(x, m)) W_IMM(op_mpyui, mulu16(x, m))
SPUOP void op_heqi(SPUThread& t SPU_RFA, uint32_t w) { if ((int32_t)pref(R(RA(w))) == I10(w)) halt(t, "heqi", w); }
SPUOP void op_hgti(SPUThread& t SPU_RFA, uint32_t w) { if ((int32_t)pref(R(RA(w))) > I10(w)) halt(t, "hgti", w); }
SPUOP void op_hlgti(SPUThread& t SPU_RFA, uint32_t w) { if (pref(R(RA(w))) > (uint32_t)I10(w)) halt(t, "hlgti", w); }

// ================= RI16
SPUOP void op_br(SPUThread& t SPU_RFA, uint32_t w) { t.npc = (t.pc + (I16(w) << 2)) & 0x3FFFC; }
SPUOP void op_bra(SPUThread& t SPU_RFA, uint32_t w) { t.npc = (I16(w) << 2) & 0x3FFFC; }
SPUOP void set_link(SPUThread& t SPU_RFA, uint32_t r) { SVI(R(r), _mm_set_epi32((int)((t.pc + 4) & 0x3FFFC), 0, 0, 0)); }
SPUOP void op_brsl(SPUThread& t SPU_RFA, uint32_t w) { uint32_t tg = (t.pc + (I16(w) << 2)) & 0x3FFFC; set_link(t SPU_RFP, RT(w)); t.npc = tg; }
SPUOP void op_brasl(SPUThread& t SPU_RFA, uint32_t w) { uint32_t tg = (I16(w) << 2) & 0x3FFFC; set_link(t SPU_RFP, RT(w)); t.npc = tg; }
SPUOP void op_brnz(SPUThread& t SPU_RFA, uint32_t w) { if (pref(R(RT(w))) != 0) t.npc = (t.pc + (I16(w) << 2)) & 0x3FFFC; }
SPUOP void op_brz(SPUThread& t SPU_RFA, uint32_t w) { if (pref(R(RT(w))) == 0) t.npc = (t.pc + (I16(w) << 2)) & 0x3FFFC; }
SPUOP void op_brhnz(SPUThread& t SPU_RFA, uint32_t w) { if (R(RT(w)).h[6] != 0) t.npc = (t.pc + (I16(w) << 2)) & 0x3FFFC; }
SPUOP void op_brhz(SPUThread& t SPU_RFA, uint32_t w) { if (R(RT(w)).h[6] == 0) t.npc = (t.pc + (I16(w) << 2)) & 0x3FFFC; }
SPUOP void op_il(SPUThread& t SPU_RFA, uint32_t w) { SVI(R(RT(w)), v32(I16(w))); }
SPUOP void op_ilh(SPUThread& t SPU_RFA, uint32_t w) { SVI(R(RT(w)), v16((int32_t)U16(w))); }
SPUOP void op_ilhu(SPUThread& t SPU_RFA, uint32_t w) { SVI(R(RT(w)), v32((int32_t)(U16(w) << 16))); }
SPUOP void op_iohl(SPUThread& t SPU_RFA, uint32_t w) { SVI(R(RT(w)), _mm_or_si128(VI(R(RT(w))), v32((int32_t)U16(w)))); }
SPUOP void op_fsmbi(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); uint32_t m = U16(w);
    for (int i = 0; i < 16; i++) BB(d, i) = (m >> (15 - i)) & 1 ? 0xFF : 0; }
SPUOP void op_lqa(SPUThread& t SPU_RFA, uint32_t w) { ls_load(t, R(RT(w)), I16(w) << 2); }
SPUOP void op_lqr(SPUThread& t SPU_RFA, uint32_t w) { ls_load(t, R(RT(w)), t.pc + (I16(w) << 2)); }
SPUOP void op_stqa(SPUThread& t SPU_RFA, uint32_t w) { ls_store(t, R(RT(w)), I16(w) << 2); }
SPUOP void op_stqr(SPUThread& t SPU_RFA, uint32_t w) { ls_store(t, R(RT(w)), t.pc + (I16(w) << 2)); }

// ================= RI8 (float <-> int with scale)
static inline double pow2(int n) { uint64_t u = (uint64_t)(1023 + n) << 52; double d; __builtin_memcpy(&d, &u, 8); return d; }
// Scaling by a power of two is exact in single precision as long as the factor and the result are normal numbers; the odd scales go through double.
static inline __m128 pow2f(int n) { return _mm_castsi128_ps(v32((127 + n) << 23)); }
SPUOP void op_cflts(SPUThread& t SPU_RFA, uint32_t w) { const int n = 173 - (int)((w >> 14) & 0xFF);
    if (n <= 127) { const __m128 v = _mm_mul_ps(VF(R(RA(w))), pow2f(n)), big = _mm_cmpge_ps(v, _mm_set1_ps(2147483648.0f));   // too large: 7FFFFFFF, cvttps gives 80000000
        SVI(R(RT(w)), _mm_and_si128(_mm_xor_si128(_mm_cvttps_epi32(v), _mm_castps_si128(big)), _mm_castps_si128(_mm_cmpord_ps(v, v)))); return; }
    SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); double s = pow2(n);
    for (int i = 0; i < 4; i++) { double v = (double)a.f[i] * s;
        d.sw[i] = v != v ? 0 : v >= 2147483648.0 ? 0x7FFFFFFF : v < -2147483648.0 ? (int32_t)0x80000000 : (int32_t)v; } }
SPUOP void op_cfltu(SPUThread& t SPU_RFA, uint32_t w) { const int n = 173 - (int)((w >> 14) & 0xFF);
    if (n <= 127) { const __m128 v = _mm_max_ps(_mm_mul_ps(VF(R(RA(w))), pow2f(n)), _mm_setzero_ps());   // negative and not-a-number: 0
#ifdef __AVX512VL__
        SVI(R(RT(w)), _mm_cvttps_epu32(v)); return; }   // too large: FFFFFFFF
#else
        const __m128 half = _mm_set1_ps(2147483648.0f), hi = _mm_cmpge_ps(v, half), big = _mm_cmpge_ps(v, _mm_set1_ps(4294967296.0f));
        const __m128i r = _mm_xor_si128(_mm_cvttps_epi32(_mm_sub_ps(v, _mm_and_ps(hi, half))), _mm_slli_epi32(_mm_castps_si128(hi), 31));
        SVI(R(RT(w)), _mm_or_si128(r, _mm_castps_si128(big))); return; }
#endif
    SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); double s = pow2(n);
    for (int i = 0; i < 4; i++) { double v = (double)a.f[i] * s;
        d.w[i] = !(v > 0) ? 0 : v >= 4294967296.0 ? 0xFFFFFFFF : (uint32_t)v; } }
SPUOP void op_csflt(SPUThread& t SPU_RFA, uint32_t w) { const int n = (int)((w >> 14) & 0xFF) - 155;
    if (n >= -95 && n <= 95) { SVF(R(RT(w)), _mm_mul_ps(_mm_cvtepi32_ps(VI(R(RA(w)))), pow2f(n))); return; }
    SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); double s = pow2(n);
    for (int i = 0; i < 4; i++) d.f[i] = (float)((double)a.sw[i] * s); }
SPUOP void op_cuflt(SPUThread& t SPU_RFA, uint32_t w) { const int n = (int)((w >> 14) & 0xFF) - 155;
#ifdef __AVX512VL__
    if (n >= -95 && n <= 95) { SVF(R(RT(w)), _mm_mul_ps(_mm_cvtepu32_ps(VI(R(RA(w)))), pow2f(n))); return; }
#endif
    SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); double s = pow2(n);
    for (int i = 0; i < 4; i++) d.f[i] = (float)((double)a.w[i] * s); }

// ================= RR
#define W_RR(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { const __m128i x = VI(R(RA(w))), y = VI(R(RB(w))); (void)x; (void)y; SVI(R(RT(w)), (expr)); }
#define H_RR W_RR
#define B_RR W_RR
#define W_RRT(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { const __m128i x = VI(R(RA(w))), y = VI(R(RB(w))), z = VI(R(RT(w))); SVI(R(RT(w)), (expr)); }
#define W_RI7(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { const __m128i x = VI(R(RA(w))); const int32_t imm = I7(w); SVI(R(RT(w)), (expr)); }
#define H_RI7 W_RI7
// variable halfword shifts: no such instruction before AVX-512, one lane after the other
#define H_LANES(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)); SPUReg& d = R(RT(w)); \
    for (int i = 0; i < 8; i++) { uint16_t x = a.h[i], y = b.h[i]; d.h[i] = (uint16_t)(expr); } }
#define W_LANES_T(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)); SPUReg& d = R(RT(w)); \
    for (int i = 0; i < 4; i++) { uint32_t x = a.w[i], y = b.w[i], z = d.w[i]; d.w[i] = (uint32_t)(expr); } }

W_RR(op_a, _mm_add_epi32(x, y)) H_RR(op_ah, _mm_add_epi16(x, y)) W_RR(op_sf, _mm_sub_epi32(y, x)) H_RR(op_sfh, _mm_sub_epi16(y, x))
W_RR(op_cg, _mm_srli_epi32(gtu32(x, _mm_add_epi32(x, y)), 31)) W_RR(op_bg, _mm_add_epi32(gtu32(x, y), v32(1)))
W_RRT(op_addx, _mm_add_epi32(_mm_add_epi32(x, y), _mm_and_si128(z, v32(1)))) W_RRT(op_sfx, _mm_add_epi32(_mm_sub_epi32(y, x), _mm_sub_epi32(_mm_and_si128(z, v32(1)), v32(1))))
W_LANES_T(op_cgx, ((uint64_t)x + y + (z & 1)) >> 32) W_LANES_T(op_bgx, ((uint64_t)y + (uint32_t)~x + (z & 1)) >> 32)
W_RR(op_mpy, muls16(x, y)) W_RR(op_mpyu, mulu16(x, y))
W_RR(op_mpyh, _mm_slli_epi32(_mm_mullo_epi16(_mm_srli_epi32(x, 16), y), 16)) W_RR(op_mpys, _mm_srai_epi32(muls16(x, y), 16))
W_RR(op_mpyhh, _mm_madd_epi16(_mm_srli_epi32(x, 16), _mm_srli_epi32(y, 16))) W_RR(op_mpyhhu, _mm_mullo_epi32(_mm_srli_epi32(x, 16), _mm_srli_epi32(y, 16)))
W_RRT(op_mpyhha, _mm_add_epi32(z, _mm_madd_epi16(_mm_srli_epi32(x, 16), _mm_srli_epi32(y, 16)))) W_RRT(op_mpyhhau, _mm_add_epi32(z, _mm_mullo_epi32(_mm_srli_epi32(x, 16), _mm_srli_epi32(y, 16))))
#ifdef __AVX512CD__
W_RR(op_clz, _mm_lzcnt_epi32(x))
#else
SPUOP void op_clz(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); for (int i = 0; i < 4; i++) d.w[i] = a.w[i] ? __builtin_clz(a.w[i]) : 32; }
#endif
static inline __m128i popcnt8(__m128i x) { const __m128i n = _mm_setr_epi8(0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4), m = v8(15); return _mm_add_epi8(_mm_shuffle_epi8(n, _mm_and_si128(x, m)), _mm_shuffle_epi8(n, _mm_and_si128(_mm_srli_epi16(x, 4), m))); }
B_RR(op_cntb, popcnt8(x)) B_RR(op_avgb, _mm_avg_epu8(x, y)) B_RR(op_absdb, _mm_or_si128(_mm_subs_epu8(x, y), _mm_subs_epu8(y, x)))
W_RR(op_and, _mm_and_si128(x, y)) W_RR(op_andc, _mm_andnot_si128(y, x)) W_RR(op_or, _mm_or_si128(x, y)) W_RR(op_orc, _mm_or_si128(x, _mm_xor_si128(y, v32(-1)))) W_RR(op_xor, _mm_xor_si128(x, y))
W_RR(op_nand, _mm_xor_si128(_mm_and_si128(x, y), v32(-1))) W_RR(op_nor, _mm_xor_si128(_mm_or_si128(x, y), v32(-1))) W_RR(op_eqv, _mm_xor_si128(_mm_xor_si128(x, y), v32(-1)))
// shift counts above the lane width give 0 (or the sign), as on the SPU
H_LANES(op_shlh, (y & 0x1F) > 15 ? 0 : x << (y & 0x1F)) H_RI7(op_shlhi, _mm_slli_epi16(x, imm & 0x1F))
W_RR(op_shl, _mm_sllv_epi32(x, _mm_and_si128(y, v32(63)))) W_RI7(op_shli, _mm_slli_epi32(x, imm & 0x3F))
H_LANES(op_roth, (uint16_t)((x << (y & 15)) | (x >> ((16 - (y & 15)) & 15)))) H_RI7(op_rothi, _mm_or_si128(_mm_slli_epi16(x, imm & 15), _mm_srli_epi16(x, 16 - (imm & 15))))
SPUOP void op_rot(SPUThread& t SPU_RFA, uint32_t w) { const __m128i x = VI(R(RA(w))), n = _mm_and_si128(VI(R(RB(w))), v32(31)); SVI(R(RT(w)), _mm_or_si128(_mm_sllv_epi32(x, n), _mm_srlv_epi32(x, _mm_sub_epi32(v32(32), n)))); }
W_RI7(op_roti, _mm_or_si128(_mm_slli_epi32(x, imm & 31), _mm_srli_epi32(x, 32 - (imm & 31))))
H_LANES(op_rothm, ((0 - y) & 0x1F) > 15 ? 0 : x >> ((0 - y) & 0x1F)) H_RI7(op_rothmi, _mm_srli_epi16(x, (0 - imm) & 0x1F))
W_RR(op_rotm, _mm_srlv_epi32(x, _mm_and_si128(_mm_sub_epi32(_mm_setzero_si128(), y), v32(63)))) W_RI7(op_rotmi, _mm_srli_epi32(x, (0 - imm) & 0x3F))
H_LANES(op_rotmah, (int16_t)x >> (((0 - y) & 0x1F) > 15 ? 15 : ((0 - y) & 0x1F))) H_RI7(op_rotmahi, _mm_srai_epi16(x, (0 - imm) & 0x1F))
W_RR(op_rotma, _mm_srav_epi32(x, _mm_and_si128(_mm_sub_epi32(_mm_setzero_si128(), y), v32(63)))) W_RI7(op_rotmai, _mm_srai_epi32(x, (0 - imm) & 0x3F))
B_RR(op_ceqb, _mm_cmpeq_epi8(x, y)) H_RR(op_ceqh, _mm_cmpeq_epi16(x, y)) W_RR(op_ceq, _mm_cmpeq_epi32(x, y))
B_RR(op_cgtb, _mm_cmpgt_epi8(x, y)) H_RR(op_cgth, _mm_cmpgt_epi16(x, y)) W_RR(op_cgt, _mm_cmpgt_epi32(x, y))
B_RR(op_clgtb, gtu8(x, y)) H_RR(op_clgth, gtu16(x, y)) W_RR(op_clgt, gtu32(x, y))
W_RR(op_xsbh, _mm_srai_epi16(_mm_slli_epi16(x, 8), 8)) W_RR(op_xshw, _mm_srai_epi32(_mm_slli_epi32(x, 16), 16)) W_RR(op_xswd, _mm_cvtepi32_epi64(_mm_shuffle_epi32(x, 0x08)))
static inline __m128i sum4(__m128i x) { return _mm_madd_epi16(_mm_maddubs_epi16(x, v8(1)), v16(1)); }   // the 4 bytes of every word added up
W_RR(op_sumb, _mm_or_si128(sum4(x), _mm_slli_epi32(sum4(y), 16)))
SPUOP void op_orx(SPUThread& t SPU_RFA, uint32_t w) { __m128i x = VI(R(RA(w))); x = _mm_or_si128(x, _mm_srli_si128(x, 8)); x = _mm_or_si128(x, _mm_srli_si128(x, 4)); SVI(R(RT(w)), _mm_slli_si128(x, 12)); }
// masks from the bits of the preferred slot, and back
SPUOP void op_fsmb(SPUThread& t SPU_RFA, uint32_t w) { const __m128i b = _mm_set1_epi64x((long long)0x8040201008040201ull);
    SVI(R(RT(w)), _mm_cmpeq_epi8(_mm_and_si128(_mm_shuffle_epi8(VI(R(RA(w))), _mm_setr_epi8(12, 12, 12, 12, 12, 12, 12, 12, 13, 13, 13, 13, 13, 13, 13, 13)), b), b)); }
SPUOP void op_fsmh(SPUThread& t SPU_RFA, uint32_t w) { const __m128i b = _mm_setr_epi16(1, 2, 4, 8, 16, 32, 64, 128); SVI(R(RT(w)), _mm_cmpeq_epi16(_mm_and_si128(_mm_shuffle_epi8(VI(R(RA(w))), v16(0x0D0C)), b), b)); }
SPUOP void op_fsm(SPUThread& t SPU_RFA, uint32_t w) { const __m128i b = _mm_setr_epi32(1, 2, 4, 8); SVI(R(RT(w)), _mm_cmpeq_epi32(_mm_and_si128(_mm_shuffle_epi32(VI(R(RA(w))), 0xFF), b), b)); }
SPUOP void op_gbb(SPUThread& t SPU_RFA, uint32_t w) { SVI(R(RT(w)), in_pref((uint32_t)_mm_movemask_epi8(_mm_slli_epi16(VI(R(RA(w))), 7)))); }
SPUOP void op_gbh(SPUThread& t SPU_RFA, uint32_t w) { SVI(R(RT(w)), in_pref((uint32_t)_mm_movemask_epi8(_mm_packs_epi16(_mm_srai_epi16(_mm_slli_epi16(VI(R(RA(w))), 15), 15), _mm_setzero_si128())))); }
SPUOP void op_gb(SPUThread& t SPU_RFA, uint32_t w) { SVI(R(RT(w)), in_pref((uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_slli_epi32(VI(R(RA(w))), 31))))); }

// quadword shifts/rotates, all in BE byte terms: a 128-bit integer whose MSB is BE byte 0.
alignas(64) static const uint8_t QSH[80] = {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128,
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128};
alignas(32) static const uint8_t QRO[32] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
// by whole bytes (n = 0..31, rotate 0..15): a byte shuffle with a window into a table; by bits (n = 0..7): 64-bit shifts plus the carry between the halves
SPUOP void qshlB(SPUThread& t SPU_RFA, uint32_t w, uint32_t n) { SVI(R(RT(w)), _mm_shuffle_epi8(VI(R(RA(w))), _mm_loadu_si128((const __m128i*)(QSH + 32 - n)))); }
SPUOP void qshrB(SPUThread& t SPU_RFA, uint32_t w, uint32_t n) { SVI(R(RT(w)), _mm_shuffle_epi8(VI(R(RA(w))), _mm_loadu_si128((const __m128i*)(QSH + 32 + n)))); }
SPUOP void qrotB(SPUThread& t SPU_RFA, uint32_t w, uint32_t n) { SVI(R(RT(w)), _mm_shuffle_epi8(VI(R(RA(w))), _mm_loadu_si128((const __m128i*)(QRO + 16 - n)))); }
SPUOP void qshl(SPUThread& t SPU_RFA, uint32_t w, uint32_t n) { __m128i a = VI(R(RA(w))); SVI(R(RT(w)), _mm_or_si128(_mm_sll_epi64(a, _mm_cvtsi32_si128((int)n)), _mm_srl_epi64(_mm_slli_si128(a, 8), _mm_cvtsi32_si128((int)(64 - n))))); }
SPUOP void qshr(SPUThread& t SPU_RFA, uint32_t w, uint32_t n) { __m128i a = VI(R(RA(w))); SVI(R(RT(w)), _mm_or_si128(_mm_srl_epi64(a, _mm_cvtsi32_si128((int)n)), _mm_sll_epi64(_mm_srli_si128(a, 8), _mm_cvtsi32_si128((int)(64 - n))))); }
SPUOP void qrot(SPUThread& t SPU_RFA, uint32_t w, uint32_t n) { __m128i a = VI(R(RA(w))); SVI(R(RT(w)), _mm_or_si128(_mm_sll_epi64(a, _mm_cvtsi32_si128((int)n)), _mm_srl_epi64(_mm_shuffle_epi32(a, 0x4E), _mm_cvtsi32_si128((int)(64 - n))))); }
SPUOP void op_shlqbi(SPUThread& t SPU_RFA, uint32_t w) { qshl(t SPU_RFP, w, pref(R(RB(w))) & 7); }
SPUOP void op_shlqbii(SPUThread& t SPU_RFA, uint32_t w) { qshl(t SPU_RFP, w, I7(w) & 7); }
SPUOP void op_shlqby(SPUThread& t SPU_RFA, uint32_t w) { qshlB(t SPU_RFP, w, (pref(R(RB(w))) & 0x1F)); }
SPUOP void op_shlqbyi(SPUThread& t SPU_RFA, uint32_t w) { qshlB(t SPU_RFP, w, (I7(w) & 0x1F)); }
SPUOP void op_shlqbybi(SPUThread& t SPU_RFA, uint32_t w) { qshlB(t SPU_RFP, w, ((pref(R(RB(w))) >> 3) & 0x1F)); }
SPUOP void op_rotqby(SPUThread& t SPU_RFA, uint32_t w) { qrotB(t SPU_RFP, w, (pref(R(RB(w))) & 0xF)); }
SPUOP void op_rotqbyi(SPUThread& t SPU_RFA, uint32_t w) { qrotB(t SPU_RFP, w, (I7(w) & 0xF)); }
SPUOP void op_rotqbybi(SPUThread& t SPU_RFA, uint32_t w) { qrotB(t SPU_RFP, w, ((pref(R(RB(w))) >> 3) & 0xF)); }
SPUOP void op_rotqbi(SPUThread& t SPU_RFA, uint32_t w) { qrot(t SPU_RFP, w, pref(R(RB(w))) & 7); }
SPUOP void op_rotqbii(SPUThread& t SPU_RFA, uint32_t w) { qrot(t SPU_RFP, w, I7(w) & 7); }
SPUOP void op_rotqmby(SPUThread& t SPU_RFA, uint32_t w) { qshrB(t SPU_RFP, w, ((0 - pref(R(RB(w)))) & 0x1F)); }
SPUOP void op_rotqmbyi(SPUThread& t SPU_RFA, uint32_t w) { qshrB(t SPU_RFP, w, ((0 - I7(w)) & 0x1F)); }
SPUOP void op_rotqmbybi(SPUThread& t SPU_RFA, uint32_t w) { qshrB(t SPU_RFP, w, ((0 - (pref(R(RB(w))) >> 3)) & 0x1F)); }
SPUOP void op_rotqmbi(SPUThread& t SPU_RFA, uint32_t w) { qshr(t SPU_RFP, w, (0 - pref(R(RB(w)))) & 7); }
SPUOP void op_rotqmbii(SPUThread& t SPU_RFA, uint32_t w) { qshr(t SPU_RFP, w, (0 - I7(w)) & 7); }

SPUOP void op_heq(SPUThread& t SPU_RFA, uint32_t w) { if (pref(R(RA(w))) == pref(R(RB(w)))) halt(t, "heq", w); }
SPUOP void op_hgt(SPUThread& t SPU_RFA, uint32_t w) { if ((int32_t)pref(R(RA(w))) > (int32_t)pref(R(RB(w)))) halt(t, "hgt", w); }
SPUOP void op_hlgt(SPUThread& t SPU_RFA, uint32_t w) { if (pref(R(RA(w))) > pref(R(RB(w)))) halt(t, "hlgt", w); }

static inline void ief(SPUThread& t, uint32_t w) { uint32_t f = (w >> 14) & 0x7F; if (f & 0x10) t.ie = true; if (f & 0x20) t.ie = false; }
SPUOP void op_bi(SPUThread& t SPU_RFA, uint32_t w) { t.npc = pref(R(RA(w))) & 0x3FFFC; ief(t, w); }
SPUOP void op_bisl(SPUThread& t SPU_RFA, uint32_t w) { uint32_t tg = pref(R(RA(w))) & 0x3FFFC; set_link(t SPU_RFP, RT(w)); t.npc = tg; ief(t, w); }
SPUOP void op_bisled(SPUThread& t SPU_RFA, uint32_t w) { uint32_t tg = pref(R(RA(w))) & 0x3FFFC; set_link(t SPU_RFP, RT(w));
    if (t.event_stat & t.event_mask) { t.npc = tg; ief(t, w); } }
SPUOP void op_biz(SPUThread& t SPU_RFA, uint32_t w) { if (pref(R(RT(w))) == 0) { t.npc = pref(R(RA(w))) & 0x3FFFC; ief(t, w); } }
SPUOP void op_binz(SPUThread& t SPU_RFA, uint32_t w) { if (pref(R(RT(w))) != 0) { t.npc = pref(R(RA(w))) & 0x3FFFC; ief(t, w); } }
SPUOP void op_bihz(SPUThread& t SPU_RFA, uint32_t w) { if (R(RT(w)).h[6] == 0) { t.npc = pref(R(RA(w))) & 0x3FFFC; ief(t, w); } }
SPUOP void op_bihnz(SPUThread& t SPU_RFA, uint32_t w) { if (R(RT(w)).h[6] != 0) { t.npc = pref(R(RA(w))) & 0x3FFFC; ief(t, w); } }
SPUOP void op_iret(SPUThread& t SPU_RFA, uint32_t w) { t.npc = t.srr0 & 0x3FFFC; ief(t, w); }
SPUOP void op_lqx(SPUThread& t SPU_RFA, uint32_t w) { ls_load(t, R(RT(w)), pref(R(RA(w))) + pref(R(RB(w)))); }
SPUOP void op_stqx(SPUThread& t SPU_RFA, uint32_t w) { ls_store(t, R(RT(w)), pref(R(RA(w))) + pref(R(RB(w)))); }

struct GenCtrl { alignas(16) uint8_t p[30][16];
    constexpr GenCtrl() : p() { int k = 0; for (int size = 1; size <= 8; size *= 2) for (int pos = 0; pos < 16; pos += size, k++) for (int i = 0; i < 16; i++)
        p[k][15 - i] = (uint8_t)(i >= pos && i < pos + size ? i - pos + (size < 8 ? 4 - size : 0) : 16 + i); } };
static constexpr GenCtrl GCT;
// insertion controls: identity pattern 0x10..0x1F with the selected slot taken from the preferred slot of RA side
SPUOP void gen_ctrl(SPUThread& t SPU_RFA, uint32_t w, uint32_t addr, int size) {
    // BE byte i: 0x10 + i, except bytes pos..pos+size-1, which get i - pos + (size < 8 ? 4 - size : 0)
    const int k = size == 1 ? 0 : size == 2 ? 16 : size == 4 ? 24 : 28;   // 16 patterns of 1 byte, 8 of 2, 4 of 4, 2 of 8
    SVI(R(RT(w)), _mm_load_si128((const __m128i*)GCT.p[k + (addr & 15) / size]));
}
SPUOP void op_cbd(SPUThread& t SPU_RFA, uint32_t w) { gen_ctrl(t SPU_RFP, w, pref(R(RA(w))) + I7(w), 1); }
SPUOP void op_chd(SPUThread& t SPU_RFA, uint32_t w) { gen_ctrl(t SPU_RFP, w, pref(R(RA(w))) + I7(w), 2); }
SPUOP void op_cwd(SPUThread& t SPU_RFA, uint32_t w) { gen_ctrl(t SPU_RFP, w, pref(R(RA(w))) + I7(w), 4); }
SPUOP void op_cdd(SPUThread& t SPU_RFA, uint32_t w) { gen_ctrl(t SPU_RFP, w, pref(R(RA(w))) + I7(w), 8); }
SPUOP void op_cbx(SPUThread& t SPU_RFA, uint32_t w) { gen_ctrl(t SPU_RFP, w, pref(R(RA(w))) + pref(R(RB(w))), 1); }
SPUOP void op_chx(SPUThread& t SPU_RFA, uint32_t w) { gen_ctrl(t SPU_RFP, w, pref(R(RA(w))) + pref(R(RB(w))), 2); }
SPUOP void op_cwx(SPUThread& t SPU_RFA, uint32_t w) { gen_ctrl(t SPU_RFP, w, pref(R(RA(w))) + pref(R(RB(w))), 4); }
SPUOP void op_cdx(SPUThread& t SPU_RFA, uint32_t w) { gen_ctrl(t SPU_RFP, w, pref(R(RA(w))) + pref(R(RB(w))), 8); }

// ---- floating point
#define D_RR(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)); SPUReg& d = R(RT(w)); \
    for (int i = 0; i < 2; i++) { double x = a.df[i], y = b.df[i], z = d.df[i]; (void)z; d.df[i] = (expr); } }
#define DC_RR(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)); SPUReg& d = R(RT(w)); \
    for (int i = 0; i < 2; i++) { double x = a.df[i], y = b.df[i]; d.d[i] = (expr) ? ~0ull : 0; } }
static inline float fabsf_(float v) { uint32_t u; __builtin_memcpy(&u, &v, 4); u &= 0x7FFFFFFF; __builtin_memcpy(&v, &u, 4); return v; }
static inline double fabs_(double v) { return v < 0 ? -v : v; }
#define VF_RR(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { __m128 x = VF(R(RA(w))), y = VF(R(RB(w))); SPUReg& d = R(RT(w)); SVF(d, (expr)); }
static inline __m128 vabs(__m128 v) { return _mm_and_ps(v, _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF))); }
VF_RR(op_fa, _mm_add_ps(x, y)) VF_RR(op_fs, _mm_sub_ps(x, y)) VF_RR(op_fm, _mm_mul_ps(x, y))
VF_RR(op_fceq, _mm_cmpeq_ps(x, y)) VF_RR(op_fcmeq, _mm_cmpeq_ps(vabs(x), vabs(y))) VF_RR(op_fcgt, _mm_cmpgt_ps(x, y)) VF_RR(op_fcmgt, _mm_cmpgt_ps(vabs(x), vabs(y)))
D_RR(op_dfa, x + y) D_RR(op_dfs, x - y) D_RR(op_dfm, x * y)
D_RR(op_dfma, x * y + z) D_RR(op_dfms, x * y - z) D_RR(op_dfnms, z - x * y) D_RR(op_dfnma, -(x * y + z))
DC_RR(op_dfceq, x == y) DC_RR(op_dfcmeq, fabs_(x) == fabs_(y)) DC_RR(op_dfcgt, x > y) DC_RR(op_dfcmgt, fabs_(x) > fabs_(y))
SPUOP void op_frest(SPUThread& t SPU_RFA, uint32_t w) { SVF(R(RT(w)), _mm_div_ps(_mm_set1_ps(1.0f), VF(R(RA(w))))); }
SPUOP void op_frsqest(SPUThread& t SPU_RFA, uint32_t w) { SVF(R(RT(w)), _mm256_cvtpd_ps(_mm256_div_pd(_mm256_set1_pd(1.0), _mm256_sqrt_pd(_mm256_cvtps_pd(vabs(VF(R(RA(w))))))))); }
SPUOP void op_fi(SPUThread& t SPU_RFA, uint32_t w) { R(RT(w)) = R(RB(w)); }
SPUOP void op_frds(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w));
    for (int i = 0; i < 2; i++) { float f = (float)a.df[i]; uint32_t u; __builtin_memcpy(&u, &f, 4); d.d[i] = (uint64_t)u << 32; } }
SPUOP void op_fesd(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w));
    for (int i = 0; i < 2; i++) { uint32_t u = (uint32_t)(a.d[i] >> 32); float f; __builtin_memcpy(&f, &u, 4); d.df[i] = f; } }
SPUOP void op_dftsv(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); d.d[0] = d.d[1] = 0; }
SPUOP void op_fscrrd(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); d.d[0] = d.d[1] = 0; }
SPUOP void op_nop(SPUThread& t SPU_RFA, uint32_t) {}
SPUOP void op_mfspr(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); d.d[0] = d.d[1] = 0; }

