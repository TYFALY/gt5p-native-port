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
SPUOP void op_mpya(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)), c = R(RC(w)); SPUReg& d = R(RT4(w));
    for (int i = 0; i < 4; i++) d.sw[i] = (int32_t)(int16_t)a.w[i] * (int16_t)b.w[i] + c.sw[i]; }
SPUOP void op_fma(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)), c = R(RC(w)); SPUReg& d = R(RT4(w));
    SVF(d, _mm_fmadd_ps(VF(a), VF(b), VF(c))); }
SPUOP void op_fms(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)), c = R(RC(w)); SPUReg& d = R(RT4(w));
    SVF(d, _mm_fmsub_ps(VF(a), VF(b), VF(c))); }
SPUOP void op_fnms(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)), c = R(RC(w)); SPUReg& d = R(RT4(w));
    SVF(d, _mm_fnmadd_ps(VF(a), VF(b), VF(c))); }

// ================= RI18
SPUOP void op_ila(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); for (int i = 0; i < 4; i++) d.w[i] = I18(w); }
SPUOP void op_hint(SPUThread& t SPU_RFA, uint32_t) {}

// ================= RI10
SPUOP void op_lqd(SPUThread& t SPU_RFA, uint32_t w) { ls_load(t, R(RT(w)), pref(R(RA(w))) + (I10(w) << 4)); }
SPUOP void op_stqd(SPUThread& t SPU_RFA, uint32_t w) { ls_store(t, R(RT(w)), pref(R(RA(w))) + (I10(w) << 4)); }
#define W_IMM(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); int32_t imm = I10(w); \
    for (int i = 0; i < 4; i++) { uint32_t x = a.w[i]; d.w[i] = (expr); } }
#define H_IMM(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); int32_t imm = I10(w); \
    for (int i = 0; i < 8; i++) { uint16_t x = a.h[i]; d.h[i] = (uint16_t)(expr); } }
#define B_IMM(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); uint8_t imm = (uint8_t)I10(w); \
    for (int i = 0; i < 16; i++) { uint8_t x = a.b[i]; d.b[i] = (uint8_t)(expr); } }
W_IMM(op_ai, x + imm) H_IMM(op_ahi, x + imm)
W_IMM(op_sfi, imm - x) H_IMM(op_sfhi, imm - x)
W_IMM(op_andi, x & imm) H_IMM(op_andhi, x & imm) B_IMM(op_andbi, x & imm)
W_IMM(op_ori, x | imm) H_IMM(op_orhi, x | imm) B_IMM(op_orbi, x | imm)
W_IMM(op_xori, x ^ imm) H_IMM(op_xorhi, x ^ imm) B_IMM(op_xorbi, x ^ imm)
W_IMM(op_ceqi, x == (uint32_t)imm ? ~0u : 0) H_IMM(op_ceqhi, x == (uint16_t)imm ? 0xFFFF : 0) B_IMM(op_ceqbi, x == imm ? 0xFF : 0)
W_IMM(op_cgti, (int32_t)x > imm ? ~0u : 0) H_IMM(op_cgthi, (int16_t)x > (int16_t)imm ? 0xFFFF : 0)
B_IMM(op_cgtbi, (int8_t)x > (int8_t)imm ? 0xFF : 0)
W_IMM(op_clgti, x > (uint32_t)imm ? ~0u : 0) H_IMM(op_clgthi, x > (uint16_t)imm ? 0xFFFF : 0) B_IMM(op_clgtbi, x > imm ? 0xFF : 0)
W_IMM(op_mpyi, (uint32_t)((int32_t)(int16_t)x * imm)) W_IMM(op_mpyui, (uint32_t)(x & 0xFFFF) * (uint32_t)(imm & 0xFFFF))
SPUOP void op_heqi(SPUThread& t SPU_RFA, uint32_t w) { if ((int32_t)pref(R(RA(w))) == I10(w)) halt(t, "heqi", w); }
SPUOP void op_hgti(SPUThread& t SPU_RFA, uint32_t w) { if ((int32_t)pref(R(RA(w))) > I10(w)) halt(t, "hgti", w); }
SPUOP void op_hlgti(SPUThread& t SPU_RFA, uint32_t w) { if (pref(R(RA(w))) > (uint32_t)I10(w)) halt(t, "hlgti", w); }

