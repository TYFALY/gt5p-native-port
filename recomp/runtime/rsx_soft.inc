// Software RSX: NV40 vertex/fragment program interpreters + a small triangle rasterizer. Included by gcm.cpp.
struct V4 { float x, y, z, w; };
static inline float u2f(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }
static inline float clamp01(float v) { return !(v > 0) ? 0 : (v > 1 ? 1 : v); }
static float f_exp2(float x) { float fl = __builtin_floorf(x); float f = x - fl; float p = 1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * 0.0096181f)));
    int e = (int)fl; if (e < -126) return 0; if (e > 127) e = 127; uint32_t b = (uint32_t)(e + 127) << 23; float s; __builtin_memcpy(&s, &b, 4); return p * s; }
static float f_log2(float x) { if (x <= 0) return -126.f; uint32_t b; __builtin_memcpy(&b, &x, 4); float e = (float)((int)(b >> 23) - 127); b = (b & 0x7FFFFF) | 0x3F800000; float m; __builtin_memcpy(&m, &b, 4);
    return e + (-1.7417939f + (2.8212026f + (-1.4699568f + (0.44717955f - 0.056570851f * m) * m) * m) * m); }
static float f_sin(float x) { const float PI2 = 6.2831853f; x -= PI2 * __builtin_floorf(x / PI2 + 0.5f); float x2 = x * x; return x * (1.f + x2 * (-0.16666667f + x2 * (0.0083333310f + x2 * (-0.00019840874f + x2 * 0.0000027525562f)))); }

// ---- vertex fetch + vertex program -------------------------------------------------------
static bool attr_ea(uint32_t off, uint32_t* ea) { uint32_t o = off & 0x7FFFFFFF; if (off >> 31) { *ea = io_to_ea(o); return *ea != 0; } *ea = RSX_LOCAL + o; return true; }
// immediate-mode vertices: inside BEGIN/END, completing a write to attribute 0 emits a vertex holding the current
// values of all 16 attributes (NV40 behaviour). gcm.cpp collects them; at END they are drawn with g_imm_on set.
#define IMM_MAX 6144u   // a multiple of 12: whole triangles and quads (the 3D grass sends up to 18000 in one BEGIN/END)
static uint32_t g_imm[IMM_MAX][64], g_nimm; static bool g_imm_on, g_in_begin;
static V4 fetch_attr(int i, uint32_t idx) {
    if (g_imm_on) { const uint32_t* v = g_imm[idx < IMM_MAX ? idx : 0] + i * 4; return V4{u2f(v[0]), u2f(v[1]), u2f(v[2]), u2f(v[3])}; }
    uint32_t fmt = g_reg[0x1740 / 4 + i]; uint32_t type = fmt & 0xF, size = (fmt >> 4) & 0xF, stride = fmt >> 8;
    V4 r = {u2f(g_reg[0x1C00 / 4 + i * 4]), u2f(g_reg[0x1C00 / 4 + i * 4 + 1]), u2f(g_reg[0x1C00 / 4 + i * 4 + 2]), u2f(g_reg[0x1C00 / 4 + i * 4 + 3])};
    if (!size) return r;
    uint32_t ea; if (!attr_ea(g_reg[0x1680 / 4 + i], &ea)) return r;
    const uint8_t* p = g_mem + ea + idx * stride;
    float c[4] = {0, 0, 0, 1};
    for (uint32_t k = 0; k < size && k < 4; k++) {
        switch (type) {
        case 1: { int16_t v = (int16_t)(((uint16_t)p[k * 2] << 8) | p[k * 2 + 1]); c[k] = (v + 0.5f) / 32767.5f; } break;   // as the hardware (RPCS3 RSXVertexFetch.glsl): / 1023 and / 511 in type 6 left cracks between car panels
        case 2: { uint32_t u = ((uint32_t)p[k * 4] << 24) | (p[k * 4 + 1] << 16) | (p[k * 4 + 2] << 8) | p[k * 4 + 3]; c[k] = u2f(u); } break;
        case 4: c[k] = p[k] / 255.f; break;
        case 5: c[k] = (float)(int16_t)(((uint16_t)p[k * 2] << 8) | p[k * 2 + 1]); break;
        case 7: c[k] = (float)p[k]; break;
        case 3: { uint32_t hv = ((uint32_t)p[k * 2] << 8) | p[k * 2 + 1], sg = (hv & 0x8000) << 16, ex = (hv >> 10) & 31, mn = hv & 0x3FF;
            c[k] = ex ? u2f(sg | ((ex + 112) << 23) | (mn << 13)) : (sg ? -1.f : 1.f) * (float)mn * (1.f / 16777216.f); } break;
        case 6: { uint32_t u = ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
            c[0] = (float)((int32_t)(u << 21) >> 21) * (32.f / 32767.f); c[1] = (float)((int32_t)(u << 10) >> 21) * (32.f / 32767.f); c[2] = (float)((int32_t)u >> 22) * (64.f / 32767.f); k = size; } break;
        default: break;
        }
    }
    if (type == 4 && size == 4) { /* ARGB-order bytes are already R,G,B,A in memory for vertex colours */ }
    r.x = c[0]; r.y = c[1]; r.z = c[2]; r.w = c[3]; return r;
}
struct VOut { V4 o[16]; };
static inline float comp(const V4& v, int s) { return s == 0 ? v.x : s == 1 ? v.y : s == 2 ? v.z : v.w; }
static void run_vp(const V4* in, VOut* out) {
    V4 R[128]; for (int i = 0; i < 128; i++) R[i] = {0, 0, 0, 0};
    for (int i = 0; i < 16; i++) out->o[i] = {0, 0, 0, 1};
    V4 CC[2] = {{0, 0, 0, 0}, {0, 0, 0, 0}}; int AR[2][4] = {};
    uint32_t pc = g_reg[0x1EA0 / 4] & 0x1FF;
    for (int step = 0; step < 512 && pc < 512; step++, pc++) {
        const uint32_t* w = &g_vpmem[pc * 4];
        uint32_t w0 = w[0], w1 = w[1], w2 = w[2], w3 = w[3];
        uint32_t vop = (w1 >> 22) & 0x1F, sop = (w1 >> 27) & 0x1F;
        uint32_t s[3] = {((w1 & 0xFF) << 9) | ((w2 >> 23) & 0x1FF), (w2 >> 6) & 0x1FFFF, ((w2 & 0x3F) << 11) | ((w3 >> 21) & 0x7FF)};
        V4 src[3];
        for (int k = 0; k < 3; k++) {
            uint32_t t = s[k] & 3; V4 v = {0, 0, 0, 0};
            if (t == 1) v = R[(s[k] >> 2) & 0x3F]; else if (t == 2) v = in[(w1 >> 8) & 0xF];
            else if (t == 3) { uint32_t ci = (w1 >> 12) & 0x3FF; if (w3 & 2) ci += AR[(w0 >> 24) & 1][w0 & 3]; ci = (ci & 0x1FF) * 4; v = {u2f(g_vconst[ci]), u2f(g_vconst[ci + 1]), u2f(g_vconst[ci + 2]), u2f(g_vconst[ci + 3])}; }
            V4 sw = {comp(v, (s[k] >> 14) & 3), comp(v, (s[k] >> 12) & 3), comp(v, (s[k] >> 10) & 3), comp(v, (s[k] >> 8) & 3)};
            if ((w0 >> (21 + k)) & 1) { sw.x = sw.x < 0 ? -sw.x : sw.x; sw.y = sw.y < 0 ? -sw.y : sw.y; sw.z = sw.z < 0 ? -sw.z : sw.z; sw.w = sw.w < 0 ? -sw.w : sw.w; }
            if ((s[k] >> 16) & 1) { sw.x = -sw.x; sw.y = -sw.y; sw.z = -sw.z; sw.w = -sw.w; }
            src[k] = sw;
        }
        V4 a = src[0], b = src[1], c = src[2], r = {0, 0, 0, 0}; bool vec = true;
        switch (vop) {
        case 0: vec = false; break;
        case 1: r = a; break;
        case 2: r = {a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w}; break;
        case 3: r = {a.x + c.x, a.y + c.y, a.z + c.z, a.w + c.w}; break;
        case 4: r = {a.x * b.x + c.x, a.y * b.y + c.y, a.z * b.z + c.z, a.w * b.w + c.w}; break;
        case 5: { float d = a.x * b.x + a.y * b.y + a.z * b.z; r = {d, d, d, d}; } break;
        case 6: { float d = a.x * b.x + a.y * b.y + a.z * b.z + b.w; r = {d, d, d, d}; } break;
        case 7: { float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; r = {d, d, d, d}; } break;
        case 9: r = {a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z, a.w < b.w ? a.w : b.w}; break;
        case 10: r = {a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z, a.w > b.w ? a.w : b.w}; break;
        case 11: r = {(float)(a.x < b.x), (float)(a.y < b.y), (float)(a.z < b.z), (float)(a.w < b.w)}; break;
        case 12: r = {(float)(a.x >= b.x), (float)(a.y >= b.y), (float)(a.z >= b.z), (float)(a.w >= b.w)}; break;
        case 13: { int* ar = AR[(w0 >> 24) & 1]; uint32_t m = w3 >> 13; if (m & 8) ar[0] = (int)__builtin_floorf(a.x); if (m & 4) ar[1] = (int)__builtin_floorf(a.y); if (m & 2) ar[2] = (int)__builtin_floorf(a.z); if (m & 1) ar[3] = (int)__builtin_floorf(a.w); vec = false; } break;
        case 17: r = {0, 0, 0, 0}; break;
        case 21: r = {1, 1, 1, 1}; break;
        case 22: r = {(float)((a.x > 0) - (a.x < 0)), (float)((a.y > 0) - (a.y < 0)), (float)((a.z > 0) - (a.z < 0)), (float)((a.w > 0) - (a.w < 0))}; break;
        case 14: r = {a.x - __builtin_floorf(a.x), a.y - __builtin_floorf(a.y), a.z - __builtin_floorf(a.z), a.w - __builtin_floorf(a.w)}; break;
        case 15: r = {__builtin_floorf(a.x), __builtin_floorf(a.y), __builtin_floorf(a.z), __builtin_floorf(a.w)}; break;
        case 16: r = {(float)(a.x == b.x), (float)(a.y == b.y), (float)(a.z == b.z), (float)(a.w == b.w)}; break;
        case 18: r = {(float)(a.x > b.x), (float)(a.y > b.y), (float)(a.z > b.z), (float)(a.w > b.w)}; break;
        case 19: r = {(float)(a.x <= b.x), (float)(a.y <= b.y), (float)(a.z <= b.z), (float)(a.w <= b.w)}; break;
        case 20: r = {(float)(a.x != b.x), (float)(a.y != b.y), (float)(a.z != b.z), (float)(a.w != b.w)}; break;
        default: vec = false; break;
        }
        float sc = 0; bool scal = true; float x = c.x;
        switch (sop) {
        case 0: scal = false; break;
        case 1: sc = x; break;
        case 2: case 3: sc = 1.f / x; break;
        case 4: sc = 1.f / __builtin_sqrtf(x < 0 ? -x : x); break;
        case 13: sc = f_log2(x); break;
        case 14: sc = f_exp2(x); break;
        case 15: sc = f_sin(x); break;
        case 16: sc = f_sin(x + 1.5707963f); break;
        default: scal = false; break;
        }
        uint32_t dtmp = (w0 >> 15) & 0x3F, stmp = (w3 >> 7) & 0x3F, dst = (w3 >> 2) & 0x1F; bool vres = (w0 >> 30) & 1;
        uint32_t vm = ((w3 >> 16) & 1) | (((w3 >> 15) & 1) << 1) | (((w3 >> 14) & 1) << 2) | (((w3 >> 13) & 1) << 3);   // x y z w
        uint32_t sm = ((w3 >> 20) & 1) | (((w3 >> 19) & 1) << 1) | (((w3 >> 18) & 1) << 2) | (((w3 >> 17) & 1) << 3);
        if ((w0 >> 26) & 1) { r = {clamp01(r.x), clamp01(r.y), clamp01(r.z), clamp01(r.w)}; sc = clamp01(sc); }
        if ((w0 >> 13) & 1) { uint32_t cnd = (w0 >> 10) & 7; const V4& q = CC[(w0 >> 25) & 1];
            for (int k = 0; k < 4; k++) { float v = comp(q, (w0 >> (8 - 2 * k)) & 3); if (!((v < 0 && (cnd & 1)) || (v == 0 && (cnd & 2)) || (v > 0 && (cnd & 4)))) { vm &= ~(1u << k); sm &= ~(1u << k); } } }
        auto put = [](V4& d, const V4& v, uint32_t m) { if (m & 1) d.x = v.x; if (m & 2) d.y = v.y; if (m & 4) d.z = v.z; if (m & 8) d.w = v.w; };
        if (w0 & ((1u << 14) | (1u << 29))) { V4& q = CC[(w0 >> 25) & 1]; if (vec) put(q, r, vm); else if (scal) put(q, V4{sc, sc, sc, sc}, sm); }
        if (vec) { if (dtmp != 0x3F) put(R[dtmp], r, vm); if (vres && dst != 0x1F) put(out->o[dst & 15], r, vm); }
        if (scal) { V4 sv = {sc, sc, sc, sc}; if (stmp != 0x3F) put(R[stmp], sv, sm); if (!vres && dst != 0x1F) put(out->o[dst & 15], sv, sm); }
        if (w3 & 1) break;
    }
}

