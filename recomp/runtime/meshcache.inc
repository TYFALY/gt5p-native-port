// Mesh cache: 76-96 % of the vertices of a race picture are the same as in the picture before (33 MB per picture in a crowd), yet every draw converted and copied them again:
// half of the RSX thread's time. Here a mesh whose memory nobody writes stays in a buffer on the graphics card.
//  - Guest memory is allocated with MEM_WRITE_WATCH; once per picture Windows lists the pages written since the last look (mesh_sweep). Only pages that some mesh wants are watched, and a
//    page found written is not watched again for 8 to 256 pictures, so memory that changes all the time costs nothing.
//  - Vertices and triangle lists are cached apart: the SPU jobs often write a new index list for vertices that never change. Triangles keep the game's own indices (base vertex = -lo).
//  - A mesh is stored after its pages were untouched for 3 pictures. A write is noticed at the next picture, so a mesh can be one picture old, never longer.
//  - Not used for draws under 48 indices, immediate mode, captures. --meshcache=0 or `knob 3 1` = off, --meshcheck=1 = convert again at every use and compare ("[MESH] ... bad");
//    that check knows nothing about what reaches the screen: always look at a picture too (NOTES ap).
extern bool g_mem_watched; extern "C" __declspec(dllimport) uint32_t WINAPI GetWriteWatch(uint32_t, void*, uint64_t, void**, uint64_t*, uint32_t*);
static uint32_t* g_pg_dirty; static uint8_t* g_pg_cool; static uint64_t* g_pg_trk; static uint32_t g_mf = 100;   // per 4 KB page: picture of the last write seen, how often, watched now; g_mf counts pictures
struct MRange { uint32_t p0, p1; };   // pages p0..p1
struct MEnt { uint64_t k1, k2, sum; void* buf; uint32_t lo, hi, ntris, bytes, built, chk, last; int next; uint8_t nr; bool ok, used; MRange r[16]; };
enum { ME_N = 1 << 15 };
static MEnt* g_me; static int g_mhead[1 << 16], g_mfree; static uint64_t g_mbytes; static uint32_t g_mnew;   // g_mnew: bytes stored in this picture
static struct { uint32_t draws, small, vhit, ihit, vnew, inew, range, old, bad, chk, dirty, runs, full, fresh; uint64_t ticks; } g_ms;
static bool g_mblind;   // --meshcheck=2: never notice a write, to prove that the check finds stale meshes
static bool mesh_on() {
    static int on = -1;
    if (on < 0) { on = 0;
        if (!rt_option_has("--meshcache=0") && g_mem_watched && p_mesh_new && p_mesh_free && p_gpu_draw2) {
            g_pg_dirty = (uint32_t*)VirtualAlloc(nullptr, 4u << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); g_pg_cool = (uint8_t*)VirtualAlloc(nullptr, 1u << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            g_pg_trk = (uint64_t*)VirtualAlloc(nullptr, 1u << 17, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); g_me = (MEnt*)VirtualAlloc(nullptr, sizeof(MEnt) * ME_N, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (g_pg_dirty && g_pg_cool && g_pg_trk && g_me) { on = 1; for (int i = 1; i < ME_N; i++) g_me[i].next = i + 1 < ME_N ? i + 1 : 0; g_mfree = 1; }
            if (rt_option_has("--meshcheck=")) g_dbg.knob[4] = 1; g_mblind = rt_option_has("--meshcheck=2");
            rt_print(on ? "[MESH] cache on\n" : "[MESH] cache off\n"); } }
    return on && !g_dbg.knob[3];
}
static inline bool pg_watched(uint32_t p) { return g_pg_trk[p >> 6] >> (p & 63) & 1; }
static void mesh_drop(int e, int* link) { MEnt& m = g_me[e]; if (m.buf) { p_mesh_free(m.buf); g_mbytes -= m.bytes; m.buf = nullptr; } *link = m.next; m.used = false; m.next = g_mfree; g_mfree = e; }
static void mesh_unstore(MEnt& m) { if (m.buf) { p_mesh_free(m.buf); g_mbytes -= m.bytes; m.buf = nullptr; m.bytes = 0; } }
static void mesh_sweep() {   // which watched pages were written since the last call?
    uint64_t t0 = __builtin_ia32_rdtsc(); static void* hit[4096];
    auto next = [](uint32_t p) { for (uint32_t w = p >> 6; w < 1u << 14; w++) { uint64_t v = g_pg_trk[w]; if (w == p >> 6) v &= ~0ull << (p & 63); if (v) return w * 64 + (uint32_t)__builtin_ctzll(v); } return 1u << 20; };
    auto wrote = [](uint32_t p) { g_pg_dirty[p] = g_mf; if (pg_watched(p)) { g_pg_trk[p >> 6] &= ~(1ull << (p & 63)); if (g_pg_cool[p] < 6) g_pg_cool[p]++; g_ms.dirty++; } };
    for (uint32_t a = g_mblind ? 1u << 20 : next(0); a < 1u << 20;) {
        uint32_t b = a, c; while ((c = next(b + 1)) <= b + 4 && c < 1u << 20) b = c;   // one run of watched pages, small gaps do not end it
        g_ms.runs++;
        for (uint32_t s = a; s <= b;) { uint64_t n = 4096; uint32_t gran = 0;
            if (GetWriteWatch(1, g_mem + ((uint64_t)s << 12), (uint64_t)(b - s + 1) << 12, hit, &n, &gran)) { for (uint32_t p = s; p <= b; p++) wrote(p); break; }   // cannot tell: treat all as written
            for (uint64_t i = 0; i < n; i++) wrote((uint32_t)(((uint8_t*)hit[i] - g_mem) >> 12));
            if (n < 4096) break; s = (uint32_t)(((uint8_t*)hit[n - 1] - g_mem) >> 12) + 1; }
        a = c;
    }
    g_mf++; g_mnew = 0;
    if (g_mf % 8 == 0 || !g_mfree) for (int h = 0; h < 1 << 16; h++) for (int* l = &g_mhead[h]; *l;) { MEnt& m = g_me[*l]; uint32_t age = g_mf - m.last; if (age > (m.buf ? (g_mbytes > (320ull << 20) ? 120u : 1800u) : 5u)) mesh_drop(*l, l); else l = &m.next; }
    g_ms.ticks += __builtin_ia32_rdtsc() - t0; static uint32_t nl;
    if (g_mf % 300 == 0) { if (nl++ < 400) { rt_print("[MESH] per picture: draws "); auto p = [&](const char* s, uint32_t v) { rt_print(s); rt_print_dec(v / 300); }; rt_print_dec(g_ms.draws / 300); p(" small ", g_ms.small); p(" vertices stored ", g_ms.vhit); p(" lists stored ", g_ms.ihit); p(" converted ", g_ms.range); p(" old way ", g_ms.old); p(" pages written ", g_ms.dirty); p(" runs ", g_ms.runs); p(" new keys ", g_ms.fresh); p(" table full ", g_ms.full);
            p(" sweep us ", (uint32_t)(g_ms.ticks / 3700)); rt_print(" | new "); rt_print_dec(g_ms.vnew); rt_print("+"); rt_print_dec(g_ms.inew); rt_print(" MB "); rt_print_dec((uint32_t)(g_mbytes >> 20)); if (g_ms.chk) { rt_print(" checked "); rt_print_dec(g_ms.chk); rt_print(" bad "); rt_print_dec(g_ms.bad); } rt_print("\n"); }
        __builtin_memset(&g_ms, 0, sizeof g_ms); }
}
static bool pages_quiet(const MRange* r, int nr) {   // untouched for 3 pictures? Starts watching what is not watched yet
    bool q = true;
    for (int i = 0; i < nr; i++) for (uint32_t p = r[i].p0; p <= r[i].p1; p++) {
        if (!pg_watched(p)) { q = false; uint32_t c = g_pg_cool[p]; if (!c || g_mf - g_pg_dirty[p] > (4u << c)) { g_pg_trk[p >> 6] |= 1ull << (p & 63); g_pg_dirty[p] = g_mf; } }
        else if (g_pg_dirty[p] + 3 > g_mf) q = false; }
    return q;
}
static bool mesh_valid(MEnt& m) {
    if (!m.buf) return false; if (m.chk == g_mf) return m.ok; m.chk = g_mf; m.ok = true;
    for (int i = 0; i < m.nr && m.ok; i++) for (uint32_t p = m.r[i].p0; p <= m.r[i].p1; p++) if (!pg_watched(p) || g_pg_dirty[p] >= m.built) { m.ok = false; break; }
    if (!m.ok) mesh_unstore(m);
    return m.ok;
}
static inline void mh(uint64_t& a, uint64_t& b, uint64_t v) { a = (a ^ v) * 0x9E3779B97F4A7C15ull; a ^= a >> 29; b = (b + v) * 0xC2B2AE3D27D4EB4Full; b ^= b >> 31; }
static MEnt* mesh_find(uint64_t k1, uint64_t k2) {
    int& h = g_mhead[k1 >> 48]; for (int e = h; e; e = g_me[e].next) if (g_me[e].k1 == k1 && g_me[e].k2 == k2) { g_me[e].last = g_mf; return &g_me[e]; }
    g_ms.fresh++; if (!g_mfree) return nullptr; int e = g_mfree; g_mfree = g_me[e].next; MEnt& m = g_me[e]; __builtin_memset(&m, 0, sizeof m); m.k1 = k1; m.k2 = k2; m.used = true; m.last = g_mf; m.next = h; h = e; return &m;
}
static uint64_t mesh_sum(const void* p, uint32_t bytes) { uint64_t h = bytes; const uint64_t* w = (const uint64_t*)p; for (uint32_t i = 0; i < bytes / 8; i++) h = (h ^ w[i]) * 0x100000001B3ull + (h >> 29); if (bytes & 4) h = (h ^ ((const uint32_t*)p)[bytes / 4 - 1]) * 0x100000001B3ull; return h; }
static bool mesh_store(MEnt& m, const void* data, uint32_t bytes, int kind) {
    if (g_mnew + bytes > (6u << 20) && g_mnew) return false; if (g_mbytes + bytes > (384ull << 20)) return false;
    void* b = p_mesh_new(data, bytes, kind); if (!b) return false; mesh_unstore(m); m.buf = b; m.bytes = bytes; m.built = m.chk = g_mf; m.ok = true; g_mbytes += bytes; g_mnew += bytes; if (g_dbg.knob[4]) m.sum = mesh_sum(data, bytes); else m.sum = 0; return true;
}
// The draw calls of one BEGIN/END, not expanded yet
static uint32_t g_dargs[4096], g_ndargs, g_dn; static bool g_dindexed;
static void bat_expand() {   // -> g_bat, as the old path wants it
    uint32_t k = g_ndargs; g_ndargs = 0; for (uint32_t i = 0; i < k; i++) (g_dindexed ? idx_expand : arr_expand)(g_dargs[i]);
}
static uint32_t emit_tris(uint32_t prim, const uint32_t* m, const uint32_t* idx, uint32_t n, bool rs, uint32_t ri) {   // triangles of a draw into g_tris (m = numbers to store, idx = the game's indices)
    uint32_t* q = g_tris; uint32_t* const qe = g_tris + 3 * (size_t)g_tcap;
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
    return (uint32_t)((q - g_tris) / 3);
}
static void min_max(const uint32_t* v, uint32_t n, bool rs, uint32_t ri, uint32_t* lo, uint32_t* hi) {
    uint32_t a = ~0u, b = 0, i = 0;
    if (!rs) { __m256i l = _mm256_set1_epi32(-1), h = _mm256_setzero_si256(); for (; i + 8 <= n; i += 8) { __m256i x = _mm256_loadu_si256((const __m256i*)(v + i)); l = _mm256_min_epu32(l, x); h = _mm256_max_epu32(h, x); }
        alignas(32) uint32_t L[8], H[8]; _mm256_store_si256((__m256i*)L, l); _mm256_store_si256((__m256i*)H, h); for (int k = 0; k < 8; k++) { if (L[k] < a) a = L[k]; if (H[k] > b) b = H[k]; } }
    for (; i < n; i++) { if (rs && v[i] == ri) continue; if (v[i] < a) a = v[i]; if (v[i] > b) b = v[i]; }
    *lo = a; *hi = b;
}
static int vert_ranges(uint32_t lo, uint32_t hi, MRange* r) {   // pages of the vertices lo..hi, interleaved attributes merged
    int nr = 0;
    for (uint32_t m = g_amask; m; m &= m - 1) { const AttrSt& a = g_ast[__builtin_ctz(m)]; if (!a.base) continue;
        uint64_t s = (uint64_t)(a.base - g_mem) + (uint64_t)lo * a.stride, e = (uint64_t)(a.base - g_mem) + (uint64_t)hi * a.stride + 16; if (e >= 1ull << 32) return -1;
        uint32_t p0 = (uint32_t)(s >> 12), p1 = (uint32_t)(e >> 12); bool in = false;
        for (int j = 0; j < nr && !in; j++) if (p0 <= r[j].p1 + 1 && p1 + 1 >= r[j].p0) { if (p0 < r[j].p0) r[j].p0 = p0; if (p1 > r[j].p1) r[j].p1 = p1; in = true; }
        if (!in) r[nr++] = {p0, p1}; }
    return nr;
}
static const uint32_t* g_iota; static V4* g_mscr;
static void conv_range(uint32_t lo, uint32_t hi, V4* out, uint32_t vst) { uint32_t n = hi - lo + 1;
    for (uint32_t c = 0; c < n; c += 512) { uint32_t e = c + 512 < n ? c + 512 : n, r = 0; for (uint32_t m = g_amask; m; m &= m - 1) fetch_col(g_ast[__builtin_ctz(m)], g_iota + lo, c, e, out + r++, vst); } }
static bool mesh_draw(uint32_t prim) {   // false: draw it the old way (g_pre says what is done already)
    static uint32_t lf = ~0u; if (lf != g_flips) { lf = g_flips; mesh_sweep(); }
    const uint32_t n = g_dn, sz = ((g_reg[0x1820 / 4] >> 4) & 1) ? 2 : 4; if (n < 48 || n > BAT_MAX) { g_ms.small++; return false; } if (ff_skip()) return true; gpu_on();
    if (!g_iota) { uint32_t* q = (uint32_t*)VirtualAlloc(nullptr, 4u << 17, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); g_mscr = (V4*)VirtualAlloc(nullptr, 65536 * 256, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); if (!q || !g_mscr) return false; for (uint32_t i = 0; i < 1u << 17; i++) q[i] = i; g_iota = q; }
    g_ms.draws++; draw_reserve(n);
    const bool rs = g_dindexed && (g_reg[0x1DAC / 4] & 1); const uint32_t ri = g_reg[0x1DB0 / 4]; g_bat_indexed = g_dindexed;
    // 1. triangle list
    uint32_t iea = 0; if (g_dindexed) { uint32_t a = g_reg[0x181C / 4]; iea = (g_reg[0x1820 / 4] & 1) ? io_to_ea(a) : RSX_LOCAL + a; if (!iea) return true; }
    uint64_t k1 = 1 + prim, k2 = 7; mh(k1, k2, (uint64_t)iea << 8 | sz << 2 | (uint32_t)rs << 1 | (uint32_t)g_dindexed); if (rs) mh(k1, k2, ri); uint32_t f0 = ~0u, f1 = 0;
    for (uint32_t i = 0; i < g_ndargs; i++) { mh(k1, k2, g_dargs[i]); uint32_t f = g_dargs[i] & 0xFFFFFF, e = f + (g_dargs[i] >> 24); if (f < f0) f0 = f; if (e > f1) f1 = e; }
    MEnt* I = mesh_find(k1, k2); if (!I) { g_ms.full++; return false; } uint32_t lo, hi, nt; bool stored = mesh_valid(*I), expanded = false;
    if (stored && !g_dbg.knob[4]) { lo = I->lo; hi = I->hi; nt = I->ntris; g_ms.ihit++; }
    else {
        bat_expand(); expanded = true; min_max(g_bat, g_nbat, rs, ri, &lo, &hi); nt = emit_tris(prim, g_bat, g_bat, g_nbat, rs, ri);
        if (stored) { g_ms.ihit++; g_ms.chk++; if (I->sum && (I->lo != lo || I->hi != hi || I->ntris != nt || I->sum != mesh_sum(g_tris, nt * 12))) g_ms.bad++; }
        else if (nt && lo <= hi) { MRange r = {(iea + f0 * sz) >> 12, (iea + f1 * sz + sz - 1) >> 12}; int nr = g_dindexed ? 1 : 0;
            if (pages_quiet(&r, nr)) { I->r[0] = r; I->nr = (uint8_t)nr; I->lo = lo; I->hi = hi; I->ntris = nt; if ((stored = mesh_store(*I, g_tris, nt * 12, 1))) g_ms.inew++; } }
    }
    if (!nt || lo > hi) { if (expanded) g_nbat = 0; return true; }
    if (hi >= 1u << 16) { if (!expanded) bat_expand(); g_ms.old++; return false; }
    // 2. vertices
    load_fp(); g_amask = p_gpu_vp(); g_vst = __builtin_popcount(g_amask & 0xFFFF); if (!g_vst) g_vst = 1; g_pre = true; attr_setup(); if (!g_fp_n) { if (!expanded) bat_expand(); return false; }
    k1 = g_amask; k2 = 99; for (uint32_t m = g_amask; m; m &= m - 1) { const AttrSt& a = g_ast[__builtin_ctz(m)]; if (a.base) mh(k1, k2, (uint64_t)(a.base - g_mem) << 24 ^ (uint64_t)a.stride << 8 ^ a.type << 4 ^ a.size); else { uint64_t d[2]; __builtin_memcpy(d, &a.def, 16); mh(k1, k2, ~d[0]); mh(k1, k2, d[1]); } }
    MEnt* V = mesh_find(k1, k2); if (V == I) V = nullptr;
    if (V && mesh_valid(*V) && V->lo <= lo && V->hi >= hi) {
        g_ms.vhit++; if (g_dbg.knob[4] && V->sum) { conv_range(V->lo, V->hi, g_mscr, g_vst); g_ms.chk++; if (mesh_sum(g_mscr, V->bytes) != V->sum) g_ms.bad++; }
    } else {
        bool now = false;
        if (V) { uint32_t a = V->lo, b = V->hi; if (!V->ntris) { a = lo; b = hi; } else { if (lo < a) a = lo; if (hi > b) b = hi; } V->ntris = 1; V->lo = a; V->hi = b;   // ntris = "has a range"; it only grows
            MRange r[16]; int nr = vert_ranges(a, b, r); if (nr >= 0 && pages_quiet(r, nr)) { conv_range(a, b, g_mscr, g_vst); __builtin_memcpy(V->r, r, sizeof r); V->nr = (uint8_t)nr; if ((now = mesh_store(*V, g_mscr, (b - a + 1) * g_vst * 16, 0))) g_ms.vnew++; } else if (V->buf) mesh_unstore(*V); }
        if (!now) { V = nullptr; if (hi - lo + 1 > n / 2 + 64) { if (!expanded) bat_expand(); g_ms.old++; return false; } }   // few of the vertices in the range are used: pick them one by one
    }
    const void* gv = nullptr; uint32_t nv = 0; int base = V ? -(int)V->lo : -(int)lo;
    if (!V) { nv = hi - lo + 1; V4* out = p_gpu_verts ? (V4*)p_gpu_verts(nv) : nullptr; if (!out) out = g_mscr; conv_range(lo, hi, out, g_vst); gv = out; g_ms.range++; }
    p_gpu_draw2(gv, nv, V ? V->buf : nullptr, base, stored ? I->buf : nullptr, g_tris, nt, g_fp, g_fp_n);
    g_nbat = 0; g_pre = false; g_draws_soft++; g_fdraws++; { uint32_t fq = g_reg[0x8E4 / 4]; bool f = false; for (uint32_t k = 0; k < g_nfprog; k++) if (g_fprog[k] == fq) f = true; if (!f && g_nfprog < 8) g_fprog[g_nfprog++] = fq; }
    return true;
}
void rt_mem_touched(uint32_t ea, uint32_t n) {   // written by Windows itself (file reads): do not rely on the watch
    if (g_pg_dirty && n) for (uint32_t p = ea >> 12; p <= (ea + n - 1) >> 12; p++) g_pg_dirty[p] = g_mf; }
