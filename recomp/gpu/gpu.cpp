// D3D11 renderer for the RSX. Built as a separate DLL (gt5p_gpu.dll, mingw g++) because the game exe is freestanding.
// Vertex programs still run on the CPU (cheap); NV40 fragment programs are translated to HLSL and run on the GPU.
// Colour/depth surfaces live on the GPU, keyed by RSX local offset; guest memory is updated only when something
// needs the pixels there (display buffer at flip, or a surface re-read in a format we can't bind).
#define COBJMACROS
#include <vector>
#include <algorithm>
#include <windows.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

static uint32_t *g_vpmem, *g_vconst;
static uint8_t* g_mem; static uint32_t* g_reg; static uint32_t (*g_tex)[8]; static uint32_t* g_io2ea;
static const uint32_t RSX_LOCAL = 0xC0000000u;
// Debug switches are looked up once per place in the code: msvcrt's getenv takes a lock and walks the whole environment, and a few of them sit in
// r_draw, where they took more than half of the renderer thread's time.
#define getenv(name) ([]() -> char* { static char* const v = (getenv)(name); return v; }())
static ID3D11Device* dev; static ID3D11DeviceContext* rctx;
// ctx = the immediate context for everything except the hot part of r_draw: any use of it forgets what r_draw knows about the bound state (g_bound),
// so passes that bind their own things need no bookkeeping. r_draw and put() use rctx and send only what differs from the draw before.
static bool g_bound;
static struct CtxP { ID3D11DeviceContext* operator->() const { g_bound = false; return rctx; } operator ID3D11DeviceContext*() const { g_bound = false; return rctx; } } ctx;
static uint32_t g_frame = 1; static uint32_t g_race_frame;   // last frame with a race scene
static bool g_async;   // play mode: shaders compile on worker threads, display readback deferred (see gpu_async)
// per-second profile, printed from gpu_flip
struct Prof { uint64_t draw, tex, readback, compile; uint32_t draws, readbacks, compiles, decodes, frames; };
static Prof g_prof;
static uint64_t qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
struct Timer { uint64_t& acc; uint64_t t0; Timer(uint64_t& a) : acc(a), t0(qpc()) {} ~Timer() { acc += qpc() - t0; } };

// Options: the command line plus gt5p.ini (0 becomes "--nokey"), handed over by the runtime before gpu_init.
static const char* g_opts;
static const char* opts() { return g_opts ? g_opts : GetCommandLineA(); }
extern "C" __declspec(dllexport) void gpu_options(const char* o) { g_opts = o; }
#include "../runtime/debug.h"
static GtDbg* g_fx;      // the same block, always there: damage of the cars, crash and smoke settings (runtime/crash.inc)
static GtDbg* g_dbg;                                    // debug menu / pipe (debug.inc); NULL = off
struct DDraw { uint32_t zs[8]; float vz[2], cam[6];  uint32_t rt, w, h, z, fp, tris, mask, tex[16], vb; bool blend; };
#include <vector>
static struct { uint32_t n, last, limit; int rec, lo = 1, hi = 0; uint32_t fp; std::vector<DDraw> log; } g_dbgr;   // draw counter of this / the last frame, skip rules, draw log
static bool quiet() { static int q = -1; if (q < 0) q = strstr(opts(), "--play") != NULL; return q == 1; }   // --play: no debug output
static void logf_(const char* fmt, ...) {
    static int n = 0; if (n++ > 400 || quiet()) return;
    char b[2048]; va_list ap; va_start(ap, fmt); int k = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (k > (int)sizeof b - 1) k = sizeof b - 1;
    DWORD w; WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, k, &w, NULL);
}
static uint32_t to_ea(uint32_t loc_local, uint32_t off) {
    if (loc_local) return RSX_LOCAL + off;
    uint32_t e = g_io2ea[(off >> 20) & 511]; return e == 0xFFFF ? 0 : (e << 20) | (off & 0xFFFFF);
}
static uint64_t hash_mem(const uint8_t* p, size_t n, size_t step) {
    uint64_t h = 1469598103934665603ull ^ n;
    if (step == 8 && n >= 256) {   // whole-texture check, done for every bound texture every frame: eight independent lanes instead of one long dependency chain
        uint64_t a[8]; for (int k = 0; k < 8; k++) a[k] = h + k * 0x9E3779B97F4A7C15ull;
        size_t i = 0; for (; i + 64 <= n; i += 64) { uint64_t v[8]; memcpy(v, p + i, 64); for (int k = 0; k < 8; k++) { a[k] = (a[k] ^ v[k]) * 1099511628211ull; } if (!(i & 192)) for (int k = 0; k < 8; k++) a[k] ^= a[k] >> 29; }
        for (; i + 8 <= n; i += 8) { uint64_t v; memcpy(&v, p + i, 8); a[0] = (a[0] ^ v) * 1099511628211ull; a[0] ^= a[0] >> 29; }
        for (int k = 0; k < 8; k++) { h = (h ^ a[k]) * 1099511628211ull; h ^= h >> 29; }
        return h;
    }
    for (size_t i = 0; i + 8 <= n; i += step) { uint64_t v; memcpy(&v, p + i, 8); h = (h ^ v) * 1099511628211ull; h ^= h >> 29; }
    return h;
}
static inline uint32_t ilog2u(uint32_t v) { uint32_t r = 0; while (v > 1) { v >>= 1; r++; } return r; }
static uint32_t swz_off(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t lw = ilog2u(w), lh = ilog2u(h), m = lw < lh ? lw : lh, o = 0;
    for (uint32_t i = 0; i < m; i++) { o |= ((x >> i) & 1) << (2 * i); o |= ((y >> i) & 1) << (2 * i + 1); }
    if (lw > lh) o |= (x >> m) << (2 * m); else if (lh > lw) o |= (y >> m) << (2 * m);
    return o;
}

// ---- surfaces
struct Surf {
    bool used, depth, dirty, pending; uint8_t misses;      // pending: a deferred display copy sits in stage
    uint32_t off, pitch, w, h, sfmt;       // sfmt: full SURFACE_FORMAT register
    float hs;                              // extra horizontal supersampling, like vs: w = guest texels * hs
    float vs;                              // extra vertical supersampling: h = guest rows * vs (guest memory only ever sees every vs-th row)
    ID3D11Texture2D* t; ID3D11RenderTargetView* rtv; ID3D11DepthStencilView* dsv; ID3D11ShaderResourceView* srv;
    ID3D11Texture2D* stage;
    uint64_t memhash; uint32_t checked, drawn;   // drawn: frame of the last GPU write
    uint64_t stamp, astamp;                                  // last GPU write; write the alias texture was built from
    ID3D11ShaderResourceView *zsrv, *ssrv;
    ID3D11Texture2D* at; ID3D11RenderTargetView* artv; ID3D11ShaderResourceView* asrv;   // depth/stencil re-read as ARGB8
};
static Surf* g_scene_ds; static uint64_t g_scene_ds_frame;   // largest depth surface drawn with depth writes this frame (SSAO input)
static uint32_t g_ssy = 2;   // vertical supersampling factor for the 2x-MSAA race scene (see vs_of)
static float g_res = 1;   // size of the finished picture: 1 = 1920x1080, 4/3 = 2560x1440, 2 = 3840x2160
static uint32_t rnd(float v) { return (uint32_t)(v + 0.5f); }
static float res_opt(double v) { float r = v >= 100 ? (float)(v / 1080) : (float)v; return r < 1 ? 1 : r > 2 ? 2 : roundf(r * 3) / 3; }   // --res=1, 2 or the number of lines: 1080, 1440, 1800, 2160
static uint32_t g_ssx = 1, g_dispw = 1920, g_disph = 1080;   // see scale_of
static ID3D11Multithread* g_ctxmt;   // lock of the immediate context: the display thread uses it too. D3D takes it by itself, NVIDIA's own calls (optical flow, DLSS) do not
struct ctx_lock { ctx_lock() { if (g_ctxmt) g_ctxmt->Enter(); } ~ctx_lock() { if (g_ctxmt) g_ctxmt->Leave(); } };
static uint64_t g_stamp = 1;
static Surf g_surf[96];
static bool surf_swz(const Surf& s) { return ((s.sfmt >> 8) & 0xF) == 2; }
static uint32_t surf_bpp(const Surf& s) { return (s.sfmt & 0x1F) == 3 ? 2 : 4; }
static float surf_vs(const Surf& s) { return s.vs ? s.vs : 1; }
static float surf_hs(const Surf& s) { return s.hs ? s.hs : 1; }
static float surf_wg(const Surf& s) { return (float)s.w / surf_hs(s); }
static uint32_t surf_wi(const Surf& s) { return rnd(s.w / surf_hs(s)); }
static uint32_t surf_hi(const Surf& s) { return rnd(s.h / surf_vs(s)); }
static float surf_hg(const Surf& s) { return (float)s.h / surf_vs(s); }   // height in the game's own texel units
static uint32_t surf_bytes(const Surf& s) {
    if (surf_swz(s)) return surf_bpp(s) << ((s.sfmt >> 16) & 0xFF) << ((s.sfmt >> 24) & 0xFF);
    return s.pitch * surf_hi(s);
}
static uint64_t surf_hash(const Surf& s) { return hash_mem(g_mem + RSX_LOCAL + s.off, surf_bytes(s), 1016); }
static void surf_free(Surf& s) {
    if (s.zsrv) s.zsrv->Release(); if (s.ssrv) s.ssrv->Release(); if (s.at) s.at->Release(); if (s.artv) s.artv->Release(); if (s.asrv) s.asrv->Release();
    if (s.rtv) s.rtv->Release(); if (s.dsv) s.dsv->Release(); if (s.srv) s.srv->Release(); if (s.t) s.t->Release(); if (s.stage) s.stage->Release();
    memset(&s, 0, sizeof s);
}
static void mark_written(uint32_t ea, uint32_t bytes);
static bool surf_stage(Surf& s) {
    if (!s.stage) {
        D3D11_TEXTURE2D_DESC d; s.t->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &s.stage))) return false;
    }
    return true;
}
static void surf_write(Surf& s, const D3D11_MAPPED_SUBRESOURCE& m);
// The game has put something else where this picture was (a menu picture's memory is freed and the next track loads its programs and textures there). Writing the
// picture back then destroyed the new data: black roads and stands, wrong spectators, only after several races. Such a picture is forgotten instead.
static bool surf_stale(Surf& s) {
    if (s.depth || g_frame - s.drawn < 8 || surf_hash(s) == s.memhash) return false;   // drawn just now: alive (the game also copies smaller versions into the same memory)
    static int nl; if (nl++ < 40) logf_("[STALE] picture %08x %ux%u scale %g/%g pitch %x fmt %08x, drawn %u pictures ago: its memory has other data now, not written back\n", s.off, s.w, s.h, surf_hs(s), surf_vs(s), s.pitch, s.sfmt, g_frame - s.drawn);
    s.dirty = s.pending = false; s.checked = g_frame - 1; return true;   // surf_valid frees it when it is drawn to or read again
}
static void surf_readback(Surf& s) {
    if (!s.dirty || s.depth || surf_stale(s)) return;
    Timer tm(g_prof.readback); g_prof.readbacks++;
    if (!surf_stage(s)) return;
    ctx->CopyResource(s.stage, s.t); s.pending = false;
    D3D11_MAPPED_SUBRESOURCE m; if (FAILED(ctx->Map(s.stage, 0, D3D11_MAP_READ, 0, &m))) return;
    surf_write(s, m);
    s.dirty = false; s.memhash = surf_hash(s); mark_written(RSX_LOCAL + s.off, surf_bytes(s));
}
// display buffers in play mode: copy now, write the copy into guest memory at a later flip once the GPU has finished it,
// so the CPU never waits on the GPU (the window shows a frame one or two flips old)
static void surf_readback_async(Surf& s) {
    if (s.depth) return;
    if (s.pending) {
        D3D11_MAPPED_SUBRESOURCE m;
        // under load the GPU can stay more than a flip behind: after two misses wait for it, or the picture never updates
        if (ctx->Map(s.stage, 0, D3D11_MAP_READ, s.misses >= 2 ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m) != S_OK) { s.misses++; return; }
        Timer tm(g_prof.readback);
        surf_write(s, m); s.pending = false; s.misses = 0;
        s.memhash = surf_hash(s); mark_written(RSX_LOCAL + s.off, surf_bytes(s));
    }
    if (!s.dirty || !surf_stage(s)) return;
    ctx->CopyResource(s.stage, s.t); s.pending = true; ctx->Flush();   // submit now so the copy is done by a later flip
}
static void surf_write(Surf& s, const D3D11_MAPPED_SUBRESOURCE& m) {
    uint32_t bpp = surf_bpp(s), sw = 0, sh = 0; float hs = surf_hs(s), vs = surf_vs(s); uint32_t w = surf_wi(s), h = surf_hi(s);
    if (surf_swz(s)) { sw = 1u << ((s.sfmt >> 16) & 0xFF); sh = 1u << ((s.sfmt >> 24) & 0xFF); if (w > sw) w = sw; if (h > sh) h = sh; }
    else if (w * bpp > s.pitch) w = s.pitch / bpp;
    uint8_t* base = g_mem + RSX_LOCAL + s.off;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t* src = (const uint8_t*)m.pData + (size_t)(y * vs) * m.RowPitch;
        if (bpp == 4 && !sw) {
            uint32_t* d = (uint32_t*)(base + (size_t)y * s.pitch); const uint32_t* q = (const uint32_t*)src;
            if (hs == 1) for (uint32_t x = 0; x < w; x++) d[x] = (q[x] << 8) | (q[x] >> 24);          // RGBA -> ARGB bytes
            else for (uint32_t x = 0; x < w; x++) { uint32_t c = q[(uint32_t)(x * hs)]; d[x] = (c << 8) | (c >> 24); }
        } else for (uint32_t x = 0; x < w; x++) {
            uint8_t* d = base + (sw ? swz_off(x, y, sw, sh) * bpp : y * s.pitch + x * bpp); const uint8_t* q = src + (uint32_t)(x * hs) * 4;
            if (bpp == 2) { uint16_t v = (uint16_t)((((q[0] * 31 + 127) / 255) << 11) | (((q[1] * 63 + 127) / 255) << 5) | ((q[2] * 31 + 127) / 255)); d[0] = v >> 8; d[1] = (uint8_t)v; }
            else { d[0] = q[3]; d[1] = q[0]; d[2] = q[1]; d[3] = q[2]; }
        }
    }
    ctx->Unmap(s.stage, 0);
}
// a surface is stale once the guest CPU has rewritten its memory
static bool surf_valid(Surf& s) {
    if (s.checked == g_frame || s.depth) return true;
    s.checked = g_frame;
    if (surf_hash(s) == s.memhash) return true;
    surf_free(s); return false;
}
static Surf* color_surface(uint32_t off, uint32_t pitch, uint32_t sfmt, uint32_t w, uint32_t h, float vs, float hs) {
    Surf* found = NULL;
    for (auto& s : g_surf) if (s.used && !s.depth && s.off == off) { found = &s; break; }
    if (found && surf_valid(*found)) {
        bool same = found->pitch == pitch && (found->sfmt & 0xFFFF0F1F) == (sfmt & 0xFFFF0F1F) && surf_vs(*found) == vs && surf_hs(*found) == hs;
        if (same && found->w >= w && found->h >= h) return found;
        if (same) { if (found->w > w) w = found->w; if (found->h > h) h = found->h; }
        { static const bool lg = getenv("GT5P_SURFLOG") != NULL; static int nl; if (lg && g_frame > 1400 && nl++ < 60) logf_("[RESIZE] %08x was %ux%u scale %g/%g fmt %08x pitch %x, now %ux%u scale %g/%g fmt %08x pitch %x\n", off, found->w, found->h, surf_hs(*found), surf_vs(*found), found->sfmt, found->pitch, w, h, hs, vs, sfmt, pitch); }
        surf_readback(*found); surf_free(*found);
    }
    Surf n; memset(&n, 0, sizeof n);
    n.used = true; n.off = off; n.pitch = pitch; n.w = w; n.h = h; n.sfmt = sfmt; n.vs = vs; n.hs = hs;
    uint32_t lo = off, hi = off + surf_bytes(n);
    Surf* slot = NULL;
    for (auto& s : g_surf) {
        if (s.used && !s.depth && s.off < hi && s.off + surf_bytes(s) > lo) { static const bool lg = getenv("GT5P_SURFLOG") != NULL; static int nl; if (lg && g_frame > 1400 && nl++ < 60) logf_("[OVERLAP] new %08x %ux%u scale %g bytes %x hits %08x %ux%u scale %g bytes %x\n", off, w, h, hs, hi - lo, s.off, s.w, s.h, surf_hs(s), surf_bytes(s)); surf_readback(s); surf_free(s); }
        if (!s.used && !slot) slot = &s;
    }
    if (!slot) { for (auto& s : g_surf) { surf_readback(s); surf_free(s); } slot = &g_surf[0]; }
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    // initial contents come from guest memory
    uint32_t* init = (uint32_t*)VirtualAlloc(NULL, (size_t)w * h * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t bpp = surf_bpp(n), sw = 0, sh = 0, cw = rnd(w / hs), ch = rnd(h / vs);
    if (surf_swz(n)) { sw = 1u << ((sfmt >> 16) & 0xFF); sh = 1u << ((sfmt >> 24) & 0xFF); if (cw > sw) cw = sw; if (ch > sh) ch = sh; }
    else if (cw * bpp > pitch) cw = pitch / bpp;
    const uint8_t* base = g_mem + RSX_LOCAL + off;
    for (uint32_t y = 0; y < ch; y++) for (uint32_t x = 0; x < cw; x++) {
        const uint8_t* p = base + (sw ? swz_off(x, y, sw, sh) * bpp : y * pitch + x * bpp); uint8_t* q = (uint8_t*)(init + (uint32_t)(y * vs) * w + (uint32_t)(x * hs));
        if (bpp == 2) { uint16_t v = (uint16_t)((p[0] << 8) | p[1]); q[0] = ((v >> 11) & 31) * 255 / 31; q[1] = ((v >> 5) & 63) * 255 / 63; q[2] = (v & 31) * 255 / 31; q[3] = 255; }
        else { q[0] = p[1]; q[1] = p[2]; q[2] = p[3]; q[3] = p[0]; }
        uint32_t nk = (uint32_t)((y + 1) * vs) - (uint32_t)(y * vs), nj = (uint32_t)((x + 1) * hs) - (uint32_t)(x * hs); for (uint32_t k = 0; k < nk; k++) for (uint32_t j = 0; j < nj; j++) if (k | j) memcpy(q + (k * w + j) * 4, q, 4);
    }
    D3D11_SUBRESOURCE_DATA sd = {init, w * 4, 0};
    HRESULT hr = dev->CreateTexture2D(&d, &sd, &n.t);
    VirtualFree(init, 0, MEM_RELEASE);
    if (FAILED(hr)) { logf_("[GPU] surface %ux%u failed %08x\n", w, h, (unsigned)hr); return NULL; }
    dev->CreateRenderTargetView(n.t, NULL, &n.rtv); dev->CreateShaderResourceView(n.t, NULL, &n.srv);
    n.memhash = surf_hash(n); n.checked = g_frame;
    *slot = n; return slot;
}
// depth-only passes (surface target 0, colour offset 0, pitch 64 - the shadow map) have no colour buffer on RSX: draw
// into a scratch target that never touches guest memory, or the pass replaces display buffer 0's surface (black menus)
static Surf g_nullrt[8]; static uint32_t g_nullnext;
static Surf* null_surface(uint32_t sfmt, uint32_t w, uint32_t h, float vs, float hs) {
    for (auto& n : g_nullrt) if (n.t && n.w == w && n.h == h) { n.sfmt = sfmt; n.vs = vs; n.hs = hs; return &n; }
    Surf& n = g_nullrt[g_nullnext++ & 7];
    if (n.rtv) n.rtv->Release(); if (n.srv) n.srv->Release(); if (n.t) n.t->Release(); memset(&n, 0, sizeof n);
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&d, NULL, &n.t))) return NULL;
    dev->CreateRenderTargetView(n.t, NULL, &n.rtv); dev->CreateShaderResourceView(n.t, NULL, &n.srv);
    n.w = w; n.h = h; n.off = 0xFFFFFFFFu; n.sfmt = sfmt; n.vs = vs; n.hs = hs; n.pitch = 64;
    { static int nl; if (nl++ < 8) logf_("[GPU] depth-only pass (no colour buffer): scratch target %ux%u\n", w, h); }
    return &n;
}
static Surf* target_surface(uint32_t off, uint32_t pitch, uint32_t sfmt, uint32_t w, uint32_t h, float vs, float hs) {
    // no colour buffer: surface target 0, or a linear surface with pitch <= 64 (swizzled targets ignore the pitch)
    bool swz = ((sfmt >> 8) & 0xF) == 2;
    if ((g_reg[0x220 / 4] & 0xF) == 0 || (pitch <= 64 && !swz)) return null_surface(sfmt, w, h, vs, hs);
    return color_surface(off, pitch, sfmt, w, h, vs, hs);
}
static Surf* depth_surface(uint32_t off, uint32_t w, uint32_t h, float vs, float hs) {
    Surf* slot = NULL;
    for (auto& s : g_surf) {
        // a helper picture of another size may share the depth memory for a moment (cockpit view: 2048x1023 between the driver and the interior): the scene's
        // depth must survive that, or the interior covers the driver's hands and everything outside loses its distance. Unused ones go after a few pictures.
        if (s.used && s.depth && s.off == off) { if (s.w == w && s.h == h && surf_vs(s) == vs) { s.hs = hs; s.drawn = g_frame; return &s; } if (g_frame - s.drawn > 3) surf_free(s); }
        if (!s.used && !slot) slot = &s;
    }
    if (!slot) return NULL;
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R24G8_TYPELESS; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    Surf n; memset(&n, 0, sizeof n); n.used = n.depth = true; n.off = off; n.w = w; n.h = h; n.vs = vs; n.hs = hs;
    if (FAILED(dev->CreateTexture2D(&d, NULL, &n.t))) return NULL;
    D3D11_DEPTH_STENCIL_VIEW_DESC vd; memset(&vd, 0, sizeof vd); vd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    dev->CreateDepthStencilView(n.t, &vd, &n.dsv);
    D3D11_SHADER_RESOURCE_VIEW_DESC rd; memset(&rd, 0, sizeof rd); rd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; rd.Texture2D.MipLevels = 1;
    rd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; dev->CreateShaderResourceView(n.t, &rd, &n.zsrv);
    rd.Format = DXGI_FORMAT_X24_TYPELESS_G8_UINT; dev->CreateShaderResourceView(n.t, &rd, &n.ssrv);
    n.drawn = g_frame; n.stamp = ++g_stamp;
    ctx->ClearDepthStencilView(n.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.f, 0);
    *slot = n; return slot;
}

