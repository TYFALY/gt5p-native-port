// Button prompts that follow the controller in use. The game draws each prompt from its own small texture; a known one (recognised by a hash of
// the guest texels) is redrawn here after decoding, with the label of the active device. Style from the exe (gpu_padstyle, runtime/pad.cpp):
// 0 PlayStation (the original picture stays), 1 Xbox, 2 Switch, 3 keyboard. All artwork is generated here (distance fields and a stroke font).
// GT5P_ICONLOG=<folder> writes the raw texels of every small texture to <folder> (to find prompts that are not in the table yet).
static volatile int g_padstyle; static volatile uint32_t g_padgen = 1;
extern "C" __declspec(dllexport) void gpu_padstyle(int s) { if (s >= 0 && s <= 3 && s != g_padstyle) { g_padstyle = s; g_padgen = g_padgen + 1; } }
static uint32_t g_iconent[4096];   // texture cache slot -> 0, or the style generation it was decoded with
enum PadIcon { PI_CROSS, PI_CIRCLE, PI_SQUARE, PI_TRIANGLE, PI_L1, PI_R1, PI_L2, PI_R2, PI_START, PI_SELECT, PI_N };
static const struct PadIconKnown { uint64_t h; uint8_t icon; } PI_KNOWN[] = {
    {0xb52725b8976e6eecull, PI_CROSS},
};
static uint64_t pi_hash(const uint8_t* p, uint32_t n, uint32_t w, uint32_t h) {
    uint64_t x = 1469598103934665603ull ^ ((uint64_t)w << 32 | h);
    for (uint32_t i = 0; i < n; i++) x = (x ^ p[i]) * 1099511628211ull;
    return x;
}
// ---- stroke font: polylines on a 4 x 6 grid, points as digit pairs "xy", a space lifts the pen
static const char* pi_glyph(char c) {
    switch (c) {
    case 'A': return "062046 1333";
    case 'B': return "060030414233 0333 3344453606";
    case 'E': return "40000646 0333";
    case 'L': return "000646";
    case 'P': return "0600 0030414233 3303";
    case 'Q': return "103041453616050110 2446";
    case 'R': return "0600 0030414233 3303 2346";
    case 'S': return "4130100102133344453616 05";
    case 'T': return "0040 2026";
    case 'X': return "0046 4006";
    case 'Y': return "0023 4023 2326";
    case 'Z': return "00400646";
    case 'C': return "4130100105163645";
    case '1': return "112026 0646";
    case '3': return "0110304142332333443616 05";
    case '+': return "2125 0343";
    case '-': return "0343";
    default: return "";
    }
}
struct PiCanvas { uint8_t* px; int w, h; };
static inline float pi_clamp(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static void pi_blend(PiCanvas& c, int x, int y, uint32_t rgb, float a) {
    if (a <= 0) return; uint8_t* q = c.px + (y * c.w + x) * 4; float da = q[3] / 255.f, oa = a + da * (1 - a); if (oa <= 0) return;
    for (int k = 0; k < 3; k++) q[k] = (uint8_t)((((rgb >> (16 - 8 * k)) & 255) * a + q[k] * da * (1 - a)) / oa + .5f);
    q[3] = (uint8_t)(oa * 255 + .5f);
}
static float pi_seg(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy, t = l > 0 ? pi_clamp(((px - ax) * dx + (py - ay) * dy) / l) : 0;
    float ex = px - ax - t * dx, ey = py - ay - t * dy; return sqrtf(ex * ex + ey * ey);
}
// rounded box (radius = half size gives a disc), vertical gradient top -> bottom
static void pi_box(PiCanvas& c, float cx, float cy, float hw, float hh, float rad, uint32_t top, uint32_t bot, float alpha = 1) {
    for (int y = 0; y < c.h; y++) for (int x = 0; x < c.w; x++) {
        float qx = fabsf(x + .5f - cx) - hw + rad, qy = fabsf(y + .5f - cy) - hh + rad;
        float mx = qx > 0 ? qx : 0, my = qy > 0 ? qy : 0, in = qx > qy ? qx : qy, d = sqrtf(mx * mx + my * my) + (in < 0 ? in : 0) - rad;
        float a = pi_clamp(.5f - d) * alpha; if (a <= 0) continue;
        float t = pi_clamp((y + .5f - (cy - hh)) / (2 * hh)); uint32_t m = 0;
        for (int k = 0; k < 24; k += 8) m |= (uint32_t)(((top >> k) & 255) * (1 - t) + ((bot >> k) & 255) * t + .5f) << k;
        pi_blend(c, x, y, m, a);
    }
}
// text centred at (cx, cy): glyph height th, stroke width sw; squeezed to fit maxw
static void pi_text(PiCanvas& c, const char* s, float cx, float cy, float th, float sw, float maxw, uint32_t rgb) {
    int n = (int)strlen(s); if (!n) return;
    float u = th / 6, gw = 4 * u, gap = 1.9f * u, tw = n * gw + (n - 1) * gap;
    float sx = tw > maxw ? maxw / tw : 1;
    float x0 = cx - tw * sx / 2, y0 = cy - th / 2;
    static float seg[256][4]; int ns = 0;
    for (int i = 0; i < n; i++) {
        float gx = x0 + i * (gw + gap) * sx; const char* g = pi_glyph(s[i]);
        float lx = 0, ly = 0; bool pen = false;
        while (*g && ns < 256) {
            if (*g == ' ') { pen = false; g++; continue; }
            float x = gx + (g[0] - '0') * u * sx, y = y0 + (g[1] - '0') * u; g += 2;
            if (pen) { seg[ns][0] = lx; seg[ns][1] = ly; seg[ns][2] = x; seg[ns][3] = y; ns++; }
            lx = x; ly = y; pen = true;
        }
    }
    for (int y = 0; y < c.h; y++) for (int x = 0; x < c.w; x++) {
        float d = 1e9f; for (int k = 0; k < ns; k++) { float e = pi_seg(x + .5f, y + .5f, seg[k][0], seg[k][1], seg[k][2], seg[k][3]); if (e < d) d = e; }
        pi_blend(c, x, y, rgb, pi_clamp(sw / 2 - d + .5f));
    }
}
static void pi_line(PiCanvas& c, float ax, float ay, float bx, float by, float sw, uint32_t rgb) {
    for (int y = 0; y < c.h; y++) for (int x = 0; x < c.w; x++) pi_blend(c, x, y, rgb, pi_clamp(sw / 2 - pi_seg(x + .5f, y + .5f, ax, ay, bx, by) + .5f));
}
static void pi_draw(PiCanvas& c, int icon, int style) {
    // the new picture takes the place of the old one: bounding box of its visible texels
    int x0 = c.w, y0 = c.h, x1 = 0, y1 = 0;
    for (int y = 0; y < c.h; y++) for (int x = 0; x < c.w; x++) if (c.px[(y * c.w + x) * 4 + 3] > 96) { if (x < x0) x0 = x; if (x >= x1) x1 = x + 1; if (y < y0) y0 = y; if (y >= y1) y1 = y + 1; }
    if (x1 - x0 < 8 || y1 - y0 < 8) return;
    memset(c.px, 0, (size_t)c.w * c.h * 4);
    float cx = (x0 + x1) / 2.f, cy = (y0 + y1) / 2.f, hw = (x1 - x0) / 2.f, hh = (y1 - y0) / 2.f, r = hw < hh ? hw : hh;
    static const char* const L[3][PI_N] = {
        {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "", ""},
        {"B", "A", "Y", "X", "L", "R", "ZL", "ZR", "+", "-"},
        {"Z", "X", "A", "S", "Q", "E", "1", "3", "SPC", "TAB"}};
    const char* s = L[style - 1][icon];
    bool face = icon <= PI_TRIANGLE;
    if (style == 3) {                      // key cap
        float kw = hw, kh = r;
        pi_box(c, cx, cy, kw, kh, kh * .34f, 0x9a9aa2, 0x3c3c42);
        pi_box(c, cx, cy, kw - r * .10f, kh - r * .10f, kh * .28f, 0x45454c, 0x18181b);
        pi_text(c, s, cx, cy, kh * (s[1] ? .74f : .92f), r * (s[1] ? .13f : .17f), kw * 1.45f, 0xf2f2f4);
        return;
    }
    if (face) pi_box(c, cx, cy, r, r, r, 0x8c8c94, 0x34343a);            // rim
    else pi_box(c, cx, cy, hw, r * .80f, r * (icon >= PI_START ? .80f : .34f), 0x9a9aa2, 0x3c3c42);
    if (face) pi_box(c, cx, cy, r * .86f, r * .86f, r * .86f, 0x2c2c31, 0x08080a);
    else pi_box(c, cx, cy, hw - r * .11f, r * .69f, r * (icon >= PI_START ? .69f : .26f), 0x34343a, 0x101013);
    if (face) {
        uint32_t col = 0xf0f0f2;
        if (style == 1) { static const uint32_t XC[4] = {0x6ccb4a, 0xe8504a, 0x4a9df0, 0xf0c23a}; col = XC[icon]; }
        pi_text(c, s, cx, cy, r * .92f, r * .19f, r * 1.2f, col);
    } else if (style == 1 && icon == PI_START) {
        for (int i = -1; i <= 1; i++) pi_line(c, cx - r * .34f, cy + i * r * .24f, cx + r * .34f, cy + i * r * .24f, r * .12f, 0xf0f0f2);
    } else if (style == 1 && icon == PI_SELECT) {
        for (int k = 0; k < 2; k++) {
            float ox = cx + (k ? r * .12f : -r * .12f), oy = cy + (k ? r * .10f : -r * .10f), a = r * .24f;
            pi_line(c, ox - a, oy - a, ox + a, oy - a, r * .09f, 0xf0f0f2); pi_line(c, ox + a, oy - a, ox + a, oy + a, r * .09f, 0xf0f0f2);
            pi_line(c, ox + a, oy + a, ox - a, oy + a, r * .09f, 0xf0f0f2); pi_line(c, ox - a, oy + a, ox - a, oy - a, r * .09f, 0xf0f0f2);
        }
    } else pi_text(c, s, cx, cy, r * (icon >= PI_START ? 1.0f : .80f), r * .17f, hw * 1.45f, 0xf0f0f2);
}
static void pi_log(const uint8_t* raw, uint32_t bytes, uint32_t w, uint32_t h, uint32_t f, uint64_t hs) {
    static const char* dir = getenv("GT5P_ICONLOG"); if (!dir) return;
    char fn[MAX_PATH]; snprintf(fn, sizeof fn, "%s\\%016llx_%ux%u_%02x.bin", dir, (unsigned long long)hs, w, h, f);
    HANDLE g = CreateFileA(fn, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (g != INVALID_HANDLE_VALUE) { DWORD wr; WriteFile(g, raw, bytes, &wr, NULL); CloseHandle(g); }
}
// after the decode of texture cache slot `slot`: redraw it if it is a button prompt
static void padicons_apply(int slot, const uint8_t* raw, uint32_t bytes, uint32_t w, uint32_t h, uint32_t f, uint8_t* rgba) {
    g_iconent[slot] = 0;
    if (w < 20 || h < 20 || w > 128 || h > 96) return;
    uint64_t hs = pi_hash(raw, bytes, w, h); pi_log(raw, bytes, w, h, f, hs);
    for (auto& k : PI_KNOWN) if (k.h == hs) {
        uint32_t gen = g_padgen; int style = g_padstyle;
        g_iconent[slot] = gen;
        if (style) { PiCanvas c = {rgba, (int)w, (int)h}; pi_draw(c, k.icon, style); }
        return;
    }
}
