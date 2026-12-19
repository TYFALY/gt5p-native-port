// D3D11 renderer for the RSX. Built as a separate DLL (gt5p_gpu.dll, mingw g++) because the game exe is freestanding.
// Vertex programs still run on the CPU (cheap); NV40 fragment programs are translated to HLSL and run on the GPU.
// Colour/depth surfaces live on the GPU, keyed by RSX local offset; guest memory is updated only when something
// needs the pixels there (display buffer at flip, or a surface re-read in a format we can't bind).
#define COBJMACROS
#include <vector>
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <stdlib.h>

static uint32_t *g_vpmem, *g_vconst;
static uint8_t* g_mem; static uint32_t* g_reg; static uint32_t (*g_tex)[8]; static uint32_t* g_io2ea;
static const uint32_t RSX_LOCAL = 0xC0000000u;
static ID3D11Device* dev; static ID3D11DeviceContext* ctx;
static uint32_t g_frame = 1;
static bool g_async;   // play mode: shaders compile on worker threads, display readback deferred (see gpu_async)
// per-second profile, printed from gpu_flip
struct Prof { uint64_t draw, tex, readback, compile; uint32_t draws, readbacks, compiles, decodes, frames; };
static Prof g_prof;
static uint64_t qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
struct Timer { uint64_t& acc; uint64_t t0; Timer(uint64_t& a) : acc(a), t0(qpc()) {} ~Timer() { acc += qpc() - t0; } };