// ---- textures ------------------------------------------------------------------------------
static inline uint32_t ilog2(uint32_t v) { uint32_t r = 0; while (v > 1) { v >>= 1; r++; } return r; }
static uint32_t swz_off(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t lw = ilog2(w), lh = ilog2(h), m = lw < lh ? lw : lh, o = 0;
    for (uint32_t i = 0; i < m; i++) { o |= ((x >> i) & 1) << (2 * i); o |= ((y >> i) & 1) << (2 * i + 1); }
    if (lw > lh) o |= (x >> m) << (2 * m); else if (lh > lw) o |= (y >> m) << (2 * m);
    return o;
}
// antialiased surfaces hold 2 (AA 3: horizontal) or 4 (AA 4,5: 2x2) samples per pixel; we rasterize at sample resolution
static inline int aa_x() { uint32_t a = (g_reg[0x208 / 4] >> 12) & 0xF; return a >= 3 && a <= 5 ? 2 : 1; }
static inline int aa_y() { uint32_t a = (g_reg[0x208 / 4] >> 12) & 0xF; return a == 4 || a == 5 ? 2 : 1; }
// colour surface address: SURFACE_FORMAT type (bits 8-11) 2 = swizzled, size 1<<bits16-23 x 1<<bits24-31
static inline uint32_t surf_off(uint32_t x, uint32_t y, uint32_t pitch, uint32_t bpp) {
    uint32_t f = g_reg[0x208 / 4];
    if (((f >> 8) & 0xF) == 2) return swz_off(x, y, 1u << ((f >> 16) & 0xFF), 1u << ((f >> 24) & 0xFF)) * bpp;
    return y * pitch + x * bpp;
}
static inline void rgb565(uint16_t c, float* o) { o[0] = ((c >> 11) & 31) / 31.f; o[1] = ((c >> 5) & 63) / 63.f; o[2] = (c & 31) / 31.f; }
static V4 sample_dxt(const uint8_t* base, uint32_t x, uint32_t y, uint32_t w, int kind) {
    uint32_t bw = (w + 3) >> 2, bs = kind == 1 ? 8 : 16; const uint8_t* b = base + ((y >> 2) * bw + (x >> 2)) * bs;
    const uint8_t* cb = kind == 1 ? b : b + 8;
    uint16_t c0 = (uint16_t)((cb[0] << 8) | cb[1]), c1 = (uint16_t)((cb[2] << 8) | cb[3]);   // stored big-endian by the PS3 loader? try LE below
    c0 = (uint16_t)(cb[0] | (cb[1] << 8)); c1 = (uint16_t)(cb[2] | (cb[3] << 8));
    float p[4][4]; rgb565(c0, p[0]); rgb565(c1, p[1]); p[0][3] = p[1][3] = 1; p[2][3] = p[3][3] = 1;
    if (kind != 1 || c0 > c1) { for (int k = 0; k < 3; k++) { p[2][k] = (2 * p[0][k] + p[1][k]) / 3; p[3][k] = (p[0][k] + 2 * p[1][k]) / 3; } }
    else { for (int k = 0; k < 3; k++) { p[2][k] = (p[0][k] + p[1][k]) / 2; p[3][k] = 0; } p[3][3] = 0; }
    uint32_t idx = (cb[4 + (y & 3)] >> (2 * (x & 3))) & 3; V4 r = {p[idx][0], p[idx][1], p[idx][2], p[idx][3]};
    if (kind == 3) { uint32_t n = (x & 3) + 4 * (y & 3); r.w = ((b[n >> 1] >> ((n & 1) * 4)) & 15) / 15.f; }
    else if (kind == 5) { float a0 = b[0], a1 = b[1]; uint64_t bits = 0; for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
        uint32_t ai = (uint32_t)((bits >> (3 * ((x & 3) + 4 * (y & 3)))) & 7); float a;
        if (ai == 0) a = a0; else if (ai == 1) a = a1; else if (a0 > a1) a = ((8 - ai) * a0 + (ai - 1) * a1) / 7; else if (ai < 6) a = ((6 - ai) * a0 + (ai - 1) * a1) / 5; else a = ai == 6 ? 0 : 255;
        r.w = a / 255.f; }
    return r;
}
static V4 tex_sample_raw(int u, float s, float t);
// sRGB -> linear via a 4096-entry table (texture gamma flags, address register bits 20-23: R,G,B,A)
static float g_s2l[4097]; static bool g_s2l_ok;
static float s2l(float x) {
    if (!g_s2l_ok) { for (int i = 0; i <= 4096; i++) { float v = i / 4096.f; g_s2l[i] = v <= 0.04045f ? v / 12.92f : f_exp2(2.4f * f_log2((v + 0.055f) / 1.055f)); } g_s2l_ok = true; }
    x = x < 0 ? 0 : x > 1 ? 1 : x; return g_s2l[(int)(x * 4096.f + 0.5f)];
}
static float l2s(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; return x <= 0.0031308f ? x * 12.92f : 1.055f * f_exp2(f_log2(x) / 2.4f) - 0.055f; }
static uint32_t tex_gamma(int u) {
    uint32_t tf = ((g_tex[u][1] >> 8) & 0xFF) & ~0x60u;
    if ((tf >= 0x81 && tf <= 0x88) || tf == 0x8B || tf == 0x8D || tf == 0x8E || tf == 0x8F || tf == 0x97 || tf == 0x9D || tf == 0x9E) return (g_tex[u][2] >> 20) & 0xF;
    return 0;
}
static V4 tex_sample(int u, float s, float t) {
    V4 c = tex_sample_raw(u, s, t); uint32_t rm = g_tex[u][4] & 0xFFFF;
    if (!((rm & 0xFF00) == 0xAA00 && (rm & 0xFF) == 0xE4)) {
        float in[4] = {c.w, c.x, c.y, c.z}, o[4]; for (int i = 0; i < 4; i++) { uint32_t m = (rm >> (8 + 2 * i)) & 3; o[i] = m == 0 ? 0.f : m == 1 ? 1.f : in[(rm >> (2 * i)) & 3]; }
        c = {o[1], o[2], o[3], o[0]};
    }
    if (uint32_t g = tex_gamma(u)) { if (g & 1) c.x = s2l(c.x); if (g & 2) c.y = s2l(c.y); if (g & 4) c.z = s2l(c.z); if (g & 8) c.w = s2l(c.w); }
    return c;
}
static V4 tex_sample_raw(int u, float s, float t) {
    uint32_t off = g_tex[u][0], fmt = g_tex[u][1], w = g_tex[u][6] >> 16, h = g_tex[u][6] & 0xFFFF, addr = g_tex[u][2];
    if (!fmt || !w || !h) return {0, 0, 0, 1};
    uint32_t loc = fmt & 3, ea = loc == 1 ? RSX_LOCAL + off : io_to_ea(off); if (!ea) return {1, 0, 1, 1};
    uint32_t f = (fmt >> 8) & 0xFF, ft = f & 0x1F; bool lin = f & 0x20, un = f & 0x40;
    float fx = un ? s : s * w, fy = un ? t : t * h; int xi = (int)__builtin_floorf(fx), yi = (int)__builtin_floorf(fy);
    uint32_t ws = addr & 0xF, wt = (addr >> 8) & 0xF;
    auto wrap = [](int v, int n, uint32_t m) -> uint32_t { if (m == 2) { int p = v % (2 * n); if (p < 0) p += 2 * n; return p < n ? p : 2 * n - 1 - p; } if (m == 1 || m == 0) { int p = v % n; if (p < 0) p += n; return p; } return v < 0 ? 0 : (v >= n ? n - 1 : v); };
    uint32_t x = wrap(xi, (int)w, ws), y = wrap(yi, (int)h, wt);
    const uint8_t* base = g_mem + ea;
    switch (ft) {
    case 5: { uint32_t pitch = lin ? (g_reg[0x1840 / 4 + u] & 0xFFFFF) : w * 4; if (!pitch) pitch = w * 4;
        const uint8_t* p = lin ? base + y * pitch + x * 4 : base + swz_off(x, y, w, h) * 4; return {p[1] / 255.f, p[2] / 255.f, p[3] / 255.f, p[0] / 255.f}; }
    case 4: { uint32_t pitch = lin ? (g_reg[0x1840 / 4 + u] & 0xFFFFF) : w * 2; const uint8_t* p = lin ? base + y * pitch + x * 2 : base + swz_off(x, y, w, h) * 2;
        float c[3]; rgb565((uint16_t)((p[0] << 8) | p[1]), c); return {c[0], c[1], c[2], 1}; }
    case 1: { uint32_t pitch = lin ? (g_reg[0x1840 / 4 + u] & 0xFFFFF) : w; const uint8_t* p = lin ? base + y * pitch + x : base + swz_off(x, y, w, h); float v = *p / 255.f; return {v, v, v, v}; }
    case 6: return sample_dxt(base, x, y, w, 1);
    case 7: return sample_dxt(base, x, y, w, 3);
    case 8: return sample_dxt(base, x, y, w, 5);
    default: return {1, 0, 1, 1};
    }
}

// ---- fragment program ------------------------------------------------------------------------
struct FPIns { uint32_t w[4]; V4 k; bool has_k; };
static inline uint32_t sw16(uint32_t v) { return (v >> 16) | (v << 16); }
typedef float F8 __attribute__((ext_vector_type(8)));
typedef int I8 __attribute__((ext_vector_type(8)));
struct Q8 { F8 x, y, z, w; };
static inline F8 bc8(float v) { return (F8)(v); }
static inline F8 sel8(I8 m, F8 a, F8 b) { return (F8)(((I8)a & m) | ((I8)b & ~m)); }
static inline F8 m08(F8 a, F8 b) { return sel8((a == 0.f) | (b == 0.f), bc8(0.f), a * b); }   // NV40: 0 * inf = 0
static inline F8 abs8(F8 a) { return (F8)((I8)a & 0x7FFFFFFF); }
static inline F8 sat8(F8 a) { a = sel8(a > 0.f, a, bc8(0.f)); return sel8(a > 1.f, bc8(1.f), a); }
static inline F8 floor8(F8 a) { return __builtin_elementwise_floor(a); }
static inline F8 one8(I8 m) { return sel8(m, bc8(1.f), bc8(0.f)); }
static inline F8 exp28(F8 x) { F8 fl = floor8(x), f = x - fl; F8 p = 1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * 0.0096181f)));
    I8 e = __builtin_convertvector(sel8(fl > 127.f, bc8(127.f), sel8(fl > -127.f, fl, bc8(-127.f))), I8); return sel8(e < -126, bc8(0.f), p * (F8)((e + 127) << 23)); }
static inline F8 log28(F8 x) { I8 b = (I8)x; F8 e = __builtin_convertvector((b >> 23) - 127, F8); F8 m = (F8)((b & 0x7FFFFF) | 0x3F800000);
    return sel8(x <= 0.f, bc8(-126.f), e + (-1.7417939f + (2.8212026f + (-1.4699568f + (0.44717955f - 0.056570851f * m) * m) * m) * m)); }
