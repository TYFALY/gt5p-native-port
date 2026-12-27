// Motion: the clock of all animations, easing, and fast picture layers (GDI+ draws each layer once, these loops put them together 60 times a second).
#pragma once
#include <emmintrin.h>
static bool g_still = true;      // no motion: pictures made by --shot, or option --still (not tied to the switch of Windows: it is off on many gaming PCs)
static double g_fake = -1;       // time for --film, in milliseconds
static bool g_live = false;      // something on the page is still moving: draw it again next time
static bool g_dirty = true;      // the page changed
static float g_dt = 0;           // seconds since the last picture
static double ms() {
    if (g_fake >= 0) return g_fake;
    static LARGE_INTEGER f, z; LARGE_INTEGER t; if (!f.QuadPart) { QueryPerformanceFrequency(&f); QueryPerformanceCounter(&z); }
    QueryPerformanceCounter(&t); return 1000 + (t.QuadPart - z.QuadPart) * 1000.0 / f.QuadPart;
}
static float clamp1(double v) { return v < 0 ? 0.f : v > 1 ? 1.f : (float)v; }
static float ease_out(float t) { t = 1 - t; return 1 - t * t * t; }
static float ease_back(float t) { if (t >= 1) return 1; t -= 1; return 1 + t * t * (2.4f * t + 1.4f); }   // a little too far, then back
static float part(double from, double delay, double length) { return g_still ? 1.f : clamp1((ms() - from - delay) / length); }
// moves v towards its goal, quickly first
static float glide(float& v, float goal, float rate) {
    if (g_still || fabsf(goal - v) < 0.004f) { v = goal; return v; }
    v += (goal - v) * (1 - expf(-rate * g_dt)); g_live = true; return v;
}
struct Spring { float x = 0, v = 0; float to(float goal, float stiff = 420, float damp = 22) {
    if (g_still) { x = goal; v = 0; return x; }
    for (int i = 0; i < 4; i++) { float d = g_dt / 4; v += ((goal - x) * stiff - v * damp) * d; x += v * d; }
    if (fabsf(goal - x) < 0.002f && fabsf(v) < 0.02f) { x = goal; v = 0; } else g_live = true;
    return x; } };

struct Layer {
    int w = 0, h = 0, x = 0, y = 0; std::vector<uint32_t> p;   // premultiplied; x, y = place in the window
    void size(int W_, int H_) { w = W_; h = H_; p.assign((size_t)w * h, 0); }
};
static inline __m128i mix2(__m128i s, __m128i d, __m128i a, __m128i z) {   // two pixels: s * a + d * (1 - alpha of s * a)
    __m128i s16 = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(s, z), a), 8);
    __m128i k = _mm_shufflehi_epi16(_mm_shufflelo_epi16(s16, 0xFF), 0xFF); k = _mm_sub_epi16(_mm_set1_epi16(255), k); k = _mm_add_epi16(k, _mm_srli_epi16(k, 7));
    return _mm_add_epi16(s16, _mm_srli_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(d, z), k), 8));
}
static void blend_row(uint32_t* d, const uint32_t* s, int n, int a) {
    __m128i z = _mm_setzero_si128(), av = _mm_set1_epi16((short)a);
    for (; n > 1; n -= 2, d += 2, s += 2) { __m128i v = _mm_loadl_epi64((const __m128i*)s); if (!_mm_cvtsi128_si64(v)) continue; _mm_storel_epi64((__m128i*)d, _mm_packus_epi16(mix2(v, _mm_loadl_epi64((__m128i*)d), av, z), z)); }
    if (n) *d = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(mix2(_mm_cvtsi32_si128((int)*s), _mm_cvtsi32_si128((int)*d), av, z), z));
}
// part (sx, sy, sw, sh) of a layer at x, y
static void blit(Layer& d, const Layer& s, int x, int y, float alpha = 1, int sx = 0, int sy = 0, int sw = 1 << 20, int sh = 1 << 20) {
    int a = (int)(alpha * 256 + 0.5f); if (a <= 0) return; if (a > 256) a = 256;
    sw = std::min(sw, s.w - sx); sh = std::min(sh, s.h - sy); if (x < 0) { sx -= x; sw += x; x = 0; } if (y < 0) { sy -= y; sh += y; y = 0; }
    sw = std::min(sw, d.w - x); sh = std::min(sh, d.h - y); if (sw <= 0) return;
    for (int i = 0; i < sh; i++) blend_row(&d.p[(size_t)(y + i) * d.w + x], &s.p[(size_t)(sy + i) * s.w + sx], sw, a);
}
// the photo, moved and enlarged by parts of a pixel; `light` = a band of light gliding over it (centre in pixels, or < -9000)
static void view(Layer& d, const Layer& s, float cx, float cy, float zoom, float light, float width, float strength, float bright) {
    static std::vector<int> xi; static std::vector<short> xf, gain; xi.resize(d.w); xf.resize(d.w); gain.assign(d.w * 2 + d.h + 4, 0);
    float step = 1 / zoom, x0 = cx - d.w * step / 2, y0 = cy - d.h * step / 2;
    x0 = std::max(0.f, std::min(x0, s.w - 1.01f - (d.w - 1) * step)); y0 = std::max(0.f, std::min(y0, s.h - 1.01f - (d.h - 1) * step));
    for (int x = 0; x < d.w; x++) { float v = std::max(0.f, x0 + x * step); xi[x] = std::min((int)v, s.w - 2); xf[x] = (short)((v - (int)v) * 128); }
    int base = (int)(bright * 128); for (size_t i = 0; i < gain.size(); i++) { float q = light < -9000 ? 9.f : ((float)i - light) / width; gain[i] = (short)(base * (1 + strength * expf(-q * q)) + 0.5f); }
    __m128i z = _mm_setzero_si128(), full = _mm_set1_epi32((int)0xFF000000);
    for (int y = 0; y < d.h; y++) {
        float v = std::max(0.f, y0 + y * step); int yi = std::min((int)v, s.h - 2); __m128i fy = _mm_set1_epi16((short)((v - yi) * 128)); const uint32_t *a = &s.p[(size_t)yi * s.w], *b = a + s.w; uint32_t* o = &d.p[(size_t)y * d.w]; const short* gn = &gain[(d.h - y) / 2];
        for (int x = 0; x < d.w; x++) {
            __m128i p = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(a + xi[x])), z), q = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(b + xi[x])), z);
            p = _mm_add_epi16(p, _mm_srai_epi16(_mm_mullo_epi16(_mm_sub_epi16(q, p), fy), 7)); q = _mm_unpackhi_epi64(p, p);
            p = _mm_add_epi16(p, _mm_srai_epi16(_mm_mullo_epi16(_mm_sub_epi16(q, p), _mm_set1_epi16(xf[x])), 7)); p = _mm_mulhi_epu16(_mm_slli_epi16(p, 5), _mm_slli_epi16(_mm_set1_epi16(gn[x]), 4));
            o[x] = (uint32_t)_mm_cvtsi128_si32(_mm_or_si128(_mm_packus_epi16(p, z), full));
        }
    }
}