// the game samples its Z24S8 buffers as ARGB8 (text is rendered into stencil, then composited): build that view on demand
static ID3D11VertexShader* g_clear_vs; static ID3D11PixelShader* g_alias_ps;
static const char* ALIAS_SRC =
"Texture2D<float> Z : register(t0); Texture2D<uint2> S : register(t1);\n"
"float4 main(float4 p : SV_Position) : SV_Target { int3 c = int3(p.xy, 0);\n"
"  uint z = (uint)(Z.Load(c) * 16777215.0 + 0.5); uint s = S.Load(c).g;\n"
"  return float4((z >> 8) & 255, z & 255, s, z >> 16) / 255.0; }\n";
static ID3D11ShaderResourceView* depth_alias(Surf& s) {
    if (!s.at) {
        D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
        d.Width = s.w; d.Height = s.h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &s.at))) return NULL;
        dev->CreateRenderTargetView(s.at, NULL, &s.artv); dev->CreateShaderResourceView(s.at, NULL, &s.asrv);
    }
    if (s.astamp != s.stamp) {
        s.astamp = s.stamp;
        ctx->ClearState();
        ctx->OMSetRenderTargets(1, &s.artv, NULL);
        D3D11_VIEWPORT vp = {0, 0, (float)s.w, (float)s.h, 0, 1}; ctx->RSSetViewports(1, &vp);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(g_clear_vs, NULL, 0); ctx->PSSetShader(g_alias_ps, NULL, 0);
        ID3D11ShaderResourceView* v[2] = {s.zsrv, s.ssrv}; ctx->PSSetShaderResources(0, 2, v);
        ctx->Draw(3, 0);
        ctx->ClearState();
    }
    return s.asrv;
}

// ---- textures decoded from guest memory
// per-4KB write generation, bumped for RSX-side inline uploads (glyphs are rewritten in the middle of a frame)
static uint32_t g_pagegen[1u << 20]; static uint32_t g_gen = 1;
extern "C" __declspec(dllexport) void gpu_written(uint32_t ea) { g_pagegen[ea >> 12] = __atomic_add_fetch(&g_gen, 1, __ATOMIC_RELAXED); }
static bool touched(uint32_t ea, uint32_t bytes, uint32_t since) {
    if (since == g_gen) return false;
    for (uint32_t p = ea >> 12, e = (ea + bytes - 1) >> 12; p <= e; p++) if (g_pagegen[p] > since) return true;
    return false;
}
static void mark_written(uint32_t ea, uint32_t bytes) { uint32_t g = __atomic_add_fetch(&g_gen, 1, __ATOMIC_RELAXED); for (uint32_t p = ea >> 12, e = (ea + bytes - 1) >> 12; p <= e; p++) g_pagegen[p] = g; }
struct Tex { uint32_t ea, fmt, w, h, pitch, bytes, checked, gen, up, decoded;   // up: bytes of the enlarged copy (texup.inc), 0 = original size; decoded: frame of the last decode
    uint64_t hash; ID3D11Texture2D* t; ID3D11ShaderResourceView* srv; uint64_t hq[4]; uint32_t still; uint64_t tp; };   // tp: replacement asked for (texpack.inc); hq: hash of each quarter; still: frames without a change
static Tex g_tc[4096];
#include "texup.inc"
#include "padicons.inc"
static void tex_drop(Tex* e) { e->srv->Release(); e->t->Release(); e->srv = NULL; TU.bytes -= e->up; e->up = 0; }
static void rgb565(uint16_t c, int* o) { o[0] = ((c >> 11) & 31) * 255 / 31; o[1] = ((c >> 5) & 63) * 255 / 63; o[2] = (c & 31) * 255 / 31; }
static ID3D11ShaderResourceView* g_magenta; static ID3D11ShaderResourceView* g_black; static bool nofix(char c);
static ID3D11ShaderResourceView* solid(uint32_t rgba) {
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = d.Height = 1; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = {&rgba, 4, 0}; ID3D11Texture2D* t; ID3D11ShaderResourceView* v;
    dev->CreateTexture2D(&d, &sd, &t); dev->CreateShaderResourceView(t, NULL, &v); t->Release(); return v;
}
// read back only guest rows [y0, y1) of a linear surface: the surface stays dirty (the other rows are still GPU-only)
// The game reads the same few rows (its auto-exposure block) back every frame. Waiting for them made the CPU wait until the GPU had drawn the whole
// scene (1-5 ms per frame, enough to miss the 60 Hz tick with a full grid of cars), so a block that was also read in the last frames is answered with
// the previous frame's copy: exposure reacts one frame later. First read, offline replay: exact, as before. GT5P_NOFIX=x: always wait.
static struct RowRing { uint32_t off, y0, y1, w, h; uint64_t frame; ID3D11Texture2D* t[2]; uint32_t k; } g_rows[4];
static uint64_t g_rowwait;   // time spent waiting for the graphics card here: how far it is behind (vram.inc)
static void surf_readback_rows(Surf& s, uint32_t y0, uint32_t y1) {
    Timer tm(g_prof.readback); g_prof.readbacks++;
    float vs = surf_vs(s); const uint32_t r0 = (uint32_t)(y0 * vs), r1 = (uint32_t)ceilf(y1 * vs - 0.01f), rh = (r1 < s.h ? r1 : s.h) - r0; D3D11_BOX bx = {0, r0, 0, s.w, r0 + rh, 1}; ID3D11Texture2D* from = NULL; uint32_t row0 = 0; D3D11_MAPPED_SUBRESOURCE m;
    if (y1 - y0 <= 16 && !nofix('x')) {
        RowRing* r = NULL; for (auto& q : g_rows) if (q.t[0] && q.off == s.off && q.y0 == y0 && q.y1 == y1 && q.w == s.w && q.h == rh) r = &q;
        bool recent = r && r->frame + 3 >= g_frame && r->frame != g_frame;
        if (!r) {
            r = &g_rows[0]; for (auto& q : g_rows) if (q.frame < r->frame) r = &q;
            for (auto& t : r->t) if (t) { t->Release(); t = NULL; }
            D3D11_TEXTURE2D_DESC d; s.t->GetDesc(&d); d.Height = rh; d.MipLevels = 1; d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(dev->CreateTexture2D(&d, NULL, &r->t[0])) || FAILED(dev->CreateTexture2D(&d, NULL, &r->t[1]))) { for (auto& t : r->t) if (t) { t->Release(); t = NULL; } r = NULL; }
            else { r->off = s.off; r->y0 = y0; r->y1 = y1; r->w = s.w; r->h = d.Height; r->k = 0; }
        }
        if (r) {
            r->k ^= 1; ctx->CopySubresourceRegion(r->t[r->k], 0, 0, 0, 0, s.t, 0, &bx); r->frame = g_frame; if (recent) ctx->Flush();
            from = r->t[recent ? r->k ^ 1 : r->k];
        }
    }
    if (!from) { if (!surf_stage(s)) return; ctx->CopySubresourceRegion(s.stage, 0, 0, r0, 0, s.t, 0, &bx); s.pending = false; from = s.stage; row0 = r0; }
    { Timer tw(g_rowwait); if (FAILED(ctx->Map(from, 0, D3D11_MAP_READ, 0, &m))) return; }
    float hs = surf_hs(s); uint32_t w = surf_wi(s), bpp = surf_bpp(s); if (w * bpp > s.pitch) w = s.pitch / bpp;
    uint8_t* base = g_mem + RSX_LOCAL + s.off;
    for (uint32_t y = y0; y < y1; y++) {
        const uint8_t* src = (const uint8_t*)m.pData + (size_t)((uint32_t)(y * vs) - r0 + row0) * m.RowPitch;
        if (bpp == 4) { uint32_t* d = (uint32_t*)(base + (size_t)y * s.pitch); const uint32_t* q = (const uint32_t*)src; for (uint32_t x = 0; x < w; x++) { uint32_t c = q[(uint32_t)(x * hs)]; d[x] = (c << 8) | (c >> 24); } }
        else for (uint32_t x = 0; x < w; x++) { uint8_t* d = base + y * s.pitch + x * 2; const uint8_t* q = src + (uint32_t)(x * hs) * 4;
            uint16_t v = (uint16_t)((((q[0] * 31 + 127) / 255) << 11) | (((q[1] * 63 + 127) / 255) << 5) | ((q[2] * 31 + 127) / 255)); d[0] = v >> 8; d[1] = (uint8_t)v; }
    }
    ctx->Unmap(from, 0);
    s.memhash = surf_hash(s); mark_written(RSX_LOCAL + s.off + y0 * s.pitch, (y1 - y0) * s.pitch);
}
// Small pictures the game copies every frame (the cars' reflection map, shrunk into its smaller versions): waiting for them stopped the RSX thread until both the
// renderer and the graphics card had caught up, 6.4 of 22 ms at a race start. When the same copy comes every frame, the memory gets the picture of the
// previous frame instead (g_sync_late, only set for queued syncs). GT5P_NOFIX=y: always wait.
static bool g_sync_late;
static bool surf_late_ok(const Surf& s) { return surf_bytes(s) <= (1u << 20) && !nofix('y'); }
static void surf_readback_late(Surf& s) {
    if (s.pending && !surf_stale(s)) {
        D3D11_MAPPED_SUBRESOURCE m; if (ctx->Map(s.stage, 0, D3D11_MAP_READ, s.misses >= 4 ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m) != S_OK) { s.misses++; s.dirty = false; return; }
        Timer tm(g_prof.readback); g_prof.readbacks++;
        surf_write(s, m); s.pending = false; s.misses = 0; s.memhash = surf_hash(s); mark_written(RSX_LOCAL + s.off, surf_bytes(s));
    }
    if (!surf_stage(s)) { surf_readback(s); return; }
    ctx->CopyResource(s.stage, s.t); s.pending = true; s.dirty = false;   // clean: textures come from guest memory, which holds the smaller versions as well
}
// would r_sync only touch a few rows of a surface, or nothing? (such a sync may be queued, see mt.inc)
static bool sync_light(uint32_t ea, uint32_t bytes) {
    for (auto& s : g_surf) if (s.used && s.dirty && !s.depth && RSX_LOCAL + s.off < ea + bytes && RSX_LOCAL + s.off + surf_bytes(s) > ea) {
        if (surf_late_ok(s)) continue;
        uint32_t lo = ea > RSX_LOCAL + s.off ? ea - (RSX_LOCAL + s.off) : 0, hi = ea + bytes - (RSX_LOCAL + s.off), y0 = s.pitch ? lo / s.pitch : 0, y1 = s.pitch ? (hi + s.pitch - 1) / s.pitch : 0;
        if (surf_swz(s) || s.pending || !s.pitch || y1 <= y0 || y1 - y0 > 16 || (y1 - y0) * 4 >= surf_hi(s)) return false;
    }
    return true;
}
static void r_sync(uint32_t ea, uint32_t bytes) {
    for (auto& s : g_surf) if (s.used && s.dirty && !s.depth && RSX_LOCAL + s.off < ea + bytes && RSX_LOCAL + s.off + surf_bytes(s) > ea) {
        if (surf_stale(s)) continue;
        if (g_sync_late && surf_late_ok(s)) { surf_readback_late(s); continue; }
        // small reads from a big target (the 16x8 auto-exposure block of the 2048x2156 scene buffer) only need their rows
        uint32_t lo = ea > RSX_LOCAL + s.off ? ea - (RSX_LOCAL + s.off) : 0, hi = ea + bytes - (RSX_LOCAL + s.off), y0 = lo / s.pitch, y1 = (hi + s.pitch - 1) / s.pitch, hg = surf_hi(s);
        if (y1 > hg) y1 = hg;
        if (!surf_swz(s) && !s.pending && s.pitch && y1 > y0 && (y1 - y0) * 4 < hg) surf_readback_rows(s, y0, y1); else surf_readback(s);
    }
}
// bytes per texel of every non-compressed RSX format (ft = format & 0x1F); all decode to RGBA8 below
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
#include "texdec.inc"
#include "texpack.inc"
static Tex* g_mt;   // entry behind the last mem_texture result (NULL = placeholder)
static ID3D11ShaderResourceView* mem_texture(int u, uint32_t ea, uint32_t fmt, uint32_t w, uint32_t h) {
    Timer tm(g_prof.tex); g_mt = NULL;
    uint32_t f = (fmt >> 8) & 0xFF, ft = f & 0x1F; bool lin = f & 0x20;
    uint32_t bpp = BPP[ft], pitch = 0, bytes;
    { static const char* of = getenv("GT5P_OLDFMT"); if (of && !(ft == 1 || ft == 4 || ft == 5 || (ft >= 6 && ft <= 8))) return g_magenta; }   // debug: pre-(aa) format set
    if (bpp) { pitch = lin ? (g_reg[0x1840 / 4 + u] & 0xFFFFF) : w * bpp; if (!pitch) pitch = w * bpp; bytes = pitch * h; }
    else if (ft >= 6 && ft <= 8) bytes = ((w + 3) / 4) * ((h + 3) / 4) * (ft == 6 ? 8 : 16);
    else { static uint32_t seen[8]; static int ns; bool kn = false; for (int i = 0; i < ns; i++) kn |= seen[i] == f;
           if (!kn && ns < 8) { seen[ns++] = f; logf_("[TEXFMT] unsupported texture format %02x (%ux%u) at %08x -> magenta\n", f, w, h, ea); }
           return g_magenta; }
    for (auto& s : g_surf) if (s.used && s.dirty && !s.depth && RSX_LOCAL + s.off < ea + bytes && RSX_LOCAL + s.off + surf_bytes(s) > ea) surf_readback(s);
    uint32_t key = (ea * 2654435761u ^ f * 40503u ^ w * 97 ^ h * 131) >> 20;
    Tex* e = NULL;
    for (uint32_t i = 0; i < 16; i++) { Tex& c = g_tc[(key + i) & 4095];
        if (c.srv && c.ea == ea && c.fmt == f && c.w == w && c.h == h && c.pitch == pitch) { e = &c; break; }
        if (!c.srv && !e) { e = &c; } }
    if (!e) { e = &g_tc[key & 4095]; tex_drop(e); e->decoded = 0; }
    if (e->srv && !(e->ea == ea && e->fmt == f && e->w == w && e->h == h && e->pitch == pitch)) { tex_drop(e); e->decoded = 0; }
    g_mt = e;
    if (e->srv && g_iconent[e - g_tc] && g_iconent[e - g_tc] != g_padgen) { e->hash = 0; e->checked = 0; e->still = 0; }   // controller changed: draw the prompt again
    bool wr = touched(ea, bytes, e->gen); e->gen = g_gen;
    if (e->srv && e->checked == g_frame && !wr) return e->srv;
    // CPU and SPU writes are not tracked, so every texture in use is hashed each frame. One that has not changed for a second only gets one quarter
    // checked per frame: a rewrite shows in any quarter at once, a small partial edit within 4 frames.
    uint32_t q4 = (bytes / 4) & ~63u; uint64_t hq[4];
    if (e->srv && !wr && e->still > 60 && q4 >= 4096) {
        uint32_t k = (g_frame + (key >> 1)) & 3; if (hash_mem(g_mem + ea + q4 * k, k == 3 ? bytes - 3 * q4 : q4, 8) == e->hq[k]) { e->checked = g_frame; return e->srv; }
    }
    uint64_t hs = 0; for (uint32_t k = 0; k < 4; k++) { hq[k] = k < 3 && !q4 ? 0 : hash_mem(g_mem + ea + q4 * k, k == 3 ? bytes - 3 * q4 : q4, 8); hs = (hs ^ hq[k]) * 0x9E3779B97F4A7C15ull; hs ^= hs >> 29; }
    if (e->srv && e->hash == hs) { e->checked = g_frame; e->still++; return e->srv; }
    memcpy(e->hq, hq, sizeof hq); e->still = 0;
    g_prof.decodes++;
    { static const char* dl = getenv("GT5P_DECLOG"); static unsigned n0 = dl ? (unsigned)atoi(dl) : 0, nd; if (dl && g_frame >= n0 && nd++ < 400) logf_("[DEC] ea %08x f %02x %ux%u pitch %u bytes %u unit %d\n", ea, f, w, h, pitch, bytes, u); }
    { static const char* want = getenv("GT5P_TEXDUMP"); if (want && strtoul(want, NULL, 16) == ea) { char fn[64]; snprintf(fn, sizeof fn, "tex_%08x_%02x_%ux%u_p%u.bin", ea, f, w, h, pitch);
        HANDLE g = CreateFileA(fn, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); if (g != INVALID_HANDLE_VALUE) { DWORD wr; WriteFile(g, g_mem + ea, bytes, &wr, NULL); CloseHandle(g); } } }
    static uint8_t* buf; if (!buf) buf = (uint8_t*)VirtualAlloc(NULL, 4096u * 4096 * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    const uint8_t* base = g_mem + ea;
    if (ft >= 6 && ft <= 8) decode_dxt(base, w, h, ft == 6 ? 1 : ft == 7 ? 3 : 5, buf);
    else decode_plain(base, w, h, ft, bpp, pitch, lin, buf);
    padicons_apply((int)(e - g_tc), base, bytes, w, h, f, buf);
    // swizzled and DXT textures are material textures: give them a mip chain so anisotropic filtering has something to use
    bool mips = ((ft >= 6 && ft <= 8) || !lin) && w >= 16 && h >= 16;
    if (TP.exp[0] && mips && !g_noup && w >= 32 && h >= 32) tp_export(hs, w, h, f, u, buf);
    bool fresh = !e->decoded || g_frame - e->decoded > 120; e->decoded = g_frame;   // not one the game rewrites all the time
    if (e->srv && (e->up || (mips && fresh && texup_want(w, h)))) tex_drop(e);
    e->fmt = f; e->w = w; e->h = h; bool rep = mips && fresh && !g_iconent[e - g_tc] && tp_ask(e, hs); if (!rep) e->tp = 0;
    if (!e->srv && !rep && mips && fresh && texup_want(w, h) && texup_make(buf, w, h, &e->t, &e->srv)) {
        e->up = w * h * 4 / 3 * 16; TU.bytes += e->up; e->ea = ea; e->fmt = f; e->w = w; e->h = h; e->pitch = pitch;
    }
    else if (e->srv) { ctx->UpdateSubresource(e->t, 0, NULL, buf, w * 4, 0); if (mips) ctx->GenerateMips(e->srv); }
    else if (mips) {
        D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
        d.Width = w; d.Height = h; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &e->t))) return g_magenta;
        dev->CreateShaderResourceView(e->t, NULL, &e->srv);
        ctx->UpdateSubresource(e->t, 0, NULL, buf, w * 4, 0); ctx->GenerateMips(e->srv);
        e->ea = ea; e->fmt = f; e->w = w; e->h = h; e->pitch = pitch;
    } else {
        D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
        d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = {buf, w * 4, 0};
        if (FAILED(dev->CreateTexture2D(&d, &sd, &e->t))) return g_magenta;
        dev->CreateShaderResourceView(e->t, NULL, &e->srv);
        e->ea = ea; e->fmt = f; e->w = w; e->h = h; e->pitch = pitch;
    }
    e->hash = hs; e->checked = g_frame; e->bytes = bytes;
    return e->srv;
}