static inline F8 rsq8(F8 a) { F8 r; for (int i = 0; i < 8; i++) r[i] = 1.f / __builtin_sqrtf(a[i]); return r; }
static inline F8 sin8(F8 x) { const float PI2 = 6.2831853f; x -= PI2 * floor8(x / PI2 + 0.5f); F8 x2 = x * x; return x * (1.f + x2 * (-0.16666667f + x2 * (0.0083333310f + x2 * (-0.00019840874f + x2 * 0.0000027525562f)))); }
static inline F8 comp8(const Q8& v, int s) { return s == 0 ? v.x : s == 1 ? v.y : s == 2 ? v.z : v.w; }
static inline Q8 splat8(F8 v) { return Q8{v, v, v, v}; }
static inline I8 cond8(uint32_t cnd, F8 v) { I8 m = 0; if (cnd & 1) m |= v < 0.f; if (cnd & 2) m |= v == 0.f; if (cnd & 4) m |= v > 0.f; return m; }
// Runs the fragment program on n (1..8) pixels at once; returns the bitmask of lanes that survived KIL.
static uint32_t run_fp8(const FPIns* prog, int np, const Q8* f, int n, Q8* out) {
    Q8 R[128]; for (int i = 0; i < 16; i++) R[i] = R[64 + i] = splat8(bc8(0.f));
    Q8 CC[2] = {splat8(bc8(0.f)), splat8(bc8(0.f))}; uint32_t alive = (1u << n) - 1;
    for (int pc = 0; pc < np; pc++) {
        const FPIns& I = prog[pc]; uint32_t w0 = I.w[0]; uint32_t op = (w0 >> 24) & 0x3F;
        Q8 src[3];
        for (int k = 0; k < 3; k++) {
            uint32_t s = I.w[1 + k], t = s & 3; Q8 v;
            if (t == 0) v = R[((s >> 2) & 0x3F) + (((s >> 8) & 1) ? 64 : 0)]; else if (t == 1) v = f[(w0 >> 13) & 0xF];
            else if (t == 2) v = Q8{bc8(I.k.x), bc8(I.k.y), bc8(I.k.z), bc8(I.k.w)}; else v = splat8(bc8(0.f));
            Q8 sw = {comp8(v, (s >> 9) & 3), comp8(v, (s >> 11) & 3), comp8(v, (s >> 13) & 3), comp8(v, (s >> 15) & 3)};
            if (t != 1 && ((I.w[2] >> (19 + 3 * k)) & 7) == 4) sw = {sat8(sw.x), sat8(sw.y), sat8(sw.z), sat8(sw.w)};   // source precision modifier: saturate
            if ((s >> (k ? 18 : 29)) & 1) sw = {abs8(sw.x), abs8(sw.y), abs8(sw.z), abs8(sw.w)};
            if ((s >> 17) & 1) sw = {-sw.x, -sw.y, -sw.z, -sw.w};
            src[k] = sw;
        }
        const Q8 &a = src[0], &b = src[1], &c = src[2]; Q8 r = splat8(bc8(0.f)); bool wr = true;
        auto tex = [&](bool proj) { uint32_t u = (w0 >> 17) & 0xF; F8 s_ = a.x, t_ = a.y; if (proj) { s_ = a.x / a.w; t_ = a.y / a.w; }
            for (int i = 0; i < n; i++) { V4 q = tex_sample(u, s_[i], t_[i]); if ((w0 >> 21) & 1) q = {q.x * 2 - 1, q.y * 2 - 1, q.z * 2 - 1, q.w * 2 - 1}; r.x[i] = q.x; r.y[i] = q.y; r.z[i] = q.z; r.w[i] = q.w; } };
        switch (op) {
        case 0: wr = false; break;
        case 1: r = a; break;
        case 2: r = {m08(a.x, b.x), m08(a.y, b.y), m08(a.z, b.z), m08(a.w, b.w)}; break;
        case 3: r = {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; break;
        case 4: r = {m08(a.x, b.x) + c.x, m08(a.y, b.y) + c.y, m08(a.z, b.z) + c.z, m08(a.w, b.w) + c.w}; break;
        case 5: r = splat8(m08(a.x, b.x) + m08(a.y, b.y) + m08(a.z, b.z)); break;
        case 6: r = splat8(m08(a.x, b.x) + m08(a.y, b.y) + m08(a.z, b.z) + m08(a.w, b.w)); break;
        case 7: r = {bc8(1.f), a.y * b.y, a.z, b.w}; break;
        case 8: r = {sel8(a.x < b.x, a.x, b.x), sel8(a.y < b.y, a.y, b.y), sel8(a.z < b.z, a.z, b.z), sel8(a.w < b.w, a.w, b.w)}; break;
        case 9: r = {sel8(a.x > b.x, a.x, b.x), sel8(a.y > b.y, a.y, b.y), sel8(a.z > b.z, a.z, b.z), sel8(a.w > b.w, a.w, b.w)}; break;
        case 10: r = {one8(a.x < b.x), one8(a.y < b.y), one8(a.z < b.z), one8(a.w < b.w)}; break;
        case 11: r = {one8(a.x >= b.x), one8(a.y >= b.y), one8(a.z >= b.z), one8(a.w >= b.w)}; break;
        case 12: r = {one8(a.x <= b.x), one8(a.y <= b.y), one8(a.z <= b.z), one8(a.w <= b.w)}; break;
        case 13: r = {one8(a.x > b.x), one8(a.y > b.y), one8(a.z > b.z), one8(a.w > b.w)}; break;
        case 14: r = {one8(a.x != b.x), one8(a.y != b.y), one8(a.z != b.z), one8(a.w != b.w)}; break;
        case 15: r = {one8(a.x == b.x), one8(a.y == b.y), one8(a.z == b.z), one8(a.w == b.w)}; break;
        case 16: r = {a.x - floor8(a.x), a.y - floor8(a.y), a.z - floor8(a.z), a.w - floor8(a.w)}; break;
        case 17: r = {floor8(a.x), floor8(a.y), floor8(a.z), floor8(a.w)}; break;
        case 18: { uint32_t cs = I.w[1] >> 21, cnd = (I.w[1] >> 18) & 7; const Q8& q = CC[I.w[1] >> 31]; I8 kill = 0;
            for (int k = 0; k < 4; k++) kill |= cond8(cnd, comp8(q, (cs >> (2 * k)) & 3));
            for (int i = 0; i < n; i++) if (kill[i]) alive &= ~(1u << i);
            if (!alive) return 0; wr = false; } break;
        case 21: case 22: case 33: break;
        case 23: case 25: case 47: case 49: tex(false); break;   // TEX; TXD/TXL/TXB at base level
        case 24: tex(true); break;
        case 26: r = splat8(1.f / a.x); break;
        case 27: r = splat8(rsq8(abs8(a.x))); break;
        case 28: r = splat8(exp28(a.x)); break;
        case 29: r = splat8(log28(a.x)); break;
        case 60: r = {bc8(1.f), a.y, sel8(a.y > 0.f, exp28(a.w), bc8(0.f)), bc8(1.f)}; break;   // LIF (see gpu.cpp)
        case 31: r = {a.x * b.x + (1 - a.x) * c.x, a.y * b.y + (1 - a.y) * c.y, a.z * b.z + (1 - a.z) * c.z, a.w * b.w + (1 - a.w) * c.w}; break;
        case 32: r = splat8(bc8(1.f)); break;
        case 34: r = splat8(sin8(a.x + 1.5707963f)); break;
        case 35: r = splat8(sin8(a.x)); break;
        case 38: r = splat8(sel8(a.x == 0.f, bc8(0.f), exp28(b.x * log28(abs8(a.x))))); break;
        case 46: r = splat8(a.x * b.x + a.y * b.y + c.x); break;
        case 56: r = splat8(a.x * b.x + a.y * b.y); break;
        case 57: { F8 l = rsq8(a.x * a.x + a.y * a.y + a.z * a.z + 1e-20f); r = {a.x * l, a.y * l, a.z * l, a.w}; } break;
        case 58: r = {a.x / b.x, a.y / b.x, a.z / b.x, a.w / b.x}; break;
        case 59: { F8 d = rsq8(abs8(b.x) + 1e-30f); r = {a.x * d, a.y * d, a.z * d, a.w * d}; } break;
        default: wr = false; break;
        }
        if (wr) {
            uint32_t sc = (I.w[2] >> 28) & 7;
            if (sc) { float m = sc == 1 ? 2.f : sc == 2 ? 4.f : sc == 3 ? 8.f : sc == 5 ? .5f : sc == 6 ? .25f : sc == 7 ? .125f : 1.f; r.x *= m; r.y *= m; r.z *= m; r.w *= m; }
            uint32_t d = ((w0 >> 1) & 0x3F) + (((w0 >> 7) & 1) ? 64 : 0); if ((w0 >> 31) & 1) r = {sat8(r.x), sat8(r.y), sat8(r.z), sat8(r.w)};
            uint32_t mask = (w0 >> 9) & 0xF, cnd = (I.w[1] >> 18) & 7;
            I8 lm[4] = {-1, -1, -1, -1};
            if (cnd != 7) { uint32_t cs = I.w[1] >> 21; const Q8 q = CC[I.w[1] >> 31]; for (int k = 0; k < 4; k++) lm[k] = cond8(cnd, comp8(q, (cs >> (2 * k)) & 3)); }
            auto put = [&](Q8& t) { if (mask & 1) t.x = sel8(lm[0], r.x, t.x); if (mask & 2) t.y = sel8(lm[1], r.y, t.y); if (mask & 4) t.z = sel8(lm[2], r.z, t.z); if (mask & 8) t.w = sel8(lm[3], r.w, t.w); };
            if (!((w0 >> 30) & 1)) put(R[d]);
            if ((w0 >> 8) & 1) put(CC[(I.w[1] >> 30) & 1]);
        }
        if (w0 & 1) break;
    }
    *out = (g_reg[0x1D60 / 4] & 0x40) ? R[0] : R[64];
    return alive;
}

// ---- rasterizer --------------------------------------------------------------------------------
struct SV { float x, y, z, iw; V4 v[16]; };
static const int FP_MAX = 2048;   // instructions. 512 slots until 2026-12-23: the longer car lamp programs were cut in half and showed their normal map
static FPIns g_fp[FP_MAX]; static int g_fp_n;
static uint32_t g_draws_soft;
static void load_fp() {
    uint32_t reg = g_reg[0x8E4 / 4], o = reg & ~3u; uint32_t ea = (reg & 3) == 1 ? RSX_LOCAL + o : io_to_ea(o); g_fp_n = 0; if (!ea) return;
    for (int i = 0; i < 2 * FP_MAX && g_fp_n < FP_MAX; i++) {
        FPIns& I = g_fp[g_fp_n]; for (int k = 0; k < 4; k++) I.w[k] = sw16(ld32(g_mem, ea + (uint32_t)(i * 16 + k * 4)));
        I.has_k = false; bool needk = false; for (int k = 0; k < 3; k++) if ((I.w[1 + k] & 3) == 2) needk = true;
        if (I.w[2] >> 31) needk = false;   // a branch: words 2 and 3 are jump targets, not sources
        g_fp_n++;
        if (needk) { i++; I.has_k = true; I.k = {u2f(sw16(ld32(g_mem, ea + (uint32_t)(i * 16)))), u2f(sw16(ld32(g_mem, ea + (uint32_t)(i * 16 + 4)))), u2f(sw16(ld32(g_mem, ea + (uint32_t)(i * 16 + 8)))), u2f(sw16(ld32(g_mem, ea + (uint32_t)(i * 16 + 12))))}; }
        if (I.w[0] & 1) break;
        if (g_fp_n == FP_MAX) { static int said; if (said++ < 4) { rt_print("[FPOP] fragment program without an end, 0x8E4="); rt_print_hex(reg, 8); rt_print("\n"); } }
    }
}
static inline float blend_f(uint32_t f, float s, float sa, float d, float da) {
    switch (f) { case 0: return 0; case 1: return 1; case 0x300: return s; case 0x301: return 1 - s; case 0x302: return sa; case 0x303: return 1 - sa; case 0x304: return da; case 0x305: return 1 - da; case 0x306: return d; case 0x307: return 1 - d; default: return 1; }
}
static struct { uint32_t col, n, fpz; } g_pxc[16]; static int g_npxc;
static void px_count(uint32_t col, bool z) { int k = 0; for (; k < g_npxc; k++) if (g_pxc[k].col == col) break; if (k == g_npxc) { if (g_npxc == 16) return; g_pxc[g_npxc++] = {col, 0, 0}; } g_pxc[k].n++; if (z) g_pxc[k].fpz++; }
extern uint32_t g_dmeth[0x20];
void soft_report() { for (int k = 0; k < 16; k++) if (g_dmeth[k]) { rt_print("[DMETH] "); rt_print_hex(0x1800 + k * 4, 4); rt_print(" x "); rt_print_dec(g_dmeth[k]); rt_print("\n"); } for (int k = 0; k < g_npxc; k++) { rt_print("[PIX] colA "); rt_print_hex(g_pxc[k].col, 8); rt_print(" pixels "); rt_print_dec(g_pxc[k].n); rt_print(" transparent "); rt_print_dec(g_pxc[k].fpz); rt_print("\n"); } }
static void draw_tri(const SV& a, const SV& b, const SV& c, int band, int nb) {
    uint32_t sfmt = g_reg[0x208 / 4] & 0x1F, pitch = g_reg[0x20C / 4] & 0xFFFFFF; uint32_t col = RSX_LOCAL + (g_reg[0x210 / 4] & 0x0FFFFFFF);
    uint32_t cw = g_reg[0x200 / 4] >> 16, ch = g_reg[0x204 / 4] >> 16; if (!pitch || !cw || !ch) return;
    int ax = aa_x(), ay = aa_y(); cw *= ax; ch *= ay;
    float minx = a.x < b.x ? a.x : b.x; minx = minx < c.x ? minx : c.x; float maxx = a.x > b.x ? a.x : b.x; maxx = maxx > c.x ? maxx : c.x;
    float miny = a.y < b.y ? a.y : b.y; miny = miny < c.y ? miny : c.y; float maxy = a.y > b.y ? a.y : b.y; maxy = maxy > c.y ? maxy : c.y;
    int x0 = (int)__builtin_floorf(minx), x1 = (int)__builtin_ceilf(maxx), y0 = (int)__builtin_floorf(miny), y1 = (int)__builtin_ceilf(maxy);
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > (int)cw) x1 = cw; if (y1 > (int)ch) y1 = ch;
    uint32_t sc = g_reg[0x8C0 / 4], sd = g_reg[0x8C4 / 4];
    if (sc || sd) { int sx = sc & 0xFFFF, sw_ = sc >> 16, sy = sd & 0xFFFF, sh = sd >> 16; sx *= ax; sw_ *= ax; sy *= ay; sh *= ay; if (x0 < sx) x0 = sx; if (y0 < sy) y0 = sy; if (x1 > sx + sw_) x1 = sx + sw_; if (y1 > sy + sh) y1 = sy + sh; }
    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); if (area == 0) return; float ia = 1.f / area;
    bool blend = g_reg[0x310 / 4] & 1; uint32_t sf = g_reg[0x314 / 4], df = g_reg[0x318 / 4]; bool at = g_reg[0x304 / 4] & 1; uint32_t afn = g_reg[0x308 / 4] & 7; float aref = (g_reg[0x30C / 4] & 0xFF) / 255.f; uint32_t sfc = sf & 0xFFFF, dfc = df & 0xFFFF, sfa = sf >> 16, dfa = df >> 16;
    bool zt = g_reg[0xA74 / 4] & 1, zw = g_reg[0xA70 / 4] & 1; uint32_t zfn = g_reg[0xA6C / 4] & 7, zoff = g_reg[0x214 / 4] & 0x0FFFFFFF, zp = g_reg[0x22C / 4] & 0xFFFFFF; bool cmask = g_reg[0x324 / 4] != 0;
    if (((g_reg[0x208 / 4] >> 5) & 7) != 2) zt = false;       // only Z24S8 surfaces are modelled
    if (!zp || !zoff) zt = false;
    { static int nd = -1; if (nd < 0) nd = GetFileAttributesA("nodepth.txt") != 0xFFFFFFFFu; if (nd) { zt = false; cmask = true; } }
    bool zbuf = ((g_reg[0x208 / 4] >> 5) & 7) == 2 && zp && zoff;
    bool st = zbuf && (g_reg[0x328 / 4] & 1); bool back = (g_reg[0x348 / 4] & 1) && ((area > 0) == ((g_reg[0x1834 / 4] & 0xFFFF) == 0x0901));
    uint32_t sb = back ? 0x34C : 0x32C; uint32_t swm = g_reg[sb / 4] & 0xFF, sfn = g_reg[(sb + 4) / 4] & 7, sref = g_reg[(sb + 8) / 4] & 0xFF, sfm = g_reg[(sb + 12) / 4] & 0xFF;
    uint32_t sopf = g_reg[(sb + 16) / 4], sopz = g_reg[(sb + 20) / 4], sopp = g_reg[(sb + 24) / 4];
    auto sop = [&](uint32_t op, uint32_t v) -> uint32_t { switch (op) { case 0: return 0; case 0x1E01: return sref; case 0x1E02: return v < 255 ? v + 1 : 255; case 0x1E03: return v ? v - 1 : 0; case 0x150A: return ~v & 0xFF; case 0x8507: return (v + 1) & 0xFF; case 0x8508: return (v - 1) & 0xFF; default: return v; } };
    int bx[8], by[8], nb8 = 0; F8 bl0 = 0, bl1 = 0, bl2 = 0;
    auto shade = [&]() {
        int n = nb8; nb8 = 0;
        for (int i = n; i < 8; i++) { bl0[i] = bl0[0]; bl1[i] = bl1[0]; bl2[i] = bl2[0]; }
        F8 pw = bl0 * a.iw + bl1 * b.iw + bl2 * c.iw, ipw = 1.f / pw; F8 q0 = bl0 * a.iw * ipw, q1 = bl1 * b.iw * ipw, q2 = bl2 * c.iw * ipw;
        auto mix = [&](int o) { Q8 r; r.x = q0 * a.v[o].x + q1 * b.v[o].x + q2 * c.v[o].x; r.y = q0 * a.v[o].y + q1 * b.v[o].y + q2 * c.v[o].y; r.z = q0 * a.v[o].z + q1 * b.v[o].z + q2 * c.v[o].z; r.w = q0 * a.v[o].w + q1 * b.v[o].w + q2 * c.v[o].w; return r; };
        Q8 f[16]; F8 fx = 0, fy = 0; for (int i = 0; i < n; i++) { fx[i] = bx[i] + 0.5f; fy[i] = by[i] + 0.5f; }
        f[0] = {fx, fy, bl0 * a.z + bl1 * b.z + bl2 * c.z, pw}; f[1] = mix(1); f[2] = mix(2); f[3] = mix(5);
        for (int k = 0; k < 8; k++) f[4 + k] = mix(7 + k);
        f[12] = mix(15); f[13] = mix(6); f[14] = f[15] = splat8(bc8(0.f));
        Q8 o; uint32_t alive = run_fp8(g_fp, g_fp_n, f, n, &o);
        for (int i = 0; i < n; i++) { if (!(alive & (1u << i))) continue;
            float cr = clamp01(o.x[i]), cg = clamp01(o.y[i]), cb = clamp01(o.z[i]), ca = clamp01(o.w[i]);
            if (g_reg[0x1FEC / 4]) { cr = l2s(cr); cg = l2s(cg); cb = l2s(cb); }   // SHADER_PACKER: sRGB output
            if (at) { bool ap; switch (afn) { case 0: ap = false; break; case 1: ap = ca < aref; break; case 2: ap = ca == aref; break; case 3: ap = ca <= aref; break; case 4: ap = ca > aref; break; case 5: ap = ca != aref; break; case 6: ap = ca >= aref; break; default: ap = true; } if (!ap) continue; }
            uint8_t* d = g_mem + col + surf_off((uint32_t)bx[i], (uint32_t)by[i], pitch, sfmt == 3 ? 2 : 4);
            if (sfmt == 3) { uint16_t v = (uint16_t)((d[0] << 8) | d[1]); float dr = ((v >> 11) & 31) / 31.f, dg = ((v >> 5) & 63) / 63.f, db = (v & 31) / 31.f;
                if (blend) { cr = cr * blend_f(sfc, cr, ca, dr, 1) + dr * blend_f(dfc, cr, ca, dr, 1); cg = cg * blend_f(sfc, cg, ca, dg, 1) + dg * blend_f(dfc, cg, ca, dg, 1); cb = cb * blend_f(sfc, cb, ca, db, 1) + db * blend_f(dfc, cb, ca, db, 1); }
                uint16_t nv = (uint16_t)(((int)(clamp01(cr) * 31 + .5f) << 11) | ((int)(clamp01(cg) * 63 + .5f) << 5) | (int)(clamp01(cb) * 31 + .5f)); d[0] = nv >> 8; d[1] = (uint8_t)nv; continue; }
            float dr = d[1] / 255.f, dg = d[2] / 255.f, db = d[3] / 255.f, da = d[0] / 255.f;
            if (blend) { float nr = cr * blend_f(sfc, cr, ca, dr, da) + dr * blend_f(dfc, cr, ca, dr, da), ng = cg * blend_f(sfc, cg, ca, dg, da) + dg * blend_f(dfc, cg, ca, dg, da), nb_ = cb * blend_f(sfc, cb, ca, db, da) + db * blend_f(dfc, cb, ca, db, da);
                float na = ca * blend_f(sfa, ca, ca, da, da) + da * blend_f(dfa, ca, ca, da, da); cr = nr; cg = ng; cb = nb_; ca = na; }
            d[0] = (uint8_t)(clamp01(ca) * 255 + .5f); d[1] = (uint8_t)(clamp01(cr) * 255 + .5f); d[2] = (uint8_t)(clamp01(cg) * 255 + .5f); d[3] = (uint8_t)(clamp01(cb) * 255 + .5f);
        }
    };
    for (int y = y0; y < y1; y++) if (nb == 1 || (y >> 2) % nb == band) for (int x = x0; x < x1; x++) {
        float px = x + 0.5f, py = y + 0.5f;
        float e0 = (b.x - px) * (c.y - py) - (b.y - py) * (c.x - px), e1 = (c.x - px) * (a.y - py) - (c.y - py) * (a.x - px), e2 = (a.x - px) * (b.y - py) - (a.y - py) * (b.x - px);
        { float sg = area > 0 ? 1.f : -1.f; float s0 = e0 * sg, s1 = e1 * sg, s2 = e2 * sg;
          if (s0 < 0 || s1 < 0 || s2 < 0) continue;
          auto tl = [&](const SV& p, const SV& q) { float dy = (q.y - p.y) * sg, dx = (q.x - p.x) * sg; return dy > 0 || (dy == 0 && dx > 0); };
          if ((s0 == 0 && !tl(b, c)) || (s1 == 0 && !tl(c, a)) || (s2 == 0 && !tl(a, b))) continue; }
        float l0 = e0 * ia, l1 = e1 * ia, l2 = e2 * ia;
        if (st) {
            uint8_t* sd = g_mem + RSX_LOCAL + zoff + (uint32_t)y * zp + (uint32_t)x * 4 + 3; uint32_t sv = *sd, a_ = sref & sfm, b_ = sv & sfm; bool sp;
            switch (sfn) { case 0: sp = false; break; case 1: sp = a_ < b_; break; case 2: sp = a_ == b_; break; case 3: sp = a_ <= b_; break; case 4: sp = a_ > b_; break; case 5: sp = a_ != b_; break; case 6: sp = a_ >= b_; break; default: sp = true; }
            bool zp_ = true;
            if (sp && zt) { float zz = l0 * a.z + l1 * b.z + l2 * c.z; uint32_t z24 = (uint32_t)(clamp01(zz) * 16777215.f + .5f); uint32_t oz = ((uint32_t)sd[-3] << 16) | ((uint32_t)sd[-2] << 8) | sd[-1];
                switch (zfn) { case 0: zp_ = false; break; case 1: zp_ = z24 < oz; break; case 2: zp_ = z24 == oz; break; case 3: zp_ = z24 <= oz; break; case 4: zp_ = z24 > oz; break; case 5: zp_ = z24 != oz; break; case 6: zp_ = z24 >= oz; break; default: zp_ = true; }
                if (zp_ && zw) { sd[-3] = (uint8_t)(z24 >> 16); sd[-2] = (uint8_t)(z24 >> 8); sd[-1] = (uint8_t)z24; } }
            uint32_t nv = sop(!sp ? sopf : !zp_ ? sopz : sopp, sv); *sd = (uint8_t)((sv & ~swm) | (nv & swm));
            if (!sp || !zp_) continue;
        } else if (zt) {
            float zz = l0 * a.z + l1 * b.z + l2 * c.z; uint32_t z24 = (uint32_t)(clamp01(zz) * 16777215.f + .5f);
            uint8_t* zd = g_mem + RSX_LOCAL + zoff + (uint32_t)y * zp + (uint32_t)x * 4; uint32_t old = __builtin_bswap32(*(uint32_t*)zd), oz = old >> 8; bool pass;
            switch (zfn) { case 0: pass = false; break; case 1: pass = z24 < oz; break; case 2: pass = z24 == oz; break; case 3: pass = z24 <= oz; break; case 4: pass = z24 > oz; break; case 5: pass = z24 != oz; break; case 6: pass = z24 >= oz; break; default: pass = true; }
            if (!pass) continue;
            if (zw) *(uint32_t*)zd = __builtin_bswap32((z24 << 8) | (old & 0xFF));
        }
        if (!cmask) continue;
        bx[nb8] = x; by[nb8] = y; bl0[nb8] = l0; bl1[nb8] = l1; bl2[nb8] = l2; if (++nb8 == 8) shade();
    }
    if (nb8) shade();
}
// ---- worker pool: every worker walks the whole triangle list in order and owns interleaved 4-row bands, so per-pixel order is kept
// per-draw buffers grow with the largest draw seen: a fixed 64K-index cap silently cut off the tail of big meshes
// (the My Page photo backdrops are single draws of > 64K indices: their last panels came out black)
extern "C" __declspec(dllimport) int WINAPI VirtualFree(void*, size_t, DWORD);
static void* big_alloc(void* old, size_t bytes) { if (old) VirtualFree(old, 0, 0x8000 /* MEM_RELEASE */); return VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }
static uint32_t* g_tris; static uint32_t g_ntris, g_tcap; static const SV* g_tri_vs;
static SRWLOCK g_pool_lk; static CONDITION_VARIABLE g_pool_go, g_pool_done; static uint32_t g_pool_gen; static int g_pool_left, g_pool_n;
static void (*g_pool_job)(int band, int nb);
static void run_band(int band, int nb) { for (uint32_t t = 0; t < g_ntris; t++) draw_tri(g_tri_vs[g_tris[3 * t]], g_tri_vs[g_tris[3 * t + 1]], g_tri_vs[g_tris[3 * t + 2]], band, nb); }
static DWORD WINAPI pool_thread(void* arg) {
    int band = (int)(uintptr_t)arg; uint32_t seen = 0;
    for (;;) {
        AcquireSRWLockExclusive(&g_pool_lk); while (g_pool_gen == seen) SleepConditionVariableSRW(&g_pool_go, &g_pool_lk, 0xFFFFFFFF, 0); seen = g_pool_gen; ReleaseSRWLockExclusive(&g_pool_lk);
        g_pool_job(band, g_pool_n);
        AcquireSRWLockExclusive(&g_pool_lk); if (--g_pool_left == 0) WakeAllConditionVariable(&g_pool_done); ReleaseSRWLockExclusive(&g_pool_lk);
    }
}
static void pool_run(void (*job)(int, int)) {
    if (!g_pool_n) { g_pool_n = 12; for (int i = 1; i < g_pool_n; i++) CreateThread(nullptr, 4 << 20, pool_thread, (void*)(uintptr_t)i, 0, nullptr); }
    AcquireSRWLockExclusive(&g_pool_lk); g_pool_job = job; g_pool_left = g_pool_n - 1; g_pool_gen++; WakeAllConditionVariable(&g_pool_go); ReleaseSRWLockExclusive(&g_pool_lk);
    job(0, g_pool_n);
    AcquireSRWLockExclusive(&g_pool_lk); while (g_pool_left) SleepConditionVariableSRW(&g_pool_done, &g_pool_lk, 0xFFFFFFFF, 0); ReleaseSRWLockExclusive(&g_pool_lk);
}
static void raster_tris(const SV* vs) {
    if (!g_ntris) return; g_tri_vs = vs;
    float area = 0; for (uint32_t t = 0; t < g_ntris && area < 8000.f; t++) { const SV &a = vs[g_tris[3 * t]], &b = vs[g_tris[3 * t + 1]], &c = vs[g_tris[3 * t + 2]]; float ar = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); ar = ar < 0 ? -ar : ar; area += ar > 2e6f ? 2e6f : ar; }
    if (area < 8000.f) { run_band(0, 1); return; }
    pool_run(run_band);
}
static bool shade_vertex(uint32_t idx, SV* sv) {
    V4 in[16]; for (int i = 0; i < 16; i++) in[i] = fetch_attr(i, idx);
    VOut o; run_vp(in, &o); V4 p = o.o[0];
    if (!(p.w > 1e-6f)) return false;
    float iw = 1.f / p.w; sv->iw = iw;
    sv->x = u2f(g_reg[0xA20 / 4]) + u2f(g_reg[0xA30 / 4]) * p.x * iw; sv->y = u2f(g_reg[0xA24 / 4]) + u2f(g_reg[0xA34 / 4]) * p.y * iw; sv->z = u2f(g_reg[0xA28 / 4]) + u2f(g_reg[0xA38 / 4]) * p.z * iw;
    sv->x *= aa_x(); sv->y *= aa_y();
    for (int i = 0; i < 16; i++) sv->v[i] = o.o[i];
    return true;
}
// GPU path: each distinct index is fetched once; the vertex program itself runs on the GPU
static uint32_t *g_vmap, *g_vuniq, g_nuniq, g_amask; static V4* g_vjob_out;
static SV* g_dvs; static bool* g_dok; static uint32_t g_vcap;
static void draw_reserve(uint32_t n) {   // room for n indices: n shaded vertices, n unique slots, n triangles (strips/fans make n - 2)
    if (n <= g_vcap) return;
    uint32_t c = 65536; while (c < n) c <<= 1;
    g_dvs = (SV*)big_alloc(g_dvs, (size_t)c * sizeof(SV)); g_dok = (bool*)big_alloc(g_dok, c);
    g_vmap = (uint32_t*)big_alloc(g_vmap, (size_t)c * 4); g_vuniq = (uint32_t*)big_alloc(g_vuniq, (size_t)c * 4);
    g_tris = (uint32_t*)big_alloc(g_tris, (size_t)c * 12); g_tcap = c; g_vcap = c;
    { static int nl; if (c > 65536 && nl++ < 6) { rt_print("[DRAW] per-draw buffers grown to "); rt_print_dec(c); rt_print(" indices\n"); } }
}
// per-draw attribute state, decoded once instead of per vertex and attribute (fetch_attr re-read the registers and
// translated the IO address for every component)
struct AttrSt { const uint8_t* base; uint32_t stride, type, size; V4 def; };
static AttrSt g_ast[16];
static void attr_setup() {
    for (uint32_t m = g_amask; m; m &= m - 1) { int i = __builtin_ctz(m); AttrSt& a = g_ast[i];
        uint32_t fmt = g_reg[0x1740 / 4 + i]; a.type = fmt & 0xF; a.size = (fmt >> 4) & 0xF; a.stride = fmt >> 8; if (a.size > 4) a.size = 4;
        a.def = V4{u2f(g_reg[0x1C00 / 4 + i * 4]), u2f(g_reg[0x1C00 / 4 + i * 4 + 1]), u2f(g_reg[0x1C00 / 4 + i * 4 + 2]), u2f(g_reg[0x1C00 / 4 + i * 4 + 3])};
        uint32_t ea; a.base = (a.size && attr_ea(g_reg[0x1680 / 4 + i], &ea)) ? g_mem + ea : nullptr; }
}
static inline V4 fetch_fast(const AttrSt& a, uint32_t idx) {
    if (!a.base) return a.def;
    const uint8_t* p = a.base + (size_t)idx * a.stride; float c[4] = {0, 0, 0, 1};
    switch (a.type) {
    case 2: for (uint32_t k = 0; k < a.size; k++) { uint32_t u; __builtin_memcpy(&u, p + k * 4, 4); c[k] = u2f(__builtin_bswap32(u)); } break;
    case 4: for (uint32_t k = 0; k < a.size; k++) c[k] = p[k] * (1.f / 255.f); break;
    case 1: for (uint32_t k = 0; k < a.size; k++) { uint16_t u; __builtin_memcpy(&u, p + k * 2, 2); c[k] = ((int16_t)__builtin_bswap16(u) + 0.5f) / 32767.5f; } break;
    case 5: for (uint32_t k = 0; k < a.size; k++) { uint16_t u; __builtin_memcpy(&u, p + k * 2, 2); c[k] = (float)(int16_t)__builtin_bswap16(u); } break;
    case 7: for (uint32_t k = 0; k < a.size; k++) c[k] = (float)p[k]; break;
    case 3: for (uint32_t k = 0; k < a.size; k++) { uint32_t hv = ((uint32_t)p[k * 2] << 8) | p[k * 2 + 1], sg = (hv & 0x8000) << 16, ex = (hv >> 10) & 31, mn = hv & 0x3FF;
            c[k] = ex ? u2f(sg | ((ex + 112) << 23) | (mn << 13)) : (sg ? -1.f : 1.f) * (float)mn * (1.f / 16777216.f); } break;
    case 6: { uint32_t u = ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
            c[0] = (float)((int32_t)(u << 21) >> 21) * (32.f / 32767.f); c[1] = (float)((int32_t)(u << 10) >> 21) * (32.f / 32767.f); c[2] = (float)((int32_t)u >> 22) * (64.f / 32767.f); } break;
    default: break;
    }
    return V4{c[0], c[1], c[2], c[3]};
}
// One attribute for vertices a..b, st = float4s per vertex. Same results as fetch_fast, decided once per column instead of per value.
static void fetch_col(const AttrSt& a, const uint32_t* ix, uint32_t i, uint32_t b, V4* o, uint32_t st) {
    if (!a.base) { for (; i < b; i++) o[(size_t)i * st] = a.def; return; }
    const uint8_t* base = a.base; const size_t sd = a.stride; const __m128 one = _mm_set_ps(1, 0, 0, 0);
    const __m128i sw32 = _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3), sw16 = _mm_set_epi8(-1, -1, -1, -1, -1, -1, -1, -1, 6, 7, 4, 5, 2, 3, 0, 1);
    auto run = [&](auto f) { for (uint32_t k = i; k < b; k++) _mm_storeu_ps((float*)&o[(size_t)k * st], f(base + (size_t)ix[k] * sd)); };
    auto l8 = [](const uint8_t* p) { return _mm_loadl_epi64((const __m128i*)p); };
    auto l4 = [](const uint8_t* p) { int v; __builtin_memcpy(&v, p, 4); return _mm_cvtsi32_si128(v); };
    if (a.type == 2 && a.size == 4) return run([&](const uint8_t* p) { return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)p), sw32)); });
    if (a.type == 2 && a.size == 3) return run([&](const uint8_t* p) { int z; __builtin_memcpy(&z, p + 8, 4); return _mm_blend_ps(_mm_castsi128_ps(_mm_shuffle_epi8(_mm_insert_epi32(l8(p), z, 2), sw32)), one, 8); });
    if (a.type == 2 && a.size == 2) return run([&](const uint8_t* p) { return _mm_blend_ps(_mm_castsi128_ps(_mm_shuffle_epi8(l8(p), sw32)), one, 12); });
    if (a.type == 4 && a.size == 4) return run([&](const uint8_t* p) { return _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(l4(p))), _mm_set1_ps(1.f / 255.f)); });
    if (a.type == 7 && a.size == 4) return run([&](const uint8_t* p) { return _mm_cvtepi32_ps(_mm_cvtepu8_epi32(l4(p))); });
    if (a.type == 1 && a.size == 4) return run([&](const uint8_t* p) { return _mm_div_ps(_mm_add_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(_mm_shuffle_epi8(l8(p), sw16))), _mm_set1_ps(0.5f)), _mm_set1_ps(32767.5f)); });
    if (a.type == 5 && a.size == 4) return run([&](const uint8_t* p) { return _mm_cvtepi32_ps(_mm_cvtepi16_epi32(_mm_shuffle_epi8(l8(p), sw16))); });
    if (a.type == 3 && (a.size == 4 || a.size == 2)) { const bool four = a.size == 4; return run([&](const uint8_t* p) {
        __m128i h = _mm_cvtepu16_epi32(_mm_shuffle_epi8(four ? l8(p) : l4(p), sw16)), m = _mm_and_si128(h, _mm_set1_epi32(0x7FFF));
        __m128 nrm = _mm_castsi128_ps(_mm_add_epi32(_mm_slli_epi32(m, 13), _mm_set1_epi32(112 << 23))), sub = _mm_mul_ps(_mm_cvtepi32_ps(m), _mm_set1_ps(1.f / 16777216.f));
        __m128 v = _mm_blendv_ps(nrm, sub, _mm_castsi128_ps(_mm_cmplt_epi32(m, _mm_set1_epi32(0x400))));
        v = _mm_or_ps(v, _mm_castsi128_ps(_mm_slli_epi32(_mm_and_si128(h, _mm_set1_epi32(0x8000)), 16))); return four ? v : _mm_blend_ps(v, one, 12); }); }
    for (; i < b; i++) o[(size_t)i * st] = fetch_fast(a, ix[i]);
}
static uint32_t g_vst = 16;   // float4s per packed vertex: only the attributes in g_amask, in order (gpu.cpp input_layout)
static void vp_job(int part, int np) {
    uint32_t a = (uint32_t)((uint64_t)g_nuniq * part / np), b = (uint32_t)((uint64_t)g_nuniq * (part + 1) / np);
    if (g_imm_on) { for (uint32_t i = a; i < b; i++) { uint32_t r = 0; for (uint32_t m = g_amask; m; m &= m - 1) g_vjob_out[(size_t)i * g_vst + r++] = fetch_attr(__builtin_ctz(m), g_vuniq[i]); } return; }
    for (uint32_t c = a; c < b; c += 512) { uint32_t e = c + 512 < b ? c + 512 : b, r = 0;   // in blocks that stay in the L1/L2 cache
        for (uint32_t m = g_amask; m; m &= m - 1) fetch_col(g_ast[__builtin_ctz(m)], g_vuniq, c, e, g_vjob_out + r++, g_vst); }
}
static bool g_pre;   // mesh_draw has loaded the vertex and fragment program of this draw already
static V4* shade_gpu(const uint32_t* idx, uint32_t n, V4* out) {
    static uint32_t stamp[1u << 17], slot[1u << 17], gen; gen++; g_nuniq = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t k = idx[i];
        if (k < (1u << 17) && !g_imm_on) { if (stamp[k] != gen) { stamp[k] = gen; slot[k] = g_nuniq; g_vuniq[g_nuniq++] = k; } g_vmap[i] = slot[k]; }
        else { g_vmap[i] = g_nuniq; g_vuniq[g_nuniq++] = k; }
    }
    if (!g_pre) g_amask = p_gpu_vp(); g_vst = __builtin_popcount(g_amask & 0xFFFF); if (!g_vst) g_vst = 1; if (p_gpu_verts) if (V4* q = (V4*)p_gpu_verts(g_nuniq)) out = q;   // straight into the renderer thread's queue
    g_vjob_out = out; if (!g_imm_on) attr_setup();
    if (g_nuniq < 4096) vp_job(0, 1); else pool_run(vp_job);
    return out;
}
static bool g_bat_indexed;
static uint64_t g_prof_vp, g_prof_rs[3];
static uint64_t prof_now() { int64_t t; QueryPerformanceCounter(&t); return (uint64_t)t; }
void prof_report() { int64_t f; QueryPerformanceFrequency(&f); auto ms = [&](uint64_t t) { rt_print_dec((uint32_t)(t * 1000 / f)); };
    rt_print("[PROF] vertex "); ms(g_prof_vp); rt_print(" ms, raster scene "); ms(g_prof_rs[0]); rt_print(" ms, raster display "); ms(g_prof_rs[1]); rt_print(" ms, raster offscreen "); ms(g_prof_rs[2]); rt_print(" ms\n"); }
