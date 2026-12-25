// texdec.inc against the simple decoder it replaced: random textures of every format and many sizes must give the same bytes; then the speed.
//   g++ -O2 -march=x86-64-v3 tools/texdectest.cpp -static -o tools/texdectest.exe && tools/texdectest.exe
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <initializer_list>
static inline uint32_t ilog2u(uint32_t v) { uint32_t r = 0; while (v > 1) { v >>= 1; r++; } return r; }
static uint32_t swz_off(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t lw = ilog2u(w), lh = ilog2u(h), m = lw < lh ? lw : lh, o = 0;
    for (uint32_t i = 0; i < m; i++) { o |= ((x >> i) & 1) << (2 * i); o |= ((y >> i) & 1) << (2 * i + 1); }
    if (lw > lh) o |= (x >> m) << (2 * m); else if (lh > lw) o |= (y >> m) << (2 * m);
    return o;
}
static void rgb565(uint16_t c, int* o) { o[0] = ((c >> 11) & 31) * 255 / 31; o[1] = ((c >> 5) & 63) * 255 / 63; o[2] = (c & 31) * 255 / 31; }
static void old_dxt(const uint8_t* base, uint32_t w, uint32_t h, int kind, uint8_t* out) {
    uint32_t bw = (w + 3) >> 2, bh = (h + 3) >> 2, bs = kind == 1 ? 8 : 16;
    for (uint32_t by = 0; by < bh; by++) for (uint32_t bx = 0; bx < bw; bx++) {
        const uint8_t* b = base + (by * bw + bx) * bs; const uint8_t* cb = kind == 1 ? b : b + 8;
        uint16_t c0 = (uint16_t)(cb[0] | (cb[1] << 8)), c1 = (uint16_t)(cb[2] | (cb[3] << 8));
        int p[4][4]; rgb565(c0, p[0]); rgb565(c1, p[1]); p[0][3] = p[1][3] = p[2][3] = p[3][3] = 255;
        if (kind != 1 || c0 > c1) { for (int k = 0; k < 3; k++) { p[2][k] = (2 * p[0][k] + p[1][k]) / 3; p[3][k] = (p[0][k] + 2 * p[1][k]) / 3; } }
        else { for (int k = 0; k < 3; k++) { p[2][k] = (p[0][k] + p[1][k]) / 2; p[3][k] = 0; } p[3][3] = 0; }
        uint64_t bits = 0; if (kind == 5) for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
        for (uint32_t y = 0; y < 4 && by * 4 + y < h; y++) for (uint32_t x = 0; x < 4 && bx * 4 + x < w; x++) {
            uint32_t idx = (cb[4 + y] >> (2 * x)) & 3; uint8_t* q = out + ((by * 4 + y) * w + bx * 4 + x) * 4;
            q[0] = p[idx][0]; q[1] = p[idx][1]; q[2] = p[idx][2]; q[3] = p[idx][3];
            uint32_t n = x + 4 * y;
            if (kind == 3) q[3] = ((b[n >> 1] >> ((n & 1) * 4)) & 15) * 17;
            else if (kind == 5) { int a0 = b[0], a1 = b[1], ai = (int)((bits >> (3 * n)) & 7), a;
                if (ai == 0) a = a0; else if (ai == 1) a = a1; else if (a0 > a1) a = ((8 - ai) * a0 + (ai - 1) * a1) / 7; else if (ai < 6) a = ((6 - ai) * a0 + (ai - 1) * a1) / 5; else a = ai == 6 ? 0 : 255;
                q[3] = (uint8_t)a; }
        }
    }
}