// ---- HLSL compilation, cached on disk (next to the exe) so later runs don't stall on new shaders
// Uncached shaders compile on worker threads while the game runs (--replay/--capture stay synchronous): the draw that
// needs one is skipped for a frame or two instead of stalling the whole game ~85 ms per new shader.
#include "shpack.inc"
struct CJob { char* src; size_t n; char target[8]; uint64_t h; void* volatile* slot; ID3DBlob* code; bool stand; };   // code: already compiled (from the pack), only the driver has to take it
static CJob g_soft[1024]; static volatile long g_sh, g_st; static HANDLE g_ssem;   // soft shadow programs: nobody waits for them (their hard-edged form is drawn meanwhile), and they are built only while no sunlit scene is on the screen (menus, loading). In a race even one idle-priority thread cost 5-8 fps, four normal ones 14 (Daytona 59 -> 46)
static volatile ULONGLONG g_sun_ms;   // when a draw last read the sun's shadow map
static CJob g_jobs[2048]; static volatile long g_jh, g_jt; static CRITICAL_SECTION g_jcs; static HANDLE g_jsem;
static DWORD WINAPI compile_worker(void* soft) {
    for (;;) {
        WaitForSingleObject(soft ? g_ssem : g_jsem, INFINITE); if (soft) while (GetTickCount64() - g_sun_ms < 1500) Sleep(100);
        EnterCriticalSection(&g_jcs); CJob j = soft ? g_soft[g_sh++ & 1023] : g_jobs[g_jh++ & 2047]; LeaveCriticalSection(&g_jcs);
        ID3DBlob *code = NULL, *err = NULL; void* sh = NULL;
        code = j.code;
        if (code || SUCCEEDED(D3DCompile(j.src, j.n, NULL, NULL, NULL, "main", j.target, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &err))) {
            if (!j.code) sp_put(j.h, j.target[0], code->GetBufferPointer(), (uint32_t)code->GetBufferSize());
            if (const char* q = getenv("GT5P_SLOWDRV")) Sleep(atoi(q));   // test: a driver that has never seen the shader (milliseconds per shader)
            if (j.target[0] == 'p') dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, (ID3D11PixelShader**)&sh);
            else dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, (ID3D11VertexShader**)&sh);
            code->Release();
        } else logf_("[GPU] shader compile failed: %.1500s\n", err ? (char*)err->GetBufferPointer() : "?");
        if (err) err->Release();
        if (sh && !j.stand) InterlockedExchangePointer((void* volatile*)j.slot, sh); else if (sh && InterlockedCompareExchangePointer((void* volatile*)j.slot, sh, NULL)) ((IUnknown*)sh)->Release();   // a stand-in never replaces the real one
        free(j.src);
    }
    return 0;
}
// Shaders of the pack are given to the driver ahead of time, by two threads of low priority from the start of the game. Before, each one was created when a draw first asked for it: 90-200 of
// them in the first seconds of a race cost the drawing thread 50-140 ms, which were the dips to 45-50 fps there. --shaderwarm=0 = as before.
static std::unordered_map<uint64_t, void*>* g_warm; static std::vector<uint64_t>* g_warmq; static volatile LONG g_warmi, g_warmhit, g_warmleft;
static DWORD WINAPI warm_worker(void*) {
    for (;;) {
        LONG i = InterlockedIncrement(&g_warmi) - 1; if (i >= (LONG)g_warmq->size()) break;
        uint64_t k = (*g_warmq)[g_warmq->size() - 1 - i]; const uint8_t* d; uint32_t n; { EnterCriticalSection(&SP.cs); auto it = SP.map->find(k); d = it->second.first; n = it->second.second; LeaveCriticalSection(&SP.cs); }
        // the kind is not stored in the map: the program type is the high half of the first token of the SHEX/SHDR chunk (0 = pixel, 1 = vertex)
        int type = -1; if (n > 36 && !memcmp(d, "DXBC", 4)) { uint32_t c; memcpy(&c, d + 28, 4); for (uint32_t j = 0; j < c && 36 + j * 4 <= n; j++) { uint32_t o; memcpy(&o, d + 32 + j * 4, 4); if (o + 12 <= n && (!memcmp(d + o, "SHEX", 4) || !memcmp(d + o, "SHDR", 4))) { uint32_t v; memcpy(&v, d + o + 8, 4); type = v >> 16; } } }
        void* sh = NULL; if (type == 0) dev->CreatePixelShader(d, n, NULL, (ID3D11PixelShader**)&sh); else if (type == 1) dev->CreateVertexShader(d, n, NULL, (ID3D11VertexShader**)&sh);
        if (sh) { EnterCriticalSection(&SP.cs); (*g_warm)[k] = sh; LeaveCriticalSection(&SP.cs); }
    }
    if (InterlockedDecrement(&g_warmleft) == 0) logf_("[GPU] %u shaders ready ahead of time\n", (unsigned)g_warm->size());
    return 0;
}
static bool warm_take(uint64_t h, char kind, void* volatile* slot) {
    if (!g_warm) return false; void* sh = NULL; EnterCriticalSection(&SP.cs); auto it = g_warm->find(sp_key(h, kind)); if (it != g_warm->end()) sh = it->second; LeaveCriticalSection(&SP.cs);
    if (!sh) return false; ((IUnknown*)sh)->AddRef(); InterlockedExchangePointer((void* volatile*)slot, sh); return true;
}
static void warm_start() {
    if (g_warm || strstr(opts(), "--shaderwarm=0")) return; sp_open(); if (!SP.map || SP.map->empty()) return;
    g_warm = new std::unordered_map<uint64_t, void*>(); g_warmq = new std::vector<uint64_t>(); { std::vector<std::pair<const uint8_t*, uint64_t>> v; for (auto& e : *SP.map) if (e.second.second) v.push_back({e.second.first, e.first}); std::sort(v.begin(), v.end()); for (auto& e : v) g_warmq->push_back(e.second); }   // in file order, taken from the end: newest first
    g_warmleft = 2; for (int i = 0; i < 2; i++) { HANDLE t = CreateThread(NULL, 0, warm_worker, NULL, CREATE_SUSPENDED, NULL); if (!t) { InterlockedDecrement(&g_warmleft); continue; } SetThreadPriority(t, THREAD_PRIORITY_LOWEST); ResumeThread(t); CloseHandle(t); }
}
static void r_async(int on) {
    if (on && !g_jsem) { InitializeCriticalSection(&g_jcs); g_jsem = CreateSemaphoreA(NULL, 0, 1 << 20, NULL);
        SYSTEM_INFO si; GetSystemInfo(&si); for (int i = 0; i < (si.dwNumberOfProcessors >= 8 ? 4 : 2); i++) { HANDLE t = CreateThread(NULL, 0, compile_worker, NULL, 0, NULL); if (t) CloseHandle(t); } }   // normal priority: below-normal starved behind spinning game threads on 4 cores (black picture)
    if (on && !g_ssem) { g_ssem = CreateSemaphoreA(NULL, 0, 1 << 20, NULL); for (int i = 0; i < 4; i++) { HANDLE t = CreateThread(NULL, 0, compile_worker, (void*)1, CREATE_SUSPENDED, NULL); if (t) { SetThreadPriority(t, THREAD_PRIORITY_LOWEST); ResumeThread(t); CloseHandle(t); } } }
    g_async = on != 0; if (on) warm_start();
}
static bool job_put(const char* src, size_t n, const char* target, uint64_t h, void* volatile* slot, ID3DBlob* code, bool stand = false) {   // pixel shaders come from the renderer thread, vertex shaders from the RSX thread
    EnterCriticalSection(&g_jcs); bool ok = g_jt - g_jh < 2000;
    if (ok) { CJob& j = g_jobs[g_jt & 2047]; j.src = NULL; if (!code) { j.src = (char*)malloc(n); memcpy(j.src, src, n); } j.n = n; strcpy(j.target, target); j.h = h; j.slot = slot; j.code = code; j.stand = stand; g_jt++; }
    LeaveCriticalSection(&g_jcs); if (ok) ReleaseSemaphore(g_jsem, 1, NULL); return ok;
}
// A shader from the pack still has to be translated by the graphics driver: well under 1 ms when the driver has it in its own cache, up to 2 s when not (a race start on Suzuka stood
// still for 4-7 s). So the workers do it, and the drawing thread waits for a moment only: at most 4 ms per shader and 8 ms per 16 ms. Later than that = the draw is left out until it is ready.
static void job_wait(void* volatile* slot, char kind) {
    static LARGE_INTEGER fq; if (!fq.QuadPart) QueryPerformanceFrequency(&fq); static LONGLONG w0[2], used[2]; int k = kind == 'p'; LARGE_INTEGER a, b; QueryPerformanceCounter(&a); LONGLONG ms = fq.QuadPart / 1000;
    if (a.QuadPart - w0[k] > 16 * ms) { w0[k] = a.QuadPart; used[k] = 0; }
    LONGLONG lim = 8 * ms - used[k]; if (lim > 4 * ms) lim = 4 * ms; b = a;
    while (!*slot && b.QuadPart - a.QuadPart < lim) { SwitchToThread(); QueryPerformanceCounter(&b); }
    used[k] += b.QuadPart - a.QuadPart;
}
// A program that reads the shadow map, built for the first time with the soft shadow: until it is ready (up to seconds) its old form with the hard edge stands in, if the pack has that one.
// Without this whole roads and cars were missing at the first race. The old form = the same text without SOFT_SRC and with txc for txs.
static bool soft_standin(const char* src, size_t n, size_t k0, uint64_t h0, const char* target, void* volatile* slot) {
    static const char A[] = "#define SEARCH ", E[] = "//endsoft\n", X[] = "remap[3][1], IN.pos.xy)"; const char *e = src + n, *a = std::search(src, e, A, A + sizeof A - 1), *b = std::search(a, e, E, E + sizeof E - 1); if (b == e) return false; b += sizeof E - 1;
    std::string o(src + k0, a); o.append(b, e); for (size_t p = 0; (p = o.find("txs(13, ", p)) != std::string::npos; p += 3) o[p + 2] = 'c'; for (size_t p = 0; (p = o.find(X, p)) != std::string::npos; ) o.replace(p, sizeof X - 1, "remap[3][1])");
    uint64_t h = 1469598103934665603ull; for (char c : o) h = (h ^ (uint8_t)c) * 1099511628211ull; static int got, no;
    if (warm_take(h, target[0], slot)) got++; else if (ID3DBlob* c = sp_get(h, target[0])) { got++; if (job_put(NULL, 0, target, h, slot, c, true)) job_wait(slot, target[0]); else c->Release(); } else { no++; if (!job_put(o.data(), o.size(), target, h, slot, NULL, true)) return false; }   // never seen: build the short old form first
    EnterCriticalSection(&g_jcs); bool ok = g_st - g_sh < 1000; if (ok) { CJob& j = g_soft[g_st++ & 1023]; j.src = (char*)malloc(n); memcpy(j.src, src, n); j.n = n; strcpy(j.target, target); j.h = h0; j.slot = slot; j.code = NULL; j.stand = false; } LeaveCriticalSection(&g_jcs); if (ok) ReleaseSemaphore(g_ssem, 1, NULL);
    static int nl; if (nl++ < 400 && nl % 20 == 1) logf_("[GPU] soft shadow programs being built: %d with their old form meanwhile, %d without\n", got, no);
    return true;
}
static bool g_nowait;   // set while programs are ordered that something else can stand in for (damage.inc): never wait for them, 20 waits in one picture were a freeze of a second
static ID3DBlob* compile(const char* src, size_t n, const char* target, void* volatile* slot = NULL) {
    static char dir[MAX_PATH]; if (!dir[0]) { GetModuleFileNameA(NULL, dir, MAX_PATH - 32); char* q = strrchr(dir, '\\'); strcpy(q ? q + 1 : dir, "shadercache"); if (getenv("GT5P_HLSL")) CreateDirectoryA(dir, NULL); }
    // key: the source minus its first "// fp <offset>" line. The game loads the same program at a different offset each run,
    // so hashing that line made every run miss the cache and recompile hundreds of shaders mid-race (2-3 s stalls).
    size_t k0 = 0; if (n > 2 && src[0] == '/' && src[1] == '/') while (k0 < n && src[k0] != '\n') k0++;
    uint64_t h = 1469598103934665603ull; for (size_t i = k0; i < n; i++) h = (h ^ (uint8_t)src[i]) * 1099511628211ull;
    if (getenv("GT5P_HLSL")) {   // debug: dump every shader source in first-use order -> shadercache/src/NNNN_hash.target.hlsl
        static int seq; char sp[MAX_PATH]; snprintf(sp, sizeof sp, "%s\\src", dir); CreateDirectoryA(sp, NULL);
        snprintf(sp, sizeof sp, "%s\\src\\%04d_%016llx.%s.hlsl", dir, seq++, (unsigned long long)h, target);
        HANDLE g = CreateFileA(sp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); if (g != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(g, src, (DWORD)n, &w, NULL); CloseHandle(g); }
    }
    sp_open(); if (slot && g_async && warm_take(h, target[0], slot)) return NULL;
    ID3DBlob* code = sp_get(h, target[0]);
    if (code) { if (!slot || !g_async || !job_put(NULL, 0, target, h, slot, code)) return code; if (!g_nowait) job_wait(slot, target[0]); return NULL; }   // NULL: the worker fills the slot
    if (slot && g_async && !g_nowait && target[0] == 'p' && soft_standin(src, n, k0, h, target, slot)) return NULL;
    if (slot && g_async && job_put(src, n, target, h, slot, NULL)) return NULL;
    ID3DBlob* err = NULL;
    HRESULT hr = D3DCompile(src, n, NULL, NULL, NULL, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &err);
    if (FAILED(hr)) { logf_("[GPU] shader compile failed: %.1500s\n", err ? (char*)err->GetBufferPointer() : "?"); if (err) err->Release(); return NULL; }
    if (err) err->Release();
    sp_put(h, target[0], code->GetBufferPointer(), (uint32_t)code->GetBufferSize());
    return code;
}

// ---- cube maps. A cube is six 2D faces (+x -x +y -y +z -z), each followed by its mip chain and aligned to 128 bytes. The car's
// environment probe is rendered by the game every frame (local 0x03B80000, 256x256 linear), the others come from the disc.
struct Cube { uint32_t off, fmt, w, k, stride; uint64_t st[6]; ID3D11Texture2D* t; ID3D11ShaderResourceView* srv; uint64_t used; };
static Cube g_cubes[64];
static uint32_t levels_of(uint32_t w) { uint32_t n = 1; while (w >>= 1) n++; return n; }
static ID3D11ShaderResourceView* cube_texture(int u, uint32_t toff, uint32_t fmt, uint32_t w, const Surf* rt) {
    uint32_t f = (fmt >> 8) & 0xFF, ft = f & 0x1F, mips = (fmt >> 16) & 15, pitch = g_reg[0x1840 / 4 + u] & 0xFFFFF, stride = 0; bool dxt = ft >= 6 && ft <= 8, lin = f & 0x20;
    if (!dxt && !BPP[ft]) return NULL;
    if (!pitch) pitch = w * BPP[ft]; if (!mips) mips = 1;
    for (uint32_t m = 0; m < mips && (w >> m); m++) { uint32_t q = w >> m, b = (q + 3) / 4; stride += dxt ? b * b * (ft == 6 ? 8 : 16) : lin ? pitch * q : q * q * BPP[ft]; }
    stride = (stride + 127) & ~127u;
    Cube *c = NULL, *old = &g_cubes[0];
    for (auto& e : g_cubes) { if (e.srv && e.off == toff && e.fmt == fmt && e.w == w) { c = &e; break; } if (e.used < old->used) old = &e; }
    if (!c) {
        c = old; if (c->srv) c->srv->Release(); if (c->t) c->t->Release(); memset(c, 0, sizeof *c);
        D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
        d.Width = d.Height = w; d.ArraySize = 6; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        d.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_GENERATE_MIPS;
        D3D11_SHADER_RESOURCE_VIEW_DESC v; memset(&v, 0, sizeof v); v.Format = d.Format; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE; v.TextureCube.MipLevels = (UINT)-1;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &c->t)) || FAILED(dev->CreateShaderResourceView(c->t, &v, &c->srv))) { if (c->t) c->t->Release(); memset(c, 0, sizeof *c); return NULL; }
        c->off = toff; c->fmt = fmt; c->w = w; c->k = 1;
        logf_("[CUBE] %08x fmt %08x %u face stride %x\n", toff, fmt, w, stride);
    }
    c->used = ++g_stamp; bool ch = false; c->stride = stride;
    { uint32_t k = 1; if ((fmt & 3) == 1 && w == 256) for (auto& q : g_surf) if (q.used && !q.depth && &q != rt && q.off >= toff && q.off < toff + 6 * stride && (q.off - toff) % stride == 0 && surf_valid(q)) k = std::max(k, (uint32_t)surf_hs(q));
      if (k != c->k) {   // the faces are drawn at another size now: same cube, new texture
        D3D11_TEXTURE2D_DESC d; c->t->GetDesc(&d); d.Width = d.Height = w * k; d.MipLevels = 0; D3D11_SHADER_RESOURCE_VIEW_DESC v; memset(&v, 0, sizeof v); v.Format = d.Format; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE; v.TextureCube.MipLevels = (UINT)-1;
        ID3D11Texture2D* t = NULL; ID3D11ShaderResourceView* sv = NULL; if (SUCCEEDED(dev->CreateTexture2D(&d, NULL, &t)) && SUCCEEDED(dev->CreateShaderResourceView(t, &v, &sv))) { c->t->Release(); c->srv->Release(); c->t = t; c->srv = sv; c->k = k; memset(c->st, 0, sizeof c->st); logf_("[CUBE] %08x drawn at %u\n", toff, w * k); } else if (t) t->Release(); } }
    for (uint32_t i = 0; i < 6; i++) {
        uint32_t fo = toff + i * stride; Surf* s = NULL; D3D11_BOX bx = {0, 0, 0, w * c->k, w * c->k, 1};
        if ((fmt & 3) == 1) for (auto& q : g_surf) if (q.used && !q.depth && q.off == fo) { s = &q; break; }
        if (s && (!surf_valid(*s) || s->w < w || surf_hg(*s) < w || surf_vs(*s) != surf_hs(*s))) s = NULL;
        if (s && surf_hs(*s) != c->k) continue;   // drawn before the size changed: wait for its next picture
        if (s && w > 1) {
            if (s == rt || c->st[i] == (s->stamp << 1 | 1)) continue;   // the face being drawn right now keeps its last picture until the next draw that samples the cube
            ctx->CopySubresourceRegion(c->t, i * levels_of(w * c->k), 0, 0, 0, s->t, 0, &bx);
            c->st[i] = s->stamp << 1 | 1; ch = true;
        } else {
            // Never read a live target back for a face: the game's 1x1 dummy cube sits at local 0 = display buffer 0, and a readback there
            // marks the display surface clean, so the async display copy stopped and Race Mode stayed black. Such a face stays as it is.
            bool live = false; if ((fmt & 3) == 1) for (auto& q : g_surf) live |= q.used && q.dirty && !q.depth && q.off < fo + stride && q.off + surf_bytes(q) > fo;
            if (live || c->k != 1) continue;
            uint32_t ea = to_ea((fmt & 3) == 1, fo); if (!ea) continue; g_noup = true; bool bad = mem_texture(u, ea, fmt, w, w) == g_magenta || !g_mt || g_mt->up; g_noup = false; if (bad) continue;
            uint64_t h = g_mt->hash << 1; if (c->st[i] == h) continue;
            ctx->CopySubresourceRegion(c->t, i * levels_of(w), 0, 0, 0, g_mt->t, 0, &bx);
            c->st[i] = h; ch = true;
        }
    }
    if (ch) ctx->GenerateMips(c->srv);
    return c->srv;
}
// ---- volume textures (spinning wheels: 8 slices of coverage, normal and colour). Compressed volumes are VTC: groups of up to 4 slices per 4x4 block.
struct Vol { uint32_t ea, fmt, w, h, d, checked, gen; uint64_t hash, used; ID3D11Texture3D* t; ID3D11ShaderResourceView* srv; };
static Vol g_vols[128];
static uint32_t swz3(uint32_t x, uint32_t y, uint32_t z, uint32_t w, uint32_t h, uint32_t d) {
    uint32_t o = 0, p = 0;
    for (uint32_t b = 1; b < w || b < h || b < d; b <<= 1) { if (b < w) { if (x & b) o |= 1u << p; p++; } if (b < h) { if (y & b) o |= 1u << p; p++; } if (b < d) { if (z & b) o |= 1u << p; p++; } }
    return o;
}
static ID3D11ShaderResourceView* volume_texture(uint32_t ea, uint32_t fmt, uint32_t w, uint32_t h, uint32_t d, uint32_t pitch) {
    uint32_t f = (fmt >> 8) & 0xFF, ft = f & 0x1F, bpp = BPP[ft], bw = (w + 3) / 4, bh = (h + 3) / 4, bs = ft == 6 ? 8 : 16; bool dxt = ft >= 6 && ft <= 8, lin = f & 0x20;
    if ((!dxt && !bpp) || w > 512 || h > 512 || d > 256) return NULL;
    if (!pitch) pitch = w * bpp; uint32_t bytes = dxt ? bw * bh * bs * d : (lin ? pitch : w * bpp) * h * d;
    Vol *v = NULL, *old = &g_vols[0];
    for (auto& e : g_vols) { if (e.srv && e.ea == ea && e.fmt == fmt && e.w == w && e.h == h && e.d == d) { v = &e; break; } if (e.used < old->used) old = &e; }
    if (v && v->checked == g_frame && !touched(ea, bytes, v->gen)) { v->used = ++g_stamp; return v->srv; }
    uint64_t hs = hash_mem(g_mem + ea, bytes, 8);
    if (v && v->hash == hs) { v->checked = g_frame; v->gen = g_gen; v->used = ++g_stamp; return v->srv; }
    if (!v) v = old; if (v->srv) v->srv->Release(); if (v->t) v->t->Release(); memset(v, 0, sizeof *v);
    std::vector<uint8_t> px((size_t)w * h * d * 4), bl(dxt ? (size_t)bw * bh * bs : 0); const uint8_t* base = g_mem + ea;
    for (uint32_t z = 0; z < d; z++) { uint8_t* o = px.data() + (size_t)z * w * h * 4;
        if (dxt) { uint32_t z0 = z & ~3u, grp = d - z0 < 4 ? d - z0 : 4;
            for (uint32_t b = 0; b < bw * bh; b++) memcpy(&bl[b * bs], base + (size_t)(z0 * bw * bh + b * grp + (z - z0)) * bs, bs);
            decode_dxt(bl.data(), w, h, ft == 6 ? 1 : ft == 7 ? 3 : 5, o);
        } else for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) decode_px(ft, base + (lin ? (size_t)(z * h + y) * pitch + x * bpp : (size_t)swz3(x, y, z, w, h, d) * bpp), o + (y * w + x) * 4); }
    D3D11_TEXTURE3D_DESC t; memset(&t, 0, sizeof t); t.Width = w; t.Height = h; t.Depth = d; t.MipLevels = 1; t.Format = DXGI_FORMAT_R8G8B8A8_UNORM; t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = {px.data(), w * 4, w * h * 4};
    if (FAILED(dev->CreateTexture3D(&t, &sd, &v->t)) || FAILED(dev->CreateShaderResourceView(v->t, NULL, &v->srv))) { if (v->t) v->t->Release(); memset(v, 0, sizeof *v); return NULL; }
    v->ea = ea; v->fmt = fmt; v->w = w; v->h = h; v->d = d; v->hash = hs; v->checked = g_frame; v->gen = g_gen; v->used = ++g_stamp;
    return v->srv;
}