static bool quiet() { static int q = -1; if (q < 0) q = strstr(GetCommandLineA(), "--play") != NULL; return q == 1; }   // --play: no debug output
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
    uint32_t vs;                           // extra vertical supersampling: h = guest rows * vs (guest memory only ever sees every vs-th row)
    ID3D11Texture2D* t; ID3D11RenderTargetView* rtv; ID3D11DepthStencilView* dsv; ID3D11ShaderResourceView* srv;
    ID3D11Texture2D* stage;
    uint64_t memhash; uint32_t checked;
    uint64_t stamp, astamp;                                  // last GPU write; write the alias texture was built from
    ID3D11ShaderResourceView *zsrv, *ssrv;
    ID3D11Texture2D* at; ID3D11RenderTargetView* artv; ID3D11ShaderResourceView* asrv;   // depth/stencil re-read as ARGB8
};
static Surf* g_scene_ds; static uint64_t g_scene_ds_frame;   // largest depth surface drawn with depth writes this frame (SSAO input)
static uint32_t g_ssy = 2;   // vertical supersampling factor for the 2x-MSAA race scene (see vs_of)
static uint64_t g_stamp = 1;
static Surf g_surf[96];
static bool surf_swz(const Surf& s) { return ((s.sfmt >> 8) & 0xF) == 2; }
static uint32_t surf_bpp(const Surf& s) { return (s.sfmt & 0x1F) == 3 ? 2 : 4; }
static uint32_t surf_vs(const Surf& s) { return s.vs ? s.vs : 1; }
static float surf_hg(const Surf& s) { return (float)s.h / surf_vs(s); }   // height in the game's own texel units
static uint32_t surf_bytes(const Surf& s) {
    if (surf_swz(s)) return surf_bpp(s) << ((s.sfmt >> 16) & 0xFF) << ((s.sfmt >> 24) & 0xFF);
    return s.pitch * (s.h / surf_vs(s));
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
static void surf_readback(Surf& s) {
    if (!s.dirty || s.depth) return;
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
    uint32_t bpp = surf_bpp(s), sw = 0, sh = 0; uint32_t w = s.w, h = s.h / surf_vs(s), vs = surf_vs(s);
    if (surf_swz(s)) { sw = 1u << ((s.sfmt >> 16) & 0xFF); sh = 1u << ((s.sfmt >> 24) & 0xFF); if (w > sw) w = sw; if (h > sh) h = sh; }
    else if (w * bpp > s.pitch) w = s.pitch / bpp;
    uint8_t* base = g_mem + RSX_LOCAL + s.off;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t* src = (const uint8_t*)m.pData + (size_t)y * vs * m.RowPitch;
        if (bpp == 4 && !sw) {
            uint32_t* d = (uint32_t*)(base + (size_t)y * s.pitch); const uint32_t* q = (const uint32_t*)src;
            for (uint32_t x = 0; x < w; x++) d[x] = (q[x] << 8) | (q[x] >> 24);          // RGBA -> ARGB bytes
        } else for (uint32_t x = 0; x < w; x++) {
            uint8_t* d = base + (sw ? swz_off(x, y, sw, sh) * bpp : y * s.pitch + x * bpp); const uint8_t* q = src + x * 4;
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
static Surf* color_surface(uint32_t off, uint32_t pitch, uint32_t sfmt, uint32_t w, uint32_t h, uint32_t vs) {
    Surf* found = NULL;
    for (auto& s : g_surf) if (s.used && !s.depth && s.off == off) { found = &s; break; }
    if (found && surf_valid(*found)) {
        bool same = found->pitch == pitch && (found->sfmt & 0xFFFF0F1F) == (sfmt & 0xFFFF0F1F) && surf_vs(*found) == vs;
        if (same && found->w >= w && found->h >= h) return found;
        if (same) { if (found->w > w) w = found->w; if (found->h > h) h = found->h; }
        surf_readback(*found); surf_free(*found);
    }
    Surf n; memset(&n, 0, sizeof n);
    n.used = true; n.off = off; n.pitch = pitch; n.w = w; n.h = h; n.sfmt = sfmt; n.vs = vs;
    uint32_t lo = off, hi = off + surf_bytes(n);
    Surf* slot = NULL;
    for (auto& s : g_surf) {
        if (s.used && !s.depth && s.off < hi && s.off + surf_bytes(s) > lo) { surf_readback(s); surf_free(s); }
        if (!s.used && !slot) slot = &s;
    }
    if (!slot) { for (auto& s : g_surf) { surf_readback(s); surf_free(s); } slot = &g_surf[0]; }
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    // initial contents come from guest memory
    uint32_t* init = (uint32_t*)VirtualAlloc(NULL, (size_t)w * h * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t bpp = surf_bpp(n), sw = 0, sh = 0, cw = w, ch = h / vs;
    if (surf_swz(n)) { sw = 1u << ((sfmt >> 16) & 0xFF); sh = 1u << ((sfmt >> 24) & 0xFF); if (cw > sw) cw = sw; if (ch > sh) ch = sh; }
    else if (cw * bpp > pitch) cw = pitch / bpp;
    const uint8_t* base = g_mem + RSX_LOCAL + off;
    for (uint32_t y = 0; y < ch; y++) for (uint32_t x = 0; x < cw; x++) {
        const uint8_t* p = base + (sw ? swz_off(x, y, sw, sh) * bpp : y * pitch + x * bpp); uint8_t* q = (uint8_t*)(init + y * vs * w + x);
        if (bpp == 2) { uint16_t v = (uint16_t)((p[0] << 8) | p[1]); q[0] = ((v >> 11) & 31) * 255 / 31; q[1] = ((v >> 5) & 63) * 255 / 63; q[2] = (v & 31) * 255 / 31; q[3] = 255; }
        else { q[0] = p[1]; q[1] = p[2]; q[2] = p[3]; q[3] = p[0]; }
        for (uint32_t k = 1; k < vs; k++) memcpy(q + k * w * 4, q, 4);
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
static Surf* null_surface(uint32_t sfmt, uint32_t w, uint32_t h, uint32_t vs) {
    for (auto& n : g_nullrt) if (n.t && n.w == w && n.h == h) { n.sfmt = sfmt; n.vs = vs; return &n; }
    Surf& n = g_nullrt[g_nullnext++ & 7];
    if (n.rtv) n.rtv->Release(); if (n.srv) n.srv->Release(); if (n.t) n.t->Release(); memset(&n, 0, sizeof n);
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&d, NULL, &n.t))) return NULL;
    dev->CreateRenderTargetView(n.t, NULL, &n.rtv); dev->CreateShaderResourceView(n.t, NULL, &n.srv);
    n.w = w; n.h = h; n.off = 0xFFFFFFFFu; n.sfmt = sfmt; n.vs = vs; n.pitch = 64;
    { static int nl; if (nl++ < 8) logf_("[GPU] depth-only pass (no colour buffer): scratch target %ux%u\n", w, h); }
    return &n;
}
static Surf* target_surface(uint32_t off, uint32_t pitch, uint32_t sfmt, uint32_t w, uint32_t h, uint32_t vs) {
    // no colour buffer: surface target 0, or a linear surface with pitch <= 64 (swizzled targets ignore the pitch)
    bool swz = ((sfmt >> 8) & 0xF) == 2;
    if ((g_reg[0x220 / 4] & 0xF) == 0 || (pitch <= 64 && !swz)) return null_surface(sfmt, w, h, vs);
    return color_surface(off, pitch, sfmt, w, h, vs);
}
static Surf* depth_surface(uint32_t off, uint32_t w, uint32_t h, uint32_t vs) {
    Surf* slot = NULL;
    for (auto& s : g_surf) {
        if (s.used && s.depth && s.off == off) { if (s.w == w && s.h == h && surf_vs(s) == vs) return &s; surf_free(s); }
        if (!s.used && !slot) slot = &s;
    }
    if (!slot) return NULL;
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R24G8_TYPELESS; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    Surf n; memset(&n, 0, sizeof n); n.used = n.depth = true; n.off = off; n.w = w; n.h = h; n.vs = vs;
    if (FAILED(dev->CreateTexture2D(&d, NULL, &n.t))) return NULL;
    D3D11_DEPTH_STENCIL_VIEW_DESC vd; memset(&vd, 0, sizeof vd); vd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    dev->CreateDepthStencilView(n.t, &vd, &n.dsv);
    D3D11_SHADER_RESOURCE_VIEW_DESC rd; memset(&rd, 0, sizeof rd); rd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; rd.Texture2D.MipLevels = 1;
    rd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; dev->CreateShaderResourceView(n.t, &rd, &n.zsrv);
    rd.Format = DXGI_FORMAT_X24_TYPELESS_G8_UINT; dev->CreateShaderResourceView(n.t, &rd, &n.ssrv);
    n.stamp = ++g_stamp;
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
extern "C" __declspec(dllexport) void gpu_written(uint32_t ea) { g_pagegen[ea >> 12] = ++g_gen; }
static bool touched(uint32_t ea, uint32_t bytes, uint32_t since) {
    if (since == g_gen) return false;
    for (uint32_t p = ea >> 12, e = (ea + bytes - 1) >> 12; p <= e; p++) if (g_pagegen[p] > since) return true;
    return false;
}
static void mark_written(uint32_t ea, uint32_t bytes) { ++g_gen; for (uint32_t p = ea >> 12, e = (ea + bytes - 1) >> 12; p <= e; p++) g_pagegen[p] = g_gen; }
struct Tex { uint32_t ea, fmt, w, h, pitch, bytes, checked, gen; uint64_t hash; ID3D11Texture2D* t; ID3D11ShaderResourceView* srv; };
static Tex g_tc[4096];
static void rgb565(uint16_t c, int* o) { o[0] = ((c >> 11) & 31) * 255 / 31; o[1] = ((c >> 5) & 63) * 255 / 63; o[2] = (c & 31) * 255 / 31; }
static void decode_dxt(const uint8_t* base, uint32_t w, uint32_t h, int kind, uint8_t* out) {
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
static ID3D11ShaderResourceView* g_magenta; static ID3D11ShaderResourceView* g_black;
static ID3D11ShaderResourceView* solid(uint32_t rgba) {
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = d.Height = 1; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = {&rgba, 4, 0}; ID3D11Texture2D* t; ID3D11ShaderResourceView* v;
    dev->CreateTexture2D(&d, &sd, &t); dev->CreateShaderResourceView(t, NULL, &v); t->Release(); return v;
}
// read back only guest rows [y0, y1) of a linear surface: the surface stays dirty (the other rows are still GPU-only)
static void surf_readback_rows(Surf& s, uint32_t y0, uint32_t y1) {
    Timer tm(g_prof.readback); g_prof.readbacks++;
    if (!surf_stage(s)) return;
    uint32_t vs = surf_vs(s); D3D11_BOX bx = {0, y0 * vs, 0, s.w, y1 * vs, 1};
    ctx->CopySubresourceRegion(s.stage, 0, 0, y0 * vs, 0, s.t, 0, &bx); s.pending = false;
    D3D11_MAPPED_SUBRESOURCE m; if (FAILED(ctx->Map(s.stage, 0, D3D11_MAP_READ, 0, &m))) return;
    uint32_t w = s.w, bpp = surf_bpp(s); if (w * bpp > s.pitch) w = s.pitch / bpp;
    uint8_t* base = g_mem + RSX_LOCAL + s.off;
    for (uint32_t y = y0; y < y1; y++) {
        const uint8_t* src = (const uint8_t*)m.pData + (size_t)y * vs * m.RowPitch;
        if (bpp == 4) { uint32_t* d = (uint32_t*)(base + (size_t)y * s.pitch); const uint32_t* q = (const uint32_t*)src; for (uint32_t x = 0; x < w; x++) d[x] = (q[x] << 8) | (q[x] >> 24); }
        else for (uint32_t x = 0; x < w; x++) { uint8_t* d = base + y * s.pitch + x * 2; const uint8_t* q = src + x * 4;
            uint16_t v = (uint16_t)((((q[0] * 31 + 127) / 255) << 11) | (((q[1] * 63 + 127) / 255) << 5) | ((q[2] * 31 + 127) / 255)); d[0] = v >> 8; d[1] = (uint8_t)v; }
    }
    ctx->Unmap(s.stage, 0);
    s.memhash = surf_hash(s); mark_written(RSX_LOCAL + s.off + y0 * s.pitch, (y1 - y0) * s.pitch);
}
extern "C" __declspec(dllexport) void gpu_sync(uint32_t ea, uint32_t bytes) {
    for (auto& s : g_surf) if (s.used && s.dirty && !s.depth && RSX_LOCAL + s.off < ea + bytes && RSX_LOCAL + s.off + surf_bytes(s) > ea) {
        // small reads from a big target (the 16x8 auto-exposure block of the 2048x2156 scene buffer) only need their rows
        uint32_t lo = ea > RSX_LOCAL + s.off ? ea - (RSX_LOCAL + s.off) : 0, hi = ea + bytes - (RSX_LOCAL + s.off), y0 = lo / s.pitch, y1 = (hi + s.pitch - 1) / s.pitch, hg = s.h / surf_vs(s);
        if (y1 > hg) y1 = hg;
        if (!surf_swz(s) && !s.pending && s.pitch && y1 > y0 && (y1 - y0) * 4 < hg) surf_readback_rows(s, y0, y1); else surf_readback(s);
    }
}
static ID3D11ShaderResourceView* mem_texture(int u, uint32_t ea, uint32_t fmt, uint32_t w, uint32_t h) {
    Timer tm(g_prof.tex);
    uint32_t f = (fmt >> 8) & 0xFF, ft = f & 0x1F; bool lin = f & 0x20;
    // bytes per texel of every non-compressed RSX format (ft = format & 0x1F); all decode to RGBA8 below
    static const uint8_t BPP[32] = {0, 1, 2, 2, 2, 4, 0, 0, 0, 0, 0, 2, 0, 0, 0, 2, 4, 4, 2, 2, 2, 4, 0, 2, 2, 2, 8, 16, 4, 2, 4, 4};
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
    if (!e) { e = &g_tc[key]; e->srv->Release(); e->t->Release(); e->srv = NULL; }
    if (e->srv && !(e->ea == ea && e->fmt == f && e->w == w && e->h == h && e->pitch == pitch)) { e->srv->Release(); e->t->Release(); e->srv = NULL; }
    if (e->srv && e->checked == g_frame && !touched(ea, bytes, e->gen)) { e->gen = g_gen; return e->srv; }
    e->gen = g_gen;
    uint64_t hs = hash_mem(g_mem + ea, bytes, 8);
    if (e->srv && e->hash == hs) { e->checked = g_frame; return e->srv; }
    g_prof.decodes++;
    { static const char* dl = getenv("GT5P_DECLOG"); static unsigned n0 = dl ? (unsigned)atoi(dl) : 0, nd; if (dl && g_frame >= n0 && nd++ < 400) logf_("[DEC] ea %08x f %02x %ux%u pitch %u bytes %u unit %d\n", ea, f, w, h, pitch, bytes, u); }
    { static const char* want = getenv("GT5P_TEXDUMP"); if (want && strtoul(want, NULL, 16) == ea) { char fn[64]; snprintf(fn, sizeof fn, "tex_%08x_%02x_%ux%u_p%u.bin", ea, f, w, h, pitch);
        HANDLE g = CreateFileA(fn, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); if (g != INVALID_HANDLE_VALUE) { DWORD wr; WriteFile(g, g_mem + ea, bytes, &wr, NULL); CloseHandle(g); } } }
    static uint8_t* buf; if (!buf) buf = (uint8_t*)VirtualAlloc(NULL, 4096u * 4096 * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    const uint8_t* base = g_mem + ea;
    if (ft >= 6 && ft <= 8) decode_dxt(base, w, h, ft == 6 ? 1 : ft == 7 ? 3 : 5, buf);
    else for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
        const uint8_t* p = base + (lin ? y * pitch + x * bpp : swz_off(x, y, w, h) * bpp); uint8_t* q = buf + (y * w + x) * 4;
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
    // swizzled and DXT textures are material textures: give them a mip chain so anisotropic filtering has something to use
    bool mips = ((ft >= 6 && ft <= 8) || !lin) && w >= 16 && h >= 16;
    if (e->srv) { ctx->UpdateSubresource(e->t, 0, NULL, buf, w * 4, 0); if (mips) ctx->GenerateMips(e->srv); }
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
struct CJob { char* src; size_t n; char target[8]; char path[MAX_PATH]; void* volatile* slot; };
static CJob g_jobs[2048]; static volatile long g_jh, g_jt; static CRITICAL_SECTION g_jcs; static HANDLE g_jsem;
static DWORD WINAPI compile_worker(void*) {
    for (;;) {
        WaitForSingleObject(g_jsem, INFINITE);
        EnterCriticalSection(&g_jcs); CJob j = g_jobs[g_jh++ & 2047]; LeaveCriticalSection(&g_jcs);
        ID3DBlob *code = NULL, *err = NULL; void* sh = NULL;
        if (SUCCEEDED(D3DCompile(j.src, j.n, NULL, NULL, NULL, "main", j.target, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &err))) {
            HANDLE f = CreateFileA(j.path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            if (f != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(f, code->GetBufferPointer(), (DWORD)code->GetBufferSize(), &w, NULL); CloseHandle(f); }
            if (j.target[0] == 'p') dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, (ID3D11PixelShader**)&sh);
            else dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, (ID3D11VertexShader**)&sh);
            code->Release();
        } else logf_("[GPU] shader compile failed: %.1500s\n", err ? (char*)err->GetBufferPointer() : "?");
        if (err) err->Release();
        if (sh) InterlockedExchangePointer((void* volatile*)j.slot, sh);
        free(j.src);
    }
    return 0;
}
extern "C" __declspec(dllexport) void gpu_async(int on) {
    if (on && !g_jsem) { InitializeCriticalSection(&g_jcs); g_jsem = CreateSemaphoreA(NULL, 0, 1 << 20, NULL);
        for (int i = 0; i < 2; i++) { HANDLE t = CreateThread(NULL, 0, compile_worker, NULL, 0, NULL); if (t) CloseHandle(t); } }   // normal priority: below-normal starved behind spinning game threads on 4 cores (black picture)
    g_async = on != 0;
}
static ID3DBlob* compile(const char* src, size_t n, const char* target, void* volatile* slot = NULL) {
    static char dir[MAX_PATH]; if (!dir[0]) { GetModuleFileNameA(NULL, dir, MAX_PATH - 32); char* q = strrchr(dir, '\\'); strcpy(q ? q + 1 : dir, "shadercache"); CreateDirectoryA(dir, NULL); }
    // key: the source minus its first "// fp <offset>" line. The game loads the same program at a different offset each run,
    // so hashing that line made every run miss the cache and recompile hundreds of shaders mid-race (2-3 s stalls).
    size_t k0 = 0; if (n > 2 && src[0] == '/' && src[1] == '/') while (k0 < n && src[k0] != '\n') k0++;
    uint64_t h = 1469598103934665603ull; for (size_t i = k0; i < n; i++) h = (h ^ (uint8_t)src[i]) * 1099511628211ull;
    char path[MAX_PATH]; snprintf(path, sizeof path, "%s\\%016llx.%s", dir, (unsigned long long)h, target);
    if (getenv("GT5P_HLSL")) {   // debug: dump every shader source in first-use order -> shadercache/src/NNNN_hash.target.hlsl
        static int seq; char sp[MAX_PATH]; snprintf(sp, sizeof sp, "%s\\src", dir); CreateDirectoryA(sp, NULL);
        snprintf(sp, sizeof sp, "%s\\src\\%04d_%016llx.%s.hlsl", dir, seq++, (unsigned long long)h, target);
        HANDLE g = CreateFileA(sp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); if (g != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(g, src, (DWORD)n, &w, NULL); CloseHandle(g); }
    }
    ID3DBlob* code = NULL;
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD sz = GetFileSize(f, NULL), got = 0;
        if (sz && SUCCEEDED(D3DCreateBlob(sz, &code))) { ReadFile(f, code->GetBufferPointer(), sz, &got, NULL); if (got != sz) { code->Release(); code = NULL; } }
        CloseHandle(f); if (code) return code;
    }
    if (slot && g_async && g_jt - g_jh < 2000) {
        CJob& j = g_jobs[g_jt & 2047]; j.src = (char*)malloc(n); memcpy(j.src, src, n); j.n = n; strcpy(j.target, target); strcpy(j.path, path); j.slot = slot;
        EnterCriticalSection(&g_jcs); g_jt++; LeaveCriticalSection(&g_jcs); ReleaseSemaphore(g_jsem, 1, NULL);
        return NULL;
    }
    ID3DBlob* err = NULL;
    HRESULT hr = D3DCompile(src, n, NULL, NULL, NULL, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &err);
    if (FAILED(hr)) { logf_("[GPU] shader compile failed: %.1500s\n", err ? (char*)err->GetBufferPointer() : "?"); if (err) err->Release(); return NULL; }
    if (err) err->Release();
    f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(f, code->GetBufferPointer(), (DWORD)code->GetBufferSize(), &w, NULL); CloseHandle(f); }
    return code;
}

// ---- fragment program -> HLSL
struct FPIns { uint32_t w[4]; float k[4]; uint32_t has_k; };
struct PSEntry { uint64_t key; ID3D11PixelShader* ps; uint32_t texmask; };
static PSEntry g_ps[2048]; static int g_nps;
static const char* PS_HEAD =
"cbuffer C : register(b0) { float4 K[512]; };\n"
"cbuffer S : register(b1) { uint4 remap[4]; float4 tscale[16]; uint afunc; float aref; uint out32; uint srgb; uint nodiff; uint3 pad3; };\n"
"float l2s(float x) { return x <= 0.0031308 ? x * 12.92 : 1.055 * pow(x, 1.0 / 2.4) - 0.055; }\n"
"Texture2D T[16] : register(t0); SamplerState SM[16] : register(s0); Texture2D<float> TZ[16] : register(t16);\n"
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
"float4 txc(uint m, Texture2D t, SamplerState sm, Texture2D<float> z, float2 uv, float4 ts, float zr, uint rm) {\n"
"  float2 dx = ddx(uv), dy = ddy(uv);\n"
"  [branch] if (m) return zsamp(z, float3(uv, zr), ts).xxxx;\n"
"  return rmap(t.SampleGrad(sm, uv, dx, dy), rm); }\n";
// experimental (--shadowcmp / ini shadowcmp=1): RSX depth-format textures do a depth compare (+PCF). Off by default: with it on the road gets its sun but some
// far geometry (cockpit view, left guardrail) turns black, so the shadow projection/bias is still not fully right.
static bool shadowcmp_on() { static int v = -1; if (v < 0) { const char* c = GetCommandLineA(); v = strstr(c, "--shadowcmp") && !strstr(c, "--shadowcmp=0") ? 1 : 0; } return v == 1; }
struct Str { char* p; size_t n, cap;
    void f(const char* fmt, ...) { va_list ap; va_start(ap, fmt); int k = vsnprintf(p + n, cap - n, fmt, ap); va_end(ap); if (k > 0) n += (size_t)k < cap - n ? (size_t)k : cap - n - 1; } };
static ID3D11PixelShader* build_ps(const FPIns* prog, int np, uint32_t* texmask, void* volatile* slot) {
    Timer tm(g_prof.compile); g_prof.compiles++;
    static char src[1 << 20]; Str s = {src, 0, sizeof src};
    s.f("// fp %08x\n%s", g_reg[0x8E4 / 4], PS_HEAD);
    s.f("float4 main(I IN) : SV_Target {\n float4 f[16] = { float4(IN.pos.xy, IN.pos.z, 1.0 / IN.pos.w), nodiff ? (float4)1 : IN.f1, IN.f2, IN.f3, IN.f4, IN.f5, IN.f6, IN.f7, IN.f8, IN.f9, IN.f10, IN.f11, IN.f12, IN.f13, (float4)0, (float4)0 };\n");
    bool used[128]; memset(used, 0, sizeof used); used[0] = used[64] = true;
    for (int pc = 0; pc < np; pc++) {
        const FPIns& I = prog[pc];
        for (int k = 0; k < 3; k++) { uint32_t v = I.w[1 + k]; if ((v & 3) == 0) used[((v >> 2) & 0x3F) + (((v >> 8) & 1) ? 64 : 0)] = true; }
        used[((I.w[0] >> 1) & 0x3F) + (((I.w[0] >> 7) & 1) ? 64 : 0)] = true;
        if (I.w[0] & 1) break;
    }
    for (int i = 0; i < 128; i++) if (used[i]) s.f(" float4 r%d = 0;\n", i);
    s.f(" float4 cc0 = 0, cc1 = 0, a, b, c, r;\n");
    static const char X[] = "xyzw";
    *texmask = 0;
    for (int pc = 0; pc < np; pc++) {
        const FPIns& I = prog[pc]; uint32_t w0 = I.w[0], op = (w0 >> 24) & 0x3F;
        static const char* N[3] = {"a", "b", "c"};
        for (int k = 0; k < 3; k++) {
            uint32_t v = I.w[1 + k], t = v & 3; char base[32];
            if (t == 0) sprintf(base, "r%u", ((v >> 2) & 0x3F) + (((v >> 8) & 1) ? 64 : 0));
            else if (t == 1) sprintf(base, "f[%u]", (w0 >> 13) & 0xF);
            else if (t == 2) sprintf(base, "K[%d]", pc);
            else strcpy(base, "((float4)0)");
            const char* ab = (v >> (k ? 18 : 29)) & 1 ? "abs" : "";   // bits 28-30 of the later words are the result scale
            s.f(" %s = %s(%s(%s.%c%c%c%c));\n", N[k], (v >> 17) & 1 ? "-" : "", ab, base, X[(v >> 9) & 3], X[(v >> 11) & 3], X[(v >> 13) & 3], X[(v >> 15) & 3]);
        }
        bool wr = true; const char* e = NULL; char tb[256];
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
        case 17: e = "floor(a)"; break;
        case 18: {
            uint32_t cs = I.w[1] >> 21, cnd = (I.w[1] >> 18) & 7;
            s.f(" { float4 q = cc%u.%c%c%c%c; if (false", I.w[1] >> 31, X[cs & 3], X[(cs >> 2) & 3], X[(cs >> 4) & 3], X[(cs >> 6) & 3]);
            if (cnd & 1) s.f(" || any(q < 0)"); if (cnd & 2) s.f(" || any(q == 0)"); if (cnd & 4) s.f(" || any(q > 0)");
            s.f(") discard; }\n"); wr = false; } break;
        case 21: case 22: case 33: e = "(float4)0"; break;
        case 23: case 25: case 47: case 49:
            *texmask |= 1u << u; sprintf(tb, "txc((pad3.x >> %u) & 1, T[%u], SM[%u], TZ[%u], a.xy * tscale[%u].xy, tscale[%u], a.z, remap[%u][%u])", u, u, u, u, u, u, u >> 2, u & 3); e = tb; break;
        case 24:
            *texmask |= 1u << u; sprintf(tb, "txc((pad3.x >> %u) & 1, T[%u], SM[%u], TZ[%u], a.xy / a.w * tscale[%u].xy, tscale[%u], a.z / a.w, remap[%u][%u])", u, u, u, u, u, u, u >> 2, u & 3); e = tb; break;
        case 26: e = "(1.0 / a.x).xxxx"; break;
        case 27: e = "rsqrt(abs(a.x)).xxxx"; break;
        case 28: e = "exp2(a.x).xxxx"; break;
        case 29: e = "lg(a.x).xxxx"; break;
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
        default: wr = false; break;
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
    s.f(" float4 o = saturate(out32 ? r0 : r64);\n if (srgb) o.rgb = float3(l2s(o.r), l2s(o.g), l2s(o.b));\n");   // SHADER_PACKER (0x1FEC): sRGB output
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
    for (int i = 0; i < g_nps; i++) if (g_ps[i].key == h) return last = &g_ps[i];
    if (g_nps == 2048) return NULL;
    PSEntry& e = g_ps[g_nps++]; e.key = h; e.ps = NULL; { ID3D11PixelShader* p = build_ps(prog, np, &e.texmask, (void* volatile*)&e.ps); if (p) e.ps = p; }
    return last = &e;
}

// ---- vertex program -> HLSL
struct VSEntry { uint64_t key; ID3D11VertexShader* vs; uint32_t attrmask; };
static VSEntry g_vse[1024]; static int g_nvse; static VSEntry* g_curvs;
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
        " O.f1 = o1; O.f2 = o2; O.f3 = o5; O.f4 = o7; O.f5 = o8; O.f6 = o9; O.f7 = o10; O.f8 = o11; O.f9 = o12; O.f10 = o13; O.f11 = o14; O.f12 = o15; O.f13 = o6;\n return O;\n}\n");
    ID3DBlob* code = compile(src, s.n, "vs_5_0", g_vs_sig ? slot : NULL); if (!code) return NULL;
    ID3D11VertexShader* vs = NULL; dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &vs);
    if (!g_vs_sig) g_vs_sig = code; else code->Release();
    return vs;
}
// selects the translated vertex program for the current state; returns the mask of vertex attributes it reads
extern "C" __declspec(dllexport) uint32_t gpu_vp() {
    uint32_t start = g_reg[0x1EA0 / 4] & 0x1FF;
    uint64_t h = 1469598103934665603ull;
    for (uint32_t pc = start, n = 0; pc < 512 && n < 512; pc++, n++) {
        const uint32_t* w = &g_vpmem[pc * 4];
        for (int k = 0; k < 4; k++) h = (h ^ w[k]) * 1099511628211ull;
        if (w[3] & 1) break;
    }
    if (g_curvs && g_curvs->key == h) return g_curvs->attrmask;
    for (int i = 0; i < g_nvse; i++) if (g_vse[i].key == h) { g_curvs = &g_vse[i]; return g_curvs->attrmask; }
    if (g_nvse == 1024) { g_curvs = NULL; return 0; }
    VSEntry& e = g_vse[g_nvse++]; e.key = h; g_vkey = h; e.vs = NULL; { ID3D11VertexShader* v = build_vs(start, &e.attrmask, (void* volatile*)&e.vs); if (v) e.vs = v; }
    g_curvs = &e; return e.attrmask;
}

// ---- pipeline
static ID3D11InputLayout* g_il; static ID3D11Buffer* g_cbc;
static ID3D11Buffer *g_vb, *g_ib, *g_cbv, *g_cbk, *g_cbs;
static uint32_t g_vb_pos, g_ib_pos;
static const uint32_t VB_BYTES = 64u << 20, IB_BYTES = 16u << 20, VSTRIDE = 256;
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
    D3D11_MAPPED_SUBRESOURCE m; if (FAILED(ctx->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy(m.pData, p, n); ctx->Unmap(b, 0);
}
extern "C" __declspec(dllexport) int gpu_init(uint8_t* mem, uint32_t* reg, uint32_t* tex, uint32_t* io2ea, uint32_t* vpmem, uint32_t* vconst) {
    g_vpmem = vpmem; g_vconst = vconst;
    timeBeginPeriod(1);   // the runtime paces vblank and idles the RSX thread with Sleep(); 15.6 ms granularity caps the frame rate
    g_mem = mem; g_reg = reg; g_tex = (uint32_t (*)[8])tex; g_io2ea = io2ea;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (getenv("GT5P_NOSSY")) g_ssy = 1;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &fl, 1, D3D11_SDK_VERSION, &dev, NULL, &ctx);
    if (FAILED(hr)) { logf_("[GPU] D3D11CreateDevice failed %08x\n", (unsigned)hr); return 0; }
    ID3DBlob *code = NULL, *err = NULL;
    static const char* SIG_SRC = "struct VI { float4 i0:A0; float4 i1:A1; float4 i2:A2; float4 i3:A3; float4 i4:A4; float4 i5:A5; float4 i6:A6; float4 i7:A7; float4 i8:A8; float4 i9:A9; float4 i10:A10; float4 i11:A11; float4 i12:A12; float4 i13:A13; float4 i14:A14; float4 i15:A15; };\n"
        "float4 main(VI i) : SV_Position { return i.i0 + i.i1 + i.i2 + i.i3 + i.i4 + i.i5 + i.i6 + i.i7 + i.i8 + i.i9 + i.i10 + i.i11 + i.i12 + i.i13 + i.i14 + i.i15; }\n";
    if (FAILED(D3DCompile(SIG_SRC, strlen(SIG_SRC), NULL, NULL, NULL, "main", "vs_5_0", 0, 0, &code, &err))) { logf_("[GPU] sig: %s\n", err ? (char*)err->GetBufferPointer() : "?"); return 0; }
    D3D11_INPUT_ELEMENT_DESC el[16];
    for (int i = 0; i < 16; i++) el[i] = {"A", (UINT)i, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, (UINT)(16 * i), D3D11_INPUT_PER_VERTEX_DATA, 0};
    if (FAILED(dev->CreateInputLayout(el, 16, code->GetBufferPointer(), code->GetBufferSize(), &g_il))) { logf_("[GPU] input layout failed\n"); return 0; }
    code->Release();
    g_cbc = mkbuf(512 * 16, D3D11_BIND_CONSTANT_BUFFER);
    if (FAILED(D3DCompile(CLEAR_SRC, strlen(CLEAR_SRC), NULL, NULL, NULL, "vs", "vs_5_0", 0, 0, &code, &err))) return 0;
    dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &g_clear_vs); code->Release();
    if (FAILED(D3DCompile(CLEAR_SRC, strlen(CLEAR_SRC), NULL, NULL, NULL, "ps", "ps_5_0", 0, 0, &code, &err))) return 0;
    dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &g_clear_ps); code->Release();
    if (FAILED(D3DCompile(ALIAS_SRC, strlen(ALIAS_SRC), NULL, NULL, NULL, "main", "ps_5_0", 0, 0, &code, &err))) { logf_("[GPU] alias: %s\n", err ? (char*)err->GetBufferPointer() : "?"); return 0; }
    dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &g_alias_ps); code->Release();
    g_vb = mkbuf(VB_BYTES, D3D11_BIND_VERTEX_BUFFER); g_ib = mkbuf(IB_BYTES, D3D11_BIND_INDEX_BUFFER);
    g_cbv = mkbuf(48, D3D11_BIND_CONSTANT_BUFFER); g_cbk = mkbuf(512 * 16, D3D11_BIND_CONSTANT_BUFFER); g_cbs = mkbuf(64 + 256 + 32, D3D11_BIND_CONSTANT_BUFFER);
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
static ID3D11DepthStencilState* ds_state(bool zt, bool zw, bool st) {
    struct E { uint32_t k[7]; ID3D11DepthStencilState* s; }; static E c[256]; static int n;
    bool two = g_reg[0x348 / 4] & 1; uint32_t b = two ? 0x34C : 0x32C;
    auto R = [](uint32_t a) { return g_reg[a / 4]; };
    uint32_t k[7] = {(uint32_t)zt | zw << 1 | st << 2 | (R(0xA6C) & 7) << 3, 0, 0, 0, 0, 0, 0};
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
    face(d.FrontFace, 0x32C); face(d.BackFace, b);
    ID3D11DepthStencilState* s = NULL; dev->CreateDepthStencilState(&d, &s);
    if (n < 256) { memcpy(c[n].k, k, sizeof k); c[n++].s = s; }
    return s;
}
static ID3D11RasterizerState* rs_state() {
    static ID3D11RasterizerState* s[2][3]; int ccw = (g_reg[0x1834 / 4] & 0xFFFF) == 0x0901;
    uint32_t cf = g_reg[0x1830 / 4] & 0xFFFF; int cull = !(g_reg[0x183C / 4] & 1) ? 0 : cf == 0x404 ? 1 : cf == 0x405 ? 2 : 0;
    if (!s[ccw][cull]) {
        D3D11_RASTERIZER_DESC d; memset(&d, 0, sizeof d);
        d.FillMode = D3D11_FILL_SOLID; d.CullMode = cull == 1 ? D3D11_CULL_FRONT : cull == 2 ? D3D11_CULL_BACK : D3D11_CULL_NONE;
        d.FrontCounterClockwise = ccw; d.DepthClipEnable = FALSE; d.ScissorEnable = TRUE;
        dev->CreateRasterizerState(&d, &s[ccw][cull]);
    }
    return s[ccw][cull];
}
static ID3D11SamplerState* sampler(uint32_t addr, uint32_t filter) {
    static ID3D11SamplerState* c[3][3][2];
    auto m = [](uint32_t v) { return v == 2 ? 1 : (v == 1 || v == 0) ? 0 : 2; };
    int s = m(addr & 0xF), t = m((addr >> 8) & 0xF), lin = ((filter >> 24) & 0xF) == 2;
    static int force = -1; if (force < 0) force = GetFileAttributesA("point.txt") != INVALID_FILE_ATTRIBUTES;
    if (force) lin = 0;
    if (!c[s][t][lin]) {
        static const D3D11_TEXTURE_ADDRESS_MODE M[3] = {D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_MIRROR, D3D11_TEXTURE_ADDRESS_CLAMP};
        D3D11_SAMPLER_DESC d; memset(&d, 0, sizeof d);
        d.Filter = lin ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_POINT; d.MaxAnisotropy = 16;
        d.AddressU = M[s]; d.AddressV = M[t]; d.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; d.MaxLOD = lin ? D3D11_FLOAT32_MAX : 0; d.ComparisonFunc = D3D11_COMPARISON_NEVER;
        dev->CreateSamplerState(&d, &c[s][t][lin]);
    }
    return c[s][t][lin];
}
// The race scene is 2x MSAA horizontally only (2560x1080): add vertical supersampling there (GT5P_NOSSY=1 turns it off).
// Everything the guest sees is unchanged (rows are subsampled on readback; the game's own downsample pass bilinear-averages row pairs).
static uint32_t vs_of() { uint32_t a = (g_reg[0x208 / 4] >> 12) & 0xF; return a == 3 ? g_ssy : 1; }
static void aa_of(uint32_t* ax, uint32_t* ay) { uint32_t a = (g_reg[0x208 / 4] >> 12) & 0xF; *ax = a >= 3 && a <= 5 ? 2 : 1; *ay = (a == 4 || a == 5 ? 2 : 1) * vs_of(); }

