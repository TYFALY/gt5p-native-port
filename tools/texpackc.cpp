// Packs RGBA8 pictures into texpack.pak: mip levels + BC7 (mode 6). Used by tools/texpack.py.   texpackc LIST OUT.pak   LIST lines: <key hex> <w> <h> <raw rgba file>
// build: clang++ -O2 -march=x86-64-v3 -std=c++17 tools/texpackc.cpp -o tools/texpackc.exe      Prints the PSNR of the packed pictures (decoded again).
#define _CRT_SECURE_NO_WARNINGS
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <algorithm>
static const int W6[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
struct Bits { uint8_t* o; int n = 0; void put(uint32_t v, int c) { for (int i = 0; i < c; i++, n++) o[n >> 3] |= ((v >> i) & 1) << (n & 7); } };
static int palette(const int q[2][4], const int p[2], int pal[16][4]) { for (int i = 0; i < 16; i++) for (int c = 0; c < 4; c++) pal[i][c] = ((64 - W6[i]) * (q[0][c] << 1 | p[0]) + W6[i] * (q[1][c] << 1 | p[1]) + 32) >> 6; return 0; }
static uint64_t assign(const uint8_t* px, const int pal[16][4], uint8_t* ix) {
    uint64_t t = 0; for (int i = 0; i < 16; i++) { int b = 1 << 30, k = 0; for (int j = 0; j < 16; j++) { int d = 0; for (int c = 0; c < 4; c++) { int e = px[i * 4 + c] - pal[j][c]; d += e * e; } if (d < b) { b = d; k = j; } } ix[i] = (uint8_t)k; t += b; } return t;
}
static uint64_t block(const uint8_t* px, uint8_t* out) {
    float m[4] = {}, cv[4][4] = {}; for (int i = 0; i < 16; i++) for (int c = 0; c < 4; c++) m[c] += px[i * 4 + c] / 16.f;
    for (int i = 0; i < 16; i++) for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) cv[a][b] += (px[i * 4 + a] - m[a]) * (px[i * 4 + b] - m[b]);
    int big = 0; for (int c = 1; c < 4; c++) if (cv[c][c] > cv[big][big]) big = c; float v[4]; for (int c = 0; c < 4; c++) v[c] = cv[big][c]; if (cv[big][big] <= 0) v[0] = v[1] = v[2] = v[3] = 0.5f;
    for (int k = 0; k < 6; k++) { float n[4] = {}, l = 0; for (int a = 0; a < 4; a++) { for (int b = 0; b < 4; b++) n[a] += cv[a][b] * v[b]; l += n[a] * n[a]; } if (l < 1e-12f) break; l = 1 / sqrtf(l); for (int a = 0; a < 4; a++) v[a] = n[a] * l; }
    float l = 0; for (float x : v) l += x * x; l = l > 0 ? 1 / sqrtf(l) : 0; for (float& x : v) x *= l;
    float lo = 1e9f, hi = -1e9f; for (int i = 0; i < 16; i++) { float d = 0; for (int c = 0; c < 4; c++) d += (px[i * 4 + c] - m[c]) * v[c]; lo = std::min(lo, d); hi = std::max(hi, d); }
    float e[2][4]; for (int c = 0; c < 4; c++) { e[0][c] = m[c] + v[c] * lo; e[1][c] = m[c] + v[c] * hi; }
    uint64_t best = ~0ull; int bq[2][4], bp[2]; uint8_t bi[16];
    for (int it = 0; it < 3; it++) {
        int q[2][4], p[2], pal[16][4]; uint8_t ix[16];
        for (int s = 0; s < 2; s++) { float be = 1e18f; for (int pb = 0; pb < 2; pb++) { float er = 0; int t[4]; for (int c = 0; c < 4; c++) { t[c] = std::clamp((int)floorf((e[s][c] - pb) / 2 + 0.5f), 0, 127); float d = (t[c] << 1 | pb) - e[s][c]; er += d * d * (c == 3 ? 4 : 1); } if (er < be) { be = er; p[s] = pb; memcpy(q[s], t, sizeof t); } } }
        palette(q, p, pal); uint64_t er = assign(px, pal, ix); if (er < best) { best = er; memcpy(bq, q, sizeof q); memcpy(bp, p, sizeof p); memcpy(bi, ix, 16); } else break; if (!er) break;
        float aa = 0, ab = 0, bb = 0, x[4] = {}, y[4] = {}; for (int i = 0; i < 16; i++) { float w = W6[ix[i]] / 64.f, u = 1 - w; aa += u * u; ab += u * w; bb += w * w; for (int c = 0; c < 4; c++) { x[c] += u * px[i * 4 + c]; y[c] += w * px[i * 4 + c]; } }
        float det = aa * bb - ab * ab; if (det < 1e-4f) break; for (int c = 0; c < 4; c++) { e[0][c] = std::clamp((bb * x[c] - ab * y[c]) / det, 0.f, 255.f); e[1][c] = std::clamp((aa * y[c] - ab * x[c]) / det, 0.f, 255.f); }
    }
    if (bi[0] & 8) { for (int c = 0; c < 4; c++) std::swap(bq[0][c], bq[1][c]); std::swap(bp[0], bp[1]); for (uint8_t& i : bi) i = 15 - i; }
    memset(out, 0, 16); Bits b{out}; b.put(64, 7); for (int c = 0; c < 4; c++) for (int s = 0; s < 2; s++) b.put(bq[s][c], 7); b.put(bp[0], 1); b.put(bp[1], 1); for (int i = 0; i < 16; i++) b.put(bi[i], i ? 4 : 3);
    return best;
}
static uint32_t get(const uint8_t* o, int& n, int c) { uint32_t v = 0; for (int i = 0; i < c; i++, n++) v |= ((o[n >> 3] >> (n & 7)) & 1) << i; return v; }
static uint64_t check(const uint8_t* px, const uint8_t* o) {   // independent decoder: error of the block as the card will show it
    int n = 0, q[2][4], p[2], pal[16][4]; if (get(o, n, 7) != 64) return 1u << 30; for (int c = 0; c < 4; c++) for (int s = 0; s < 2; s++) q[s][c] = get(o, n, 7); p[0] = get(o, n, 1); p[1] = get(o, n, 1); palette(q, p, pal);
    uint64_t t = 0; for (int i = 0; i < 16; i++) { int k = get(o, n, i ? 4 : 3); for (int c = 0; c < 4; c++) { int e = px[i * 4 + c] - pal[k][c]; t += e * e; } } return t;
}
template <class F> static void par(uint32_t n, F f) { std::atomic<uint32_t> a{0}; std::vector<std::thread> t; uint32_t c = std::max(1u, std::thread::hardware_concurrency() - 2); for (uint32_t i = 0; i < c; i++) t.emplace_back([&] { for (uint32_t k; (k = a++) < n;) f(k); }); for (auto& x : t) x.join(); }
#pragma pack(push, 1)
struct Ent { uint64_t key, off; uint32_t size; uint16_t w, h, mips, fmt; uint32_t zero; };
#pragma pack(pop)
int main(int c, char** v) {
    if (c < 3) return 2; FILE* l = fopen(v[1], "r"); if (!l) return 1; struct In { uint64_t k; uint32_t w, h; std::string f; }; std::vector<In> in; char s[1200];
    while (fgets(s, sizeof s, l)) { unsigned long long k; unsigned w, h; int n = 0; if (sscanf(s, "%llx %u %u %n", &k, &w, &h, &n) == 3 && n) { std::string f = s + n; while (!f.empty() && (f.back() == '\n' || f.back() == '\r')) f.pop_back(); in.push_back({k, w, h, f}); } } fclose(l);
    std::string tmp = std::string(v[2]) + ".new"; FILE* o = fopen(tmp.c_str(), "wb"); if (!o) return 1; std::vector<Ent> E; uint32_t hd[2] = {(uint32_t)in.size(), 0}; fwrite("GT5PTEX1", 8, 1, o); fwrite(hd, 8, 1, o); std::vector<uint8_t> z(in.size() * sizeof(Ent)); fwrite(z.data(), 1, z.size(), o);
    uint64_t off = 16 + z.size(), err = 0, cnt = 0; double worst = 99; std::string wn;
    for (auto& i : in) {
        std::vector<uint8_t> px((size_t)i.w * i.h * 4), out; FILE* f = fopen(i.f.c_str(), "rb"); if (!f || (i.w & 3) || (i.h & 3) || fread(px.data(), 1, px.size(), f) != px.size()) { printf("cannot use %s\n", i.f.c_str()); return 1; } fclose(f);
        uint32_t w = i.w, h = i.h; uint16_t mips = 0; uint64_t e0 = 0;
        for (;;) {
            uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4; size_t at = out.size(); out.resize(at + (size_t)bw * bh * 16); std::atomic<uint64_t> er{0};
            par(bh, [&](uint32_t by) { uint64_t t = 0; for (uint32_t bx = 0; bx < bw; bx++) { uint8_t b[64]; for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) memcpy(b + (y * 4 + x) * 4, &px[((size_t)std::min(by * 4 + y, h - 1) * w + std::min(bx * 4 + x, w - 1)) * 4], 4); uint8_t* q = &out[at + ((size_t)by * bw + bx) * 16]; block(b, q); t += check(b, q); } er += t; });
            if (!mips) { e0 = er; err += er; cnt += (uint64_t)w * h * 4; } mips++; if (w == 1 && h == 1) break;
            uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2); std::vector<uint8_t> n((size_t)nw * nh * 4);   // alpha-weighted: cut-outs get no dark fringe
            for (uint32_t y = 0; y < nh; y++) for (uint32_t x = 0; x < nw; x++) { uint32_t c4[4] = {}, a = 0, p[4]; for (int k = 0; k < 4; k++) p[k] = (std::min(y * 2 + (k >> 1), h - 1) * w + std::min(x * 2 + (k & 1), w - 1)) * 4;
                for (int k = 0; k < 4; k++) { uint32_t al = px[p[k] + 3] + 1; a += al; for (int d = 0; d < 3; d++) c4[d] += px[p[k] + d] * al; c4[3] += px[p[k] + 3]; } uint8_t* q = &n[((size_t)y * nw + x) * 4]; for (int d = 0; d < 3; d++) q[d] = (uint8_t)((c4[d] + a / 2) / a); q[3] = (uint8_t)((c4[3] + 2) / 4); }
            px.swap(n); w = nw; h = nh;
        }
        double ps = e0 ? 10 * log10(255.0 * 255 * i.w * i.h * 4 / e0) : 99; if (ps < worst) { worst = ps; wn = i.f; }
        Ent e = {i.k, off, (uint32_t)out.size(), (uint16_t)i.w, (uint16_t)i.h, mips, 98, 0}; E.push_back(e); fwrite(out.data(), 1, out.size(), o); off += out.size();
    }
    _fseeki64(o, 16, SEEK_SET); fwrite(E.data(), sizeof(Ent), E.size(), o); bool bad = ferror(o); fclose(o); if (bad) return 1; remove(v[2]); if (rename(tmp.c_str(), v[2])) return 1;
    printf("%zu textures, %llu MB, PSNR %.1f dB, lowest %.1f (%s)\n", in.size(), (unsigned long long)(off >> 20), err ? 10 * log10(255.0 * 255 * cnt / err) : 99, worst, wn.c_str()); return 0;
}