// ---- fragment program -> HLSL
struct FPIns { uint32_t w[4]; float k[4]; uint32_t has_k; };
struct PSEntry { uint64_t key; ID3D11PixelShader* ps; uint32_t texmask; bool paint; short sun; ID3D11PixelShader* dps; bool dtry; };   // sun: instruction whose constant is the direction to the light
enum { PS_MAX = 16384, VS_MAX = 8192 };   // a full table means surfaces are not drawn (black roads in the fifth race of one game: about 400 new programs per track)
static PSEntry g_ps[PS_MAX]; static int g_nps;
static const char* PS_HEAD =
"cbuffer C : register(b0) { float4 K[512]; };\n"
"cbuffer S : register(b1) { uint4 remap[4]; float4 tscale[16]; uint afunc; float aref; uint out32; uint srgb; uint nodiff; uint3 pad3; };\n"
"float l2s(float x) { return x <= 0.0031308 ? x * 12.92 : 1.055 * pow(x, 1.0 / 2.4) - 0.055; }\n"
"Texture2D T[16] : register(t0); SamplerState SM[16] : register(s0); Texture2D<float> TZ[16] : register(t16); TextureCube TC[16] : register(t32); Texture3D TV[16] : register(t48);\n"
"struct I { float4 pos : SV_Position; float4 f1 : V0; float4 f2 : V1; float4 f3 : V2; float4 f4 : V3; float4 f5 : V4; float4 f6 : V5; float4 f7 : V6; float4 f8 : V7; float4 f9 : V8; float4 f10 : V9; float4 f11 : V10; float4 f12 : V11; float4 f13 : V12; };\n"
"float m0(float a, float b) { return (a == 0 || b == 0) ? 0 : a * b; }\n"
"float4 m04(float4 a, float4 b) { return float4(m0(a.x, b.x), m0(a.y, b.y), m0(a.z, b.z), m0(a.w, b.w)); }\n"
"float lg(float x) { return x <= 0 ? -126 : log2(x); }\n"
"float s2l(float x) { return x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4); }\n"
"float4 rmap(float4 c, uint rm) { float4 r = c;\n"   // rm: bits 0-15 remap, 16-19 gamma R,G,B,A (sRGB -> linear after the remap)
"  if ((rm & 0xFFFF) != 0xAAE4) { float i4[4] = {c.a, c.r, c.g, c.b}; float o[4];\n"
"    [unroll] for (uint i = 0; i < 4; i++) { uint m = (rm >> (8 + 2 * i)) & 3; o[i] = m == 0 ? 0 : m == 1 ? 1 : i4[(rm >> (2 * i)) & 3]; }\n"
"    r = float4(o[1], o[2], o[3], o[0]); }\n"
"  uint g = rm >> 16; if (g) { if (g & 1) r.r = s2l(r.r); if (g & 2) r.g = s2l(r.g); if (g & 4) r.b = s2l(r.b); if (g & 8) r.a = s2l(r.a); }\n"
"  return r; }\n"
// RSX depth-format textures (DEPTH24_D8, shadow maps) return (stored depth FUNC coordinate r), 1 = lit in GT5P's shaders; see zcmp (zfunc, address word bits 28-30),
// bilinearly filtered over the 4 compare results (hardware PCF) when the min filter is linear. ts.z = zfunc, ts.w = linear.
"float zcmp(uint f, float r, float z) { return f == 0 ? 0 : f == 1 ? (z < r) : f == 2 ? (z == r) : f == 3 ? (z <= r) : f == 4 ? (z > r) : f == 5 ? (z != r) : f == 6 ? (z >= r) : 1; }\n"
"float ztap(Texture2D<float> t, int2 p, int2 mx, uint f, float r) { if (any(p < 0) || any(p > mx)) return 1; return zcmp(f, r, t.Load(int3(p, 0))); }\n"
"float zsamp(Texture2D<float> t, float3 c, float4 ts) { float w, h; t.GetDimensions(w, h); int2 mx = int2(w - 1, h - 1); uint f = (uint)ts.z; float r = saturate(c.z); float2 st = c.xy * float2(w, h);\n"
"  if (ts.w < 0.5) return ztap(t, (int2)floor(st), mx, f, r);\n"
"  st -= 0.5; float2 fr = frac(st); int2 p = (int2)floor(st);\n"
"  float a = ztap(t, p, mx, f, r), b = ztap(t, p + int2(1, 0), mx, f, r), c2 = ztap(t, p + int2(0, 1), mx, f, r), d = ztap(t, p + int2(1, 1), mx, f, r);\n"
"  return lerp(lerp(a, b, fr.x), lerp(c2, d, fr.x), fr.y); }\n"
// pad3.x: shadow-map units, pad3.y: cube units (bits 0-15) and volume units (bits 16-31)
"float4 txc(uint u, Texture2D t, SamplerState sm, Texture2D<float> z, TextureCube tc, Texture3D tv, float3 c, float4 ts, uint rm) {\n"
"  float3 dx = ddx(c), dy = ddy(c); float2 uv = c.xy * ts.xy;\n"
"  [branch] if ((pad3.x >> u) & 1) return zsamp(z, float3(uv, c.z), ts).xxxx;\n"
"  [branch] if ((pad3.y >> u) & 1) return rmap(tc.SampleGrad(sm, c, dx, dy), rm);\n"
"  [branch] if ((pad3.y >> (16 + u)) & 1) return rmap(tv.SampleGrad(sm, c, dx, dy), rm);\n"
"  return rmap(t.SampleGrad(sm, uv, dx.xy * ts.xy, dy.xy * ts.xy), rm); }\n"
// _bx2 (opdest bit 21): expand unsigned components [0,1] -> [-1,1]; rm bits 20-23 = components it applies to
"float4 bx2(float4 v, uint rm) { float4 e = float4((rm >> 20) & 1, (rm >> 21) & 1, (rm >> 22) & 1, (rm >> 23) & 1); return v + e * (v - 1); }\n";
// GT5P_NOFIX=<letters> turns single renderer features off for A/B: e _bx2, s source saturation, c cube maps, v volumes, p polygon offset
static bool nofix(char c) { static const char* e = getenv("GT5P_NOFIX"); return e && strchr(e, c); }
// RSX depth-format textures (the shadow map) do a depth compare with 2x2 PCF. On by default; --shadowcmp=0 (ini shadowcmp=0) turns it off.
// The black guardrails it used to cause were negative light terms the shaders clamp with a source saturate modifier, not a bad projection.
static int g_shadowcmp = -1;
static bool shadowcmp_on();
#include "fogfix.inc"
static bool shadowcmp_on() { int& v = g_shadowcmp; if (v < 0) v = strstr(opts(), "--shadowcmp=0") || (strstr(opts(), "--noshadowcmp") && !strstr(opts(), "--shadowcmp")) ? 0 : 1; return v == 1; }
struct Str { char* p; size_t n, cap;
    void f(const char* fmt, ...) { va_list ap; va_start(ap, fmt); int k = vsnprintf(p + n, cap - n, fmt, ap); va_end(ap); if (k > 0) n += (size_t)k < cap - n ? (size_t)k : cap - n - 1; } };
// The game copies its 2x-MSAA scene to the screen with its own shader: pixel = lerp(tap(2 * floor(x)), tap(2 * floor(x) + 2), frac(x)), x = scene pixel
// 0..1280. That rounds every position to one of 1280 columns, so edges step 3 pixels at a time in a 3840 picture however wide the scene is rendered.
// When unit 0 is the enlarged scene (gpu_draw sets pad3.z bit 16) floor(x) becomes x, which puts the first tap at the exact place with frac 0 for the
// second one, and the tap is a tent filter as wide as an output pixel over all scene samples (at least one scene sample).
static const char* RESOLVE_SRC =
"float4 rsamp(float2 uv, uint rm) { float w, h; T[0].GetDimensions(w, h); float2 sz = float2(w, h), p = uv * sz - 0.5; float2 r = clamp(float2(length(float2(ddx(p.x), ddy(p.x))), length(float2(ddx(p.y), ddy(p.y)))), 1, 4);\n"
"  int2 a = (int2)ceil(p - r), b = (int2)floor(p + r); float4 s = 0; float ws = 0;\n"
"  [loop] for (int y = a.y; y <= b.y; y++) [loop] for (int x = a.x; x <= b.x; x++) { float2 k = saturate(1 - abs(float2(x, y) - p) / r); float q = k.x * k.y; s += q * T[0].Load(int3(clamp(int2(x, y), 0, int2(sz) - 1), 0)); ws += q; }\n"
"  return rmap(s / max(ws, 1e-5), rm); }\n";
static bool has_floor(const FPIns* prog, int np) { for (int pc = 0; pc < np; pc++) { if (((prog[pc].w[0] >> 24) & 0x3F) == 17) return true; if (prog[pc].w[0] & 1) break; } return false; }
enum { MENUCOPY_KEY = 0x9FF6B857 };   // plain picture x colour: also copies the 3D scene of the menus. A scene drawn at double size is shrunk up to four times on the way (depth blur of the pit garage), which skipped rows and made thin highlights dotted: read it with the same filter as the race scene
static uint32_t g_pskey;   // key of the program being built, as shown by "draws"
// Heat haze of the long-lens cameras (race start, replays): the game bends the finished scene with a 128x128 texture of raw noise. On a television that shimmered softly, at 4K it cuts every edge
// into steps and drags in what lies beyond the border. Here the noise is read with a smooth curve (cubic B-spline), centred on "no shift", and the scene is never read past its last pixel.
enum { HAZE_KEY = 0xB69B6EF8 };
static const char* HAZE_SRC = "float4 hznoise(Texture2D t, SamplerState sm, float2 uv) { float2 p = uv * 128 - 0.5, i = floor(p), f = p - i, g = 1 - f;\n"
"  float2 w0 = g * g * g / 6, w1 = 2.0 / 3 - 0.5 * f * f * (2 - f), w3 = f * f * f / 6, w2 = 1 - w0 - w1 - w3, a = w0 + w1, b = w2 + w3, x = (i - 0.5 + w1 / a) / 128, y = (i + 1.5 + w3 / b) / 128;\n"
"  float v = (t.SampleLevel(sm, x, 0).g * a.x + t.SampleLevel(sm, float2(y.x, x.y), 0).g * b.x) * a.y + (t.SampleLevel(sm, float2(x.x, y.y), 0).g * a.x + t.SampleLevel(sm, y, 0).g * b.x) * b.y; return (0.5 + (v - 0.72) * 1.5).xxxx; }\n";
#include "paint.inc"
#include "smoke.inc"
#include "grass.inc"
static const char* DMG_SRC =
#include "damage.hlsl"
;
static const char* DMG_PAINT =
#include "damage2.hlsl"
;
static bool g_dmgps;   // build the form of a paint program for a damaged car
// Screen effects (the game's speed blur, heat haze, bloom) read pictures from a scratch area that holds several one below the other. The hardware clamps at the edge of the picture, D3D11 only at the
// edge of the whole area: the lowest lines showed the top of the next picture. gpu_draw puts the last place that may be read into tscale.zw. Only these programs, so that all other shaders stay as they are.
static bool sub_prog(uint32_t k) { static const uint32_t K[] = {0x83D60A31, HAZE_KEY, 0x5BCF8A16, 0xB2FD4D5B, 0xCA743534, 0xF6DA182B, 0xB06D1011, 0x164C9811, 0x9FF6B857}; for (uint32_t x : K) if (x == k) return true; return false; }
// Soft edges of the sun's shadow (--shadowsoft=0..2, ini shadowsoft): close to what throws it a shadow is sharp, further away it gets wider (PCSS). Only programs that read the shadow map (unit 13) get this text,
// all others keep theirs and stay valid in the shader cache. ts.w >= 2: soft, its fraction = turn of the pattern in this picture (DLSS averages the grain away).
static const char* SOFT_SRC = R"HLSL(
float ssoft(Texture2D<float> t, SamplerState sm, float3 c, float2 dx, float2 dy, float2 dz, float4 ts, float2 sp) { uint f = (uint)ts.z; float w, h; t.GetDimensions(w, h); float r = saturate(c.z), str = floor(ts.w - 1) / 16, G = 1.0 / 1024;
  float det = dx.x * dy.y - dx.y * dy.x; float2 g = abs(det) < 1e-16 ? 0 : float2(dy.y * dz.x - dx.y * dz.y, dx.x * dz.y - dy.x * dz.x) / det; g = clamp(g, -0.6, 0.6);
  float a = 6.2831853 * frac(52.9829189 * frac(dot(sp, float2(0.06711056, 0.00583715))) + frac(ts.w)), n = 0, dist = 0, s, q; float2 cs, o; sincos(a, cs.y, cs.x);
  [loop] for (int i = 0; i < 8; i++) { sincos(i * 2.3999632, s, q); o = sqrt((i + 0.5) / 8) * SEARCH * str * G * float2(q * cs.x - s * cs.y, q * cs.y + s * cs.x); float2 u = c.xy + o; float z = t.Load(int3(int2(saturate(u) * (float2(w, h) - 1)), 0)), rr = saturate(r + dot(g, o)); if (all(u == saturate(u)) && zcmp(f, rr, z) == 0) { n++; dist += abs(rr - z); } }
  [branch] if (n == 0 || n == 8) return n == 0;   // most of the picture is fully lit or fully in the shade: done
  float pen = n > 0 ? clamp(dist / n * WIDEN * str, 0.5, SEARCH * str) * G : 0.5 * G, l = 0;
  [loop] for (int k = 0; k < 10; k++) { sincos(k * 2.3999632, s, q); o = sqrt((k + 0.5) / 10) * pen * float2(q * cs.x - s * cs.y, q * cs.y + s * cs.x); float2 u = c.xy + o; float rr = saturate(r + dot(g, o)); float4 z = t.GatherRed(sm, u); float2 fr = frac(u * float2(w, h) - 0.5);
    float4 e = float4(zcmp(f, rr, z.x), zcmp(f, rr, z.y), zcmp(f, rr, z.z), zcmp(f, rr, z.w)); l += any(u != saturate(u)) ? 1 : lerp(lerp(e.w, e.z, fr.x), lerp(e.x, e.y, fr.x), fr.y); }
  return l / 10; }
float4 txs(uint u, Texture2D t, SamplerState sm, Texture2D<float> z, TextureCube tc, Texture3D tv, float3 c, float4 ts, uint rm, float2 sp) { float2 uv = c.xy * ts.xy, dx = ddx(uv), dy = ddy(uv), dz = float2(ddx(c.z), ddy(c.z));
  [branch] if (((pad3.x >> u) & 1) && ts.w >= 2) return ssoft(z, sm, float3(uv, c.z), dx, dy, dz, ts, sp).xxxx; return txc(u, t, sm, z, tc, tv, c, ts, rm); }
//endsoft
)HLSL";
static float g_softsh = -1; static float softsh();
static bool g_soft_src;   // the program being built reads the shadow map
static bool g_resolve_src;   // the program being built has a floor: its unit 0 taps can be the scene copy
static void tex_expr(char* o, uint32_t u, const char* c, bool ex) {
    if (g_pskey == HAZE_KEY && u == 1) { sprintf(o, "hznoise(T[1], SM[1], (%s).xy)", c); return; }
    char sub[900]; if (!ex && sub_prog(g_pskey)) { snprintf(sub, sizeof sub, "float3(tscale[%u].z > 0 ? min((%s).xy, tscale[%u].zw) : (%s).xy, (%s).z)", u, c, u, c, c); c = sub; }
    char lim[1200]; if (g_pskey == HAZE_KEY && u == 2) { snprintf(lim, sizeof lim, "float3(clamp((%s).xy, 0.0012, 0.9988), 0)", c); c = lim; }
    if (u == 0 && g_resolve_src && !ex) { sprintf(o, "((pad3.z >> 16) ? rsamp((%s).xy * tscale[0].xy, remap[0][0]) : txc(0, T[0], SM[0], TZ[0], TC[0], TV[0], %s, tscale[0], remap[0][0]))", c, c); return; }
    if (u == 13 && !ex && g_soft_src) { sprintf(o, "txs(13, T[13], SM[13], TZ[13], TC[13], TV[13], %s, tscale[13], remap[3][1], IN.pos.xy)", c); return; }
    o += sprintf(o, "%stxc(%u, T[%u], SM[%u], TZ[%u], TC[%u], TV[%u], %s, tscale[%u], remap[%u][%u])", ex ? "bx2(" : "", u, u, u, u, u, u, c, u, u >> 2, u & 3);
    if (ex) sprintf(o, ", remap[%u][%u])", u >> 2, u & 3);
}
static ID3D11PixelShader* build_ps(const FPIns* prog, int np, uint32_t* texmask, void* volatile* slot) {
    Timer tm(g_prof.compile); g_prof.compiles++;
    static char src[1 << 20]; Str s = {src, 0, sizeof src};
    { static char* longhead; if (np > 512 && !longhead) { size_t n = strlen(PS_HEAD); const char* q = strstr(PS_HEAD, "K[512]"); longhead = (char*)malloc(n + 2); size_t a = (size_t)(q - PS_HEAD);   // short programs keep their old text: the shader cache stays valid
        memcpy(longhead, PS_HEAD, a); memcpy(longhead + a, "K[2048]", 7); memcpy(longhead + a + 7, q + 6, n - a - 6 + 1); }
      s.f("// fp %08x key %08X\n%s", g_reg[0x8E4 / 4], g_pskey, np > 512 ? longhead : PS_HEAD); }   // first line: not part of the cache key
    g_soft_src = false; for (int pc = 0; pc < np; pc++) { uint32_t op = (prog[pc].w[0] >> 24) & 0x3F; if ((op == 23 || op == 24 || op == 25 || op == 47 || op == 49) && ((prog[pc].w[0] >> 17) & 15) == 13) g_soft_src = true; if (prog[pc].w[0] & 1) break; }
    if (g_soft_src) s.f("#define SEARCH 5\n#define WIDEN 400\n%s", SOFT_SRC);
    if (has_floor(prog, np) || g_pskey == MENUCOPY_KEY) s.f("%s", RESOLVE_SRC); if (g_pskey == HAZE_KEY) s.f("%s", HAZE_SRC); if (g_pskey == SMOKE_KEY) s.f("%s", smoke_src()); const bool paint = paint_prog(prog, np); if (paint) { int k = paint_sun(prog, np); s.f("#define KEY 0x%08X\n#define KIND %d\n", g_pskey, paint_kind(prog, np)); if (k >= 0) s.f("#define SUN K[%d].xyz\n", k); else s.f("#define SUN float3(0, 0, 0)\n"); s.f("%s", paint_src()); if (g_dmgps) s.f("%s%s", DMG_SRC, DMG_PAINT); }
    bool wpos = false; for (int pc = 0; pc < np; pc++) { const FPIns& I = prog[pc]; for (int k = 0; k < 3; k++) if ((I.w[1 + k] & 3) == 1 && ((I.w[0] >> 13) & 0xF) == 0) wpos = true; if (I.w[0] & 1) break; }
    s.f("float4 main(I IN) : SV_Target {\n float4 f[16] = { float4(IN.pos.xy%s, IN.pos.z, 1.0 / IN.pos.w), nodiff ? (float4)1 : IN.f1, IN.f2, IN.f3, IN.f4, IN.f5, IN.f6, IN.f7, IN.f8, IN.f9, IN.f10, IN.f11, IN.f12, IN.f13, (float4)0, (float4)0 };\n", wpos ? " / (float2(pad3.z & 255, (pad3.z >> 8) & 255) / 48)" : ""); if (paint) s.f(" p_init(f);\n");   // pad3.z: render scale, so the program sees guest pixels
    if (reads_fog(prog, np)) s.f("%s", FOG_SRC);
    bool used[128]; memset(used, 0, sizeof used); used[0] = used[64] = true;
    for (int pc = 0; pc < np; pc++) {
        const FPIns& I = prog[pc];
        for (int k = 0; k < 3; k++) { uint32_t v = I.w[1 + k]; if ((v & 3) == 0) used[((v >> 2) & 0x3F) + (((v >> 8) & 1) ? 64 : 0)] = true; }
        used[((I.w[0] >> 1) & 0x3F) + (((I.w[0] >> 7) & 1) ? 64 : 0)] = true;
        if (I.w[0] & 1) break;
    }
    for (int i = 0; i < 128; i++) if (used[i]) s.f(" float4 r%d = 0;\n", i);
    bool resolve = g_resolve_src = has_floor(prog, np) || g_pskey == MENUCOPY_KEY;
    s.f(" float4 cc0 = 0, cc1 = 0, a, b, c, r;\n%s", g_pskey == GRASS_KEY ? GRASS_TOP : "");
    static const char X[] = "xyzw";
    *texmask = 0;
    struct { uint32_t els, end; } blk[32]; int nb = 0; uint32_t slot_ = 0;
    for (int pc = 0; pc < np; pc++) {
        const FPIns& I = prog[pc]; uint32_t w0 = I.w[0], op = (w0 >> 24) & 0x3F;
        // Flow control. Jump targets count 32-bit words of the microcode, where a constant takes a slot of its own.
        while (nb && blk[nb - 1].end <= slot_) { s.f(" }\n"); nb--; }
        if (nb && blk[nb - 1].els == slot_) { s.f(" } else {\n"); blk[nb - 1].els = 0xFFFFFFFF; }
        slot_ += I.has_k ? 2 : 1;
        if (I.w[2] >> 31) {   // opcode bit 6: 40 BRK 41 CAL 42 IFE 43 LOOP 44 REP 45 RET. Read as MUL (2) etc. until 2026-12-23: car lamps came out as their raw normal map
            uint32_t cs = I.w[1] >> 21, cnd = (I.w[1] >> 18) & 7, end = I.w[3] >> 2, els = (I.w[2] & 0x7FFFFFFF) >> 2;
            char cond[160]; int n = sprintf(cond, "false"); char q[16]; sprintf(q, "cc%u.%c%c%c%c", I.w[1] >> 31, X[cs & 3], X[(cs >> 2) & 3], X[(cs >> 4) & 3], X[(cs >> 6) & 3]);
            if (cnd == 7) sprintf(cond, "true"); else { if (cnd & 1) n += sprintf(cond + n, " || any(%s < 0)", q); if (cnd & 2) n += sprintf(cond + n, " || any(%s == 0)", q); if (cnd & 4) n += sprintf(cond + n, " || any(%s > 0)", q); }
            if (op == 2 && end > slot_ && nb < 32) { s.f(" if (%s) {\n", cond); blk[nb++] = {els > slot_ && els < end ? els : 0xFFFFFFFF, end}; if (els == slot_) { s.f(" } else {\n"); } }
            else if ((op == 3 || op == 4) && end > slot_ && nb < 32) { s.f(" if (%s) for (uint i%d = 0; i%d < %u; i%d++) {\n", cond, pc, pc, (I.w[2] >> 2) & 0xFF, pc); blk[nb++] = {0xFFFFFFFF, end}; }
            else if (op == 0 && nb) s.f(" if (%s) break;\n", cond);
            else if (op > 5 || op == 1 || (op == 5 && !(w0 & 1))) { static int said; if (said++ < 8) logf_("[FPOP] branch instruction %02X is not implemented (program %08X)\n", op | 64, g_reg[0x8E4 / 4]); }
            if (w0 & 1) break;
            continue;
        }
        static const char* N[3] = {"a", "b", "c"};
        for (int k = 0; k < 3; k++) {
            uint32_t v = I.w[1 + k], t = v & 3; char base[32];
            if (t == 0) sprintf(base, "r%u", ((v >> 2) & 0x3F) + (((v >> 8) & 1) ? 64 : 0));
            else if (t == 1) sprintf(base, "f[%u]", (w0 >> 13) & 0xF);
            else if (t == 2) sprintf(base, "K[%d]", pc);
            else strcpy(base, "((float4)0)");
            const char* ab = (v >> (k ? 18 : 29)) & 1 ? "abs" : "";   // bits 28-30 of the later words are the result scale
            // source precision modifier 4 = saturate, on temporaries and constants only, before abs and negate
            const char* sat = t != 1 && ((I.w[2] >> (19 + 3 * k)) & 7) == 4 && !nofix('s') ? "saturate" : "";
            s.f(" %s = %s(%s(%s(%s.%c%c%c%c)));\n", N[k], (v >> 17) & 1 ? "-" : "", ab, sat, base, X[(v >> 9) & 3], X[(v >> 11) & 3], X[(v >> 13) & 3], X[(v >> 15) & 3]);
        }
        bool wr = true; const char* e = NULL; char tb[2000]; const char *x0 = (w0 >> 21) & 1 && !nofix('e') ? "bx2(" : "";
        uint32_t u = (w0 >> 17) & 0xF;
        switch (op) {
        case 0: wr = false; break;
        case 1: e = "a"; break;
        case 2: e = "m04(a, b)"; break;
        case 3: e = "a + b"; break;
        case 4: e = "m04(a, b) + c"; break;
        case 5: e = "(m0(a.x, b.x) + m0(a.y, b.y) + m0(a.z, b.z)).xxxx"; break;
        case 6: e = "(m0(a.x, b.x) + m0(a.y, b.y) + m0(a.z, b.z) + m0(a.w, b.w)).xxxx"; break;
        case 7: e = "float4(1, a.y * b.y, a.z, b.w)"; break;
        case 8: e = "min(a, b)"; break;
        case 9: e = "max(a, b)"; break;
        case 10: e = "(float4)(a < b)"; break;
        case 11: e = "(float4)(a >= b)"; break;
        case 12: e = "(float4)(a <= b)"; break;
        case 13: e = "(float4)(a > b)"; break;
        case 14: e = "(float4)(a != b)"; break;
        case 15: e = "(float4)(a == b)"; break;
        case 16: e = "a - floor(a)"; break;
        case 17: e = resolve ? "((pad3.z >> 16) ? a : floor(a))" : "floor(a)"; break;
        case 18: {
            uint32_t cs = I.w[1] >> 21, cnd = (I.w[1] >> 18) & 7;
            s.f(" { float4 q = cc%u.%c%c%c%c; if (false", I.w[1] >> 31, X[cs & 3], X[(cs >> 2) & 3], X[(cs >> 4) & 3], X[(cs >> 6) & 3]);
            if (cnd & 1) s.f(" || any(q < 0)"); if (cnd & 2) s.f(" || any(q == 0)"); if (cnd & 4) s.f(" || any(q > 0)");
            s.f(") discard; }\n"); wr = false; } break;
        case 21: e = "ddx(a) * ((pad3.z & 255) / 48.0)"; break;                 // per game pixel: the scene may be drawn at a multiple of the game's size
        case 22: e = "ddy(a) * (((pad3.z >> 8) & 255) / 48.0)"; break;
        case 33: e = "(float4)0"; break;
        case 60: e = "float4(1, a.y, a.y > 0 ? exp2(a.w) : 0, 1)"; break;   // LIF, last step of LIT: diffuse in y, highlight in z. Skipped until 2026-12-23: car lamps showed their normal map (blue / rainbow)
        case 61: case 62: wr = false; break;                                // FENCT / FENCB: scheduling hints
        case 54: e = "float4(reflect(a.xyz, b.xyz), a.w)"; break;
        case 23: case 25: case 47: case 49:
            *texmask |= 1u << u; if (paint && u == 14 && !*x0) { s.f(" P_R = a.xyz;\n"); sprintf(tb, "p_cube(a.xyz, txc(14, T[14], SM[14], TZ[14], TC[14], TV[14], a.xyz, tscale[14], remap[3][2]))"); } else if (paint && u == 0 && !*x0 && (I.w[1] & 3) == 0) sprintf(tb, "p_albedo(txc(0, T[0], SM[0], TZ[0], TC[0], TV[0], a.xyz, tscale[0], remap[0][0]))"); else tex_expr(tb, u, "a.xyz", *x0 != 0); e = tb; break;
        case 24:
            *texmask |= 1u << u; tex_expr(tb, u, "a.xyz / a.w", *x0 != 0); if (paint && u == 13) { s.f(" P_sh = %s.x;\n", tb); e = "P_sh.xxxx"; break; } e = tb; break;
        case 26: e = "(1.0 / a.x).xxxx"; break;
        case 27: e = "rsqrt(abs(a.x)).xxxx"; break;
        case 28: e = "exp2(a.x).xxxx"; break;
        case 29: e = "lg(a.x).xxxx"; break;
        case 30: e = "float4(1, max(a.x, 0), a.x > 0 ? exp2(a.w * lg(max(a.y, 1e-10))) : 0, 1)"; break;   // LIT
        case 31: e = "a * b + (1 - a) * c"; break;
        case 32: e = "(float4)1"; break;
        case 34: e = "cos(a.x).xxxx"; break;
        case 35: e = "sin(a.x).xxxx"; break;
        case 38: e = "(a.x == 0 ? 0 : exp2(b.x * lg(abs(a.x)))).xxxx"; break;
        case 46: e = "(a.x * b.x + a.y * b.y + c.x).xxxx"; break;
        case 56: e = "(a.x * b.x + a.y * b.y).xxxx"; break;
        case 57: e = "float4(a.xyz * rsqrt(dot(a.xyz, a.xyz) + 1e-20), a.w)"; break;
        case 58: e = "a / b.x"; break;
        case 59: e = "a * rsqrt(abs(b.x) + 1e-30)"; break;
        default: { static uint64_t said; if (!(said >> op & 1)) { said |= 1ull << op; logf_("[FPOP] fragment instruction %02X is not implemented (program %08X)\n", op, g_reg[0x8E4 / 4]); } wr = false; } break;
        }
        if (wr && e) {
            uint32_t sc = (I.w[2] >> 28) & 7;
            const char* m = sc == 1 ? "2.0" : sc == 2 ? "4.0" : sc == 3 ? "8.0" : sc == 5 ? "0.5" : sc == 6 ? "0.25" : sc == 7 ? "0.125" : NULL;
            if (m) s.f(" r = (%s) * %s;\n", e, m); else s.f(" r = %s;\n", e);
            if ((w0 >> 31) & 1) s.f(" r = saturate(r);\n");
            uint32_t d = ((w0 >> 1) & 0x3F) + (((w0 >> 7) & 1) ? 64 : 0), mask = (w0 >> 9) & 0xF, cnd = (I.w[1] >> 18) & 7, cs = I.w[1] >> 21;
            char dst[2][16]; int nd = 0;
            if (!((w0 >> 30) & 1)) sprintf(dst[nd++], "r%u", d);
            if ((w0 >> 8) & 1) sprintf(dst[nd++], "cc%u", (I.w[1] >> 30) & 1);
            if (cnd != 7) s.f(" { float4 q = cc%u.%c%c%c%c;\n", I.w[1] >> 31, X[cs & 3], X[(cs >> 2) & 3], X[(cs >> 4) & 3], X[(cs >> 6) & 3]);
            for (int j = 0; j < nd; j++) for (int k = 0; k < 4; k++) if (mask & (1 << k)) {
                if (cnd == 7) s.f(" %s.%c = r.%c;\n", dst[j], X[k], X[k]);
                else {
                    const char* op_ = cnd == 1 ? "<" : cnd == 2 ? "==" : cnd == 3 ? "<=" : cnd == 4 ? ">" : cnd == 5 ? "!=" : cnd == 6 ? ">=" : NULL;
                    if (op_) s.f(" if (q.%c %s 0) %s.%c = r.%c;\n", X[k], op_, dst[j], X[k], X[k]);
                }
            }
            if (cnd != 7) s.f(" }\n");
        }
        if (w0 & 1) break;
    }
    while (nb--) s.f(" }\n");
    if (g_pskey == SMOKE_KEY) s.f(" { float4 q = float4(r64.rgb, 0); if (smoke(IN.pos, f, dot(txc(0, T[0], SM[0], TZ[0], TC[0], TV[0], f[5].xyz, tscale[0], remap[0][0]).xyz, K[2].xyz), q, f[1].w)) r0 = r64 = q; }\n");
    if (g_pskey == GRASS_KEY) s.f("%s", GRASS_END);
    s.f(" float4 o = saturate(out32 ? r0 : r64);\n%s if (srgb) o.rgb = float3(l2s(o.r), l2s(o.g), l2s(o.b));\n", !paint ? "" : g_dmgps ? " o.rgb = dm_paint(o.rgb); o.rgb = carpaint(o.rgb, f, IN.pos.xy);\n" : " o.rgb = carpaint(o.rgb, f, IN.pos.xy);\n");   // SHADER_PACKER (0x1FEC): sRGB output
    s.f(" if (afunc != 7) { bool p = afunc == 1 ? o.a < aref : afunc == 2 ? o.a == aref : afunc == 3 ? o.a <= aref : afunc == 4 ? o.a > aref : afunc == 5 ? o.a != aref : afunc == 6 ? o.a >= aref : afunc == 8 ? o.a * 4 >= (float)((uint(IN.pos.x) & 1) + (uint(IN.pos.y) & 1) * 2) + 0.5 : false; if (!p) discard; }\n");
    s.f(" return o;\n}\n");
    ID3DBlob* code = compile(src, s.n, "ps_5_0", slot); if (!code) return NULL;
    ID3D11PixelShader* ps = NULL; dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &ps); code->Release();
    return ps;
}
static PSEntry* get_ps(const FPIns* prog, int np) {
    uint64_t h = 1469598103934665603ull ^ (uint64_t)np;
    for (int i = 0; i < np; i++) for (int k = 0; k < 4; k++) h = (h ^ prog[i].w[k]) * 1099511628211ull;
    static PSEntry* last; if (last && last->key == h) return last;
    static uint16_t tab[PS_MAX * 4]; const uint32_t M = PS_MAX * 4 - 1; uint32_t t = (uint32_t)(h >> 40) & M; for (; tab[t]; t = (t + 1) & M) if (g_ps[tab[t] - 1].key == h) return last = &g_ps[tab[t] - 1];
    if (g_nps == PS_MAX) { static bool said; if (!said) { said = true; logf_("[GPU] pixel shader table full (%d)\n", PS_MAX); } return NULL; }
    tab[t] = (uint16_t)(g_nps + 1); PSEntry& e = g_ps[g_nps++]; e.key = h; e.ps = NULL; e.paint = paint_prog(prog, np); e.sun = e.paint ? (short)paint_sun(prog, np) : -1; g_pskey = (uint32_t)(h ^ h >> 32); { ID3D11PixelShader* p = build_ps(prog, np, &e.texmask, (void* volatile*)&e.ps); if (p) e.ps = p; }
    return last = &e;
}