// ================= RI16
SPUOP void op_br(SPUThread& t SPU_RFA, uint32_t w) { t.npc = (t.pc + (I16(w) << 2)) & 0x3FFFC; }
SPUOP void op_bra(SPUThread& t SPU_RFA, uint32_t w) { t.npc = (I16(w) << 2) & 0x3FFFC; }
SPUOP void set_link(SPUThread& t SPU_RFA, uint32_t r) { SPUReg& d = R(r); d.w[0] = d.w[1] = d.w[2] = 0; d.w[3] = (t.pc + 4) & 0x3FFFC; }
SPUOP void op_brsl(SPUThread& t SPU_RFA, uint32_t w) { uint32_t tg = (t.pc + (I16(w) << 2)) & 0x3FFFC; set_link(t SPU_RFP, RT(w)); t.npc = tg; }
SPUOP void op_brasl(SPUThread& t SPU_RFA, uint32_t w) { uint32_t tg = (I16(w) << 2) & 0x3FFFC; set_link(t SPU_RFP, RT(w)); t.npc = tg; }
SPUOP void op_brnz(SPUThread& t SPU_RFA, uint32_t w) { if (pref(R(RT(w))) != 0) t.npc = (t.pc + (I16(w) << 2)) & 0x3FFFC; }
SPUOP void op_brz(SPUThread& t SPU_RFA, uint32_t w) { if (pref(R(RT(w))) == 0) t.npc = (t.pc + (I16(w) << 2)) & 0x3FFFC; }
SPUOP void op_brhnz(SPUThread& t SPU_RFA, uint32_t w) { if (R(RT(w)).h[6] != 0) t.npc = (t.pc + (I16(w) << 2)) & 0x3FFFC; }
SPUOP void op_brhz(SPUThread& t SPU_RFA, uint32_t w) { if (R(RT(w)).h[6] == 0) t.npc = (t.pc + (I16(w) << 2)) & 0x3FFFC; }
SPUOP void op_il(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); for (int i = 0; i < 4; i++) d.sw[i] = I16(w); }
SPUOP void op_ilh(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); for (int i = 0; i < 8; i++) d.h[i] = (uint16_t)U16(w); }
SPUOP void op_ilhu(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); for (int i = 0; i < 4; i++) d.w[i] = U16(w) << 16; }
SPUOP void op_iohl(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); for (int i = 0; i < 4; i++) d.w[i] |= U16(w); }
SPUOP void op_fsmbi(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); uint32_t m = U16(w);
    for (int i = 0; i < 16; i++) BB(d, i) = (m >> (15 - i)) & 1 ? 0xFF : 0; }
SPUOP void op_lqa(SPUThread& t SPU_RFA, uint32_t w) { ls_load(t, R(RT(w)), I16(w) << 2); }
SPUOP void op_lqr(SPUThread& t SPU_RFA, uint32_t w) { ls_load(t, R(RT(w)), t.pc + (I16(w) << 2)); }
SPUOP void op_stqa(SPUThread& t SPU_RFA, uint32_t w) { ls_store(t, R(RT(w)), I16(w) << 2); }
SPUOP void op_stqr(SPUThread& t SPU_RFA, uint32_t w) { ls_store(t, R(RT(w)), t.pc + (I16(w) << 2)); }

// ================= RI8 (float <-> int with scale)
static inline double pow2(int n) { uint64_t u = (uint64_t)(1023 + n) << 52; double d; __builtin_memcpy(&d, &u, 8); return d; }
SPUOP void op_cflts(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); double s = pow2(173 - (int)((w >> 14) & 0xFF));
    for (int i = 0; i < 4; i++) { double v = (double)a.f[i] * s;
        d.sw[i] = v != v ? 0 : v >= 2147483648.0 ? 0x7FFFFFFF : v < -2147483648.0 ? (int32_t)0x80000000 : (int32_t)v; } }
