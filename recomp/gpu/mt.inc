// Renderer thread. The game-side RSX thread reads the command buffer, fetches vertices and used to call Direct3D as well: with a full grid of cars that was
// 17+ ms per frame on one core, just over the 60 Hz budget. Here every renderer call is copied into a ring together with the registers it depends on, and one
// worker thread does all Direct3D work from the ring, in order.
//  - gpu_flip lets the RSX thread run at most one frame ahead.
//  - Whatever needs a result (memory reads of rendered pictures, debug pause, new vertex programs) drains the ring first; the one readback that repeats every
//    frame (auto-exposure, 16x8 texels) is queued instead and the game gets the previous frame's values.
// Live game only: offline replays and gputhread=0 call the renderer directly, exactly as before. Included by gpu.cpp after gpu_flip.
enum { Q_VERTS = 1, Q_DRAW, Q_CLEAR, Q_FLIP, Q_SYNC, Q_WRAP, Q_FREE };
struct QHdr { uint32_t op, size, a, b, c, d; const void* verts; VSEntry* vs; uint32_t state; int base; ID3D11Buffer *vb, *ib; };   // followed by the state (q_state), [triangles], [program]
static const uint64_t Q_BYTES = 192ull << 20; static const uint32_t Q_REG = 0x2000, Q_TEX = 16 * 8 * 4, Q_KC = 2048 * 4;
static struct {
    bool on; uint8_t* buf; HANDLE wake, done; volatile LONG64 head, tail; uint64_t res;   // byte positions ever growing; [tail, head) is queued, res = end of what the producer has written
    volatile LONG asleep, waiting; volatile LONG flips_in, flips_out; uint32_t *reg, *tex, *kc; DWORD tid;
    // sent: what the worker will have after everything queued so far; work: what it has now. Two draws in a row differ in a few registers only, so just the changed 64-byte pieces travel.
    uint8_t reg_sent[Q_REG], kc_sent[Q_KC], reg_work[Q_REG], kc_work[Q_KC]; uint64_t dm[4]; bool sent_any;
    struct Pat { uint32_t ea, bytes; LONG flip; bool light; } pat[16];
} Q;
static uint8_t* q_patch(uint8_t* to, const uint64_t* m, uint8_t* p) { for (int j = 0; j < 2; j++) for (uint64_t b = m[j]; b; b &= b - 1, p += 64) memcpy(to + (j * 64 + __builtin_ctzll(b)) * 64, p, 64); return p; }
static void q_run(QHdr* h) {
    uint8_t* p = (uint8_t*)(h + 1);
    if (h->op == Q_DRAW || h->op == Q_CLEAR || h->op == Q_FLIP) {
        const uint64_t* m = (const uint64_t*)p; g_tex = (uint32_t (*)[8])(p + 64); uint8_t* e = q_patch(Q.kc_work, m + 2, q_patch(Q.reg_work, m, p + 64 + Q_TEX)); g_reg = (uint32_t*)Q.reg_work;
        if (m[2] | m[3]) g_kc_dirty = true; p = e;
    }
    switch (h->op) {
    case Q_DRAW: g_drawvs = h->vs; g_mvb = h->vb; g_mib = h->ib; g_mbase = h->base; r_draw(h->verts, h->a, (const uint32_t*)p, h->b, (const FPIns*)(p + (h->ib ? 0 : (size_t)h->b * 12)), (int)h->c); g_mvb = g_mib = NULL; g_mbase = 0; break;
    case Q_FREE: ((ID3D11Buffer*)h->verts)->Release(); break;
    case Q_CLEAR: r_clear(h->a); break;
    case Q_FLIP: { uint64_t t0 = __rdtsc(); r_flip(h->a); if (g_dbg) dbg_tr(*g_dbg, 0xB0000002u, 10, g_drawseq, t0, __rdtsc()); } InterlockedIncrement(&Q.flips_out); break;
    case Q_SYNC: g_sync_late = true; r_sync(h->a, h->b); g_sync_late = false; break;
    }
}
static DWORD WINAPI q_thread(void*) {
    if (auto f = (HRESULT (WINAPI*)(HANDLE, PCWSTR))GetProcAddress(GetModuleHandleA("kernelbase.dll"), "SetThreadDescription")) f(GetCurrentThread(), L"gt-d3d");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); uint64_t pos = 0;
    for (;;) {
        uint64_t tr0 = __rdtsc(); bool idle = (uint64_t)Q.head == pos;
        for (int k = 0; (uint64_t)Q.head == pos; k++) {
            if (k < 2000) { YieldProcessor(); continue; }
            InterlockedExchange(&Q.asleep, 1); if ((uint64_t)Q.head == pos) WaitForSingleObject(Q.wake, 50); InterlockedExchange(&Q.asleep, 0); k = 0;
        }
        if (idle && g_dbg) { uint64_t t = __rdtsc(); if (t - tr0 > 100000) dbg_tr(*g_dbg, 0xB0000002u, 9, 0, tr0, t); }
        QHdr* h = (QHdr*)(Q.buf + pos % Q_BYTES); uint32_t op = h->op; pos += h->size; if (op != Q_VERTS && op != Q_WRAP) q_run(h);
        if (op != Q_VERTS) { InterlockedExchange64(&Q.tail, (LONG64)pos); if (Q.waiting) SetEvent(Q.done); }   // vertices stay valid until the draw that uses them is done
    }
}
static void q_wait(bool (*ok)(uint64_t), uint64_t arg) {
    for (int k = 0; !ok(arg); k++) { if (k < 500) { YieldProcessor(); continue; } InterlockedExchange(&Q.waiting, 1); if (!ok(arg)) WaitForSingleObject(Q.done, 2); InterlockedExchange(&Q.waiting, 0); }
}
static void q_publish() { InterlockedExchange64(&Q.head, (LONG64)Q.res); if (Q.asleep) SetEvent(Q.wake); }
static uint32_t g_drain_why;   // debug trace: what made the RSX thread wait for the renderer
static void q_drain() { if (Q.on && GetCurrentThreadId() != Q.tid) { q_publish(); uint64_t t0 = __rdtsc(); q_wait([](uint64_t) { return Q.tail == Q.head; }, 0); if (g_dbg) dbg_tr(*g_dbg, 0xB0000001u, 13, g_drain_why, t0, __rdtsc()); g_drain_why = 0; } }   // (a trailing Q_VERTS would keep tail behind: q_draw always follows it, see gpu_verts)
static QHdr* q_new(uint32_t op, uint64_t bytes) {
    bytes = (bytes + sizeof(QHdr) + 63) & ~63ull; uint64_t pos = Q.res % Q_BYTES, left = Q_BYTES - pos;
    if (pos > (2u << 20) && bytes < pos && (uint64_t)Q.tail == Q.res) {   // the worker has caught up: start over at the front, whose memory is still in the CPU cache
        QHdr* w = (QHdr*)(Q.buf + pos); w->op = Q_WRAP; w->size = (uint32_t)left; Q.res += left; left = Q_BYTES; }
    uint64_t need = bytes + (left < bytes ? left : 0);
    if (Q.res + need > (uint64_t)Q.tail + Q_BYTES) { q_publish(); q_wait([](uint64_t e) { return e <= (uint64_t)Q.tail + Q_BYTES; }, Q.res + need); }
    if (left < bytes) { QHdr* w = (QHdr*)(Q.buf + Q.res % Q_BYTES); w->op = Q_WRAP; w->size = (uint32_t)left; Q.res += left; }
    QHdr* h = (QHdr*)(Q.buf + Q.res % Q_BYTES); h->op = op; h->size = (uint32_t)bytes; h->state = 0; h->base = 0; h->vb = h->ib = NULL; Q.res += bytes; return h;
}
// The state a draw depends on: 4 masks of changed 64-byte pieces (registers, vertex constants), textures, the pieces. q_diff says how many bytes that takes, q_state writes it.
static uint32_t q_diff(bool kc) {
    uint32_t n = 0; const bool all = !Q.sent_any || g_dbg && g_dbg->knob[8]; Q.dm[2] = Q.dm[3] = 0;   // knob 8: send everything, as before
    for (int s = 0; s < (kc ? 2 : 1); s++) { const uint8_t *a = (const uint8_t*)(s ? Q.kc : Q.reg), *b = s ? Q.kc_sent : Q.reg_sent;
        for (int j = 0; j < 2; j++) { uint64_t m = 0;
            for (int k = 0; k < 64; k++, a += 64, b += 64) { __m256i x = _mm256_or_si256(_mm256_xor_si256(_mm256_loadu_si256((const __m256i*)a), _mm256_loadu_si256((const __m256i*)b)), _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(a + 32)), _mm256_loadu_si256((const __m256i*)(b + 32))));
                m |= (uint64_t)!_mm256_testz_si256(x, x) << k; }
            if (all) m = ~0ull; Q.dm[s * 2 + j] = m; n += __builtin_popcountll(m); } }
    if (kc) Q.sent_any = true;
    return 64 + Q_TEX + n * 64;
}
static uint8_t* q_state(QHdr* h, uint32_t bytes) {
    uint8_t* p = (uint8_t*)(h + 1); h->state = bytes; memcpy(p, Q.dm, sizeof Q.dm); p += 64; memcpy(p, Q.tex, Q_TEX); p += Q_TEX;
    for (int s = 0; s < 2; s++) { const uint8_t* a = (const uint8_t*)(s ? Q.kc : Q.reg); uint8_t* b = s ? Q.kc_sent : Q.reg_sent;
        for (int j = 0; j < 2; j++) for (uint64_t m = Q.dm[s * 2 + j]; m; m &= m - 1, p += 64) { size_t o = (j * 64 + __builtin_ctzll(m)) * 64; memcpy(p, a + o, 64); memcpy(b + o, p, 64); } }
    return p;
}