// ---- vertex program -> HLSL
struct VSEntry { uint64_t key; ID3D11VertexShader* vs; uint32_t attrmask; bool car; char* src; ID3D11VertexShader* dvs; bool dtry; };   // car: a car body
static bool g_vscar; static char* g_vssrc; static void pres_dump(ID3D11Texture2D* t, const char* name);
static VSEntry g_vse[VS_MAX]; static int g_nvse; static VSEntry* g_curvs;
static ID3DBlob* g_vs_sig;
static uint64_t g_vkey;
static ID3D11VertexShader* build_vs(uint32_t start, uint32_t* attrmask, void* volatile* slot) {
    Timer tm(g_prof.compile); g_prof.compiles++;
    static char src[1 << 20]; Str s = {src, 0, sizeof src};
    s.f("// vp %016llx\n", (unsigned long long)g_vkey);
    s.f("cbuffer V : register(b0) { float4 voff; float4 vscl; float4 rt; };\n"
        "cbuffer C : register(b1) { float4 K[512]; };\n"
        "struct VO { float4 pos : SV_Position; float4 f1 : V0; float4 f2 : V1; float4 f3 : V2; float4 f4 : V3; float4 f5 : V4; float4 f6 : V5; float4 f7 : V6; float4 f8 : V7; float4 f9 : V8; float4 f10 : V9; float4 f11 : V10; float4 f12 : V11; float4 f13 : V12; };\n"
        "float lg(float x) { return x <= 0 ? -126 : log2(x); }\n"
        "struct VI { float4 i0:A0; float4 i1:A1; float4 i2:A2; float4 i3:A3; float4 i4:A4; float4 i5:A5; float4 i6:A6; float4 i7:A7; float4 i8:A8; float4 i9:A9; float4 i10:A10; float4 i11:A11; float4 i12:A12; float4 i13:A13; float4 i14:A14; float4 i15:A15; };\n"
        "VO main(VI IN) {\n float4 a, b, c, r; float sc; int4 ar0 = 0, ar1 = 0; float4 cc0 = 0, cc1 = 0;\n");
    for (int i = 0; i < 16; i++) s.f(" float4 o%d = float4(0, 0, 0, 1);\n", i);
    bool used[64]; memset(used, 0, sizeof used);
    for (uint32_t pc = start, n = 0; pc < 512 && n < 512; pc++, n++) {
        const uint32_t* w = &g_vpmem[pc * 4];
        uint32_t sr[3] = {((w[1] & 0xFF) << 9) | ((w[2] >> 23) & 0x1FF), (w[2] >> 6) & 0x1FFFF, ((w[2] & 0x3F) << 11) | ((w[3] >> 21) & 0x7FF)};
        for (int k = 0; k < 3; k++) if ((sr[k] & 3) == 1) used[(sr[k] >> 2) & 0x3F] = true;
        uint32_t d = (w[0] >> 15) & 0x3F, t = (w[3] >> 7) & 0x3F;
        if (d != 0x3F) used[d] = true; if (t != 0x3F) used[t] = true;
        if (w[3] & 1) break;
    }
    for (int i = 0; i < 64; i++) if (used[i]) s.f(" float4 t%d = 0;\n", i);
    static const char X[] = "xyzw";
    *attrmask = 0;
    for (uint32_t pc = start, n = 0; pc < 512 && n < 512; pc++, n++) {
        const uint32_t* w = &g_vpmem[pc * 4];
        uint32_t w0 = w[0], w1 = w[1], w2 = w[2], w3 = w[3];
        uint32_t vop = (w1 >> 22) & 0x1F, sop = (w1 >> 27) & 0x1F;
        uint32_t sr[3] = {((w1 & 0xFF) << 9) | ((w2 >> 23) & 0x1FF), (w2 >> 6) & 0x1FFFF, ((w2 & 0x3F) << 11) | ((w3 >> 21) & 0x7FF)};
        static const char* N[3] = {"a", "b", "c"};
        for (int k = 0; k < 3; k++) {
            uint32_t v = sr[k], t = v & 3; char base[96];
            if (t == 1) sprintf(base, "t%u", (v >> 2) & 0x3F);
            else if (t == 2) { sprintf(base, "IN.i%u", (w1 >> 8) & 0xF); *attrmask |= 1u << ((w1 >> 8) & 0xF); }
            else if (t == 3) { if (w3 & 2) sprintf(base, "K[(%u + ar%u.%c) & 511]", (w1 >> 12) & 0x3FF, (w0 >> 24) & 1, X[w0 & 3]); else sprintf(base, "K[%u]", (w1 >> 12) & 0x1FF); }
            else strcpy(base, "((float4)0)");
            s.f(" %s = %s(%s(%s.%c%c%c%c));\n", N[k], (v >> 16) & 1 ? "-" : "", (w0 >> (21 + k)) & 1 ? "abs" : "", base, X[(v >> 14) & 3], X[(v >> 12) & 3], X[(v >> 10) & 3], X[(v >> 8) & 3]);
        }
        const char* e = NULL;
        switch (vop) {
        case 1: e = "a"; break; case 2: e = "a * b"; break; case 3: e = "a + c"; break; case 4: e = "a * b + c"; break;
        case 5: e = "dot(a.xyz, b.xyz).xxxx"; break; case 6: e = "(dot(a.xyz, b.xyz) + b.w).xxxx"; break; case 7: e = "dot(a, b).xxxx"; break;
        case 9: e = "min(a, b)"; break; case 10: e = "max(a, b)"; break;
        case 11: e = "(float4)(a < b)"; break; case 12: e = "(float4)(a >= b)"; break;
        case 13: { uint32_t m = w3 >> 13; for (int k = 0; k < 4; k++) if (m & (8 >> k)) s.f(" ar%u.%c = (int)floor(a.%c);\n", (w0 >> 24) & 1, X[k], X[k]); } break;
        case 14: e = "a - floor(a)"; break; case 15: e = "floor(a)"; break; case 16: e = "(float4)(a == b)"; break;
        case 17: e = "(float4)0"; break; case 18: e = "(float4)(a > b)"; break; case 19: e = "(float4)(a <= b)"; break; case 20: e = "(float4)(a != b)"; break;
        case 21: e = "(float4)1"; break; case 22: e = "(float4)sign(a)"; break;
        }
        const char* se = NULL;
        switch (sop) {
        case 1: se = "c.x"; break; case 2: case 3: se = "1.0 / c.x"; break; case 4: se = "rsqrt(abs(c.x))"; break;
        case 13: se = "lg(c.x)"; break; case 14: se = "exp2(c.x)"; break; case 15: se = "sin(c.x)"; break; case 16: se = "cos(c.x)"; break;
        }
        if ((vop && !e && vop != 13) || (sop && !se)) s.f(" // UNHANDLED vop %u sop %u\n", vop, sop);
        bool sat = (w0 >> 26) & 1;
        if (e) s.f(sat ? " r = saturate(%s);\n" : " r = %s;\n", e);
        if (se) s.f(sat ? " sc = saturate(%s);\n" : " sc = %s;\n", se);
        uint32_t dtmp = (w0 >> 15) & 0x3F, stmp = (w3 >> 7) & 0x3F, dst = (w3 >> 2) & 0x1F; bool vres = (w0 >> 30) & 1;
        uint32_t vm = ((w3 >> 16) & 1) | (((w3 >> 15) & 1) << 1) | (((w3 >> 14) & 1) << 2) | (((w3 >> 13) & 1) << 3);
        uint32_t sm = ((w3 >> 20) & 1) | (((w3 >> 19) & 1) << 1) | (((w3 >> 18) & 1) << 2) | (((w3 >> 17) & 1) << 3);
        bool cond = (w0 >> 13) & 1; uint32_t cnd = (w0 >> 10) & 7, ci = (w0 >> 25) & 1;
        if (cond) s.f(" { float4 q = cc%u.%c%c%c%c;\n", ci, X[(w0 >> 8) & 3], X[(w0 >> 6) & 3], X[(w0 >> 4) & 3], X[(w0 >> 2) & 3]);
        const char* opn = cnd == 1 ? "<" : cnd == 2 ? "==" : cnd == 3 ? "<=" : cnd == 4 ? ">" : cnd == 5 ? "!=" : cnd == 6 ? ">=" : NULL;
        auto put = [&](const char* d, uint32_t m, bool scalar) {
            for (int k = 0; k < 4; k++) if (m & (1 << k)) {
                char rhs[8]; if (scalar) strcpy(rhs, "sc"); else sprintf(rhs, "r.%c", X[k]);
                if (!cond || cnd == 7) s.f(" %s.%c = %s;\n", d, X[k], rhs);
                else if (opn) s.f(" if (q.%c %s 0) %s.%c = %s;\n", X[k], opn, d, X[k], rhs);
            }
        };
        char d[16];
        if (w0 & ((1u << 14) | (1u << 29))) { sprintf(d, "cc%u", ci); if (e) put(d, vm, false); else if (se) put(d, sm, true); }
        if (e) { if (dtmp != 0x3F) { sprintf(d, "t%u", dtmp); put(d, vm, false); } if (vres && dst != 0x1F) { sprintf(d, "o%u", dst & 15); put(d, vm, false); } }
        if (se) { if (stmp != 0x3F) { sprintf(d, "t%u", stmp); put(d, sm, true); } if (!vres && dst != 0x1F) { sprintf(d, "o%u", dst & 15); put(d, sm, true); } }
        if (cond) s.f(" }\n");
        if (w3 & 1) break;
    }
    s.f(" VO O; float4 p = o0;\n"
        " O.pos.x = 2 * (voff.x * p.w + vscl.x * p.x) * rt.z / rt.x - p.w;\n"
        " O.pos.y = -(2 * (voff.y * p.w + vscl.y * p.y) * rt.w / rt.y - p.w);\n"
        " O.pos.z = voff.z * p.w + vscl.z * p.z; O.pos.w = p.w;\n"
        " O.f1 = o1; O.f2 = o2; O.f3 = o5; O.f4 = o7; O.f5 = o8; O.f6 = o9; O.f7 = o10; O.f8 = o11; O.f9 = o12; O.f10 = o13; O.f11 = o14; O.f12 = o15; O.f13 = o6;\n%s return O;\n}\n", (g_vscar = paint_vs(src)) ? " if (vscl.w == -12345) { O.f7.w = IN.i0.x; O.f8.w = IN.i0.y; O.f9.w = IN.i0.z; }\n" : "");
    g_vssrc = NULL; if (g_vscar && (g_vssrc = (char*)malloc(s.n + 1))) memcpy(g_vssrc, src, s.n + 1);   // for the form with dents (damage.inc)
    ID3DBlob* code = compile(src, s.n, "vs_5_0", g_vs_sig ? slot : NULL); if (!code) return NULL;
    ID3D11VertexShader* vs = NULL; dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &vs);
    if (!g_vs_sig) g_vs_sig = code; else code->Release();
    return vs;
}
// selects the translated vertex program for the current state; returns the mask of vertex attributes it reads
static void q_drain(); static uint32_t* g_vpreg;
extern "C" __declspec(dllexport) uint32_t gpu_vp() {
    uint32_t start = g_vpreg[0x1EA0 / 4] & 0x1FF;
    uint64_t h = 1469598103934665603ull;
    for (uint32_t pc = start, n = 0; pc < 512 && n < 512; pc++, n++) {
        const uint32_t* w = &g_vpmem[pc * 4];
        for (int k = 0; k < 4; k++) h = (h ^ w[k]) * 1099511628211ull;
        if (w[3] & 1) break;
    }
    if (g_curvs && g_curvs->key == h) return g_curvs->attrmask;
    static uint16_t tab[VS_MAX * 4]; const uint32_t M = VS_MAX * 4 - 1; uint32_t t = (uint32_t)(h >> 40) & M; for (; tab[t]; t = (t + 1) & M) if (g_vse[tab[t] - 1].key == h) { g_curvs = &g_vse[tab[t] - 1]; return g_curvs->attrmask; }
    if (g_nvse == VS_MAX) { static bool said; if (!said) { said = true; logf_("[GPU] vertex shader table full (%d)\n", VS_MAX); } g_curvs = NULL; return 0; }
    q_drain();   // the shader cache is shared with the renderer thread
    tab[t] = (uint16_t)(g_nvse + 1); VSEntry& e = g_vse[g_nvse++]; e.key = h; g_vkey = h; e.vs = NULL; { ID3D11VertexShader* v = build_vs(start, &e.attrmask, (void* volatile*)&e.vs); if (v) e.vs = v; } e.src = g_vssrc; e.car = g_vscar;
    g_curvs = &e; return e.attrmask;
}

// ---- pipeline
static ID3DBlob* g_sig; static ID3D11Buffer* g_cbc; static bool g_kc_dirty = true;   // g_kc_dirty: the vertex constants changed since the last upload
static ID3D11Buffer *g_vb, *g_ib, *g_cbv, *g_cbk, *g_cbs;
static uint32_t g_vb_pos, g_ib_pos;
static const uint32_t VB_BYTES = 64u << 20, IB_BYTES = 16u << 20, VSTRIDE = 256;
// Vertices hold only the attributes the vertex program reads (float4 each, in attribute order): 16 * popcount(mask) bytes instead of 256.
static uint32_t vstride_of(uint32_t mask) { uint32_t n = __builtin_popcount(mask & 0xFFFF); return n ? n * 16 : 16; }
static ID3D11InputLayout* input_layout(uint32_t mask) {
    static ID3D11InputLayout* tab[65536]; mask &= 0xFFFF; if (tab[mask]) return tab[mask];
    D3D11_INPUT_ELEMENT_DESC el[16];   // attributes the program does not read must still exist: they alias the first one
    for (int i = 0; i < 16; i++) el[i] = {"A", (UINT)i, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, mask >> i & 1 ? 16u * (UINT)__builtin_popcount(mask & ((1u << i) - 1)) : 0u, D3D11_INPUT_PER_VERTEX_DATA, 0};
    dev->CreateInputLayout(el, 16, g_sig->GetBufferPointer(), g_sig->GetBufferSize(), &tab[mask]); return tab[mask];
}
static ID3D11PixelShader* g_clear_ps;
static const char* CLEAR_SRC =
"cbuffer V : register(b0) { float4 col; float4 z; float4 pad; };\n"
"float4 vs(uint id : SV_VertexID) : SV_Position { return float4((id & 1) ? 3 : -1, (id & 2) ? -3 : 1, z.x, 1); }\n"
"float4 ps() : SV_Target { return col; }\n";