SPUOP void op_cfltu(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); double s = pow2(173 - (int)((w >> 14) & 0xFF));
    for (int i = 0; i < 4; i++) { double v = (double)a.f[i] * s;
        d.w[i] = !(v > 0) ? 0 : v >= 4294967296.0 ? 0xFFFFFFFF : (uint32_t)v; } }
SPUOP void op_csflt(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); double s = pow2(-(155 - (int)((w >> 14) & 0xFF)));
    for (int i = 0; i < 4; i++) d.f[i] = (float)((double)a.sw[i] * s); }
SPUOP void op_cuflt(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); double s = pow2(-(155 - (int)((w >> 14) & 0xFF)));
    for (int i = 0; i < 4; i++) d.f[i] = (float)((double)a.w[i] * s); }

// ================= RR
#define W_RR(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)); SPUReg& d = R(RT(w)); \
    for (int i = 0; i < 4; i++) { uint32_t x = a.w[i], y = b.w[i]; (void)x; (void)y; d.w[i] = (uint32_t)(expr); } }
#define H_RR(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)); SPUReg& d = R(RT(w)); \
    for (int i = 0; i < 8; i++) { uint16_t x = a.h[i], y = b.h[i]; (void)x; (void)y; d.h[i] = (uint16_t)(expr); } }
#define B_RR(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)); SPUReg& d = R(RT(w)); \
    for (int i = 0; i < 16; i++) { uint8_t x = a.b[i], y = b.b[i]; (void)x; (void)y; d.b[i] = (uint8_t)(expr); } }
#define W_RRT(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)); SPUReg& d = R(RT(w)); \
    for (int i = 0; i < 4; i++) { uint32_t x = a.w[i], y = b.w[i], z = d.w[i]; (void)z; d.w[i] = (uint32_t)(expr); } }
#define W_RI7(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); int32_t imm = I7(w); \
    for (int i = 0; i < 4; i++) { uint32_t x = a.w[i]; d.w[i] = (uint32_t)(expr); } }
#define H_RI7(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); int32_t imm = I7(w); \
    for (int i = 0; i < 8; i++) { uint16_t x = a.h[i]; d.h[i] = (uint16_t)(expr); } }

W_RR(op_a, x + y) H_RR(op_ah, x + y) W_RR(op_sf, y - x) H_RR(op_sfh, y - x)
W_RR(op_cg, ((uint64_t)x + y) >> 32) W_RR(op_bg, y >= x ? 1 : 0)
W_RRT(op_addx, x + y + (z & 1)) W_RRT(op_sfx, y + ~x + (z & 1))
W_RRT(op_cgx, ((uint64_t)x + y + (z & 1)) >> 32) W_RRT(op_bgx, ((uint64_t)y + (uint32_t)~x + (z & 1)) >> 32)
W_RR(op_mpy, (int32_t)(int16_t)x * (int16_t)y) W_RR(op_mpyu, (x & 0xFFFF) * (y & 0xFFFF))
W_RR(op_mpyh, ((x >> 16) * (y & 0xFFFF)) << 16) W_RR(op_mpys, ((int32_t)(int16_t)x * (int16_t)y) >> 16)
W_RR(op_mpyhh, (int32_t)(int16_t)(x >> 16) * (int16_t)(y >> 16)) W_RR(op_mpyhhu, (x >> 16) * (y >> 16))
W_RRT(op_mpyhha, z + (int32_t)(int16_t)(x >> 16) * (int16_t)(y >> 16)) W_RRT(op_mpyhhau, z + (x >> 16) * (y >> 16))
W_RR(op_clz, x ? __builtin_clz(x) : 32)
B_RR(op_cntb, __builtin_popcount(x)) B_RR(op_avgb, ((uint32_t)x + y + 1) >> 1) B_RR(op_absdb, x > y ? x - y : y - x)
W_RR(op_and, x & y) W_RR(op_andc, x & ~y) W_RR(op_or, x | y) W_RR(op_orc, x | ~y) W_RR(op_xor, x ^ y)
W_RR(op_nand, ~(x & y)) W_RR(op_nor, ~(x | y)) W_RR(op_eqv, ~(x ^ y))
H_RR(op_shlh, (y & 0x1F) > 15 ? 0 : x << (y & 0x1F)) H_RI7(op_shlhi, (imm & 0x1F) > 15 ? 0 : x << (imm & 0x1F))
SPUOP void op_shl(SPUThread& t SPU_RFA, uint32_t w) { __m128i x = VI(R(RA(w))), y = _mm_and_si128(VI(R(RB(w))), _mm_set1_epi32(63)); SVI(R(RT(w)), _mm_sllv_epi32(x, y)); }   // counts above 31 give 0 (or the sign)
 W_RI7(op_shli, (imm & 0x3F) > 31 ? 0 : x << (imm & 0x3F))