static const uint8_t BPP[32] = {0, 1, 2, 2, 2, 4, 0, 0, 0, 0, 0, 2, 0, 0, 0, 2, 4, 4, 2, 2, 2, 4, 0, 2, 2, 2, 8, 16, 4, 2, 4, 4};
static inline void decode_px(uint32_t ft, const uint8_t* p, uint8_t* q) {   // one uncompressed RSX texel -> RGBA8
    uint16_t v16 = (uint16_t)((p[0] << 8) | p[1]);
    auto x5 = [](uint32_t v) { return (uint8_t)((v << 3) | (v >> 2)); }; auto x4 = [](uint32_t v) { return (uint8_t)(v * 17); };
    auto hf = [](uint16_t h) { uint32_t e = (h >> 10) & 31, m = h & 1023; float f = e == 0 ? m / 16777216.f : e == 31 ? 65504.f : (1.f + m / 1024.f) * (float)(1u << e) / 32768.f; f = h >> 15 ? 0.f : f; return (uint8_t)(f >= 1.f ? 255 : (int)(f * 255.f + .5f)); };
    auto ff = [](const uint8_t* b) { uint32_t u = (uint32_t)(b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]); float f; memcpy(&f, &u, 4); return (uint8_t)(!(f > 0.f) ? 0 : f >= 1.f ? 255 : (int)(f * 255.f + .5f)); };
    switch (ft) {
    case 5: case 0x10: case 0x11: q[0] = p[1]; q[1] = p[2]; q[2] = p[3]; q[3] = p[0]; break;          // A8R8G8B8; depth24 raw bytes
    case 0x1E: q[0] = p[1]; q[1] = p[2]; q[2] = p[3]; q[3] = 255; break;                                  // D8R8G8B8
    case 4: { int c[3]; rgb565(v16, c); q[0] = c[0]; q[1] = c[1]; q[2] = c[2]; q[3] = 255; } break;      // R5G6B5
    case 2: case 0x1D: q[0] = x5(v16 >> 10 & 31); q[1] = x5(v16 >> 5 & 31); q[2] = x5(v16 & 31); q[3] = ft == 2 && !(v16 >> 15) ? 0 : 255; break;   // A1R5G5B5 / D1R5G5B5
    case 3: q[3] = x4(v16 >> 12); q[0] = x4(v16 >> 8 & 15); q[1] = x4(v16 >> 4 & 15); q[2] = x4(v16 & 15); break;   // A4R4G4B4
    case 0xF: q[0] = (uint8_t)((v16 >> 10) * 255 / 63); q[1] = x5(v16 >> 5 & 31); q[2] = x5(v16 & 31); q[3] = 255; break;   // R6G5B5
    case 0x17: q[0] = x5(v16 >> 11); q[1] = x5(v16 >> 6 & 31); q[2] = x5(v16 >> 1 & 31); q[3] = v16 & 1 ? 255 : 0; break;   // R5G5B5A1
    case 0xB: case 0x18: case 0x19: q[0] = p[1]; q[1] = p[0]; q[2] = p[1]; q[3] = p[0]; break;             // G8B8 / HILO8: two channels
    case 0x12: case 0x13: case 0x14: q[0] = q[1] = q[2] = q[3] = p[0]; break;                               // 16-bit depth / X16: high byte
    case 0x15: q[0] = p[0]; q[1] = p[2]; q[2] = 0; q[3] = 255; break;                                      // Y16_X16
    case 0x1F: q[0] = hf(v16); q[1] = hf((uint16_t)(p[2] << 8 | p[3])); q[2] = 0; q[3] = 255; break;       // Y16_X16_FLOAT
    case 0x1A: q[0] = hf(v16); q[1] = hf((uint16_t)(p[2] << 8 | p[3])); q[2] = hf((uint16_t)(p[4] << 8 | p[5])); q[3] = hf((uint16_t)(p[6] << 8 | p[7])); break;   // RGBA16F
    case 0x1B: q[0] = ff(p); q[1] = ff(p + 4); q[2] = ff(p + 8); q[3] = ff(p + 12); break;                  // RGBA32F
    case 0x1C: q[0] = q[1] = q[2] = q[3] = ff(p); break;                                                     // X32_FLOAT
    default: q[0] = q[1] = q[2] = q[3] = p[0]; break;                                                        // B8
    }
}
#include "../recomp/gpu/texdec.inc"
static uint8_t in[4096 * 1100 * 4 + 64], a[1024 * 1024 * 4 + 64], b[1024 * 1024 * 4 + 64]; static uint64_t s = 88172645463325252ull; static uint32_t rnd() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (uint32_t)(s >> 20); }
static double now() { LARGE_INTEGER f, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return t.QuadPart * 1000.0 / f.QuadPart; }
static void oldd(uint32_t ft, uint32_t w, uint32_t h, uint32_t pitch, bool lin, uint8_t* o) { if (ft >= 6 && ft <= 8) old_dxt(in, w, h, ft == 6 ? 1 : ft == 7 ? 3 : 5, o); else for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) decode_px(ft, in + (lin ? y * pitch + x * BPP[ft] : swz_off(x, y, w, h) * BPP[ft]), o + (y * w + x) * 4); }
static void newd(uint32_t ft, uint32_t w, uint32_t h, uint32_t pitch, bool lin, uint8_t* o) { if (ft >= 6 && ft <= 8) decode_dxt(in, w, h, ft == 6 ? 1 : ft == 7 ? 3 : 5, o); else decode_plain(in, w, h, ft, BPP[ft], pitch, lin, o); }
int main() {
    int bad = 0, n = 0;
    for (int k = 0; k < 1200; k++) { uint32_t ft = 1 + rnd() % 31; bool dxt = ft >= 6 && ft <= 8, lin = dxt || rnd() & 1; if (!dxt && !BPP[ft]) continue;
        uint32_t w = lin ? 1 + rnd() % (k % 6 ? 90 : 1024) : 1u << rnd() % (k % 6 ? 8 : 11), h = lin ? 1 + rnd() % (k % 6 ? 90 : 1024) : 1u << rnd() % (k % 6 ? 8 : 11), pitch = dxt ? 0 : w * BPP[ft] + (lin ? rnd() % 3 * 16 : 0);
        for (size_t i = 0; i < (size_t)(dxt ? (w + 3) / 4 * ((h + 3) / 4) * 16 : pitch * h) + 16; i += 4) *(uint32_t*)(in + i) = rnd() * 2654435761u;
        memset(a, 0x55, w * h * 4 + 64); memset(b, 0x55, w * h * 4 + 64); oldd(ft, w, h, pitch, lin, a); newd(ft, w, h, pitch, lin, b); n++;
        if (memcmp(a, b, w * h * 4 + 64)) { if (bad++ < 10) printf("DIFFERENT format %02x %ux%u lin %d\n", ft, w, h, lin); } }
    printf("%d textures, %d different\n", n, bad);
    for (uint32_t ft : {6u, 8u, 5u, 4u}) { double t0 = now(); for (int i = 0; i < 10; i++) oldd(ft, 1024, 1024, 0, false, a); double t1 = now(); for (int i = 0; i < 10; i++) newd(ft, 1024, 1024, 0, false, b); double t2 = now(); printf("format %02x 1024x1024: %.2f ms -> %.2f ms\n", ft, (t1 - t0) / 10, (t2 - t1) / 10); }
    return bad != 0; }