static ID3D11Buffer* mkbuf(uint32_t bytes, UINT bind) {
    D3D11_BUFFER_DESC d; memset(&d, 0, sizeof d); d.ByteWidth = bytes; d.Usage = D3D11_USAGE_DYNAMIC; d.BindFlags = bind; d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ID3D11Buffer* b = NULL; dev->CreateBuffer(&d, NULL, &b); return b;
}
static void put(ID3D11Buffer* b, const void* p, size_t n) {
    static struct { ID3D11Buffer* b; size_t n; uint8_t d[512]; } last[4];   // small buffers: skip the upload when nothing changed
    if (n <= 512) for (auto& l : last) { if (l.b && l.b != b) continue; if (l.b && l.n == n && !memcmp(l.d, p, n)) return; l.b = b; l.n = n; memcpy(l.d, p, n); break; }
    else for (auto& l : last) if (l.b == b) l.n = 0;
    D3D11_MAPPED_SUBRESOURCE m; if (FAILED(rctx->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { for (auto& l : last) if (l.b == b) l.n = 0; return; }
    memcpy(m.pData, p, n); rctx->Unmap(b, 0);
}
extern "C" __declspec(dllexport) int gpu_init(uint8_t* mem, uint32_t* reg, uint32_t* tex, uint32_t* io2ea, uint32_t* vpmem, uint32_t* vconst) {
    g_vpmem = vpmem; g_vconst = vconst;
    timeBeginPeriod(1);   // the runtime paces vblank and idles the RSX thread with Sleep(); 15.6 ms granularity caps the frame rate
    g_mem = mem; g_reg = g_vpreg = reg; g_tex = (uint32_t (*)[8])tex; g_io2ea = io2ea;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (getenv("GT5P_NOSSY")) g_ssy = 1;
    { const char* p = strstr(opts(), "--res="); if (p) g_res = res_opt(atof(p + 6)); p = strstr(opts(), "--ssx="); if (p) g_ssx = (uint32_t)atoi(p + 6); if (g_ssx < 1 || g_ssx > 2) g_ssx = 1; p = strstr(opts(), "--ssy="); if (p) g_ssy = atoi(p + 6) >= 4 ? 4 : 2; }
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &fl, 1, D3D11_SDK_VERSION, &dev, NULL, &rctx);
    if (FAILED(hr)) { logf_("[GPU] D3D11CreateDevice failed %08x\n", (unsigned)hr); return 0; }
    ID3DBlob *code = NULL, *err = NULL;
    static const char* SIG_SRC = "struct VI { float4 i0:A0; float4 i1:A1; float4 i2:A2; float4 i3:A3; float4 i4:A4; float4 i5:A5; float4 i6:A6; float4 i7:A7; float4 i8:A8; float4 i9:A9; float4 i10:A10; float4 i11:A11; float4 i12:A12; float4 i13:A13; float4 i14:A14; float4 i15:A15; };\n"
        "float4 main(VI i) : SV_Position { return i.i0 + i.i1 + i.i2 + i.i3 + i.i4 + i.i5 + i.i6 + i.i7 + i.i8 + i.i9 + i.i10 + i.i11 + i.i12 + i.i13 + i.i14 + i.i15; }\n";
    if (FAILED(D3DCompile(SIG_SRC, strlen(SIG_SRC), NULL, NULL, NULL, "main", "vs_5_0", 0, 0, &code, &err))) { logf_("[GPU] sig: %s\n", err ? (char*)err->GetBufferPointer() : "?"); return 0; }
    g_sig = code; if (!input_layout(0xFFFF)) { logf_("[GPU] input layout failed\n"); return 0; }
    g_cbc = mkbuf(512 * 16, D3D11_BIND_CONSTANT_BUFFER);
    if (FAILED(D3DCompile(CLEAR_SRC, strlen(CLEAR_SRC), NULL, NULL, NULL, "vs", "vs_5_0", 0, 0, &code, &err))) return 0;
    dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &g_clear_vs); code->Release();
    if (FAILED(D3DCompile(CLEAR_SRC, strlen(CLEAR_SRC), NULL, NULL, NULL, "ps", "ps_5_0", 0, 0, &code, &err))) return 0;
    dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &g_clear_ps); code->Release();
    if (FAILED(D3DCompile(ALIAS_SRC, strlen(ALIAS_SRC), NULL, NULL, NULL, "main", "ps_5_0", 0, 0, &code, &err))) { logf_("[GPU] alias: %s\n", err ? (char*)err->GetBufferPointer() : "?"); return 0; }
    dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &g_alias_ps); code->Release();
    g_vb = mkbuf(VB_BYTES, D3D11_BIND_VERTEX_BUFFER); g_ib = mkbuf(IB_BYTES, D3D11_BIND_INDEX_BUFFER);
    g_cbv = mkbuf(48, D3D11_BIND_CONSTANT_BUFFER); g_cbk = mkbuf(2048 * 16, D3D11_BIND_CONSTANT_BUFFER); g_cbs = mkbuf(64 + 256 + 32, D3D11_BIND_CONSTANT_BUFFER);
    g_magenta = solid(0xFFFF00FFu); g_black = solid(0xFF000000u);
    logf_("[GPU] D3D11 renderer ready\n");
    return 1;
}

static D3D11_BLEND blend_of(uint32_t f, bool alpha) {
    switch (f) {
    case 0: return D3D11_BLEND_ZERO; case 1: return D3D11_BLEND_ONE;
    case 0x300: return alpha ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_SRC_COLOR;
    case 0x301: return alpha ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_INV_SRC_COLOR;
    case 0x302: return D3D11_BLEND_SRC_ALPHA; case 0x303: return D3D11_BLEND_INV_SRC_ALPHA;
    case 0x304: return D3D11_BLEND_DEST_ALPHA; case 0x305: return D3D11_BLEND_INV_DEST_ALPHA;
    case 0x306: return alpha ? D3D11_BLEND_DEST_ALPHA : D3D11_BLEND_DEST_COLOR;
    case 0x307: return alpha ? D3D11_BLEND_INV_DEST_ALPHA : D3D11_BLEND_INV_DEST_COLOR;
    case 0x8001: case 0x8003: return D3D11_BLEND_BLEND_FACTOR; case 0x8002: case 0x8004: return D3D11_BLEND_INV_BLEND_FACTOR;   // constant colour / alpha (register 0x31C): the tint of all coloured glass
    default: return D3D11_BLEND_ONE;
    }
}
static ID3D11BlendState* blend_state(bool colour, bool is565) {
    struct E { uint64_t key; ID3D11BlendState* s; }; static E c[256]; static int n;
    bool en = g_reg[0x310 / 4] & 1; uint32_t sf = en ? g_reg[0x314 / 4] : 0, df = en ? g_reg[0x318 / 4] : 0;
    uint64_t key = ((uint64_t)sf << 32 | df) ^ ((uint64_t)en << 63) ^ ((uint64_t)colour << 30) ^ ((uint64_t)is565 << 29);
    for (int i = 0; i < n; i++) if (c[i].key == key) return c[i].s;
    D3D11_BLEND_DESC d; memset(&d, 0, sizeof d);
    auto& t = d.RenderTarget[0]; t.BlendEnable = en;
    t.SrcBlend = blend_of(sf & 0xFFFF, false); t.DestBlend = blend_of(df & 0xFFFF, false); t.BlendOp = D3D11_BLEND_OP_ADD;
    t.SrcBlendAlpha = blend_of(sf >> 16, true); t.DestBlendAlpha = blend_of(df >> 16, true); t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    t.RenderTargetWriteMask = !colour ? 0 : is565 ? 7 : 15;
    ID3D11BlendState* s = NULL; dev->CreateBlendState(&d, &s);
    if (n < 256) c[n++] = {key, s};
    return s;
}
static D3D11_STENCIL_OP sop_of(uint32_t op) {
    switch (op) { case 0: return D3D11_STENCIL_OP_ZERO; case 0x1E01: return D3D11_STENCIL_OP_REPLACE; case 0x1E02: return D3D11_STENCIL_OP_INCR_SAT; case 0x1E03: return D3D11_STENCIL_OP_DECR_SAT;
    case 0x150A: return D3D11_STENCIL_OP_INVERT; case 0x8507: return D3D11_STENCIL_OP_INCR; case 0x8508: return D3D11_STENCIL_OP_DECR; default: return D3D11_STENCIL_OP_KEEP; }
}
static ID3D11DepthStencilState* ds_state(bool zt, bool zw, bool st, bool tag = false) {   // tag: write the reference value (object number, dlss.inc) where the draw is visible
    struct E { uint32_t k[7]; ID3D11DepthStencilState* s; }; static E c[256]; static int n;
    bool two = g_reg[0x348 / 4] & 1; uint32_t b = two ? 0x34C : 0x32C;
    auto R = [](uint32_t a) { return g_reg[a / 4]; };
    uint32_t k[7] = {(uint32_t)zt | zw << 1 | st << 2 | (R(0xA6C) & 7) << 3 | tag << 6, 0, 0, 0, 0, 0, 0};
    if (st) {
        k[1] = (R(0x330) & 7) | (R(0x32C) & 0xFF) << 8 | (R(0x338) & 0xFF) << 16; k[2] = (R(0x33C) & 0xFFFF) | R(0x340) << 16; k[3] = (R(0x344) & 0xFFFF) | (R(b + 4) & 7) << 16; k[4] = R(b + 16); k[5] = R(b + 20); k[6] = R(b + 24);
    }
    for (int i = 0; i < n; i++) if (!memcmp(c[i].k, k, sizeof k)) return c[i].s;
    D3D11_DEPTH_STENCIL_DESC d; memset(&d, 0, sizeof d);
    d.DepthEnable = zt; d.DepthWriteMask = zt && zw ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO; d.DepthFunc = (D3D11_COMPARISON_FUNC)((R(0xA6C) & 7) + 1);
    d.StencilEnable = st; d.StencilWriteMask = R(0x32C) & 0xFF; d.StencilReadMask = R(0x338) & 0xFF;
    auto face = [&](D3D11_DEPTH_STENCILOP_DESC& f, uint32_t base) {
        f.StencilFunc = (D3D11_COMPARISON_FUNC)((R(base + 4) & 7) + 1);
        f.StencilFailOp = sop_of(R(base + 16)); f.StencilDepthFailOp = sop_of(R(base + 20)); f.StencilPassOp = sop_of(R(base + 24));
    };
    if (tag) { d.StencilEnable = TRUE; d.StencilReadMask = d.StencilWriteMask = 0xFF; d.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS; d.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE; d.FrontFace.StencilFailOp = d.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP; d.BackFace = d.FrontFace; }
    else { face(d.FrontFace, 0x32C); face(d.BackFace, b); }
    ID3D11DepthStencilState* s = NULL; dev->CreateDepthStencilState(&d, &s);
    if (n < 256) { memcpy(c[n].k, k, sizeof k); c[n++].s = s; }
    return s;
}
static ID3D11RasterizerState* rs_state() {
    static ID3D11RasterizerState* s[2][3]; int ccw = (g_reg[0x1834 / 4] & 0xFFFF) == 0x0901;
    uint32_t cf = g_reg[0x1830 / 4] & 0xFFFF; int cull = !(g_reg[0x183C / 4] & 1) ? 0 : cf == 0x404 ? 1 : cf == 0x405 ? 2 : 0;
    float pf = 0, pb = 0; if ((g_reg[0xA68 / 4] & 1) && !nofix('p')) { memcpy(&pf, &g_reg[0xA78 / 4], 4); memcpy(&pb, &g_reg[0xA7C / 4], 4); }   // polygon offset (decals)
    if (pf != 0 || pb != 0) {
        struct P { float f, b; int k; ID3D11RasterizerState* s; }; static P c[64]; static int n; int k = ccw | cull << 1;
        for (int i = 0; i < n; i++) if (c[i].f == pf && c[i].b == pb && c[i].k == k) return c[i].s;
        D3D11_RASTERIZER_DESC d; memset(&d, 0, sizeof d);
        d.FillMode = D3D11_FILL_SOLID; d.CullMode = cull == 1 ? D3D11_CULL_FRONT : cull == 2 ? D3D11_CULL_BACK : D3D11_CULL_NONE;
        d.FrontCounterClockwise = ccw; d.DepthClipEnable = FALSE; d.ScissorEnable = TRUE; d.DepthBias = (INT)pb; d.SlopeScaledDepthBias = pf;
        ID3D11RasterizerState* r = NULL; dev->CreateRasterizerState(&d, &r);
        if (n < 64) c[n++] = {pf, pb, k, r}; else { static int nx; P& q = c[nx++ & 63]; if (q.s) q.s->Release(); q = {pf, pb, k, r}; }
        logf_("[POFS] factor %g bias %g fp %08x\n", pf, pb, g_reg[0x8E4 / 4]); return r;
    }
    if (!s[ccw][cull]) {
        D3D11_RASTERIZER_DESC d; memset(&d, 0, sizeof d);
        d.FillMode = D3D11_FILL_SOLID; d.CullMode = cull == 1 ? D3D11_CULL_FRONT : cull == 2 ? D3D11_CULL_BACK : D3D11_CULL_NONE;
        d.FrontCounterClockwise = ccw; d.DepthClipEnable = FALSE; d.ScissorEnable = TRUE;
        dev->CreateRasterizerState(&d, &s[ccw][cull]);
    }
    return s[ccw][cull];
}
static int g_lod;
static ID3D11SamplerState* sampler(uint32_t addr, uint32_t filter) {
    static ID3D11SamplerState* cc[5][3][3][3][2]; const int bi = g_lod; auto& c = cc[bi];   // g_lod: DLSS draws the scene smaller than the picture, so textures must be read as sharply as the picture needs
    static const float BIAS[5] = {0, -0.6f, -1.1f, -1.3f, -1.5f};
    auto m = [](uint32_t v) { return v == 2 ? 1 : (v == 1 || v == 0) ? 0 : 2; };
    int s = m(addr & 0xF), t = m((addr >> 8) & 0xF), rr = m((addr >> 16) & 0xF), lin = ((filter >> 24) & 0xF) == 2;
    static int force = -1; if (force < 0) force = GetFileAttributesA("point.txt") != INVALID_FILE_ATTRIBUTES;
    if (force) lin = 0;
    if (!c[s][t][rr][lin]) {
        static const D3D11_TEXTURE_ADDRESS_MODE M[3] = {D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_MIRROR, D3D11_TEXTURE_ADDRESS_CLAMP};
        D3D11_SAMPLER_DESC d; memset(&d, 0, sizeof d);
        d.Filter = lin ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_POINT; d.MaxAnisotropy = 16; d.MipLODBias = lin ? BIAS[bi] : 0;
        d.AddressU = M[s]; d.AddressV = M[t]; d.AddressW = M[rr]; d.MaxLOD = lin ? D3D11_FLOAT32_MAX : 0; d.ComparisonFunc = D3D11_COMPARISON_NEVER;
        dev->CreateSamplerState(&d, &c[s][t][rr][lin]);
    }
    return c[s][t][rr][lin];
}
// The camera of the 3D scene, recovered from a draw's own transform: four consecutive vertex constants r0..r3 with clip = (r0.v, r1.v, r2.v, r3.v).
// For an unscaled object r3.xyz is a unit vector, r0 / r1 are perpendicular to it with lengths 1/tan(half fov), and r2 = A * r3 + (0,0,0,B).
static uint64_t g_mirror_frame;
static bool cube_face(uint32_t off, uint32_t cw) { if (cw != 256) return false; for (auto& c : g_cubes) if (c.srv && c.w == 256 && (c.fmt & 3) == 1 && c.stride && off >= c.off && off < c.off + 6 * c.stride && (off - c.off) % c.stride == 0) return true; return false; }
static struct { float tx, ty, A, B, zo, zs; uint64_t frame; uint32_t at; } g_cam;   // depth buffer value = zoff + zscl * (A + B / viewz)
#include "grassz.inc"
#include "rtgi.inc"
#include "dxr.inc"
static bool dl_on();
#include "grade.inc"
#include "air.inc"
static void pres_base(Surf& s); static struct { volatile uint32_t at; ID3D11Texture2D* t; uint32_t w, h, pic; bool taken; } SNAP; static void snap_take(Surf& s);   // present.inc: a picture of My Page for the launcher
static bool pres_based(Surf& s);   // present.inc
static bool d_drop_later;   // new picture sizes from the next picture on
#include "dlss.inc"
#include "ssao.inc"
static void find_camera() {
    const float* K = (const float*)g_vconst; static uint32_t hint = 0; g_cam.at = ~0u;
    auto d3 = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    for (uint32_t n = 0; n < 508; n++) { uint32_t i = (hint + n) % 508; const float *a = K + i * 4, *b = a + 4, *c = a + 8, *d = a + 12;
        float dd = d3(d, d); if (!(fabsf(dd - 1) < 1e-3f)) continue;
        float aa = d3(a, a), bb = d3(b, b); if (!(aa > 0.2f && aa < 40000 && bb > 0.2f && bb < 40000)) continue;   // the TV cameras of the race intro zoom in to a few degrees
        if (fabsf(d3(a, d)) > 2e-3f * sqrtf(aa) || fabsf(d3(b, d)) > 2e-3f * sqrtf(bb) || fabsf(d3(a, b)) > 2e-3f * sqrtf(aa * bb)) continue;
        float A = d3(c, d), e[3] = {c[0] - A * d[0], c[1] - A * d[1], c[2] - A * d[2]}; if (d3(e, e) > 1e-5f) continue;
        float B = c[3] - A * d[3]; if (fabsf(B) < 1e-4f || fabsf(A) < 0.5f) continue;
        float vx, vy, sx, sy, cw = (float)(g_reg[0x200 / 4] >> 16), ch = (float)(g_reg[0x204 / 4] >> 16); memcpy(&vx, &g_reg[0xA20 / 4], 4); memcpy(&vy, &g_reg[0xA24 / 4], 4); memcpy(&sx, &g_reg[0xA30 / 4], 4); memcpy(&sy, &g_reg[0xA34 / 4], 4); sx = fabsf(sx); sy = fabsf(sy);
        hint = i; if (sx * 2 < 0.9f * cw || sy * 2 < 0.9f * ch) { g_mirror[0] = (vx - sx) / cw; g_mirror[1] = (vy - sy) / ch; g_mirror[2] = (vx + sx) / cw; g_mirror[3] = (vy + sy) / ch; g_mirror_frame = g_frame; return; }   // a view inside the picture: the mirror
        g_cam.tx = 1 / sqrtf(aa); g_cam.ty = 1 / sqrtf(bb); g_cam.A = A; g_cam.B = B; memcpy(&g_cam.zo, &g_reg[0xA28 / 4], 4); memcpy(&g_cam.zs, &g_reg[0xA38 / 4], 4); g_cam.frame = g_frame; g_cam.at = i; if (g_mirror_frame != g_frame) memset(g_mirror, 0, sizeof g_mirror);
        static int nl; if (nl++ < 12) logf_("[CAM] c%u tanx %.4f tany %.4f A %.6f B %.5f zoff %g zscl %g fp %08x\n", i, g_cam.tx, g_cam.ty, A, B, *(float*)&g_reg[0xA28 / 4], *(float*)&g_reg[0xA38 / 4], g_reg[0x8E4 / 4]);
        return; }
}
// The race scene is 2x MSAA horizontally only (2560x1080): add vertical supersampling there (GT5P_NOSSY=1 turns it off).
// Everything the guest sees is unchanged (rows are subsampled on readback; the game's own downsample pass bilinear-averages row pairs).
// The composited 1920x1080 picture (scene resolve + HUD) is drawn at g_res times that size, so the 2560x2160 scene keeps its detail up to
// the screen (--res=2, ini res=). The race scene itself can also be widened: --ssx=2 renders it at 5120x2160.
// Sharper sun shadows (--shadowres=1..4): the game draws all cars and scenery as seen from the sun into a 1024x1024 depth map; here it is drawn that many times larger.
// Sharper car reflections (--cuberes=1..4): the surroundings of the car, 6 pictures of 256x256 that paint, glass and chrome reflect. The faces are recognised once the cube has been sampled.
static int g_shres = -1, g_cuberes = -1; static bool cube_face(uint32_t off, uint32_t cw);
static int opt_scale(int& v, const char* key, int def) { if (v < 0) { const char* p = strstr(opts(), key); size_t n = strlen(key); v = !p ? def : p[n] == '=' ? atoi(p + n + 1) : 1; if (v < 1) v = 1; if (v > 4) v = 4; } return v; }
static int shadowres() { return opt_scale(g_shres, "--shadowres", 4); }
static float softsh() { if (g_softsh < 0) g_softsh = opt_real("--shadowsoft", 0, 1, 2); return g_softsh; }
static int cuberes() { return opt_scale(g_cuberes, "--cuberes", 4); }
static bool shadow_pass() { uint32_t f = g_reg[0x208 / 4]; return !((f >> 12) & 0xF) && g_reg[0x200 / 4] >> 16 == 1024 && g_reg[0x204 / 4] >> 16 == 1024 && ((g_reg[0x220 / 4] & 0xF) == 0 || ((g_reg[0x20C / 4] & 0xFFFFFF) <= 64 && ((f >> 8) & 0xF) != 2)); }
static void scale_of(float* hs, float* vs) {
    uint32_t f = g_reg[0x208 / 4], a = (f >> 12) & 0xF; *hs = *vs = 1;
    if (shadow_pass()) { *hs = *vs = shadowres(); return; }
    if (!a && cube_face(g_reg[0x210 / 4] & 0x0FFFFFFF, g_reg[0x200 / 4] >> 16)) { *hs = *vs = cuberes(); return; }
    if (a == 3) { if (!dl_scale(hs, vs)) { *hs = g_ssx; *vs = g_ssy; } return; }
    if (!a && (f & 0x1F) == 8 && (*hs = *vs = crowd_scale(g_reg[0x200 / 4] >> 16, g_reg[0x204 / 4] >> 16)) > 1) return;
    if (g_res <= 1 || a || ((f >> 8) & 0xF) == 2 || (f & 0x1F) == 3 || !g_dispw) return;
    uint32_t cw = g_reg[0x200 / 4] >> 16, ch = g_reg[0x204 / 4] >> 16, pitch = g_reg[0x20C / 4] & 0xFFFFFF, off = g_reg[0x210 / 4] & 0x0FFFFFFF;
    if (cw == g_dispw && ch == g_disph) { *hs = *vs = off == 0x01980000 && g_ssx > 1 ? 2 * g_res : g_res; return; }   // the 3D scene of the menus (showroom, garage) has no anti-aliasing of its own: draw it at twice the picture's size, its copy to the screen averages 2x2
    for (auto& s : g_surf) if (s.used && !s.depth && s.off == off && s.pitch == pitch && surf_hs(s) > 1 && cw <= surf_wg(s) && ch <= surf_hg(s)) { *hs = s.hs; *vs = s.vs; return; }   // smaller clip on the same picture
}
static void aa_of(float* ax, float* ay, float* hs, float* vs) { uint32_t a = (g_reg[0x208 / 4] >> 12) & 0xF; scale_of(hs, vs); *ax = (a >= 3 && a <= 5 ? 2 : 1) * *hs; *ay = (a == 4 || a == 5 ? 2 : 1) * *vs; }