// Room for n vertices (vstride_of the current vertex program), filled by the caller and passed to gpu_draw; NULL = use your own buffer
static uint8_t* g_qv; static uint64_t g_qv_res;
extern "C" __declspec(dllexport) void* gpu_verts(uint32_t n) {
    g_qv = NULL; if (!Q.on || !g_curvs || (uint64_t)n * VSTRIDE > VB_BYTES) return NULL;
    uint64_t before = Q.res; QHdr* h = q_new(Q_VERTS, (uint64_t)n * vstride_of(g_curvs->attrmask)); g_qv_res = before; return g_qv = (uint8_t*)(h + 1);
}
extern "C" __declspec(dllexport) void gpu_draw(const void* verts, uint32_t nv, const uint32_t* tris, uint32_t ntris, const FPIns* fp, int nfp) {
    if (!Q.on) { g_drawvs = g_curvs; g_kc_dirty = true; r_draw(verts, nv, tris, ntris, fp, nfp); return; }
    bool own = g_qv && verts == g_qv; g_qv = NULL;
    if (!ntris || !nv || !nfp || !g_curvs || (uint64_t)nv * VSTRIDE > VB_BYTES || (uint64_t)ntris * 12 > IB_BYTES) { ntris = 0; nfp = 0; }   // still queue it: it frees the vertices
    const uint32_t sb = q_diff(true); uint64_t vb = own || !ntris ? 0 : (uint64_t)nv * vstride_of(g_curvs->attrmask);
    QHdr* h = q_new(Q_DRAW, (uint64_t)sb + (uint64_t)ntris * 12 + (uint64_t)nfp * sizeof(FPIns) + vb); uint8_t* p = q_state(h, sb);
    h->a = nv; h->b = ntris; h->c = (uint32_t)nfp; h->vs = g_curvs; h->verts = verts; memcpy(p, tris, (size_t)ntris * 12); p += (size_t)ntris * 12; memcpy(p, fp, (size_t)nfp * sizeof(FPIns));
    if (vb) { p += (size_t)nfp * sizeof(FPIns); memcpy(p, verts, vb); h->verts = p; }
    q_publish();
}
// Meshes that stay on the card (runtime/meshcache.inc): kind 0 vertices, 1 triangles. Created by the RSX thread (the device is thread-safe), freed in queue order after their last draw.
extern "C" __declspec(dllexport) void* gpu_mesh_new(const void* data, uint32_t bytes, int kind) {
    D3D11_BUFFER_DESC d; memset(&d, 0, sizeof d); d.ByteWidth = bytes; d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = kind ? D3D11_BIND_INDEX_BUFFER : D3D11_BIND_VERTEX_BUFFER; D3D11_SUBRESOURCE_DATA sd = {data, 0, 0};
    ID3D11Buffer* b = NULL; return SUCCEEDED(dev->CreateBuffer(&d, &sd, &b)) ? b : NULL;
}
extern "C" __declspec(dllexport) void gpu_mesh_free(void* b) { if (!Q.on) { ((ID3D11Buffer*)b)->Release(); return; } QHdr* h = q_new(Q_FREE, 0); h->verts = b; }
// verts (nv of them, at index -base) or the stored vb; tris (the game's indices) or the stored ib
extern "C" __declspec(dllexport) void gpu_draw2(const void* verts, uint32_t nv, void* vb, int base, void* ib, const uint32_t* tris, uint32_t ntris, const FPIns* fp, int nfp) {
    if (!Q.on) { g_drawvs = g_curvs; g_kc_dirty = true; g_mvb = (ID3D11Buffer*)vb; g_mib = (ID3D11Buffer*)ib; g_mbase = base; r_draw(verts, nv, tris, ntris, fp, nfp); g_mvb = g_mib = NULL; g_mbase = 0; return; }
    bool own = g_qv && verts == g_qv; g_qv = NULL;
    if (!ntris || !nfp || !g_curvs || (!vb && !nv) || (uint64_t)nv * VSTRIDE > VB_BYTES || (uint64_t)ntris * 12 > IB_BYTES) { ntris = 0; nfp = 0; }   // still queue it: it frees the vertices
    const uint32_t sb = q_diff(true); uint64_t nb = vb || own || !ntris ? 0 : (uint64_t)nv * vstride_of(g_curvs->attrmask), tb = ib ? 0 : (uint64_t)ntris * 12;
    QHdr* h = q_new(Q_DRAW, (uint64_t)sb + tb + (uint64_t)nfp * sizeof(FPIns) + nb); uint8_t* p = q_state(h, sb);
    h->a = nv; h->b = ntris; h->c = (uint32_t)nfp; h->vs = g_curvs; h->verts = verts; h->vb = (ID3D11Buffer*)vb; h->ib = (ID3D11Buffer*)ib; h->base = base;
    if (tb) memcpy(p, tris, tb); p += tb; memcpy(p, fp, (size_t)nfp * sizeof(FPIns)); if (nb) { p += (size_t)nfp * sizeof(FPIns); memcpy(p, verts, nb); h->verts = p; }
    q_publish();
}
extern "C" __declspec(dllexport) void gpu_clear(uint32_t mask) { if (!Q.on) { r_clear(mask); return; } const uint32_t sb = q_diff(false); QHdr* h = q_new(Q_CLEAR, sb); q_state(h, sb); h->a = mask; q_publish(); }
extern "C" __declspec(dllexport) void gpu_flip(uint32_t off) {
    if (!Q.on) { r_flip(off); return; }
    const uint32_t sb = q_diff(false); QHdr* h = q_new(Q_FLIP, sb); q_state(h, sb); h->a = off; q_publish(); LONG n = InterlockedIncrement(&Q.flips_in); uint64_t t0 = __rdtsc();
    q_wait([](uint64_t want) { return Q.flips_out >= (LONG)want; }, (uint64_t)(n > 1 ? n - 1 : 0));
    if (g_dbg) dbg_tr(*g_dbg, 0xB0000001u, 11, 0, t0, __rdtsc());
}
extern "C" __declspec(dllexport) void gpu_sync(uint32_t ea, uint32_t bytes) {
    if (!Q.on) { r_sync(ea, bytes); return; }
    decltype(&Q.pat[0]) e = NULL, old = &Q.pat[0]; for (auto& p : Q.pat) { if (p.bytes == bytes && p.ea == ea) e = &p; if (p.flip < old->flip) old = &p; }
    if (e && e->light && Q.flips_in - e->flip <= 3) { e->flip = Q.flips_in; QHdr* h = q_new(Q_SYNC, 0); h->a = ea; h->b = bytes; q_publish(); return; }
    g_drain_why = ea; q_drain(); if (!e) { e = old; e->ea = ea; e->bytes = bytes; } e->flip = Q.flips_in; e->light = bytes <= 1048576 && sync_light(ea, bytes); r_sync(ea, bytes);
}
extern "C" __declspec(dllexport) void gpu_set_display(uint32_t w, uint32_t h) { if (w == g_dispw && h == g_disph) return; q_drain(); g_dispw = w; g_disph = h; }
extern "C" __declspec(dllexport) void gpu_idle() { q_drain(); r_idle(); }
extern "C" __declspec(dllexport) void gpu_async(int on) { q_drain(); r_async(on); }
extern "C" __declspec(dllexport) int gpu_thread(uint32_t* reg, uint32_t* tex, uint32_t* kc) {   // live game: start the worker
    if (Q.on || strstr(opts(), "--nogputhread") || strstr(opts(), "--gputhread=0")) return 0;
    Q.buf = (uint8_t*)VirtualAlloc(NULL, Q_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); Q.wake = CreateEventA(NULL, FALSE, FALSE, NULL); Q.done = CreateEventA(NULL, FALSE, FALSE, NULL); if (!Q.buf || !Q.wake || !Q.done) return 0;
    Q.reg = reg; Q.tex = tex; Q.kc = kc; g_vconst = (uint32_t*)Q.kc_work; HANDLE t = CreateThread(NULL, 4 << 20, q_thread, NULL, CREATE_SUSPENDED, &Q.tid); if (!t) { g_vconst = kc; return 0; }
    Q.on = true; ResumeThread(t); CloseHandle(t); logf_("[GPU] renderer thread on\n"); return 1;
}