H_RR(op_roth, (uint16_t)((x << (y & 15)) | (x >> ((16 - (y & 15)) & 15)))) H_RI7(op_rothi, (uint16_t)((x << (imm & 15)) | (x >> ((16 - (imm & 15)) & 15))))
W_RR(op_rot, (x << (y & 31)) | (x >> ((32 - (y & 31)) & 31))) W_RI7(op_roti, (x << (imm & 31)) | (x >> ((32 - (imm & 31)) & 31)))
H_RR(op_rothm, ((0 - y) & 0x1F) > 15 ? 0 : x >> ((0 - y) & 0x1F)) H_RI7(op_rothmi, ((0 - imm) & 0x1F) > 15 ? 0 : x >> ((0 - imm) & 0x1F))
SPUOP void op_rotm(SPUThread& t SPU_RFA, uint32_t w) { __m128i x = VI(R(RA(w))), y = _mm_and_si128(_mm_sub_epi32(_mm_setzero_si128(), VI(R(RB(w)))), _mm_set1_epi32(63)); SVI(R(RT(w)), _mm_srlv_epi32(x, y)); }   // counts above 31 give 0 (or the sign)
 W_RI7(op_rotmi, ((0 - imm) & 0x3F) > 31 ? 0 : x >> ((0 - imm) & 0x3F))
H_RR(op_rotmah, (int16_t)x >> (((0 - y) & 0x1F) > 15 ? 15 : ((0 - y) & 0x1F)))
H_RI7(op_rotmahi, (int16_t)x >> (((0 - imm) & 0x1F) > 15 ? 15 : ((0 - imm) & 0x1F)))
SPUOP void op_rotma(SPUThread& t SPU_RFA, uint32_t w) { __m128i x = VI(R(RA(w))), y = _mm_and_si128(_mm_sub_epi32(_mm_setzero_si128(), VI(R(RB(w)))), _mm_set1_epi32(63)); SVI(R(RT(w)), _mm_srav_epi32(x, y)); }   // counts above 31 give 0 (or the sign)
W_RI7(op_rotmai, (int32_t)x >> (((0 - imm) & 0x3F) > 31 ? 31 : ((0 - imm) & 0x3F)))
B_RR(op_ceqb, x == y ? 0xFF : 0) H_RR(op_ceqh, x == y ? 0xFFFF : 0) W_RR(op_ceq, x == y ? ~0u : 0)
B_RR(op_cgtb, (int8_t)x > (int8_t)y ? 0xFF : 0) H_RR(op_cgth, (int16_t)x > (int16_t)y ? 0xFFFF : 0) W_RR(op_cgt, (int32_t)x > (int32_t)y ? ~0u : 0)
B_RR(op_clgtb, x > y ? 0xFF : 0) H_RR(op_clgth, x > y ? 0xFFFF : 0) W_RR(op_clgt, x > y ? ~0u : 0)
SPUOP void op_xsbh(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); for (int i = 0; i < 8; i++) d.sh[i] = (int8_t)a.h[i]; }
SPUOP void op_xshw(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); for (int i = 0; i < 4; i++) d.sw[i] = (int16_t)a.w[i]; }
SPUOP void op_xswd(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); for (int i = 0; i < 2; i++) d.sd[i] = (int32_t)a.d[i]; }
SPUOP void op_sumb(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)); SPUReg& d = R(RT(w));
    for (int i = 0; i < 4; i++) {
        uint32_t sa = a.b[4*i] + a.b[4*i+1] + a.b[4*i+2] + a.b[4*i+3], sb = b.b[4*i] + b.b[4*i+1] + b.b[4*i+2] + b.b[4*i+3];
        d.w[i] = (sb << 16) | (sa & 0xFFFF);
    } }