static uint32_t g_drawseq; static VSEntry* g_drawvs;   // vertex program of the draw being rendered (g_curvs belongs to the thread that calls gpu_vp)
#include "damage.inc"
static ID3D11Buffer *g_mvb, *g_mib; static int g_mbase;   // stored vertices / triangles of this draw (gpu_draw2), added to every index
// GT5P_SLOWLOG=1: every draw that keeps the renderer thread longer than 2 ms goes to the log, with the part that took the time
static double ms_now() { static LARGE_INTEGER f; LARGE_INTEGER t; if (!f.QuadPart) QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return t.QuadPart * 1000.0 / f.QuadPart; }
static void r_draw(const void* verts, uint32_t nv, const uint32_t* tris, uint32_t ntris, const FPIns* fp, int nfp) { static const bool sl = getenv("GT5P_SLOWLOG") != NULL; double T0 = sl ? ms_now() : 0, T1 = 0, T2 = 0; uint32_t tex0 = g_prof.decodes;
    if (!ntris || (!nv && !g_mvb) || !nfp) return;
    Timer tm(g_prof.draw); g_prof.draws++; g_drawseq++;
    uint32_t sfmt = g_reg[0x208 / 4], pitch = g_reg[0x20C / 4] & 0xFFFFFF, off = g_reg[0x210 / 4] & 0x0FFFFFFF;
    uint32_t cw = g_reg[0x200 / 4] >> 16, ch = g_reg[0x204 / 4] >> 16; if (!pitch || !cw || !ch) return;
    float ax, ay, hs, vs; aa_of(&ax, &ay, &hs, &vs); const uint32_t gw = cw, gh = ch; cw = rnd(cw * ax); ch = rnd(ch * ay);
    if (cw > 8192 || ch > 8192) return;
    Surf* rt = target_surface(off, pitch, sfmt, cw, ch, vs, hs); if (!rt) return;
    bool zbuf = ((sfmt >> 5) & 7) == 2;
    uint32_t zoff = g_reg[0x214 / 4] & 0x0FFFFFFF, zp = g_reg[0x22C / 4] & 0xFFFFFF;
    if (!zp || !zoff) zbuf = false;
    bool zt = zbuf && (g_reg[0xA74 / 4] & 1), zw = g_reg[0xA70 / 4] & 1, st = zbuf && (g_reg[0x328 / 4] & 1);
    Surf* ds = (zt || st) ? depth_surface(zoff, rt->w, rt->h, surf_vs(*rt), surf_hs(*rt)) : NULL;
    const bool menu3d = off == 0x01980000 && !((sfmt >> 12) & 0xF) && gw == g_dispw && gh == g_disph;   // the 3D scene of the menus (My Page, showroom, garage): no anti-aliasing of its own
    if (ds && zw && (uint64_t)surf_wi(*ds) * surf_hi(*ds) >= 1500000 && ds->w != ds->h) { g_scene_ds = ds; g_scene_ds_frame = g_frame; if (ntris > 20 && (((sfmt >> 12) & 0xF) == 3 || menu3d)) { find_camera(); if (g_drawvs && !g_drawvs->car) air_axes(ntris); } else g_cam.at = ~0u; }

    PSEntry* ps = get_ps(fp, nfp); if (!ps || !ps->ps || !g_drawvs || !g_drawvs->vs) return;
    if (g_dbg) {
        int k = (int)g_dbgr.n++; uint32_t key = (uint32_t)(ps->key ^ ps->key >> 32);
        if (g_dbgr.rec == 1) { DDraw d; memset(&d, 0, sizeof d); d.rt = off; d.w = cw; d.h = ch; d.z = zbuf ? zoff : 0; d.fp = key; d.tris = ntris; d.mask = ps->texmask; d.blend = g_reg[0x310 / 4] & 1; d.vb = g_reg[0x1680 / 4]; { static const uint16_t q[8] = {0xA74, 0xA70, 0xA6C, 0x328, 0x330, 0x334, 0x338, 0x340}; for (int k = 0; k < 8; k++) d.zs[k] = g_reg[q[k] / 4]; memcpy(d.vz, &g_reg[0xA28 / 4], 4); memcpy(d.vz + 1, &g_reg[0xA38 / 4], 4); const float* K = (const float*)g_vconst; auto d3 = [K](int a, int b) { return K[a] * K[b] + K[a + 1] * K[b + 1] + K[a + 2] * K[b + 2]; }; float w = d3(12, 12); if (w > 1e-9f) { float A = d3(8, 12) / w; d.cam[0] = sqrtf(w); d.cam[1] = sqrtf(d3(0, 0) / w); d.cam[2] = sqrtf(d3(4, 4) / w); d.cam[3] = A; d.cam[4] = K[11] - A * K[15]; d.cam[5] = K[15]; } } for (int u = 0; u < 16; u++) d.tex[u] = g_tex[u][0]; g_dbgr.log.push_back(d); }
        if ((k >= g_dbgr.lo && k <= g_dbgr.hi) || (g_dbgr.fp && key == g_dbgr.fp) || (g_dbgr.limit && k >= (int)g_dbgr.limit)) return;
    }
    { static int on = -1; if (on < 0) on = getenv("GT5P_PASSLOG") != NULL; static uint32_t lo = 1, lp, cnt; if (on) {   // debug: one line per run of draws into the same target
        cnt++; uint32_t kfp = cw * ch > 200000 && ntris > 4 ? 0 : g_reg[0x8E4 / 4]; if (off != lo || kfp != lp) { char b[640]; int k = snprintf(b, sizeof b, "[PASS] draw %u rt %08x p%x fmt %x %ux%u (ax %g ay %g) z %08x tris %u fp %08x blend %u |", g_prof.draws, off, pitch, sfmt, cw, ch, ax, ay, zbuf ? zoff : 0, ntris, g_reg[0x8E4 / 4], g_reg[0x310 / 4] & 1);
            for (int u = 0; u < 16; u++) if (ps->texmask >> u & 1) k += snprintf(b + k, sizeof b - k, " u%d %s%08x f%02x %ux%u", u, (g_tex[u][1] & 3) == 1 ? "L" : "M", g_tex[u][0], (g_tex[u][1] >> 8) & 255, g_tex[u][6] >> 16, g_tex[u][6] & 0xFFFF);
            b[k++] = '\n'; DWORD w; WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, k, &w, NULL); lo = off; lp = kfp; cnt = 0; } } }
    if (off == 0x01980000) gz_draw(ds, (uint32_t)(ps->key ^ ps->key >> 32) == GRASS_KEY);
    int tag = -2;   // object number for DLSS
    if (((sfmt >> 12) & 0xF) == 3 && dl_on()) { dl_begin(ds, cw, ch); tag = dl_object(rt, ax, ay, ntris, nv, g_drawvs->key, ps->key); if (st && (g_reg[0x330 / 4] & 7) == 7) st = false; }
    g_lod = tag >= 0 ? dl_opt() : 0;
    if (g_kc_dirty) { put(g_cbc, g_vconst, 512 * 16); g_kc_dirty = false; }

    // shader resources
    bool shrink = false, scene0 = false, scene1 = false;   // unit 0 is the 3D scene being copied to the picture
    ID3D11ShaderResourceView *zv[16] = {}, *cv[16] = {}, *vv[16] = {}; ID3D11ShaderResourceView* srv[16]; ID3D11SamplerState* smp[16]; ID3D11Texture2D* tmp[16]; ID3D11ShaderResourceView* tmpv[16]; int ntmp = 0;
    struct { uint32_t remap[16]; float tscale[64]; uint32_t afunc; float aref; uint32_t out32, pad, nodiff, pad3[3]; } S; memset(&S, 0, sizeof S);
    for (int u = 0; u < 16; u++) {
        srv[u] = g_black; smp[u] = sampler(g_tex[u][2], g_tex[u][5]); S.remap[u] = 0xAAE4; S.tscale[u * 4] = S.tscale[u * 4 + 1] = 1;
        if (!(ps->texmask & (1u << u))) continue;
        uint32_t fmt = g_tex[u][1], w = g_tex[u][6] >> 16, h = g_tex[u][6] & 0xFFFF;
        if (!fmt || !w || !h || w > 4096 || h > 4096) continue;
        uint32_t toff = g_tex[u][0], f = (fmt >> 8) & 0xFF, ft = f & 0x1F; bool un = f & 0x40;
        S.remap[u] = g_tex[u][4] & 0xFFFF;
        { uint32_t tf = ((g_tex[u][1] >> 8) & 0xFF) & ~0x60u;   // gamma (address reg bits 20-23) only on 8-bit/DXT formats
          if ((tf >= 0x81 && tf <= 0x88) || tf == 0x8B || tf == 0x8D || tf == 0x8E || tf == 0x8F || tf == 0x97 || tf == 0x9D || tf == 0x9E) S.remap[u] |= ((g_tex[u][2] >> 20) & 0xF) << 16; }
        if (ft < 0x1A || ft == 0x1D || ft == 0x1E) for (int i = 0; i < 4; i++) if ((g_tex[u][4] >> (8 + 2 * i)) & 3) S.remap[u] |= 1u << (20 + ((i + 3) & 3));   // _bx2 mask: not float formats, not constant-zero outputs
        { static int on = -1; if (on < 0) on = getenv("GT5P_DIMLOG") != NULL; if (on && ((fmt & 4) || ((fmt >> 4) & 0xF) != 2)) {
            static uint32_t seen[512][2]; static int ns; bool kn = false; for (int i = 0; i < ns; i++) kn |= seen[i][0] == toff && seen[i][1] == fmt;
            if (!kn && ns < 512) { seen[ns][0] = toff; seen[ns++][1] = fmt; bool sf = false; for (auto& q : g_surf) sf |= q.used && !q.depth && q.off == toff && (fmt & 3) == 1;
                logf_("[DIM] fp %08x u%d off %08x fmt %08x (%s dim %u mips %u) %ux%u ctl3 %08x addr %08x surf %d\n", g_reg[0x8E4 / 4], u, toff, fmt, fmt & 4 ? "cube" : "-", (fmt >> 4) & 15, (fmt >> 16) & 15, w, h, g_reg[0x1840 / 4 + u], g_tex[u][2], sf); } } }
        if ((fmt & 4) && w == h && !nofix('c')) { if ((cv[u] = cube_texture(u, toff, fmt, w, rt))) { S.pad3[1] |= 1u << u; continue; } }
        if (!(fmt & 4) && ((fmt >> 4) & 0xF) == 3 && !nofix('v')) { uint32_t c3 = g_reg[0x1840 / 4 + u], ea = to_ea((fmt & 3) == 1, toff);
            if (ea && (c3 >> 20) > 1 && (vv[u] = volume_texture(ea, fmt, w, h, c3 >> 20, c3 & 0xFFFFF))) { S.pad3[1] |= 1u << (16 + u); continue; } }
        if ((fmt & 3) == 1 && (ft == 0x10 || ft == 0x11) && shadowcmp_on()) {   // depth-format texture = shadow map: compare against the live depth surface
            Surf* zs = NULL; for (auto& s : g_surf) if (s.used && s.depth && s.off == toff && (!zs || s.stamp > zs->stamp)) zs = &s;
            if (zs && zs->zsrv) {
                zv[u] = zs->zsrv; S.pad3[0] |= 1u << u;
                S.tscale[u * 4] = un ? 1.f / w : 1.f; S.tscale[u * 4 + 1] = un ? 1.f / h : 1.f;
                S.tscale[u * 4 + 2] = (float)((g_tex[u][2] >> 28) & 7); S.tscale[u * 4 + 3] = ((g_tex[u][5] >> 24) & 0xF) == 2 ? 1.f : 0.f;
                if (u == 13) g_sun_ms = GetTickCount64();
                if (u == 13 && softsh() > 0 && S.tscale[u * 4 + 3] > 0) S.tscale[u * 4 + 3] = 1 + rnd(softsh() * 16) + (dl_on() ? (g_frame & 7) / 8.f : 0);   // see SOFT_SRC
                static int nl; if (nl++ < 40) logf_("[SHADOW] u%d depth tex %08x %ux%u zfunc %u lin %g surf %ux%u addr %08x ctl0 %08x ctl1 %08x filt %08x border %08x fp %08x\n", u, toff, w, h, (unsigned)S.tscale[u * 4 + 2], S.tscale[u * 4 + 3], zs->w, zs->h, g_tex[u][2], g_tex[u][3], g_tex[u][4], g_tex[u][5], g_tex[u][7], g_reg[0x8E4 / 4]);
                if (getenv("GT5P_SHDUMP")) { static int dumped; if (!dumped++) {   // debug: write the shadow depth map as shadowmap.pgm (24-bit depth -> 8 bit) + stats
                    D3D11_TEXTURE2D_DESC dd; zs->t->GetDesc(&dd); dd.Usage = D3D11_USAGE_STAGING; dd.BindFlags = 0; dd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ID3D11Texture2D* st = NULL;
                    if (SUCCEEDED(dev->CreateTexture2D(&dd, NULL, &st))) { ctx->CopyResource(st, zs->t); D3D11_MAPPED_SUBRESOURCE mp;
                        if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &mp))) { uint32_t mn = 0xFFFFFF, mxv = 0, nfar = 0; std::vector<uint8_t> img(dd.Width * dd.Height);
                            for (uint32_t y = 0; y < dd.Height; y++) for (uint32_t x = 0; x < dd.Width; x++) { uint32_t v = ((uint32_t*)((uint8_t*)mp.pData + y * mp.RowPitch))[x] & 0xFFFFFF; if (v >= 0xFFFFF0) nfar++; else { if (v < mn) mn = v; if (v > mxv) mxv = v; } img[y * dd.Width + x] = (uint8_t)(v >> 16); }
                            logf_("[SHDUMP] %ux%u min %06x max(non-far) %06x far %u of %u\n", dd.Width, dd.Height, mn, mxv, nfar, dd.Width * dd.Height);
                            FILE* fo = fopen("shadowmap.pgm", "wb"); if (fo) { fprintf(fo, "P5 %u %u 255\n", dd.Width, dd.Height); fwrite(img.data(), 1, img.size(), fo); fclose(fo); }
                            ctx->Unmap(st, 0); } st->Release(); } } }
                continue;
            }
        }
        Surf* ts = NULL;
        if ((fmt & 3) == 1) for (auto& s : g_surf) if (s.used && !s.depth && s.off == toff) { ts = &s; break; }
        if (ts && !surf_valid(*ts)) ts = NULL;
        if ((fmt & 3) == 1 && ft == 5) {
            Surf* zs = NULL; for (auto& s : g_surf) if (s.used && s.depth && s.off == toff && (!zs || s.stamp > zs->stamp)) zs = &s;
            if (zs && (!ts || zs->stamp > ts->stamp)) {
                ID3D11ShaderResourceView* a = depth_alias(*zs);
                if (a) { srv[u] = a; S.tscale[u * 4] = (un ? 1.f : (float)w) / surf_wg(*zs); S.tscale[u * 4 + 1] = (un ? 1.f : (float)h) / surf_hg(*zs); continue; }
            }
        }
        if (ts && !((ft == 5 && surf_bpp(*ts) == 4) || (ft == 4 && surf_bpp(*ts) == 2))) { surf_readback(*ts); ts = NULL; }
        if (ts) {
            if (u == 0 && ts != rt && ts->off == 0x01980000 && !((ts->sfmt >> 12) & 0xF) && surf_hs(*ts) > g_res) shrink = true;   // to the picture, and the small copy for its depth blur
            if (ts != rt && gw == g_dispw && gh == g_disph) { if (((ts->sfmt >> 12) & 0xF) == 3) { g_race_frame = g_frame; if (u == 0) scene0 = true; ssao_apply(*ts); rt_apply(*ts); air_apply(*ts); grade_apply(*ts); dl_apply(*ts); } else if (u == 0 && ts->off == 0x01980000 && ntris <= 2) { scene1 = true; { static const char* fd = getenv("GT5P_SCENEDUMP"); if (fd) pres_dump(ts->t, fd); }   // debug: the 3D scene of the menus as .bmp, before the effects
                ssao_apply(*ts); rt_apply(*ts); grade_apply(*ts); } }   // the game composites its finished 3D scene into the picture
            if (ts == rt) {   // feedback: sample a copy
                D3D11_TEXTURE2D_DESC d; ts->t->GetDesc(&d); d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (SUCCEEDED(dev->CreateTexture2D(&d, NULL, &tmp[ntmp]))) { ctx->CopyResource(tmp[ntmp], ts->t); dev->CreateShaderResourceView(tmp[ntmp], NULL, &tmpv[ntmp]); srv[u] = tmpv[ntmp]; ntmp++; }
            } else srv[u] = dl_picture(*ts);
            S.tscale[u * 4] = (un ? 1.f : (float)w) / surf_wg(*ts); S.tscale[u * 4 + 1] = (un ? 1.f : (float)h) / surf_hg(*ts);
            if (ntris <= 6 && (w < (uint32_t)surf_wg(*ts) || h < (uint32_t)surf_hg(*ts)) && (g_tex[u][2] & 0xF) == 3 && ((g_tex[u][2] >> 8) & 0xF) == 3) {   // see sub_prog
                const float lx = (float)w - 0.5f * surf_wg(*ts) / ts->w, ly = (float)h - 0.5f * surf_hg(*ts) / ts->h; S.tscale[u * 4 + 2] = un ? lx : lx / w; S.tscale[u * 4 + 3] = un ? ly : ly / h; }
            { static const char* want = getenv("GT5P_TDBG"); static int nt; if (want && strtoul(want, NULL, 16) == g_reg[0x8E4 / 4] && nt++ < 8) logf_("[TDBG] vp %016llx u%d surf %08x %dx%d (tex %ux%u) ts==rt %d tscale %g %g\n", g_drawvs ? (unsigned long long)g_drawvs->key : 0ull, u, ts->off, ts->w, ts->h, w, h, ts == rt, S.tscale[u * 4], S.tscale[u * 4 + 1]); }
        } else {
            { static const char* want = getenv("GT5P_TDBG"); static int nt; if (want && strtoul(want, NULL, 16) == g_reg[0x8E4 / 4] && nt++ < 8) logf_("[TDBG] u%d no surface for %08x fmt %08x (%ux%u) ctl0 %08x\n", u, toff, fmt, w, h, g_tex[u][3]); }
            Surf* in = NULL;
            if ((fmt & 3) == 1 && ft == 5 && (f & 0x20)) {
                uint32_t tp = g_reg[0x1840 / 4 + u] & 0xFFFFF;
                Surf* best = NULL;   // several surfaces can cover this memory (old taller ones from earlier screens): take the one drawn last, as the game measures into it
                for (auto& c : g_surf) if (c.used && c.dirty && !c.depth && !surf_swz(c) && surf_vs(c) == surf_hs(c) && surf_bpp(c) == 4 && c.pitch == tp && toff > c.off && toff < c.off + surf_bytes(c) && (!best || c.stamp > best->stamp)) best = &c;
                if (best) { Surf& s = *best;
                    uint32_t x0 = (toff - s.off) % tp / 4, y0 = (toff - s.off) / tp;
                    const float k = surf_hs(s);   // drawn k times larger (car reflections)
                    if ((x0 + w) * k <= s.w && (y0 + h) * k <= s.h) {
                        D3D11_TEXTURE2D_DESC d; s.t->GetDesc(&d); d.Width = rnd(w * k); d.Height = rnd(h * k); d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                        if (SUCCEEDED(dev->CreateTexture2D(&d, NULL, &tmp[ntmp]))) {
                            D3D11_BOX bx = {rnd(x0 * k), rnd(y0 * k), 0, rnd(x0 * k) + d.Width, rnd(y0 * k) + d.Height, 1};
                            ctx->CopySubresourceRegion(tmp[ntmp], 0, 0, 0, 0, s.t, 0, &bx);
                            dev->CreateShaderResourceView(tmp[ntmp], NULL, &tmpv[ntmp]); srv[u] = tmpv[ntmp]; ntmp++; in = &s;
                        }
                    }
                }
            }
            if (in) { if (un) { S.tscale[u * 4] = 1.f / w; S.tscale[u * 4 + 1] = 1.f / h; } continue; }
            uint32_t ea = to_ea((fmt & 3) == 1, toff);
            srv[u] = ea ? mem_texture(u, ea, fmt, w, h) : g_magenta;
            { static const char* fw = getenv("GT5P_TEXWHITE"); if (fw && (uint32_t)atoi(fw) == (uint32_t)u) srv[u] = g_magenta; }   // debug: force one unit to (1,0,1,1)
            { static const char* want = getenv("GT5P_TEXDUMP"); static int nl; if (want && strtoul(want, NULL, 16) == ea && nl++ < 4) logf_("[TEXDUMP] fp %08x u%d fmt %08x addr %08x ctl0 %08x remap %08x filter %08x\n", g_reg[0x8E4 / 4], u, fmt, g_tex[u][2], g_tex[u][3], g_tex[u][4], g_tex[u][5]); }
            if (un) { S.tscale[u * 4] = 1.f / w; S.tscale[u * 4 + 1] = 1.f / h; }
        }
    }
    if ((uint32_t)(ps->key ^ ps->key >> 32) == SMOKE_KEY) {
        const float* A = AIR.ax; float v[3], l = 0; for (int i = 0; i < 3; i++) { v[i] = A[i] * AIR.sun[0] + A[3 + i] * AIR.sun[1] + A[6 + i] * AIR.sun[2]; l += v[i] * v[i]; } l = sqrtf(l); const bool ok = AIR.sunf && AIR.sunf + 6000 > g_frame && l > 0.5f;
        for (int i = 0; i < 3; i++) S.tscale[48 + i] = ok ? v[i] / l : i == 1; S.tscale[51] = 1; ID3D11ShaderResourceView* nz = smoke_noise(); ctx->PSSetShaderResources(70, 1, &nz);
        static uint32_t again; if (g_dbg && g_dbg->knob[5] != again) { again = g_dbg->knob[5]; g_pskey = SMOKE_KEY; uint32_t tm; ID3D11PixelShader* p = build_ps(fp, nfp, &tm, (void* volatile*)&ps->ps); if (p) ps->ps = p; }
    }
    if (ps->sun >= 0 && ps->sun < nfp) air_sun((const float*)fp[ps->sun].k);
    const bool dmg = dmg_draw(g_drawvs->car); if (dmg) dmg_programs(g_drawvs, ps, fp, nfp);
    const bool coat = ps->paint && paint_on() && (g_drawvs->attrmask & 0x82) != 0x82;   // bone weights and numbers = a person: the overalls of the pit crew use the same program as car paint and looked like plastic
    if (coat) S.pad3[0] |= (uint32_t)(paint_str() * 63) << 24;   // bits 24-30; 31 = fogfix
    S.afunc = (g_reg[0x304 / 4] & 1) ? (g_reg[0x308 / 4] & 7) : 7; S.aref = (g_reg[0x30C / 4] & 0xFF) / 255.f; S.out32 = (g_reg[0x1D60 / 4] & 0x40) != 0; S.pad = g_reg[0x1FEC / 4] != 0;
    // alpha-to-coverage (AA control 0x1D7C bit 4) on a multisampled target: we render without MSAA, so approximate it with an ordered 2x2 alpha threshold
    if (S.afunc == 7 && (g_reg[0x1D7C / 4] & 0x11) == 0x11 && (g_reg[0x208 / 4] & 0xF000) && !(g_reg[0x310 / 4] & 1) && !getenv("GT5P_NOA2C")) S.afunc = 8;
    // alpha-to-coverage bit without multisampling (My Page tree cards: 0x1D7C = ffff0010, 1-sample target, no blend): one sample's
    // coverage is alpha >= 0.5. Without this the cards' transparent texels (rgb premultiplied to 0) wrote opaque black panels over the sky.
    else if (S.afunc == 7 && (g_reg[0x1D7C / 4] & 0x10) && !(g_reg[0x310 / 4] & 1) && !getenv("GT5P_NOA2C")) { S.afunc = 6; S.aref = 0.5f; }
    S.pad3[2] = rnd(hs * 48) | rnd(vs * 48) << 8;
    if (fogfix_on()) S.pad3[0] |= 1u << 31;
    if ((g_res > 1 && scene0 || shrink) && !nofix('r')) S.pad3[2] |= 1u << 16;   // the scene copy: see RESOLVE_SRC
    S.nodiff = !(g_reg[0x1FF4 / 4] & 1) && getenv("GT5P_NODIFF");   // experiment: COL0 = 1 when the VP does not output front diffuse (no visible effect, off)
    if (sl) T1 = ms_now();
    put(g_cbs, &S, sizeof S);
    { static float K[2048 * 4]; int n = nfp < 2048 ? nfp : 2048; for (int i = 0; i < n; i++) memcpy(K + i * 4, fp[i].k, 16);
      static float last[2048 * 4]; static int ln; if (n > ln || memcmp(last, K, n * 16)) { put(g_cbk, K, n * 16); memcpy(last, K, n * 16); ln = n; } }
    { static const char* want = getenv("GT5P_KDUMP"); static int nk;   // debug: GT5P_KDUMP=05731581 logs that program's constants
      if (want && strtoul(want, NULL, 16) == g_reg[0x8E4 / 4] && nk++ < 8) for (int i = 0; i < nfp; i++) if (fp[i].has_k) logf_("[KDUMP] %08x K[%d] = %g %g %g %g\n", g_reg[0x8E4 / 4], i, fp[i].k[0], fp[i].k[1], fp[i].k[2], fp[i].k[3]); }
    float V[12]; memcpy(V, &g_reg[0xA20 / 4], 16); memcpy(V + 4, &g_reg[0xA30 / 4], 16); if (coat) V[7] = -12345; V[8] = (float)rt->w; V[9] = (float)rt->h; V[10] = (float)ax; V[11] = (float)ay;
    if (tag >= 0) { V[0] += DL.jx / ax; V[1] += DL.jy / ay; }
    put(g_cbv, V, sizeof V);

    const uint32_t vst = vstride_of(g_drawvs->attrmask); uint32_t vbytes = nv * vst, ibytes = ntris * 12;
    if (vbytes > VB_BYTES || ibytes > IB_BYTES) { static int nl; if (nl++ < 4) logf_("[GPU] draw too big for the vertex/index buffers: %u vertices, %u triangles (dropped)\n", nv, ntris); return; }
    g_vb_pos = (g_vb_pos + vst - 1) / vst * vst;   // whole vertices, so the buffer stays bound at offset 0
    D3D11_MAP vm = D3D11_MAP_WRITE_NO_OVERWRITE, im = D3D11_MAP_WRITE_NO_OVERWRITE;
    if (g_vb_pos + vbytes > VB_BYTES || !g_vb_pos) { g_vb_pos = 0; vm = D3D11_MAP_WRITE_DISCARD; }
    if (g_ib_pos + ibytes > IB_BYTES || !g_ib_pos) { g_ib_pos = 0; im = D3D11_MAP_WRITE_DISCARD; }
    D3D11_MAPPED_SUBRESOURCE m;
    if (!g_mvb) { if (FAILED(rctx->Map(g_vb, 0, vm, 0, &m))) return; memcpy((uint8_t*)m.pData + g_vb_pos, verts, vbytes); rctx->Unmap(g_vb, 0); }
    if (!g_mib) { if (FAILED(rctx->Map(g_ib, 0, im, 0, &m))) return; memcpy((uint8_t*)m.pData + g_ib_pos, tris, ibytes); rctx->Unmap(g_ib, 0); }
    ID3D11Buffer *dvb = g_mvb ? g_mvb : g_vb, *dib = g_mib ? g_mib : g_ib;

    // Bind only what changed since the last draw (GT5P_NOFIX=z = everything, every time). B = what the context holds, valid while g_bound.
    static struct { ID3D11RenderTargetView* rtv; ID3D11DepthStencilView* dsv; ID3D11ShaderResourceView* v[64]; ID3D11SamplerState* smp[16]; ID3D11BlendState* bs; float bf[4]; ID3D11DepthStencilState* dss; UINT sref;
        ID3D11RasterizerState* rs; float vw, vh; D3D11_RECT sr; ID3D11InputLayout* il; UINT stride; ID3D11Buffer *vb, *ib; ID3D11VertexShader* vs; ID3D11PixelShader* ps; } B;
    static const bool always = nofix('z'); const bool all = always || !g_bound;
    ID3D11DepthStencilView* dsv = ds ? ds->dsv : NULL; bool views = all;
    if (all || B.rtv != rt->rtv || B.dsv != dsv) {   // a new target may still be bound as a texture: the runtime would refuse it
        ID3D11ShaderResourceView* none[64] = {}; rctx->PSSetShaderResources(0, 64, none); rctx->OMSetRenderTargets(1, &rt->rtv, dsv); B.rtv = rt->rtv; B.dsv = dsv; views = true; }
    { uint32_t bc = g_reg[0x31C / 4], c1 = g_reg[0x314 / 4] & 0xFFFF, c2 = g_reg[0x318 / 4] & 0xFFFF; float al = (bc >> 24) / 255.f, bf[4] = {((bc >> 16) & 255) / 255.f, ((bc >> 8) & 255) / 255.f, (bc & 255) / 255.f, al};
      if (c1 == 0x8003 || c1 == 0x8004 || c2 == 0x8003 || c2 == 0x8004) bf[0] = bf[1] = bf[2] = al;
      static const char* nf = getenv("GT5P_NOFIX"); if (nf && strchr(nf, 'b')) bf[0] = bf[1] = bf[2] = bf[3] = 1;
      ID3D11BlendState* bs = blend_state(g_reg[0x324 / 4] != 0, surf_bpp(*rt) == 2);
      if (all || bs != B.bs || memcmp(bf, B.bf, 16)) { rctx->OMSetBlendState(bs, bf, 0xFFFFFFFF); B.bs = bs; memcpy(B.bf, bf, 16); } }
    { ID3D11DepthStencilState* q = ds_state(zt && ds, zw, st && ds, tag >= 0 && zt && zw && ds && !st);   /* transparent parts too: a car window that writes its distance but not its number moved with the road behind it (torn windows in generated pictures) */ UINT ref = tag >= 0 && !st ? (UINT)tag : g_reg[((g_reg[0x348 / 4] & 1) ? 0x354 : 0x334) / 4] & 0xFF; if (all || q != B.dss || ref != B.sref) { rctx->OMSetDepthStencilState(q, ref); B.dss = q; B.sref = ref; } }
    { ID3D11RasterizerState* q = rs_state(); if (all || q != B.rs) { rctx->RSSetState(q); B.rs = q; } }
    if (all || B.vw != (float)rt->w || B.vh != (float)rt->h) { D3D11_VIEWPORT vp = {0, 0, (float)rt->w, (float)rt->h, 0, 1}; rctx->RSSetViewports(1, &vp); B.vw = vp.Width; B.vh = vp.Height; }
    D3D11_RECT sr = {0, 0, (LONG)cw, (LONG)ch};
    uint32_t sc = g_reg[0x8C0 / 4], sd = g_reg[0x8C4 / 4];
    if (sc || sd) {
        LONG sx = rnd((sc & 0xFFFF) * ax), sw = rnd(((sc & 0xFFFF) + (sc >> 16)) * ax) - sx, sy = rnd((sd & 0xFFFF) * ay), sh = rnd(((sd & 0xFFFF) + (sd >> 16)) * ay) - sy;
        if (sr.left < sx) sr.left = sx; if (sr.top < sy) sr.top = sy; if (sr.right > sx + sw) sr.right = sx + sw; if (sr.bottom > sy + sh) sr.bottom = sy + sh;
    }
    if (all || memcmp(&sr, &B.sr, sizeof sr)) { rctx->RSSetScissorRects(1, &sr); B.sr = sr; }
    { ID3D11InputLayout* q = input_layout(g_drawvs->attrmask); if (all || q != B.il) { rctx->IASetInputLayout(q); B.il = q; } }
    if (all) { rctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11Buffer *vcb[2] = {g_cbv, g_cbc}, *cbs[2] = {g_cbk, g_cbs}; rctx->VSSetConstantBuffers(0, 2, vcb); rctx->PSSetConstantBuffers(0, 2, cbs); if (g_dmgcb) { rctx->VSSetConstantBuffers(3, 1, &g_dmgcb); rctx->PSSetConstantBuffers(3, 1, &g_dmgcb); } }
    if (all || dib != B.ib) { rctx->IASetIndexBuffer(dib, DXGI_FORMAT_R32_UINT, 0); B.ib = dib; }
    { UINT stride = vst, voffs = 0; if (all || stride != B.stride || dvb != B.vb) { rctx->IASetVertexBuffers(0, 1, &dvb, &stride, &voffs); B.stride = stride; B.vb = dvb; } }   // the position itself goes into the draw call
    { ID3D11VertexShader* q = dmg && g_drawvs->dvs ? g_drawvs->dvs : g_drawvs->vs; if (all || B.vs != q) { rctx->VSSetShader(q, NULL, 0); B.vs = q; } }
    { ID3D11PixelShader* q = dmg && ps->dps ? ps->dps : ps->ps; if (all || B.ps != q) { rctx->PSSetShader(q, NULL, 0); B.ps = q; } }
    { ID3D11ShaderResourceView* v[64]; memcpy(v, srv, sizeof srv); memcpy(v + 16, zv, sizeof zv); memcpy(v + 32, cv, sizeof cv); memcpy(v + 48, vv, sizeof vv);
      for (int g = 0; g < 64; g += 16) { int lo = 0, hi = 15; if (!views) { while (lo < 16 && v[g + lo] == B.v[g + lo]) lo++; if (lo == 16) continue; while (v[g + hi] == B.v[g + hi]) hi--; } rctx->PSSetShaderResources(g + lo, hi - lo + 1, v + g + lo); }
      memcpy(B.v, v, sizeof v); }
    { int lo = 0, hi = 15; if (!all) { while (lo < 16 && smp[lo] == B.smp[lo]) lo++; while (hi > lo && smp[hi] == B.smp[hi]) hi--; } if (lo < 16) { rctx->PSSetSamplers(lo, hi - lo + 1, smp + lo); memcpy(B.smp, smp, sizeof smp); } }
    g_bound = true;
    bool so = false; if (ds && zt && (((sfmt >> 12) & 0xF) == 3 || menu3d)) {   // the ray-traced world: solid triangles seen by the main camera
        float vsx, vsy; memcpy(&vsx, &g_reg[0xA30 / 4], 4); memcpy(&vsy, &g_reg[0xA34 / 4], 4);
        if (fabsf(vsx) * 2 * ax >= 0.9f * cw && fabsf(vsy) * 2 * ay >= 0.9f * ch) so = dxr_begin(rt, ds, ntris, zw && !(g_reg[0x310 / 4] & 1) && S.afunc == 7 && g_reg[0x324 / 4], (S.pad3[1] & 0xFFFF) != 0 && g_drawvs && g_drawvs->car); }   // shop windows and facades have environment maps too: only cars mirror
    if (sl) T2 = ms_now();
    if (scene1) SNAP.pic = SNAP.at ? rt->off + 1 : 0; else if (SNAP.pic == rt->off + 1 && (g_reg[0x310 / 4] & 1)) { snap_take(*rt); SNAP.pic = 0; }   // the first blended draw is the menu
    rctx->DrawIndexed(ntris * 3, g_mib ? 0 : g_ib_pos / 4, (g_mvb ? 0 : (INT)(g_vb_pos / vst)) + g_mbase); if (so) { dxr_end(); g_bound = false; } if (scene0 || (ntris == 2 && gw == g_dispw && gh == g_disph && !(g_reg[0x310 / 4] & 1) && pres_based(*rt))) pres_base(*rt);   // the scene copy only parks the raw scene at the right of the picture; the two opaque full-screen draws after it (exposure and depth effects, glow) make the picture
    if (sl) { double T3 = ms_now(); static int nl_; if (T3 - T0 > 2 && nl_++ < 3000) logf_("[SLOW] frame %llu draw %.1f ms: textures %.1f (%u decoded) buffers and state %.1f DrawIndexed %.1f  ps %016llx vs %p tris %u\n", (unsigned long long)g_frame, T3 - T0, T1 - T0, g_prof.decodes - tex0, T2 - T1, T3 - T2, (unsigned long long)ps->key, (void*)g_drawvs, ntris); }
    if (!g_mvb) g_vb_pos += (vbytes + 15) & ~15u; if (!g_mib) g_ib_pos += (ibytes + 15) & ~15u;
    if (cw && ch) { rt->dirty = true; rt->drawn = g_frame; if (g_reg[0x324 / 4]) rt->stamp = ++g_stamp; if (ds) ds->stamp = ++g_stamp; }
    for (int i = 0; i < ntmp; i++) { tmpv[i]->Release(); tmp[i]->Release(); }
}