// While capturing: keep the bytes this draw reads from main memory. The game rewrites small vertex buffers several times per frame and the
// capture saves memory only once, at the end (dealership and My Page replayed with a broken scene until 2026-12-23).
static void cap_mem(uint32_t ea, uint32_t bytes) {   // goes in front of the method being executed, which is already in the stream
    ea &= ~3u; bytes = (bytes + 11) & ~7u; if (!g_cap_n || bytes > (16u << 20) || g_cap_n + 2 + bytes / 8 >= CAP_MAX) return;
    uint32_t* q = g_cap_stream + 2 * (g_cap_n - 1), m = q[0], a = q[1];
    q[0] = 0xFEAD; q[1] = ea; q[2] = 0xFEAE; q[3] = bytes / 8; __builtin_memcpy(q + 4, g_mem + ea, bytes); q += 4 + bytes / 4; q[0] = m; q[1] = a; g_cap_n += 2 + bytes / 8;
}
static void cap_verts(const uint32_t* idx, uint32_t n) {
    if (g_imm_on || !n) return; uint32_t lo = ~0u, hi = 0; for (uint32_t i = 0; i < n; i++) { if (idx[i] < lo) lo = idx[i]; if (idx[i] > hi) hi = idx[i]; }
    uint32_t a[16], b[16]; int k = 0;
    for (int i = 0; i < 16; i++) { uint32_t fmt = g_reg[0x1740 / 4 + i], off = g_reg[0x1680 / 4 + i], ea; if (!(fmt & 0xF0) || !(off >> 31) || !attr_ea(off, &ea)) continue;
        uint32_t s = ea + lo * (fmt >> 8), e = ea + hi * (fmt >> 8) + 16; bool in = false;
        for (int j = 0; j < k && !in; j++) if (s <= b[j] && e >= a[j]) { if (s < a[j]) a[j] = s; if (e > b[j]) b[j] = e; in = true; }   // interleaved attributes: one range
        if (!in) { a[k] = s; b[k++] = e; } }
    for (int j = 0; j < k; j++) cap_mem(a[j], b[j] - a[j]);
}
static void soft_draw(uint32_t prim, const uint32_t* idx, uint32_t n) { if (ff_skip()) return; gpu_on(); if (g_cap_on) cap_verts(idx, n);
    { static uint32_t seen[16][3]; static int ns = 0; uint32_t k0 = g_reg[0x210 / 4], k1 = g_reg[0x20C / 4], k2 = g_reg[0x220 / 4]; bool f = false;
      for (int k = 0; k < ns; k++) if (seen[k][0] == k0 && seen[k][1] == k1 && seen[k][2] == k2) f = true;
      if (!f && ns < 16) { seen[ns][0] = k0; seen[ns][1] = k1; seen[ns][2] = k2; ns++; rt_print("[DTGT] draw colA "); rt_print_hex(k0, 8); rt_print(" pitchA "); rt_print_hex(k1, 8); rt_print(" clipW/H "); rt_print_hex(g_reg[0x200 / 4], 8); rt_print("/"); rt_print_hex(g_reg[0x204 / 4], 8); rt_print(" target "); rt_print_hex(k2, 8); rt_print(" colB "); rt_print_hex(g_reg[0x218 / 4], 8); rt_print(" pitchB "); rt_print_hex(g_reg[0x21C / 4], 8); rt_print(" flip "); rt_print_dec(g_flips); rt_print("\n"); } }
    draw_reserve(n); SV* vs = g_dvs; bool* ok = g_dok;
    { uint32_t fq = g_reg[0x8E4 / 4] & ~3u; if (g_flips >= 900 && fq != 0x03EFED00 && fq != 0x03EFF000 && fq != 0x0F8FFDC0 && false) draw_state_log((n - 1) << 24); }
    { static int hn = 0; for (int u = 0; u < 16; u++) { uint32_t o = g_tex[u][0]; if (o >= 0x1980000 && o < 0x1980000 + 0x2800 * 800 && hn < 20) { hn++; rt_print("[HDRUSE] unit "); rt_print_dec(u); rt_print(" off "); rt_print_hex(o, 8); rt_print(" fmt "); rt_print_hex(g_tex[u][1], 8); rt_print(" rect "); rt_print_hex(g_tex[u][6], 8); rt_print(" fp "); rt_print_hex(g_reg[0x8E4 / 4], 8); rt_print(" colA "); rt_print_hex(g_reg[0x210 / 4], 8); rt_print(" sfmt "); rt_print_hex(g_reg[0x208 / 4], 8); rt_print("\n"); } } }
    { static int hs = 0; if ((g_reg[0x210 / 4] & 0x0FFFFFFF) == 0x1980000 && hs < 3) { hs++; rt_print("[HDRSURF] sfmt "); rt_print_hex(g_reg[0x208 / 4], 8); rt_print(" pitch "); rt_print_hex(g_reg[0x20C / 4], 8); rt_print(" zeta "); rt_print_hex(g_reg[0x214 / 4], 8); rt_print(" clip "); rt_print_hex(g_reg[0x200 / 4], 8); rt_print_hex(g_reg[0x204 / 4], 8); rt_print("\n"); } }
    if (false) { rt_print("[FD] f "); rt_print_dec(g_flips); rt_print(" col "); rt_print_hex(g_reg[0x210 / 4], 8); rt_print(" sf "); rt_print_hex(g_reg[0x208 / 4], 4); rt_print(" fp "); rt_print_hex(g_reg[0x8E4 / 4], 8); rt_print(" n "); rt_print_dec(n); rt_print(" cm "); rt_print_hex(g_reg[0x324 / 4], 8); rt_print(" bl "); rt_print_hex(g_reg[0x310 / 4], 1); rt_print(" st "); rt_print_hex(g_reg[0x328 / 4], 1); rt_print(" at "); rt_print_hex(g_reg[0x304 / 4], 1); { uint32_t o = g_tex[0][0], ea = (g_tex[0][1] & 3) == 1 ? RSX_LOCAL + o : io_to_ea(o); uint32_t nz = 0; if (ea) for (int i = 0; i < 4096; i++) nz += g_mem[ea + i] != 0; rt_print(" nz "); rt_print_dec(nz); } for (int u = 0; u < 4; u++) if (g_tex[u][3] & 0x80000000u) { rt_print(" t"); rt_print_dec(u); rt_print(" "); rt_print_hex(g_tex[u][0], 8); rt_print("/"); rt_print_hex(g_tex[u][1], 8); } rt_print("\n"); }
    if (g_dstat && g_flips >= 960) { static uint32_t seen[256]; static int ns = 0; uint32_t key = (g_reg[0x210 / 4] & 0x0FFFFFFF) ^ (g_reg[0x8E4 / 4] * 7) ^ (g_tex[0][0] * 13); bool f = false; for (int k = 0; k < ns; k++) if (seen[k] == key) f = true;
        if (!f && ns < 256) { seen[ns++] = key; rt_print("[UQ] f "); rt_print_dec(g_flips); rt_print(" col "); rt_print_hex(g_reg[0x210 / 4], 8); rt_print(" sf "); rt_print_hex(g_reg[0x208 / 4], 4); rt_print(" fp "); rt_print_hex(g_reg[0x8E4 / 4], 8); rt_print(" n "); rt_print_dec(n); rt_print(" cm "); rt_print_hex(g_reg[0x324 / 4], 8); for (int u = 0; u < 16; u++) if (g_tex[u][3] & 0x80000000u) { rt_print(" t"); rt_print_dec(u); rt_print(" "); rt_print_hex(g_tex[u][0], 8); rt_print("/"); rt_print_hex(g_tex[u][1], 8); } rt_print("\n"); } }
    if (!g_pre) load_fp(); if (!g_fp_n) { static int nf = 0; if ((g_reg[0x210 / 4] & 0x0FFFFFFF) >= 0x03B80000 && nf++ < 4) { rt_print("[OFFDRAW] no fragment program, 0x8E4="); rt_print_hex(g_reg[0x8E4 / 4], 8); rt_print(" n "); rt_print_dec(n); rt_print("\n"); } return; }
    uint64_t tv0 = prof_now();
    const void* gv = vs;
    if (g_gpu == 1) { gv = shade_gpu(idx, n, (V4*)vs); if (g_dstat || g_draws_soft < 5000) for (uint32_t i = 0; i < n; i++) ok[i] = true; }   // ok: only the CPU rasterizer and the debug logs read it
    else for (uint32_t i = 0; i < n; i++) ok[i] = shade_vertex(idx[i], &vs[i]);
    g_prof_vp += prof_now() - tv0;
    { static int dbg = 0; if (g_flips == 900 && (g_reg[0x8E4 / 4] & ~3u) == 0x03EFED00 && dbg < 1 && n >= 4) { dbg++;
        for (uint32_t i = 0; i < n; i += 4) { rt_print("[Q] pos "); rt_print_dec((int)vs[i].x); rt_print(","); rt_print_dec((int)vs[i].y); rt_print(" uv0 "); rt_print_dec((int)vs[i].v[8].x); rt_print(","); rt_print_dec((int)vs[i].v[8].y); rt_print(" uv2 "); rt_print_dec((int)vs[i + 2].v[8].x); rt_print(","); rt_print_dec((int)vs[i + 2].v[8].y); rt_print(" o10 "); rt_print_dec((int)vs[i].v[10].x); rt_print(","); rt_print_dec((int)vs[i].v[10].y); rt_print("\n"); }
        for (uint32_t i = 0; i < 4; i++) { rt_print("[V] pos "); rt_print_dec((int)vs[i].x); rt_print(","); rt_print_dec((int)vs[i].y);
            for (int o = 1; o < 16; o++) { const V4& q = vs[i].v[o]; if (q.x == 0 && q.y == 0 && q.z == 0 && q.w == 1) continue; rt_print(" o"); rt_print_dec(o); rt_print("=("); rt_print_hex((uint32_t)(int)(q.x * 1000), 8); rt_print(","); rt_print_hex((uint32_t)(int)(q.y * 1000), 8); rt_print(","); rt_print_hex((uint32_t)(int)(q.z * 1000), 8); rt_print(","); rt_print_hex((uint32_t)(int)(q.w * 1000), 8); rt_print(")"); }
            rt_print("\n"); }
        rt_print("[V] vp words:"); for (int i = 0; i < 40; i++) { rt_print(" "); rt_print_hex(g_vpmem[i], 8); } rt_print("\n"); } }
    { static int od = 0; if ((g_reg[0x210 / 4] & 0x0FFFFFFF) >= 0x03B80000 && od < 6) { od++; uint32_t nok = 0; for (uint32_t i = 0; i < n; i++) nok += ok[i];
        rt_print("[OFFDRAW] prim "); rt_print_dec(prim); rt_print(" n "); rt_print_dec(n); rt_print(" ok "); rt_print_dec(nok); rt_print(" clip "); rt_print_hex(g_reg[0x200 / 4], 8); rt_print("/"); rt_print_hex(g_reg[0x204 / 4], 8);
        rt_print(" scissor "); rt_print_hex(g_reg[0x8C0 / 4], 8); rt_print("/"); rt_print_hex(g_reg[0x8C4 / 4], 8); rt_print(" vp "); rt_print_hex(g_reg[0xA00 / 4], 8); rt_print("/"); rt_print_hex(g_reg[0xA04 / 4], 8);
        rt_print(" vpoff "); rt_print_hex(g_reg[0xA20 / 4], 8); rt_print(","); rt_print_hex(g_reg[0xA24 / 4], 8); rt_print(" sc "); rt_print_hex(g_reg[0xA30 / 4], 8); rt_print(","); rt_print_hex(g_reg[0xA34 / 4], 8); rt_print("\n");
        for (uint32_t i = 0; i < n && i < 4; i++) { rt_print("   v"); rt_print_dec(i); rt_print(" ok "); rt_print_dec(ok[i]); rt_print(" x "); rt_print_dec((int)vs[i].x); rt_print(" y "); rt_print_dec((int)vs[i].y); rt_print(" z "); rt_print_hex((uint32_t)(int)(vs[i].z * 1000), 8); rt_print("\n"); } } }
    g_ntris = 0;
    auto tri = [&](uint32_t i, uint32_t j, uint32_t k) { if (ok[i] && ok[j] && ok[k] && g_ntris < g_tcap) { uint32_t* q = g_tris + 3 * g_ntris++; q[0] = i; q[1] = j; q[2] = k; } };
    // primitive restart (0x1DAC enable, 0x1DB0 index) splits indexed draws into independent segments
    bool rs = !g_imm_on && g_bat_indexed && (g_reg[0x1DAC / 4] & 1); uint32_t ri = g_reg[0x1DB0 / 4];
    if (g_gpu == 1) {   // graphics card: every vertex is good, and the indices go straight to the shared vertices
        const uint32_t* m = g_vmap; uint32_t* q = g_tris; uint32_t* const qe = g_tris + 3 * (size_t)g_tcap;
        for (uint32_t b = 0; b < n;) {
            uint32_t e = b; if (rs) { while (e < n && idx[e] != ri) e++; } else e = n;
            uint32_t k = e - b, nt = prim == 5 ? k / 3 : prim == 6 || prim == 7 || prim == 10 ? (k > 2 ? k - 2 : 0) : prim == 8 ? k / 4 * 2 : prim == 9 ? (k > 3 ? (k - 2) / 2 * 2 : 0) : 0;
            if (nt > (size_t)(qe - q) / 3) nt = (uint32_t)((qe - q) / 3);
            const uint32_t* v = m + b;
            switch (prim) {
            case 5: __builtin_memcpy(q, v, (size_t)nt * 12); q += 3 * (size_t)nt; break;
            case 6: for (uint32_t i = 0; i < nt; i++, q += 3) { q[0] = v[i + (i & 1)]; q[1] = v[i + 1 - (i & 1)]; q[2] = v[i + 2]; } break;
            case 7: case 10: for (uint32_t i = 0; i < nt; i++, q += 3) { q[0] = v[0]; q[1] = v[i + 1]; q[2] = v[i + 2]; } break;
            case 8: for (uint32_t i = 0; i + 1 < nt; i += 2, v += 4, q += 6) { q[0] = v[0]; q[1] = v[1]; q[2] = v[2]; q[3] = v[0]; q[4] = v[2]; q[5] = v[3]; } break;
            case 9: for (uint32_t i = 0; i + 1 < nt; i += 2, v += 2, q += 6) { q[0] = v[0]; q[1] = v[1]; q[2] = v[3]; q[3] = v[0]; q[4] = v[3]; q[5] = v[2]; } break;
            default: break;
            }
            b = e + 1;
        }
        g_ntris = (uint32_t)((q - g_tris) / 3);
    } else for (uint32_t b = 0; b < n;) {
        uint32_t e = b; if (rs) { while (e < n && idx[e] != ri) e++; } else e = n;
        switch (prim) {
        case 5: for (uint32_t i = b; i + 2 < e; i += 3) tri(i, i + 1, i + 2); break;
        case 6: for (uint32_t i = b; i + 2 < e; i++) ((i - b) & 1) ? tri(i + 1, i, i + 2) : tri(i, i + 1, i + 2); break;
        case 7: case 10: for (uint32_t i = b + 1; i + 1 < e; i++) tri(b, i, i + 1); break;
        case 8: for (uint32_t i = b; i + 3 < e; i += 4) { tri(i, i + 1, i + 2); tri(i, i + 2, i + 3); } break;
        case 9: for (uint32_t i = b; i + 3 < e; i += 2) { tri(i, i + 1, i + 3); tri(i, i + 3, i + 2); } break;
        default: break;
        }
        b = e + 1;
    }
    if (g_dstat) { static int k = 0; if (k++ < 400 && (g_reg[0x210 / 4] & 0x0FFFFFFF) < 0x1100000) { rt_print("[DD] "); rt_print_dec(g_draws_soft); rt_print(" col "); rt_print_hex(g_reg[0x210 / 4], 8); rt_print(" fp "); rt_print_hex(g_reg[0x8E4 / 4], 8); rt_print(" prim "); rt_print_dec(prim); rt_print(" n "); rt_print_dec(n);
        rt_print(" bl "); rt_print_hex(g_reg[0x310 / 4], 1); rt_print(" st "); rt_print_hex(g_reg[0x328 / 4], 1); rt_print(" z "); rt_print_hex(g_reg[0xA74 / 4], 1);
        for (int u = 0; u < 4; u++) if (g_tex[u][3] & 0x80000000u) { rt_print(" t"); rt_print_dec(u); rt_print(" "); rt_print_hex(g_tex[u][0], 8); rt_print("/"); rt_print_hex(g_tex[u][1], 8); rt_print("/"); rt_print_hex(g_tex[u][6], 8); rt_print("/"); rt_print_hex(g_tex[u][4], 8); rt_print(" p"); rt_print_hex(g_reg[0x1840 / 4 + u], 8); }
        for (int i = 0; i < g_fp_n && i < 6; i++) { rt_print(" |"); for (int q = 0; q < 4; q++) { rt_print(" "); rt_print_hex(g_fp[i].w[q], 8); } }
        rt_print("\n"); } }
    if (g_dstat && (g_reg[0x210 / 4] & 0x0FFFFFFF) == 0x1980000) for (int u = 0; u < 16; u++) if (g_tex[u][3] & 0x80000000u) {
        static uint32_t seen[512]; static int ns = 0; uint32_t key = g_tex[u][0] ^ (u << 1) ^ g_tex[u][2]; bool f = false; for (int k = 0; k < ns; k++) if (seen[k] == key) f = true;
        if (!f && ns < 512) { seen[ns++] = key; rt_print("[TU] draw "); rt_print_dec(g_draws_soft); rt_print(" u"); rt_print_dec(u); rt_print(" "); rt_print_hex(g_tex[u][0], 8); rt_print(" fmt "); rt_print_hex(g_tex[u][1], 8); rt_print(" addr "); rt_print_hex(g_tex[u][2], 8); rt_print(" flt "); rt_print_hex(g_tex[u][5], 8); rt_print(" rect "); rt_print_hex(g_tex[u][6], 8); rt_print(" fp "); rt_print_hex(g_reg[0x8E4 / 4], 8); rt_print("\n"); } }
    uint32_t px0 = g_fpxs; tv0 = prof_now();
    if (g_gpu == 1) { p_gpu_draw(gv, g_nuniq, g_tris, g_ntris, g_fp, g_fp_n); } else raster_tris(vs);
    { uint64_t dt = prof_now() - tv0; uint32_t o = g_reg[0x210 / 4] & 0x0FFFFFFF; g_prof_rs[o == 0x1980000 ? 0 : o < 0x1980000 ? 1 : 2] += dt; }
    if (g_dstat && (g_reg[0x210 / 4] & 0x0FFFFFFF) == 0x1980000) { uint32_t nok = 0; int lo[2] = {99999, 99999}, hi[2] = {-99999, -99999}; for (uint32_t i = 0; i < n; i++) if (ok[i]) { nok++; int x = (int)vs[i].x, y = (int)vs[i].y; if (x < lo[0]) lo[0] = x; if (y < lo[1]) lo[1] = y; if (x > hi[0]) hi[0] = x; if (y > hi[1]) hi[1] = y; }
        rt_print("[DS] "); rt_print_dec(g_draws_soft); rt_print(" fp "); rt_print_hex(g_reg[0x8E4 / 4], 8); rt_print(" prim "); rt_print_dec(prim); rt_print(" n "); rt_print_dec(n); rt_print(" ok "); rt_print_dec(nok); rt_print(" tris "); rt_print_dec(g_ntris); rt_print(" px "); rt_print_dec(g_fpxs - px0);
        rt_print(" box "); rt_print_hex(lo[0], 8); rt_print(","); rt_print_hex(lo[1], 8); rt_print(" - "); rt_print_hex(hi[0], 8); rt_print(","); rt_print_hex(hi[1], 8);
        rt_print(" z "); rt_print_hex(g_reg[0xA74 / 4], 1); rt_print_hex(g_reg[0xA6C / 4], 4); rt_print(" cm "); rt_print_hex(g_reg[0x324 / 4], 8); rt_print(" bl "); rt_print_hex(g_reg[0x310 / 4], 1); rt_print(" at "); rt_print_hex(g_reg[0x304 / 4], 1); rt_print(" st "); rt_print_hex(g_reg[0x328 / 4], 1);
        rt_print(" sc "); rt_print_hex(g_reg[0x8C0 / 4], 8); rt_print("/"); rt_print_hex(g_reg[0x8C4 / 4], 8); rt_print(" vp "); rt_print_hex(g_reg[0xA00 / 4], 8); rt_print("/"); rt_print_hex(g_reg[0xA04 / 4], 8); for (int q = 0; q < 8; q++) { rt_print(" "); rt_print_hex(g_reg[0xA20 / 4 + q], 8); }
        rt_print(" sf "); rt_print_hex(g_reg[0x32C / 4], 8); rt_print(","); rt_print_hex(g_reg[0x330 / 4], 8); rt_print(","); rt_print_hex(g_reg[0x334 / 4], 8); rt_print(" zoff "); rt_print_hex(g_reg[0x214 / 4], 8); rt_print(" cull "); rt_print_hex(g_reg[0x183C / 4], 1); rt_print_hex(g_reg[0x1830 / 4], 4);
        for (int u = 0; u < 3; u++) if (g_tex[u][3] & 0x80000000u) { rt_print(" t"); rt_print_dec(u); rt_print(" "); rt_print_hex(g_tex[u][0], 8); rt_print("/"); rt_print_hex(g_tex[u][1], 8); }
        rt_print("\n"); }
    g_draws_soft++; g_fdraws++; { uint32_t fq = g_reg[0x8E4 / 4]; bool f = false; for (uint32_t k = 0; k < g_nfprog; k++) if (g_fprog[k] == fq) f = true; if (!f && g_nfprog < 8) g_fprog[g_nfprog++] = fq; }
}
static const uint32_t BAT_MAX = 1u << 21; static uint32_t g_bat[BAT_MAX], g_nbat;
static void arr_expand(uint32_t arg) {
    uint32_t first = arg & 0xFFFFFF, cnt = (arg >> 24) + 1; g_bat_indexed = false;
    for (uint32_t i = 0; i < cnt && g_nbat < BAT_MAX; i++) g_bat[g_nbat++] = first + i;
}
static void idx_expand(uint32_t arg) {
    uint32_t first = arg & 0xFFFFFF, cnt = (arg >> 24) + 1;
    g_bat_indexed = true; uint32_t a = g_reg[0x181C / 4], fmt = g_reg[0x1820 / 4]; uint32_t ea = (fmt & 1) ? io_to_ea(a) : RSX_LOCAL + a; if (!ea) return; bool u16 = (fmt >> 4) & 1; if (g_cap_on && (fmt & 1)) cap_mem(ea + first * (u16 ? 2 : 4), cnt * (u16 ? 2 : 4));
    if (u16 && g_nbat + cnt <= BAT_MAX) {   // 8 indices at a time
        const uint8_t* q = g_mem + ea + (size_t)first * 2; uint32_t* o = g_bat + g_nbat, i = 0; const __m128i sw = _mm_set_epi8(14, 15, 12, 13, 10, 11, 8, 9, 6, 7, 4, 5, 2, 3, 0, 1);
        for (; i + 8 <= cnt; i += 8) _mm256_storeu_si256((__m256i*)(o + i), _mm256_cvtepu16_epi32(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(q + 2 * i)), sw)));
        for (; i < cnt; i++) o[i] = (uint32_t)(q[2 * i] << 8 | q[2 * i + 1]);
        g_nbat += cnt; return;
    }
    for (uint32_t i = 0; i < cnt && g_nbat < BAT_MAX; i++) g_bat[g_nbat++] = u16 ? (uint32_t)((g_mem[ea + (first + i) * 2] << 8) | g_mem[ea + (first + i) * 2 + 1]) : ld32(g_mem, ea + (first + i) * 4);
}
#include "meshcache.inc"
static void soft_flush() {
    if (g_ndargs) { bool done = mesh_draw(g_prim); if (!done) bat_expand(); g_ndargs = 0; }
    if (g_nbat) soft_draw(g_prim, g_bat, g_nbat); g_nbat = 0; g_pre = false;
}
static void soft_batch(uint32_t arg, bool indexed) {   // DRAW_ARRAYS / DRAW_INDEX_ARRAY: note it for mesh_draw, or expand it at once
    if (g_gpu == 1 && !g_nbat && !g_cap_on && !g_dstat && (!g_ndargs || g_dindexed == indexed) && g_ndargs < 4096 && mesh_on()) { if (!g_ndargs) g_dn = 0; g_dindexed = indexed; g_dargs[g_ndargs++] = arg; g_dn += (arg >> 24) + 1; return; }
    if (g_ndargs) bat_expand(); (indexed ? idx_expand : arr_expand)(arg);
}
static void soft_draw_arrays(uint32_t arg) { soft_batch(arg, false); }
static void soft_draw_indexed(uint32_t arg) { soft_batch(arg, true); }
static void clear_scissor(uint32_t& cx, uint32_t& cy, uint32_t& cwid, uint32_t& chei) {   // clears are limited by the scissor
    uint32_t sh = g_reg[0x8C0 / 4], sv = g_reg[0x8C4 / 4]; if (!(sh >> 16) || !(sv >> 16)) return;
    uint32_t x0 = (sh & 0xFFFF) * aa_x(), x1 = x0 + (sh >> 16) * aa_x(), y0 = (sv & 0xFFFF) * aa_y(), y1 = y0 + (sv >> 16) * aa_y(), ex = cx + cwid, ey = cy + chei;
    if (x0 > cx) cx = x0; if (y0 > cy) cy = y0; if (x1 < ex) ex = x1; if (y1 < ey) ey = y1;
    cwid = ex > cx ? ex - cx : 0; chei = ey > cy ? ey - cy : 0;
}
static void soft_clear_zs(uint32_t mask) { if (ff_skip()) return;
    if (g_dstat) { rt_print("[CLR] after "); rt_print_dec(g_draws_soft); rt_print(" mask "); rt_print_hex(mask, 2); rt_print(" col "); rt_print_hex(g_reg[0x210 / 4], 8); rt_print(" z "); rt_print_hex(g_reg[0x214 / 4], 8); rt_print(" zp "); rt_print_hex(g_reg[0x22C / 4], 8); rt_print(" clip "); rt_print_hex(g_reg[0x200 / 4], 8); rt_print("/"); rt_print_hex(g_reg[0x204 / 4], 8); rt_print(" sc "); rt_print_hex(g_reg[0x8C0 / 4], 8); rt_print("/"); rt_print_hex(g_reg[0x8C4 / 4], 8); rt_print(" v "); rt_print_hex(g_reg[0x1D8C / 4], 8); rt_print(" sfmt "); rt_print_hex(g_reg[0x208 / 4], 8); rt_print("\n"); }
    uint32_t pitch = g_reg[0x22C / 4] & 0xFFFFFF, zoff = g_reg[0x214 / 4] & 0x0FFFFFFF, ch = g_reg[0x204 / 4] >> 16, cw = g_reg[0x200 / 4] >> 16; if (!pitch || !(mask & 3)) return;
    uint32_t v = g_reg[0x1D8C / 4];
    uint32_t cx = g_reg[0x1D98 / 4] & 0xFFFF, cwid = g_reg[0x1D98 / 4] >> 16, cy = g_reg[0x1D9C / 4] & 0xFFFF, chei = g_reg[0x1D9C / 4] >> 16;
    cw *= aa_x(); ch *= aa_y(); cx *= aa_x(); cwid *= aa_x(); cy *= aa_y(); chei *= aa_y();
    if (!cwid || !chei) { cx = cy = 0; cwid = cw; chei = ch; } if (cx + cwid > cw) cwid = cw > cx ? cw - cx : 0; if (cy + chei > ch) chei = ch > cy ? ch - cy : 0;
    clear_scissor(cx, cy, cwid, chei);
    for (uint32_t y = cy; y < cy + chei; y++) { uint8_t* d = g_mem + RSX_LOCAL + zoff + y * pitch; for (uint32_t x = cx; x < cx + cwid; x++) { uint8_t* q = d + x * 4; if (mask & 1) { q[0] = v >> 24; q[1] = v >> 16; q[2] = v >> 8; } if (mask & 2) q[3] = (uint8_t)v; } }
}
static void soft_clear(uint32_t mask) { if (ff_skip()) return;
    if (gpu_on()) { p_gpu_clear(mask); return; }
    if (GetFileAttributesA("nozs.txt") == 0xFFFFFFFFu) soft_clear_zs(mask);
    { static uint32_t seen[8]; static int ns = 0; uint32_t co = g_reg[0x210 / 4] & 0x0FFFFFFF; bool f = false; for (int k = 0; k < ns; k++) if (seen[k] == co) f = true; if (!f && ns < 8) { seen[ns++] = co; rt_print("[TARGET] draw to colA "); rt_print_hex(co, 8); rt_print(" fmt "); rt_print_hex(g_reg[0x208 / 4], 8); rt_print(" pitch "); rt_print_hex(g_reg[0x20C / 4], 8); rt_print(" zeta "); rt_print_hex(g_reg[0x214 / 4], 8); rt_print(" colB "); rt_print_hex(g_reg[0x218 / 4], 8); rt_print(" pitchB "); rt_print_hex(g_reg[0x21C / 4], 8); rt_print(" target(0x220) "); rt_print_hex(g_reg[0x220 / 4], 8); rt_print(" colC "); rt_print_hex(g_reg[0x2B4 / 4], 8); rt_print(" colD "); rt_print_hex(g_reg[0x2B8 / 4], 8); rt_print("\n"); if (co == 0x03B80000 || co == 0) { rt_print("   regs:"); static const uint16_t rr[] = {0x304,0x308,0x310,0x324,0xA6C,0xA70,0xA74,0xCA4,0xCA8,0xCAC,0xCB0,0xCB4,0xCB8,0xCBC,0xCC0,0xCC4,0xCC8,0xCCC,0xCD0,0xCD4,0xCD8,0xCDC,0xCE0,0x1830,0x1834,0x1838,0x183C,0x1D8C,0x1D90,0x1D94,0x1D78,0x1D7C,0xA68,0xA60}; for (unsigned k = 0; k < sizeof rr / 2; k++) { rt_print(" "); rt_print_hex(rr[k], 4); rt_print("="); rt_print_hex(g_reg[rr[k] / 4], 8); } rt_print("\n"); } } }
    uint32_t sfmt = g_reg[0x208 / 4] & 0x1F, pitch = g_reg[0x20C / 4] & 0xFFFFFF; uint32_t col = RSX_LOCAL + (g_reg[0x210 / 4] & 0x0FFFFFFF);
    uint32_t cw = g_reg[0x200 / 4] >> 16, ch = g_reg[0x204 / 4] >> 16; if (!pitch || !(mask & 0xF0)) return;
    uint32_t cx = g_reg[0x1D98 / 4] & 0xFFFF, cwid = g_reg[0x1D98 / 4] >> 16, cy = g_reg[0x1D9C / 4] & 0xFFFF, chei = g_reg[0x1D9C / 4] >> 16;
    cw *= aa_x(); ch *= aa_y(); cx *= aa_x(); cwid *= aa_x(); cy *= aa_y(); chei *= aa_y();
    if (!cwid || !chei) { cx = cy = 0; cwid = cw; chei = ch; } if (cx + cwid > cw) cwid = cw > cx ? cw - cx : 0; if (cy + chei > ch) chei = ch > cy ? ch - cy : 0;
    clear_scissor(cx, cy, cwid, chei);
    uint32_t v = g_reg[0x1D90 / 4];
    for (uint32_t y = cy; y < cy + chei; y++) {
        uint8_t* d = g_mem + col;
        if (sfmt == 3) { uint16_t p = (uint16_t)((((v >> 19) & 31) << 11) | (((v >> 10) & 63) << 5) | ((v >> 3) & 31)); for (uint32_t x = cx; x < cx + cwid; x++) { uint8_t* q = d + surf_off(x, y, pitch, 2); q[0] = p >> 8; q[1] = (uint8_t)p; } }
        else for (uint32_t x = cx; x < cx + cwid; x++) { uint8_t* q = d + surf_off(x, y, pitch, 4); if (mask & 0x80) q[0] = v >> 24; if (mask & 0x10) q[1] = v >> 16; if (mask & 0x20) q[2] = v >> 8; if (mask & 0x40) q[3] = (uint8_t)v; }
    }
}
