// Decoder for mono and stereo Dolby Digital (AC-3) sound, written from the public standard ATSC A/52. The game's songs are stored in this format.
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>
#include <algorithm>
struct Ac3 {
    static constexpr uint8_t LOGADD[256] = {64, 63, 62, 61, 60, 59, 58, 57, 56, 55, 54, 53, 52, 52, 51, 50, 49, 48, 47, 47, 46, 45, 44, 44, 43, 42, 41, 41, 40, 39, 38, 38, 37, 36, 36, 35, 35, 34, 33, 33, 32, 32, 31, 30, 30, 29, 29, 28, 28, 27, 27, 26, 26, 25, 25, 24, 24, 23, 23, 22, 22, 21, 21, 21, 20, 20, 19, 19, 19, 18, 18, 18, 17, 17, 17, 16, 16, 16, 15, 15, 15, 14, 14, 14, 13, 13, 13, 13, 12, 12, 12, 12, 11, 11, 11, 11, 10, 10, 10, 10, 10, 9, 9, 9, 9, 9, 8, 8, 8, 8, 8, 8, 7, 7, 7, 7, 7, 7, 6, 6, 6, 6, 6, 6, 6, 6, 5, 5, 5, 5, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    static constexpr uint16_t HEAR[3][50] = {
     {1232, 1232, 1088, 1024, 992, 960, 944, 944, 928, 928, 928, 928, 928, 912, 912, 912, 896, 896, 880, 880, 864, 864, 848, 848, 832, 832, 816, 800, 784, 768, 752, 752, 752, 752, 768, 784, 832, 912, 992, 1056, 1120, 1168, 1184, 1120, 1088, 1088, 1312, 2048, 2112, 2112},
     {1264, 1264, 1120, 1040, 992, 976, 960, 944, 944, 928, 928, 928, 928, 928, 912, 912, 912, 896, 896, 896, 880, 880, 864, 864, 848, 848, 832, 832, 800, 784, 768, 752, 752, 752, 752, 768, 800, 848, 912, 992, 1056, 1104, 1184, 1168, 1120, 1088, 1152, 1584, 2112, 2112},
     {1408, 1408, 1200, 1104, 1056, 1008, 992, 976, 960, 944, 944, 944, 928, 928, 928, 928, 928, 928, 928, 928, 912, 912, 912, 912, 896, 896, 896, 880, 864, 848, 832, 816, 800, 784, 768, 752, 752, 752, 768, 784, 816, 848, 960, 1040, 1136, 1184, 1120, 1088, 1104, 1248}};   // threshold of hearing
    static constexpr uint8_t BAP[64] = {0, 1, 1, 1, 1, 1, 2, 2, 3, 3, 3, 4, 4, 5, 5, 6, 6, 6, 6, 7, 7, 7, 7, 8, 8, 8, 8, 9, 9, 9, 9, 10, 10, 10, 10, 11, 11, 11, 11, 12, 12, 12, 12, 13, 13, 13, 13, 14, 14, 14, 14, 14, 14, 14, 14, 15, 15, 15, 15, 15, 15, 15, 15, 15};
    static constexpr uint8_t BAND[51] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 31, 34, 37, 40, 43, 46, 49, 55, 61, 67, 73, 79, 85, 97, 109, 121, 133, 157, 181, 205, 229, 253};
    // bits of one frame
    const uint8_t* b = nullptr; int bp = 0, be = 0; bool bad = false;
    uint32_t get(int n) { uint32_t v = 0; if (bp + n > be) { bad = true; return 0; } while (n--) { v = v << 1 | (b[bp >> 3] >> (7 - (bp & 7)) & 1); bp++; } return v; }
    int gets(int n) { uint32_t v = get(n); return (int)(v << (32 - n)) >> (32 - n); }

    int nch = 0, fs = 0; uint32_t seed = 1; float delay[2][256] = {}, win[256], xc[2][128], xs[2][128]; uint8_t bandof[256];
    // state kept from block to block; channel 2 = the shared ("coupling") channel
    int exps[3][256] = {}, bap[3][256] = {}, endm[3] = {}, sdec = 0, fdec = 0, sgain = 0, knee = 0, floor_ = 0, csnr = 0, fsnr[3] = {}, fgain[3] = {}, fleak = 0, sleak = 0;
    int dba[3] = {2, 2, 2}, nseg[3] = {}, seg[3][8][3] = {}, cplin = 0, inc[2] = {}, cbeg = 0, cend = 0, phase = 0, nbnd = 0, bnd[19] = {}, phs[19] = {}, remat[4] = {}; float cpl[2][19] = {}, drc = 1;
    float co[3][256];