static void r_clear(uint32_t mask) {
    uint32_t sfmt = g_reg[0x208 / 4], pitch = g_reg[0x20C / 4] & 0xFFFFFF, off = g_reg[0x210 / 4] & 0x0FFFFFFF;
    uint32_t cw = g_reg[0x200 / 4] >> 16, ch = g_reg[0x204 / 4] >> 16; if (!cw || !ch) return;
    float ax, ay, hs, vs; aa_of(&ax, &ay, &hs, &vs); auto lo16 = [](uint32_t r, float k) { return rnd((r & 0xFFFF) * k); }; auto len16 = [](uint32_t r, float k) { return rnd(((r & 0xFFFF) + (r >> 16)) * k) - rnd((r & 0xFFFF) * k); };
    uint32_t cx = lo16(g_reg[0x1D98 / 4], ax), cwid = len16(g_reg[0x1D98 / 4], ax), cy = lo16(g_reg[0x1D9C / 4], ay), chei = len16(g_reg[0x1D9C / 4], ay);
    cw = rnd(cw * ax); ch = rnd(ch * ay);
    if (cw > 8192 || ch > 8192) return;
    if (!cwid || !chei) { cx = cy = 0; cwid = cw; chei = ch; }
    {   // clears are limited by the scissor (the race masks its mirror with a scissored depth clear to 0)
        uint32_t sh = g_reg[0x8C0 / 4], sv = g_reg[0x8C4 / 4];
        if (sh >> 16 && sv >> 16) {
            uint32_t x0 = lo16(sh, ax), x1 = x0 + len16(sh, ax), y0 = lo16(sv, ay), y1 = y0 + len16(sv, ay), ex = cx + cwid, ey = cy + chei;
            if (x0 > cx) cx = x0; if (y0 > cy) cy = y0; if (x1 < ex) ex = x1; if (y1 < ey) ey = y1;
            if (ex <= cx || ey <= cy) return;
            cwid = ex - cx; chei = ey - cy;
        }
    }
    if (cx + cwid > cw) cwid = cw > cx ? cw - cx : 0; if (cy + chei > ch) chei = ch > cy ? ch - cy : 0;
    if (!cwid || !chei) return;
    Surf* rt = pitch ? target_surface(off, pitch, sfmt, cw, ch, vs, hs) : NULL; if (!rt) return;
    uint32_t zoff = g_reg[0x214 / 4] & 0x0FFFFFFF, zp = g_reg[0x22C / 4] & 0xFFFFFF;
    Surf* ds = (mask & 3) && zp && zoff ? depth_surface(zoff, rt->w, rt->h, surf_vs(*rt), surf_hs(*rt)) : NULL;
    bool colour = mask & 0xF0; if (!colour && !ds) return;
    uint32_t v = g_reg[0x1D90 / 4], zv = g_reg[0x1D8C / 4];
    float col[4] = {((v >> 16) & 255) / 255.f, ((v >> 8) & 255) / 255.f, (v & 255) / 255.f, (v >> 24) / 255.f};
    float z = (zv >> 8) / 16777215.f;
    bool full = !cx && !cy && cwid >= rt->w && chei >= rt->h;
    if (g_dbgr.rec == 1) { DDraw d; memset(&d, 0, sizeof d); d.fp = 0xC1EA0000 | mask; d.rt = g_reg[0x210 / 4]; d.w = cwid; d.h = chei; d.tris = zv; g_dbgr.log.push_back(d); }   // clears in the draw log
    UINT8 wm = 0; if (mask & 0x10) wm |= 1; if (mask & 0x20) wm |= 2; if (mask & 0x40) wm |= 4; if (mask & 0x80) wm |= 8;
    if (surf_bpp(*rt) == 2 && colour) { wm = 15; col[3] = 1; }
    if (colour) { rt->dirty = true; rt->drawn = g_frame; rt->stamp = ++g_stamp; }
    if (ds) ds->stamp = ++g_stamp;
    if (full && (!colour || wm == 15) && (!ds || (mask & 3) == 3)) {
        if (colour) ctx->ClearRenderTargetView(rt->rtv, col);
        if (ds) ctx->ClearDepthStencilView(ds->dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, z, zv & 0xFF);
        return;
    }
    static ID3D11BlendState* bs[16]; static ID3D11DepthStencilState* dss[4]; static ID3D11RasterizerState* rs;
    int cm = colour ? wm : 0, zm = ds ? (mask & 3) : 0;
    if (!bs[cm]) { D3D11_BLEND_DESC d; memset(&d, 0, sizeof d); d.RenderTarget[0].RenderTargetWriteMask = cm; dev->CreateBlendState(&d, &bs[cm]); }
    if (!dss[zm]) {
        D3D11_DEPTH_STENCIL_DESC d; memset(&d, 0, sizeof d);
        d.DepthEnable = zm & 1; d.DepthWriteMask = (zm & 1) ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO; d.DepthFunc = D3D11_COMPARISON_ALWAYS;
        d.StencilEnable = (zm & 2) != 0; d.StencilReadMask = d.StencilWriteMask = 0xFF;
        d.FrontFace = {D3D11_STENCIL_OP_REPLACE, D3D11_STENCIL_OP_REPLACE, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS}; d.BackFace = d.FrontFace;
        dev->CreateDepthStencilState(&d, &dss[zm]);
    }
    if (!rs) { D3D11_RASTERIZER_DESC d; memset(&d, 0, sizeof d); d.FillMode = D3D11_FILL_SOLID; d.CullMode = D3D11_CULL_NONE; d.ScissorEnable = TRUE; dev->CreateRasterizerState(&d, &rs); }
    float C[12] = {col[0], col[1], col[2], col[3], z}; put(g_cbv, C, sizeof C);
    ID3D11ShaderResourceView* none[16] = {}; ctx->PSSetShaderResources(0, 16, none);
    ctx->OMSetRenderTargets(1, &rt->rtv, ds ? ds->dsv : NULL);
    ctx->OMSetBlendState(bs[cm], NULL, 0xFFFFFFFF); ctx->OMSetDepthStencilState(dss[zm], zv & 0xFF); ctx->RSSetState(rs);
    D3D11_VIEWPORT vp = {0, 0, (float)rt->w, (float)rt->h, 0, 1}; ctx->RSSetViewports(1, &vp);
    D3D11_RECT sr = {(LONG)cx, (LONG)cy, (LONG)(cx + cwid), (LONG)(cy + chei)}; ctx->RSSetScissorRects(1, &sr);
    ctx->IASetInputLayout(NULL); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g_clear_vs, NULL, 0); ctx->PSSetShader(g_clear_ps, NULL, 0);
    ctx->VSSetConstantBuffers(0, 1, &g_cbv); ctx->PSSetConstantBuffers(0, 1, &g_cbv);
    ctx->Draw(3, 0);
}

// end of frame: bring the display buffer into guest memory for the window / dumps
static void dbg_draw_menu(ID3D11DeviceContext* c, ID3D11RenderTargetView* rt0, float vx, float vy, float vh);
static void msg_draw(ID3D11DeviceContext* c, ID3D11RenderTargetView* rt0, float vx, float vy, float vw, float vh);   // wheel.inc
#include "present.inc"
#include "debug.inc"
#include "wheel.inc"
#include "vram.inc"
static void r_flip(uint32_t off) {
    g_bound = false;
    if (g_dbg) { D.disp = NULL; D.dispoff = off; for (auto& s : g_surf) if (s.used && !s.depth && s.off == off) D.disp = &s; dbg_tick(true); }
    for (auto& s : g_surf) if (s.used && !s.depth && s.off == off) { if (surf_valid(s)) { static bool nodump; if (!(g_frame & 63)) nodump = GetFileAttributesA("quiet.txt") != INVALID_FILE_ATTRIBUTES;
        if (P.sc && (quiet() || nodump)) {} else if (g_async) surf_readback_async(s); else surf_readback(s);   // direct present: guest memory is only needed for debug dumps (gpu_sync fetches it on demand)
         pres_flip(s, g_dispw, g_disph, surf_vs(s), surf_hs(s)); } break; }
    { static const char* fd = getenv("GT5P_FULLDUMP"); if (fd) for (auto& s : g_surf) if (s.used && !s.depth && s.off == off) { pres_dump(s.t, fd); break; } }   // debug: full-resolution picture as .bmp
    g_frame++; tp_tick(); vram_tick(); { static bool was; bool now = dl_on(); if (now != was || d_drop_later) { was = now; d_drop_later = false; DL.frame = DL.began = 0; d_drop_surfaces(); } } dl_reflex_tick();
    g_prof.frames++;
    static uint64_t last; uint64_t now = qpc(); LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
    if (now - last > (uint64_t)fq.QuadPart * 2) {
        static int n; auto ms = [&](uint64_t t) { return (unsigned)(t * 1000 / fq.QuadPart); };
        if (last && n++ < 600 && !quiet()) { char b[256]; int k = snprintf(b, sizeof b, "[GPROF] %ums frames %u draws %u | draw %ums (tex %ums, %u decodes; compile %ums, %u) readback %ums x%u\n", ms(now - last), g_prof.frames, g_prof.draws, ms(g_prof.draw), ms(g_prof.tex), g_prof.decodes, ms(g_prof.compile), g_prof.compiles, ms(g_prof.readback), g_prof.readbacks);
            DWORD w; WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, k, &w, NULL); }
        last = now; memset(&g_prof, 0, sizeof g_prof);
    }
}
#include "mt.inc"