extern "C" __declspec(dllexport) void gpu_draw(const void* verts, uint32_t nv, const uint32_t* tris, uint32_t ntris, const FPIns* fp, int nfp) {
    if (!ntris || !nv || !nfp) return;
    Timer tm(g_prof.draw); g_prof.draws++;
    uint32_t sfmt = g_reg[0x208 / 4], pitch = g_reg[0x20C / 4] & 0xFFFFFF, off = g_reg[0x210 / 4] & 0x0FFFFFFF;
    uint32_t cw = g_reg[0x200 / 4] >> 16, ch = g_reg[0x204 / 4] >> 16; if (!pitch || !cw || !ch) return;
    uint32_t ax, ay; aa_of(&ax, &ay); cw *= ax; ch *= ay;
    if (cw > 8192 || ch > 8192) return;
    Surf* rt = target_surface(off, pitch, sfmt, cw, ch, vs_of()); if (!rt) return;
    bool zbuf = ((sfmt >> 5) & 7) == 2;
    uint32_t zoff = g_reg[0x214 / 4] & 0x0FFFFFFF, zp = g_reg[0x22C / 4] & 0xFFFFFF;
    if (!zp || !zoff) zbuf = false;
    bool zt = zbuf && (g_reg[0xA74 / 4] & 1), zw = g_reg[0xA70 / 4] & 1, st = zbuf && (g_reg[0x328 / 4] & 1);
    Surf* ds = (zt || st) ? depth_surface(zoff, rt->w, rt->h, surf_vs(*rt)) : NULL;
    if (ds && zw && (uint64_t)ds->w * ds->h >= 1500000) { g_scene_ds = ds; g_scene_ds_frame = g_frame; }

    PSEntry* ps = get_ps(fp, nfp); if (!ps || !ps->ps || !g_curvs || !g_curvs->vs) return;
    put(g_cbc, g_vconst, 512 * 16);

    // shader resources
    ID3D11ShaderResourceView* zv[16] = {}; ID3D11ShaderResourceView* srv[16]; ID3D11SamplerState* smp[16]; ID3D11Texture2D* tmp[16]; ID3D11ShaderResourceView* tmpv[16]; int ntmp = 0;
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
        if ((fmt & 3) == 1 && (ft == 0x10 || ft == 0x11) && shadowcmp_on()) {   // depth-format texture = shadow map: compare against the live depth surface
            Surf* zs = NULL; for (auto& s : g_surf) if (s.used && s.depth && s.off == toff) { zs = &s; break; }
            if (zs && zs->zsrv) {
                zv[u] = zs->zsrv; S.pad3[0] |= 1u << u;
                S.tscale[u * 4] = un ? 1.f / w : 1.f; S.tscale[u * 4 + 1] = un ? 1.f / h : 1.f;
                S.tscale[u * 4 + 2] = (float)((g_tex[u][2] >> 28) & 7); S.tscale[u * 4 + 3] = ((g_tex[u][5] >> 24) & 0xF) == 2 ? 1.f : 0.f;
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
            Surf* zs = NULL; for (auto& s : g_surf) if (s.used && s.depth && s.off == toff) { zs = &s; break; }
            if (zs && (!ts || zs->stamp > ts->stamp)) {
                ID3D11ShaderResourceView* a = depth_alias(*zs);
                if (a) { srv[u] = a; S.tscale[u * 4] = (un ? 1.f : (float)w) / zs->w; S.tscale[u * 4 + 1] = (un ? 1.f : (float)h) / surf_hg(*zs); continue; }
            }
        }
        if (ts && !((ft == 5 && surf_bpp(*ts) == 4) || (ft == 4 && surf_bpp(*ts) == 2))) { surf_readback(*ts); ts = NULL; }
        if (ts) {
            if (ts == rt) {   // feedback: sample a copy
                D3D11_TEXTURE2D_DESC d; ts->t->GetDesc(&d); d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (SUCCEEDED(dev->CreateTexture2D(&d, NULL, &tmp[ntmp]))) { ctx->CopyResource(tmp[ntmp], ts->t); dev->CreateShaderResourceView(tmp[ntmp], NULL, &tmpv[ntmp]); srv[u] = tmpv[ntmp]; ntmp++; }
            } else srv[u] = ts->srv;
            S.tscale[u * 4] = (un ? 1.f : (float)w) / ts->w; S.tscale[u * 4 + 1] = (un ? 1.f : (float)h) / surf_hg(*ts);
            { static const char* want = getenv("GT5P_TDBG"); static int nt; if (want && strtoul(want, NULL, 16) == g_reg[0x8E4 / 4] && nt++ < 8) logf_("[TDBG] vp %016llx u%d surf %08x %dx%d (tex %ux%u) ts==rt %d tscale %g %g\n", g_curvs ? (unsigned long long)g_curvs->key : 0ull, u, ts->off, ts->w, ts->h, w, h, ts == rt, S.tscale[u * 4], S.tscale[u * 4 + 1]); }
        } else {
            { static const char* want = getenv("GT5P_TDBG"); static int nt; if (want && strtoul(want, NULL, 16) == g_reg[0x8E4 / 4] && nt++ < 8) logf_("[TDBG] u%d no surface for %08x fmt %08x (%ux%u) ctl0 %08x\n", u, toff, fmt, w, h, g_tex[u][3]); }
            Surf* in = NULL;
            if ((fmt & 3) == 1 && ft == 5 && (f & 0x20)) {
                uint32_t tp = g_reg[0x1840 / 4 + u] & 0xFFFFF;
                Surf* best = NULL;   // several surfaces can cover this memory (old taller ones from earlier screens): take the one drawn last, as the game measures into it
                for (auto& c : g_surf) if (c.used && c.dirty && !c.depth && !surf_swz(c) && surf_vs(c) == 1 && surf_bpp(c) == 4 && c.pitch == tp && toff > c.off && toff < c.off + surf_bytes(c) && (!best || c.stamp > best->stamp)) best = &c;
                if (best) { Surf& s = *best;
                    uint32_t x0 = (toff - s.off) % tp / 4, y0 = (toff - s.off) / tp;
                    if (x0 + w <= s.w && y0 + h <= s.h) {
                        D3D11_TEXTURE2D_DESC d; s.t->GetDesc(&d); d.Width = w; d.Height = h; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                        if (SUCCEEDED(dev->CreateTexture2D(&d, NULL, &tmp[ntmp]))) {
                            D3D11_BOX bx = {x0, y0, 0, x0 + w, y0 + h, 1};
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
    S.afunc = (g_reg[0x304 / 4] & 1) ? (g_reg[0x308 / 4] & 7) : 7; S.aref = (g_reg[0x30C / 4] & 0xFF) / 255.f; S.out32 = (g_reg[0x1D60 / 4] & 0x40) != 0; S.pad = g_reg[0x1FEC / 4] != 0;
    // alpha-to-coverage (AA control 0x1D7C bit 4) on a multisampled target: we render without MSAA, so approximate it with an ordered 2x2 alpha threshold
    if (S.afunc == 7 && (g_reg[0x1D7C / 4] & 0x11) == 0x11 && (g_reg[0x208 / 4] & 0xF000) && !(g_reg[0x310 / 4] & 1) && !getenv("GT5P_NOA2C")) S.afunc = 8;
    // alpha-to-coverage bit without multisampling (My Page tree cards: 0x1D7C = ffff0010, 1-sample target, no blend): one sample's
    // coverage is alpha >= 0.5. Without this the cards' transparent texels (rgb premultiplied to 0) wrote opaque black panels over the sky.
    else if (S.afunc == 7 && (g_reg[0x1D7C / 4] & 0x10) && !(g_reg[0x310 / 4] & 1) && !getenv("GT5P_NOA2C")) { S.afunc = 6; S.aref = 0.5f; }
    S.nodiff = !(g_reg[0x1FF4 / 4] & 1) && getenv("GT5P_NODIFF");   // experiment: COL0 = 1 when the VP does not output front diffuse (no visible effect, off)
    put(g_cbs, &S, sizeof S);
    { static float K[512 * 4]; int n = nfp < 512 ? nfp : 512; for (int i = 0; i < n; i++) memcpy(K + i * 4, fp[i].k, 16); put(g_cbk, K, n * 16); }
    { static const char* want = getenv("GT5P_KDUMP"); static int nk;   // debug: GT5P_KDUMP=05731581 logs that program's constants
      if (want && strtoul(want, NULL, 16) == g_reg[0x8E4 / 4] && nk++ < 8) for (int i = 0; i < nfp; i++) if (fp[i].has_k) logf_("[KDUMP] %08x K[%d] = %g %g %g %g\n", g_reg[0x8E4 / 4], i, fp[i].k[0], fp[i].k[1], fp[i].k[2], fp[i].k[3]); }
    float V[12]; memcpy(V, &g_reg[0xA20 / 4], 16); memcpy(V + 4, &g_reg[0xA30 / 4], 16); V[8] = (float)rt->w; V[9] = (float)rt->h; V[10] = (float)ax; V[11] = (float)ay;
    put(g_cbv, V, sizeof V);

    uint32_t vbytes = nv * VSTRIDE, ibytes = ntris * 12;
    if (vbytes > VB_BYTES || ibytes > IB_BYTES) { static int nl; if (nl++ < 4) logf_("[GPU] draw too big for the vertex/index buffers: %u vertices, %u triangles (dropped)\n", nv, ntris); return; }
    D3D11_MAP vm = D3D11_MAP_WRITE_NO_OVERWRITE, im = D3D11_MAP_WRITE_NO_OVERWRITE;
    if (g_vb_pos + vbytes > VB_BYTES || !g_vb_pos) { g_vb_pos = 0; vm = D3D11_MAP_WRITE_DISCARD; }
    if (g_ib_pos + ibytes > IB_BYTES || !g_ib_pos) { g_ib_pos = 0; im = D3D11_MAP_WRITE_DISCARD; }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(g_vb, 0, vm, 0, &m))) return;
    memcpy((uint8_t*)m.pData + g_vb_pos, verts, vbytes); ctx->Unmap(g_vb, 0);
    if (FAILED(ctx->Map(g_ib, 0, im, 0, &m))) return;
    memcpy((uint8_t*)m.pData + g_ib_pos, tris, ibytes); ctx->Unmap(g_ib, 0);

    ID3D11ShaderResourceView* none[16] = {}; ctx->PSSetShaderResources(0, 16, none); ctx->PSSetShaderResources(16, 16, none);
    ctx->OMSetRenderTargets(1, &rt->rtv, ds ? ds->dsv : NULL);
    ctx->OMSetBlendState(blend_state(g_reg[0x324 / 4] != 0, surf_bpp(*rt) == 2), NULL, 0xFFFFFFFF);
    ctx->OMSetDepthStencilState(ds_state(zt && ds, zw, st && ds), g_reg[((g_reg[0x348 / 4] & 1) ? 0x354 : 0x334) / 4] & 0xFF);
    ctx->RSSetState(rs_state());
    D3D11_VIEWPORT vp = {0, 0, (float)rt->w, (float)rt->h, 0, 1}; ctx->RSSetViewports(1, &vp);
    D3D11_RECT sr = {0, 0, (LONG)cw, (LONG)ch};
    uint32_t sc = g_reg[0x8C0 / 4], sd = g_reg[0x8C4 / 4];
    if (sc || sd) {
        LONG sx = (sc & 0xFFFF) * ax, sw = (sc >> 16) * ax, sy = (sd & 0xFFFF) * ay, sh = (sd >> 16) * ay;
        if (sr.left < sx) sr.left = sx; if (sr.top < sy) sr.top = sy; if (sr.right > sx + sw) sr.right = sx + sw; if (sr.bottom > sy + sh) sr.bottom = sy + sh;
    }
    ctx->RSSetScissorRects(1, &sr);
    UINT stride = VSTRIDE, voffs = g_vb_pos;
    ctx->IASetInputLayout(g_il); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetVertexBuffers(0, 1, &g_vb, &stride, &voffs); ctx->IASetIndexBuffer(g_ib, DXGI_FORMAT_R32_UINT, g_ib_pos);
    ID3D11Buffer* vcb[2] = {g_cbv, g_cbc};
    ctx->VSSetShader(g_curvs->vs, NULL, 0); ctx->VSSetConstantBuffers(0, 2, vcb);
    ctx->PSSetShader(ps->ps, NULL, 0);
    ID3D11Buffer* cbs[2] = {g_cbk, g_cbs}; ctx->PSSetConstantBuffers(0, 2, cbs);
    ctx->PSSetShaderResources(0, 16, srv); ctx->PSSetShaderResources(16, 16, zv); ctx->PSSetSamplers(0, 16, smp);
    ctx->DrawIndexed(ntris * 3, 0, 0);
    g_vb_pos += (vbytes + 15) & ~15u; g_ib_pos += (ibytes + 15) & ~15u;
    if (cw && ch) { rt->dirty = true; if (g_reg[0x324 / 4]) rt->stamp = ++g_stamp; if (ds) ds->stamp = ++g_stamp; }
    for (int i = 0; i < ntmp; i++) { tmpv[i]->Release(); tmp[i]->Release(); }
}

extern "C" __declspec(dllexport) void gpu_clear(uint32_t mask) {
    uint32_t sfmt = g_reg[0x208 / 4], pitch = g_reg[0x20C / 4] & 0xFFFFFF, off = g_reg[0x210 / 4] & 0x0FFFFFFF;
    uint32_t cw = g_reg[0x200 / 4] >> 16, ch = g_reg[0x204 / 4] >> 16; if (!cw || !ch) return;
    uint32_t ax, ay; aa_of(&ax, &ay);
    uint32_t cx = (g_reg[0x1D98 / 4] & 0xFFFF) * ax, cwid = (g_reg[0x1D98 / 4] >> 16) * ax, cy = (g_reg[0x1D9C / 4] & 0xFFFF) * ay, chei = (g_reg[0x1D9C / 4] >> 16) * ay;
    cw *= ax; ch *= ay;
    if (cw > 8192 || ch > 8192) return;
    if (!cwid || !chei) { cx = cy = 0; cwid = cw; chei = ch; }
    {   // clears are limited by the scissor (the race masks its mirror with a scissored depth clear to 0)
        uint32_t sh = g_reg[0x8C0 / 4], sv = g_reg[0x8C4 / 4];
        if (sh >> 16 && sv >> 16) {
            uint32_t x0 = (sh & 0xFFFF) * ax, x1 = x0 + (sh >> 16) * ax, y0 = (sv & 0xFFFF) * ay, y1 = y0 + (sv >> 16) * ay, ex = cx + cwid, ey = cy + chei;
            if (x0 > cx) cx = x0; if (y0 > cy) cy = y0; if (x1 < ex) ex = x1; if (y1 < ey) ey = y1;
            if (ex <= cx || ey <= cy) return;
            cwid = ex - cx; chei = ey - cy;
        }
    }
    if (cx + cwid > cw) cwid = cw > cx ? cw - cx : 0; if (cy + chei > ch) chei = ch > cy ? ch - cy : 0;
    if (!cwid || !chei) return;
    Surf* rt = pitch ? target_surface(off, pitch, sfmt, cw, ch, vs_of()) : NULL; if (!rt) return;
    uint32_t zoff = g_reg[0x214 / 4] & 0x0FFFFFFF, zp = g_reg[0x22C / 4] & 0xFFFFFF;
    Surf* ds = (mask & 3) && zp && zoff ? depth_surface(zoff, rt->w, rt->h, surf_vs(*rt)) : NULL;
    bool colour = mask & 0xF0; if (!colour && !ds) return;
    uint32_t v = g_reg[0x1D90 / 4], zv = g_reg[0x1D8C / 4];
    float col[4] = {((v >> 16) & 255) / 255.f, ((v >> 8) & 255) / 255.f, (v & 255) / 255.f, (v >> 24) / 255.f};
    float z = (zv >> 8) / 16777215.f;
    bool full = !cx && !cy && cwid >= rt->w && chei >= rt->h;
    UINT8 wm = 0; if (mask & 0x10) wm |= 1; if (mask & 0x20) wm |= 2; if (mask & 0x40) wm |= 4; if (mask & 0x80) wm |= 8;
    if (surf_bpp(*rt) == 2 && colour) { wm = 15; col[3] = 1; }
    if (colour) { rt->dirty = true; rt->stamp = ++g_stamp; }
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
#include "ssao.inc"
static uint32_t g_dispw, g_disph;
extern "C" __declspec(dllexport) void gpu_set_display(uint32_t w, uint32_t h) { g_dispw = w; g_disph = h; }
#include "present.inc"
extern "C" __declspec(dllexport) void gpu_flip(uint32_t off) {
    for (auto& s : g_surf) if (s.used && !s.depth && s.off == off) { if (surf_valid(s)) { ssao_apply(s); if (g_async) surf_readback_async(s); else surf_readback(s); pres_flip(s, g_dispw, g_disph, surf_vs(s)); } break; }
    g_frame++;
    g_prof.frames++;
    static uint64_t last; uint64_t now = qpc(); LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
    if (now - last > (uint64_t)fq.QuadPart * 2) {
        static int n; auto ms = [&](uint64_t t) { return (unsigned)(t * 1000 / fq.QuadPart); };
        if (last && n++ < 600 && !quiet()) { char b[256]; int k = snprintf(b, sizeof b, "[GPROF] %ums frames %u draws %u | draw %ums (tex %ums, %u decodes; compile %ums, %u) readback %ums x%u\n", ms(now - last), g_prof.frames, g_prof.draws, ms(g_prof.draw), ms(g_prof.tex), g_prof.decodes, ms(g_prof.compile), g_prof.compiles, ms(g_prof.readback), g_prof.readbacks);
            DWORD w; WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, k, &w, NULL); }
        last = now; memset(&g_prof, 0, sizeof g_prof);
    }
}