    Ac3() {
        const double PI = 3.14159265358979323846; double sum = 0, c[257]; auto bessel = [](double x) { double s = 1, t = 1; for (int k = 1; k < 60; k++) { t *= x / 2 / k; s += t * t; } return s; };
        for (int i = 0; i <= 256; i++) { double q = i / 128.0 - 1; sum += bessel(5 * PI * sqrt(std::max(0.0, 1 - q * q))); c[i] = sum; }
        for (int i = 0; i < 256; i++) win[i] = (float)sqrt(c[i] / sum);
        for (int k = 0; k < 128; k++) for (int s = 0; s < 2; s++) { double a = 2 * PI * (8 * k + 1) / (s ? 2048 : 4096); xc[s][k] = (float)-cos(a); xs[s][k] = (float)-sin(a); }
        for (int k = 0; k < 50; k++) for (int i = BAND[k]; i < BAND[k + 1]; i++) bandof[i] = (uint8_t)k; for (int i = 253; i < 256; i++) bandof[i] = 49;
    }
    static void fft(float* r, float* q, int n) {   // sum of Z[k] e^(+2 pi i k n / N)
        for (int i = 1, j = 0; i < n; i++) { int m = n >> 1; for (; j & m; m >>= 1) j ^= m; j |= m; if (i < j) { std::swap(r[i], r[j]); std::swap(q[i], q[j]); } }
        static float cs[128], sn[128]; static const bool once = [] { for (int i = 0; i < 128; i++) { cs[i] = (float)cos(2 * 3.14159265358979323846 * i / 256); sn[i] = (float)sin(2 * 3.14159265358979323846 * i / 256); } return true; }(); (void)once;
        for (int l = 2; l <= n; l <<= 1) for (int k = 0, h = l / 2; k < h; k++) { float c = cs[k * 256 / l], s = sn[k * 256 / l];
            for (int i = k; i < n; i += l) { float a = r[i + h] * c - q[i + h] * s, d = r[i + h] * s + q[i + h] * c; r[i + h] = r[i] - a; q[i + h] = q[i] - d; r[i] += a; q[i] += d; } }
    }
    void half(const float* X, int step, int s, float* r, float* q) {   // s: 0 = one long, 1 = one of two short transforms
        int n = s ? 64 : 128; for (int k = 0; k < n; k++) { float a = X[(2 * n - 2 * k - 1) * step], d = X[2 * k * step]; r[k] = a * xc[s][k] - d * xs[s][k]; q[k] = d * xc[s][k] + a * xs[s][k]; }
        fft(r, q, n); for (int k = 0; k < n; k++) { float a = r[k], d = q[k]; r[k] = a * xc[s][k] - d * xs[s][k]; q[k] = d * xc[s][k] + a * xs[s][k]; }
    }
    void synth(int ch, bool two, float* out, int stride) {
        float x[512], r[128], q[128], r2[64], q2[64]; const float* w = win;
        if (!two) { half(co[ch], 1, 0, r, q); for (int n = 0; n < 64; n++) {
            x[2 * n] = -q[64 + n] * w[2 * n]; x[2 * n + 1] = r[63 - n] * w[2 * n + 1]; x[128 + 2 * n] = -r[n] * w[128 + 2 * n]; x[129 + 2 * n] = q[127 - n] * w[129 + 2 * n];
            x[256 + 2 * n] = -r[64 + n] * w[255 - 2 * n]; x[257 + 2 * n] = q[63 - n] * w[254 - 2 * n]; x[384 + 2 * n] = q[n] * w[127 - 2 * n]; x[385 + 2 * n] = -r[127 - n] * w[126 - 2 * n]; } }
        else { half(co[ch], 2, 1, r, q); half(co[ch] + 1, 2, 1, r2, q2); for (int n = 0; n < 64; n++) {
            x[2 * n] = -q[n] * w[2 * n]; x[2 * n + 1] = r[63 - n] * w[2 * n + 1]; x[128 + 2 * n] = -r[n] * w[128 + 2 * n]; x[129 + 2 * n] = q[63 - n] * w[129 + 2 * n];
            x[256 + 2 * n] = -r2[n] * w[255 - 2 * n]; x[257 + 2 * n] = q2[63 - n] * w[254 - 2 * n]; x[384 + 2 * n] = q2[n] * w[127 - 2 * n]; x[385 + 2 * n] = -r2[63 - n] * w[126 - 2 * n]; } }
        for (int n = 0; n < 256; n++) { out[n * stride] = 2 * (x[n] + delay[ch][n]); delay[ch][n] = x[256 + n]; }
    }
    void exponents(int c, int str, int from, int groups, int start) {   // three differences in every 7 bits
        int rep = 1 << (str - 1), e = start, at = from;
        for (int g = 0; g < groups; g++) { int v = get(7), d[3] = {v / 25, v % 25 / 5, v % 5}; for (int k = 0; k < 3; k++) { e += d[k] - 2; if (e < 0 || e > 24) { bad = true; e = std::clamp(e, 0, 24); } for (int r = 0; r < rep && at < 256; r++) exps[c][at++] = e; } }
    }
    static int low(int a, int p, int n, int i) { if (i < 20) { if (p + 256 == n) return i < 7 ? 384 : 320; return p > n ? std::max(0, a - 64) : a; } return std::max(0, a - 128); }
    void allocate(int c, int start) {   // how many bits each value got: the ear decides
        int end = endm[c], psd[256], bp_[50] = {}, ex[50], mask[50]; if (end <= start) return;
        if (!csnr && !fsnr[0] && !fsnr[1] && !fsnr[2]) { memset(bap[c], 0, sizeof bap[c]); return; }
        for (int i = start; i < end; i++) psd[i] = 3072 - (exps[c][i] << 7);
        int b0 = bandof[start], b1 = bandof[end - 1] + 1;
        for (int k = b0, j = start; k < b1; k++) { int v = psd[j++]; for (int l = std::min((int)BAND[k + 1], end); j < l; j++) { int d = v - psd[j]; v = std::max(v, psd[j]) + LOGADD[std::min(abs(d) >> 1, 255)]; } bp_[k] = v; }
        int fast = (fleak << 8) + 768, slow = (sleak << 8) + 768, begin = b0, lc = 0;
        if (!b0) {
            lc = low(lc, bp_[0], bp_[1], 0); ex[0] = bp_[0] - fgain[c] - lc; lc = low(lc, bp_[1], bp_[2], 1); ex[1] = bp_[1] - fgain[c] - lc; begin = 7;
            for (int i = 2; i < 7; i++) { lc = low(lc, bp_[i], bp_[i + 1], i); fast = bp_[i] - fgain[c]; slow = bp_[i] - sgain; ex[i] = fast - lc; if (bp_[i] <= bp_[i + 1]) { begin = i + 1; break; } }
            for (int i = begin; i < std::min(b1, 22); i++) { lc = low(lc, bp_[i], i + 1 < 50 ? bp_[i + 1] : 0, i); fast = std::max(fast - fdec, bp_[i] - fgain[c]); slow = std::max(slow - sdec, bp_[i] - sgain); ex[i] = std::max(fast - lc, slow); }
            begin = 22;
        }
        for (int i = begin; i < b1; i++) { fast = std::max(fast - fdec, bp_[i] - fgain[c]); slow = std::max(slow - sdec, bp_[i] - sgain); ex[i] = std::max(fast, slow); }
        for (int i = b0; i < b1; i++) { if (bp_[i] < knee) ex[i] += (knee - bp_[i]) >> 2; mask[i] = std::max(ex[i], (int)HEAR[fs][i]); }
        if (dba[c] < 2) for (int s = 0, k = 0; s < nseg[c]; s++) { k += seg[c][s][0]; int v = seg[c][s][2]; v = v >= 4 ? (v - 3) << 7 : (v - 4) * 128; for (int l = 0; l < seg[c][s][1] && k < 50; l++, k++) mask[k] += v; }
        int snr = (((csnr - 15) << 4) + fsnr[c]) * 4;
        for (int i = start; i < end; i++) { int m = std::max(0, mask[bandof[i]] - snr - floor_) & 0x1FE0; bap[c][i] = BAP[std::clamp((psd[i] - m - floor_) >> 5, 0, 63)]; }
    }
    float group[3][2]; int left[3];
    float value(int bits, bool dither) {
        static const int LEN[16] = {0, 0, 0, 3, 0, 4, 5, 6, 7, 8, 9, 10, 11, 12, 14, 16};
        auto many = [&](int g, int n, int levels, int len) { if (left[g]) return group[g][--left[g]]; int v = get(len); float o[3]; for (int k = n - 1; k >= 0; k--) { o[k] = (2 * (v % levels) - (levels - 1)) / (float)levels; v /= levels; } for (int k = 1; k < n; k++) group[g][n - 1 - k] = o[k]; left[g] = n - 1; return o[0]; };
        switch (bits) {
        case 0: if (!dither) return 0; seed = seed * 1664525 + 1013904223; return (int32_t)seed * (0.7071f / 2147483648.f);
        case 1: return many(0, 3, 3, 5); case 2: return many(1, 3, 5, 7); case 4: return many(2, 2, 11, 7);
        case 3: return (2 * (int)get(3) - 6) / 7.f; case 5: return (2 * (int)get(4) - 14) / 15.f;
        default: return gets(LEN[bits]) / (float)(1 << (LEN[bits] - 1)); }
    }
    bool block(float* out) {
        int sw[2] = {}, dith[2] = {}, str[3] = {}; for (int c = 0; c < nch; c++) sw[c] = get(1); for (int c = 0; c < nch; c++) dith[c] = get(1);
        if (get(1)) { int v = gets(8), e = v >> 5; drc = ldexpf((32 + (v & 31)) / 64.f, e + 1); }
        if (get(1)) { cplin = get(1); inc[0] = inc[1] = 0;
            if (cplin) { for (int c = 0; c < nch; c++) inc[c] = get(1); phase = nch == 2 ? get(1) : 0; cbeg = get(4); cend = get(4) + 3; if (cend <= cbeg) return false; nbnd = 1; bnd[0] = 0; for (int i = 1; i < cend - cbeg; i++) { if (!get(1)) nbnd++; bnd[i] = nbnd - 1; } } }
        if (cplin) { int got = 0; for (int c = 0; c < nch; c++) if (inc[c] && get(1)) { got = 1; int m = get(2) * 3; for (int i = 0; i < nbnd; i++) { int e = get(4), v = get(4); cpl[c][i] = ldexpf(e == 15 ? v / 16.f : (v + 16) / 32.f, 3 - e - m); } }
            if (nch == 2 && phase && got) for (int i = 0; i < nbnd; i++) phs[i] = get(1); }
        if (nch == 2 && get(1)) for (int i = 0, n = !cplin || cbeg > 2 ? 4 : cbeg > 0 ? 3 : 2; i < n; i++) remat[i] = get(1);
        if (cplin) str[2] = get(2); for (int c = 0; c < nch; c++) str[c] = get(2);
        int cs = cbeg * 12 + 37; for (int c = 0; c < nch; c++) if (str[c]) { if (inc[c]) endm[c] = cs; else { int w = get(6); if (w > 60) return false; endm[c] = (w + 12) * 3 + 37; } }
        if (cplin && str[2]) { endm[2] = cend * 12 + 37; int a = get(4) << 1; exponents(2, str[2], cs, (endm[2] - cs) / (3 << (str[2] - 1)), a); }
        for (int c = 0; c < nch; c++) if (str[c]) { int a = get(4), l = 3 << (str[c] - 1); exps[c][0] = a; exponents(c, str[c], 1, (endm[c] - 1 + l - 3) / l, a); get(2); }
        if (get(1)) { static const int KNEE[4] = {0, 0x700, 0x900, 0xB00}, GAIN[4] = {0x540, 0x4D8, 0x478, 0x410}, FLOOR[8] = {0x2F0, 0x2B0, 0x270, 0x230, 0x1F0, 0x170, 0x0F0, -2048}; sdec = 15 + 2 * get(2); fdec = 63 + 20 * get(2); sgain = GAIN[get(2)]; knee = KNEE[get(2)]; floor_ = FLOOR[get(3)]; }
        if (get(1)) { csnr = get(6); if (cplin) { fsnr[2] = get(4); fgain[2] = (get(3) + 1) << 7; } for (int c = 0; c < nch; c++) { fsnr[c] = get(4); fgain[c] = (get(3) + 1) << 7; } }
        if (cplin && get(1)) { fleak = get(3); sleak = get(3); }
        if (get(1)) { if (cplin) dba[2] = get(2); for (int c = 0; c < nch; c++) dba[c] = get(2); for (int k = 0; k < 3; k++) { int c = (k + 2) % 3; if ((c == 2 ? cplin : c < nch) && dba[c] == 1) { nseg[c] = get(3) + 1; for (int s = 0; s < nseg[c]; s++) { seg[c][s][0] = get(5); seg[c][s][1] = get(4); seg[c][s][2] = get(3); } } } }
        if (get(1)) { int n = get(9); bp += n * 8; }
        if (bad) return false;
        for (int c = 0; c < nch; c++) allocate(c, 0); if (cplin) allocate(2, cs);
        left[0] = left[1] = left[2] = 0; bool shared = false; memset(co, 0, sizeof co);
        for (int c = 0; c < nch; c++) { for (int i = 0; i < endm[c]; i++) co[c][i] = ldexpf(value(bap[c][i], dith[c]), -exps[c][i]);
            if (inc[c] && !shared) { shared = true; for (int i = cs; i < endm[2]; i++) co[2][i] = value(bap[2][i], false); } }
        if (bad || bp > be) return false;
        if (cplin) for (int c = 0; c < nch; c++) if (inc[c]) for (int i = cs; i < endm[2]; i++) { int k = bnd[(i - cs) / 12]; co[c][i] = ldexpf(bap[2][i] ? co[2][i] : value(0, dith[c]), -exps[2][i]) * cpl[c][k] * (c && phase && phs[k] ? -1 : 1); }
        if (nch == 2) { static const int R[5] = {13, 25, 37, 61, 253}; int top = std::min(inc[0] ? endm[2] : endm[0], inc[1] ? endm[2] : endm[1]); if (cplin) top = std::min(top, cs); for (int k = 0; k < 4; k++) if (remat[k]) for (int i = R[k]; i < std::min(R[k + 1], top); i++) { float l = co[0][i], r = co[1][i]; co[0][i] = l + r; co[1][i] = l - r; } }
        for (int c = 0; c < nch; c++) { for (int i = 0; i < 256; i++) co[c][i] *= drc; synth(c, sw[c], out + c, 2); }
        if (nch == 1) for (int i = 0; i < 256; i++) out[i * 2 + 1] = out[i * 2];
        return true;
    }
    // length of the frame at p in bytes, 0 = no frame here
    static int frame_size(const uint8_t* p, size_t n) {
        static const int KB[19] = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640};
        if (n < 7 || p[0] != 0x0B || p[1] != 0x77 || (p[5] >> 3) > 8) return 0; int f = p[4] >> 6, c = p[4] & 63; if (f == 3 || c > 37) return 0; int k = KB[c >> 1];
        return 2 * (f == 0 ? 2 * k : f == 2 ? 3 * k : 320 * k / 147 + (c & 1));
    }
    bool frame(const uint8_t* p, int n, float* out) {   // 1536 samples, left and right in turn
        b = p; bp = 32; be = n * 8; bad = false; fs = get(2); get(6); get(8); int mode = get(3); if (mode != 1 && mode != 2) return false; nch = mode; if (mode == 2) get(2); if (get(1)) return false;
        get(5); if (get(1)) get(8); if (get(1)) get(8); if (get(1)) get(7); get(2); if (get(1)) get(14); if (get(1)) get(14); if (get(1)) { int k = get(6) + 1; bp += k * 8; }
        drc = 1; cplin = 0; dba[0] = dba[1] = dba[2] = 2; for (int i = 0; i < 6; i++) if (!block(out + i * 512)) { memset(out + i * 512, 0, (6 - i) * 512 * sizeof(float)); return false; }
        return true;
    }
};
