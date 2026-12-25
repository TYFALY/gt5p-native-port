// Fast decoding of guest textures to RGBA8. A burst of new textures at a race start (17 in one picture) kept the renderer thread 70 ms: one pixel after the other on one core.
// Now whole blocks from a palette, and big textures spread over a few cores. Proof against the simple version: tools/texdectest.cpp (same bytes). Included by gpu.cpp.
struct ParJob { void (*fn)(void*, uint32_t, uint32_t); void* arg; uint32_t n, step; volatile LONG next, left; HANDLE done; volatile LONG refs; };
static void par_run(ParJob* j) { for (;;) { uint32_t a = (uint32_t)InterlockedExchangeAdd(&j->next, (LONG)j->step); if (a >= j->n) break; uint32_t b = a + j->step < j->n ? a + j->step : j->n; j->fn(j->arg, a, b); if (InterlockedExchangeAdd(&j->left, -(LONG)(b - a)) == (LONG)(b - a)) SetEvent(j->done); } }
static void par_free(ParJob* j) { if (InterlockedDecrement(&j->refs) == 0) { CloseHandle(j->done); free(j); } }
static VOID CALLBACK par_cb(PTP_CALLBACK_INSTANCE, PVOID p) { par_run((ParJob*)p); par_free((ParJob*)p); }
// fn(arg, from, to) over 0..n in pieces of `step`; the caller works too, so a busy PC only makes it as slow as before
static void par_for(uint32_t n, uint32_t step, bool many, void (*fn)(void*, uint32_t, uint32_t), void* arg) {
    ParJob* j = many && n > step ? (ParJob*)malloc(sizeof(ParJob)) : NULL; if (j && !(j->done = CreateEventA(NULL, TRUE, FALSE, NULL))) { free(j); j = NULL; }
    if (!j) { fn(arg, 0, n); return; }
    j->fn = fn; j->arg = arg; j->n = n; j->step = step; j->next = 0; j->left = (LONG)n; j->refs = 1;
    for (int i = 0; i < 3; i++) { InterlockedIncrement(&j->refs); if (!TrySubmitThreadpoolCallback(par_cb, j, NULL)) InterlockedDecrement(&j->refs); }
    par_run(j); WaitForSingleObject(j->done, INFINITE); par_free(j);
}
struct DxtJob { const uint8_t* base; uint32_t w, h; int kind; uint8_t* out; };
static void dxt_rows(void* arg, uint32_t y0, uint32_t y1) {
    const DxtJob& J = *(DxtJob*)arg; const uint32_t bw = (J.w + 3) >> 2, bs = J.kind == 1 ? 8 : 16, w = J.w, h = J.h;
    for (uint32_t by = y0; by < y1; by++) for (uint32_t bx = 0; bx < bw; bx++) {
        const uint8_t* b = J.base + ((size_t)by * bw + bx) * bs; const uint8_t* cb = J.kind == 1 ? b : b + 8;
        uint16_t c0 = (uint16_t)(cb[0] | (cb[1] << 8)), c1 = (uint16_t)(cb[2] | (cb[3] << 8)); int p[2][4]; rgb565(c0, p[0]); rgb565(c1, p[1]);
        uint32_t c[4], bits; const uint32_t A = J.kind == 1 ? 0xFF000000u : 0; memcpy(&bits, cb + 4, 4);
        #define PK(r, g, b) ((uint32_t)(r) | (uint32_t)(g) << 8 | (uint32_t)(b) << 16)
        c[0] = PK(p[0][0], p[0][1], p[0][2]) | A; c[1] = PK(p[1][0], p[1][1], p[1][2]) | A;
        if (J.kind != 1 || c0 > c1) { c[2] = PK((2 * p[0][0] + p[1][0]) / 3, (2 * p[0][1] + p[1][1]) / 3, (2 * p[0][2] + p[1][2]) / 3) | A; c[3] = PK((p[0][0] + 2 * p[1][0]) / 3, (p[0][1] + 2 * p[1][1]) / 3, (p[0][2] + 2 * p[1][2]) / 3) | A; }
        else { c[2] = PK((p[0][0] + p[1][0]) / 2, (p[0][1] + p[1][1]) / 2, (p[0][2] + p[1][2]) / 2) | A; c[3] = 0; }
        #undef PK
        uint32_t q[16]; for (int n = 0; n < 16; n++) q[n] = c[(bits >> (2 * n)) & 3];
        if (J.kind == 3) { uint64_t a; memcpy(&a, b, 8); for (int n = 0; n < 16; n++) q[n] |= (uint32_t)((a >> (4 * n)) & 15) * 17 << 24; }
        else if (J.kind == 5) { uint64_t a; memcpy(&a, b, 8); a >>= 16; int a0 = b[0], a1 = b[1]; uint32_t t[8] = {(uint32_t)a0 << 24, (uint32_t)a1 << 24};
            for (int i = 2; i < 8; i++) t[i] = (uint32_t)(a0 > a1 ? ((8 - i) * a0 + (i - 1) * a1) / 7 : i < 6 ? ((6 - i) * a0 + (i - 1) * a1) / 5 : i == 6 ? 0 : 255) << 24;
            for (int n = 0; n < 16; n++) q[n] |= t[(a >> (3 * n)) & 7]; }
        uint32_t cw = w - bx * 4 < 4 ? w - bx * 4 : 4, ch = h - by * 4 < 4 ? h - by * 4 : 4; uint8_t* o = J.out + ((size_t)by * 4 * w + bx * 4) * 4;
        if (cw == 4) for (uint32_t y = 0; y < ch; y++) memcpy(o + (size_t)y * w * 4, q + y * 4, 16); else for (uint32_t y = 0; y < ch; y++) memcpy(o + (size_t)y * w * 4, q + y * 4, cw * 4);
    }
}
static void decode_dxt(const uint8_t* base, uint32_t w, uint32_t h, int kind, uint8_t* out) { DxtJob j = {base, w, h, kind, out}; par_for((h + 3) >> 2, 16, w * h >= 256 * 256, dxt_rows, &j); }
struct PxJob { const uint8_t* base; uint32_t w, h, ft, bpp, pitch; bool lin; uint8_t* out; const uint32_t* xo; };
static void px_rows(void* arg, uint32_t y0, uint32_t y1) {
    const PxJob& J = *(PxJob*)arg; const uint32_t w = J.w, bpp = J.bpp, ft = J.ft;
    for (uint32_t y = y0; y < y1; y++) { const uint8_t* r = J.base + (J.lin ? (size_t)y * J.pitch : (size_t)swz_off(0, y, w, J.h) * bpp); uint8_t* o = J.out + (size_t)y * w * 4;
        for (uint32_t x = 0; x < w; x++) { const uint8_t* p = r + (J.lin ? x * bpp : J.xo[x] * bpp);
            if (ft == 5) { uint32_t v; memcpy(&v, p, 4); v = v >> 8 | v << 24; memcpy(o + x * 4, &v, 4); } else decode_px(ft, p, o + x * 4); } }
}
static void decode_plain(const uint8_t* base, uint32_t w, uint32_t h, uint32_t ft, uint32_t bpp, uint32_t pitch, bool lin, uint8_t* out) {
    static uint32_t xo[4096]; if (!lin) for (uint32_t x = 0; x < w && x < 4096; x++) xo[x] = (uint32_t)swz_off(x, 0, w, h);   // the bits of x and y are interleaved: the offset is the sum of the two parts
    PxJob j = {base, w, h, ft, bpp, pitch, lin, out, xo}; par_for(h, 64, w * h >= 256 * 256, px_rows, &j);
}