SPUOP void op_orx(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w));
    uint32_t v = a.w[0] | a.w[1] | a.w[2] | a.w[3]; d.w[0] = d.w[1] = d.w[2] = 0; d.w[3] = v; }
SPUOP void op_fsmb(SPUThread& t SPU_RFA, uint32_t w) { uint32_t m = pref(R(RA(w))) & 0xFFFF; SPUReg& d = R(RT(w));
    for (int i = 0; i < 16; i++) BB(d, i) = (m >> (15 - i)) & 1 ? 0xFF : 0; }
SPUOP void op_fsmh(SPUThread& t SPU_RFA, uint32_t w) { uint32_t m = pref(R(RA(w))) & 0xFF; SPUReg& d = R(RT(w));
    for (int i = 0; i < 8; i++) d.h[7 - i] = (m >> (7 - i)) & 1 ? 0xFFFF : 0; }
SPUOP void op_fsm(SPUThread& t SPU_RFA, uint32_t w) { uint32_t m = pref(R(RA(w))) & 0xF; SPUReg& d = R(RT(w));
    for (int i = 0; i < 4; i++) d.w[3 - i] = (m >> (3 - i)) & 1 ? ~0u : 0; }
SPUOP void op_gbb(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); uint32_t v = 0;
    for (int i = 0; i < 16; i++) v = (v << 1) | (BB(a, i) & 1); d.w[0] = d.w[1] = d.w[2] = 0; d.w[3] = v; }
SPUOP void op_gbh(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); uint32_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 1) | (a.h[7 - i] & 1); d.w[0] = d.w[1] = d.w[2] = 0; d.w[3] = v; }
SPUOP void op_gb(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); uint32_t v = 0;
    for (int i = 0; i < 4; i++) v = (v << 1) | (a.w[3 - i] & 1); d.w[0] = d.w[1] = d.w[2] = 0; d.w[3] = v; }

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
#define F_RR(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)); SPUReg& d = R(RT(w)); \
    for (int i = 0; i < 4; i++) { float x = a.f[i], y = b.f[i]; d.f[i] = (expr); } }
#define FC_RR(name, expr) SPUOP void name(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)), b = R(RB(w)); SPUReg& d = R(RT(w)); \
    for (int i = 0; i < 4; i++) { float x = a.f[i], y = b.f[i]; d.w[i] = (expr) ? ~0u : 0; } }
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
SPUOP void op_frest(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w)); for (int i = 0; i < 4; i++) d.f[i] = 1.0f / a.f[i]; }
SPUOP void op_frsqest(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w));
    for (int i = 0; i < 4; i++) d.f[i] = (float)(1.0 / __builtin_sqrt((double)fabsf_(a.f[i]))); }
SPUOP void op_fi(SPUThread& t SPU_RFA, uint32_t w) { R(RT(w)) = R(RB(w)); }
SPUOP void op_frds(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w));
    for (int i = 0; i < 2; i++) { float f = (float)a.df[i]; uint32_t u; __builtin_memcpy(&u, &f, 4); d.d[i] = (uint64_t)u << 32; } }
SPUOP void op_fesd(SPUThread& t SPU_RFA, uint32_t w) { SPUReg a = R(RA(w)); SPUReg& d = R(RT(w));
    for (int i = 0; i < 2; i++) { uint32_t u = (uint32_t)(a.d[i] >> 32); float f; __builtin_memcpy(&f, &u, 4); d.df[i] = f; } }
SPUOP void op_dftsv(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); d.d[0] = d.d[1] = 0; }
SPUOP void op_fscrrd(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); d.d[0] = d.d[1] = 0; }
SPUOP void op_nop(SPUThread& t SPU_RFA, uint32_t) {}
SPUOP void op_mfspr(SPUThread& t SPU_RFA, uint32_t w) { SPUReg& d = R(RT(w)); d.d[0] = d.d[1] = 0; }

