// Direct D3D11 present + frame generation (included by gpu.cpp just before gpu_flip).
//
// The display surface already lives on the GPU. At every flip we copy it into a ring texture, and (when frame generation is on)
// estimate motion between the previous and the new frame with block matching on a half-resolution luma image, then render an
// in-between frame. A presenter thread shows [interpolated, real] frames half a frame interval apart, so the output rate doubles.
// All our passes are recorded on a deferred context and executed with RestoreContextState, so the draw path's state is untouched.
// Options: --framegen (gt5p.ini framegen=1) interpolation, --dxpresent presents through the swapchain without interpolation,
// --fgdump=N writes fg_interp.bmp / fg_real.bmp at flip N.
#include <dxgi1_2.h>
#include <d3d11_4.h>

#include "nvof.inc"
static const char* PRES_SRC =
"cbuffer P : register(b0) { float4 a; float4 b; };\n"   // a = (lumaW, lumaH, blocksW, blocksH)
"Texture2D<float4> Cur : register(t0); Texture2D<float4> Prev : register(t1);\n"
"Texture2D<float> L1 : register(t2); Texture2D<float> L0 : register(t3); Texture2D<float4> MV : register(t4);\n"
"SamplerState lin : register(s0);\n"
"struct VO { float4 p : SV_Position; float2 uv : TEXCOORD0; };\n"
"VO vs(uint id : SV_VertexID) { VO o; float2 t = float2((id << 1) & 2, id & 2); o.uv = t; o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1); return o; }\n"
"float lum(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }\n"
"float ps_luma(VO i) : SV_Target { return lum(Cur.SampleLevel(lin, i.uv, 0).rgb); }\n"
"float3 S(float2 uv) { return Cur.SampleLevel(lin, uv, 0).rgb; }\n"
// Catmull-Rom bicubic in 5 bilinear taps (clean upscaling instead of a blurry bilinear stretch)
"float3 cr(float2 uv, float2 sz) { float2 pos = uv * sz, c = floor(pos - 0.5) + 0.5, f = pos - c;\n"
"  float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f), w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);\n"
"  float2 w12 = w1 + w2, t12 = (c + w2 / w12) / sz, t0 = (c - 1.0) / sz, t3 = (c + 2.0) / sz;\n"
"  float3 r = S(float2(t12.x, t0.y)) * (w12.x * w0.y) + S(float2(t0.x, t12.y)) * (w0.x * w12.y) + S(t12) * (w12.x * w12.y) + S(float2(t3.x, t12.y)) * (w3.x * w12.y) + S(float2(t12.x, t3.y)) * (w12.x * w3.y);\n"
"  float ws = (w12.x * w0.y) + (w0.x * w12.y) + (w12.x * w12.y) + (w3.x * w12.y) + (w12.x * w3.y); return max(r / ws, 0); }\n"
// FXAA 3.11 (compact): edge-directed smoothing of the stair-stepped geometry edges
"float3 fxaa(float2 uv, float2 px) { float3 m = S(uv); float lM = lum(m), lNW = lum(S(uv + float2(-1, -1) * px)), lNE = lum(S(uv + float2(1, -1) * px)), lSW = lum(S(uv + float2(-1, 1) * px)), lSE = lum(S(uv + float2(1, 1) * px));\n"
"  float mn = min(lM, min(min(lNW, lNE), min(lSW, lSE))), mx = max(lM, max(max(lNW, lNE), max(lSW, lSE)));\n"
"  if (mx - mn < max(0.0625, mx * 0.125)) return m;\n"
"  float2 d = float2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE)); float dr = max((lNW + lNE + lSW + lSE) * 0.03125, 1.0 / 128); d = clamp(d / (min(abs(d.x), abs(d.y)) + dr), -8, 8) * px;\n"
"  float3 a = 0.5 * (S(uv + d * (1.0 / 3 - 0.5)) + S(uv + d * (2.0 / 3 - 0.5))); float3 b2 = a * 0.5 + 0.25 * (S(uv + d * -0.5) + S(uv + d * 0.5)); float lB = lum(b2);\n"
"  return (lB < mn || lB > mx) ? a : b2; }\n"
// source denser than the window (--res=2): average the source texels under the output pixel instead of skipping some
"float3 area(float2 uv, float2 px) { float2 o = px * 0.25; return 0.25 * (S(uv + float2(-o.x, -o.y)) + S(uv + float2(o.x, -o.y)) + S(uv + float2(-o.x, o.y)) + S(uv + float2(o.x, o.y))); }\n"
"float3 sharp(float3 c, float3 n, float3 s2, float3 e, float3 w, float k) { float3 mn = min(c, min(min(n, s2), min(e, w))), mx = max(c, max(max(n, s2), max(e, w)));\n"
"  float3 wgt = -sqrt(saturate(min(mn, 1.0 - mx) / max(mx, 1e-4))) * lerp(0.125, 0.2, k); return saturate((c + wgt * (n + s2 + e + w)) / (1.0 + 4.0 * wgt)); }\n"
// b = (srcW, srcH, mode bits: 1 upscale (bicubic + sharpen), 2 fxaa, sharpness)
"float4 ps_blit(VO i) : SV_Target { uint md = (uint)b.z; float2 sz = b.xy;\n"
"  float2 pxo = float2(length(float2(ddx(i.uv.x), ddy(i.uv.x))), length(float2(ddx(i.uv.y), ddy(i.uv.y))));\n"
"  bool dn = pxo.x * sz.x > 1.05 || pxo.y * sz.y > 1.05;\n"
"  float3 c; float2 o4 = pxo * 0.25; if ((md & 2) && dn) c = 0.25 * (fxaa(i.uv - o4, 1.0 / sz) + fxaa(i.uv + float2(o4.x, -o4.y), 1.0 / sz) + fxaa(i.uv + float2(-o4.x, o4.y), 1.0 / sz) + fxaa(i.uv + o4, 1.0 / sz));\n"
"  else c = (md & 2) ? fxaa(i.uv, 1.0 / sz) : dn ? area(i.uv, pxo) : S(i.uv);\n"
"  if (!(md & 1)) return float4(c, 1);\n"
"  if (dn) return float4(sharp(c, area(i.uv + float2(0, -pxo.y), pxo), area(i.uv + float2(0, pxo.y), pxo), area(i.uv + float2(pxo.x, 0), pxo), area(i.uv + float2(-pxo.x, 0), pxo), b.w * 0.5), 1);\n"
"  if (pxo.x * sz.x < 0.999 || pxo.y * sz.y < 0.999) c = (md & 2) ? c : cr(i.uv, sz);   // upscaling (output denser than source): bicubic\n"
"  else if (!(md & 2)) c = cr(i.uv, sz);\n"
"  float3 n = cr(i.uv + float2(0, -pxo.y), sz), s2 = cr(i.uv + float2(0, pxo.y), sz), e = cr(i.uv + float2(pxo.x, 0), sz), w = cr(i.uv + float2(-pxo.x, 0), sz);\n"
"  float3 mn = min(c, min(min(n, s2), min(e, w))), mx = max(c, max(max(n, s2), max(e, w)));\n"
"  float3 amp = sqrt(saturate(min(mn, 1.0 - mx) / max(mx, 1e-4))); float3 wgt = -amp * lerp(0.125, 0.2, b.w);\n"
"  return float4(saturate((c + wgt * (n + s2 + e + w)) / (1.0 + 4.0 * wgt)), 1); }\n"
"cbuffer F : register(b1) { uint4 dg; float4 fo; };\n"   // dg = digits (15 = blank), fo = (left, top, pixel scale)
"float4 ps_fps(VO i) : SV_Target { static const uint F[10] = {0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF};\n"
"  float2 p = (i.p.xy - fo.xy) / fo.z; if (p.x < -1 || p.y < -1 || p.x >= 12 || p.y >= 6) discard; int2 q = int2(floor(p)); int c = q.x >= 0 ? q.x / 4 : -1, x = q.x - c * 4;\n"
"  bool on = false; if (c >= 0 && c < 3 && x < 3 && q.y >= 0 && q.y < 5) { uint d = dg[c]; on = d < 10 && ((F[min(d, 9u)] >> (14 - (q.y * 3 + x))) & 1); }\n"
"  return on ? (fo.w > 0 ? float4(0.35, 1, 0.45, 1) : float4(1, 1, 0.3, 1)) : float4(0, 0, 0, 1); }\n"
"float4 ps_me(VO i) : SV_Target {\n"
"  int2 blk = int2(i.p.xy) * 8; int2 hi = int2(a.xy) - 1; float best = 1e9, zero = 0; int2 bd = 0;\n"
"  float cur[64];\n"
"  [unroll] for (int k = 0; k < 64; k++) cur[k] = L1.Load(int3(clamp(blk + int2(k & 7, k >> 3), 0, hi), 0));\n"
"  [loop] for (int dy = -8; dy <= 8; dy++) [loop] for (int dx = -8; dx <= 8; dx++) {\n"
"    float sad = 0;\n"
"    [loop] for (int k = 0; k < 64; k++) sad += abs(cur[k] - L0.Load(int3(clamp(blk + int2(k & 7, k >> 3) + int2(dx, dy), 0, hi), 0)));\n"
"    if (dx == 0 && dy == 0) zero = sad;\n"
"    float cost = sad + 0.35 * (abs(dx) + abs(dy));\n"
"    if (cost < best) { best = cost; bd = int2(dx, dy); }\n"
"  }\n"
"  if (zero <= best + 1.5) { bd = 0; best = zero; }\n"   // prefer no motion unless clearly better
"  return float4(bd, best / 64, zero / 64);\n"
"}\n"
"float4 ps_interp(VO i) : SV_Target {\n"
"  float2 guv = i.uv * a.xy / (a.zw * 8);\n"
"  float4 m = MV.SampleLevel(lin, guv, 0);\n"
"  float2 d = m.xy / a.xy;\n"
"  float3 A = Prev.SampleLevel(lin, i.uv + 0.5 * d, 0).rgb, B = Cur.SampleLevel(lin, i.uv - 0.5 * d, 0).rgb;\n"
"  float3 fb = 0.5 * (Prev.SampleLevel(lin, i.uv, 0).rgb + Cur.SampleLevel(lin, i.uv, 0).rgb);\n"
"  float conf = saturate(1 - abs(lum(A) - lum(B)) * 10) * saturate(1 - m.z * 6);\n"
"  return float4(lerp(fb, 0.5 * (A + B), conf), 1);\n"
"}\n"
// ---- interpolation with the motion of the optical flow engine. FlowC: new picture -> old, FlowP: old -> new, one vector per 4x4 pixels of 1920x1080, 1/32 pixel
"Texture2D<int2> FlowC : register(t5); Texture2D<int2> FlowP : register(t6); Texture2D<float4> FV : register(t7); cbuffer T : register(b2) { float4 tt; };\n"   // tt.x = moment between old (0) and new (1)
"int2 fl(Texture2D<int2> T, int2 p) { return T.Load(int3(clamp(p, 0, int2(479, 269)), 0)); }\n"
"int2 md3(int2 a, int2 b, int2 c) { return max(min(a, b), min(max(a, b), c)); }\n"
"int2 med(Texture2D<int2> T, int2 p) { int2 c = fl(T, p); return md3(md3(fl(T, p + int2(1, 0)), c, fl(T, p - int2(1, 0))), c, md3(fl(T, p + int2(0, 1)), c, fl(T, p - int2(0, 1)))); }\n"   // single wrong vectors go
"float4 ps_flow(VO i) : SV_Target { int2 p = int2(i.p.xy); return float4(med(FlowC, p) / float2(32 * 1920, 32 * 1080), med(FlowP, p) / float2(32 * 1920, 32 * 1080)); }\n"
"float ins(float2 u) { return all(u > 0.002) && all(u < 0.998) ? 1 : 0; }\n"
"float3 dif(float3 x, float3 y) { return abs(x - y); }\n"
"float4 ps_fi(VO i) : SV_Target { float t = tt.x; float2 x = i.uv;\n"
"  float2 y = x, z = x; [unroll] for (int k = 0; k < 4; k++) { y = x - (1 - t) * FV.SampleLevel(lin, y, 0).xy; z = x - t * FV.SampleLevel(lin, z, 0).zw; }\n"   // where this point sits in the new picture (y) and in the old one (z)
"  float2 fy = FV.SampleLevel(lin, y, 0).xy, fz = FV.SampleLevel(lin, z, 0).zw;\n"
"  float3 c1 = Cur.SampleLevel(lin, y, 0).rgb, p1 = Prev.SampleLevel(lin, y + fy, 0).rgb, p2 = Prev.SampleLevel(lin, z, 0).rgb, c2 = Cur.SampleLevel(lin, z + fz, 0).rgb;\n"
"  float2 px = float2(1920, 1080); float r1 = length((fy + FV.SampleLevel(lin, y + fy, 0).zw) * px), r2 = length((fz + FV.SampleLevel(lin, z + fz, 0).xy) * px);\n"   // round trip error: large where something appears or disappears
"  float e1 = dot(dif(c1, p1), 1) + r1 * 0.04, e2 = dot(dif(c2, p2), 1) + r2 * 0.04;\n"
"  float o1 = saturate(1.6 - r1 * 0.35) * ins(y + fy), o2 = saturate(1.6 - r2 * 0.35) * ins(z + fz); e1 += 3 * (1 - ins(y)); e2 += 3 * (1 - ins(z));\n"   // nothing to take from beyond the edge of the screen
"  float3 m1 = lerp(c1, lerp(p1, c1, t), o1), m2 = lerp(p2, lerp(p2, c2, t), o2);\n"   // no counterpart in the other picture: use the one that has it
"  float w1 = 1 / (0.02 + e1 * e1), w2 = 1 / (0.02 + e2 * e2); float3 c = (m1 * w1 + m2 * w2) / (w1 + w2);\n"
"  float3 a0 = Cur.SampleLevel(lin, x, 0).rgb, b0 = Prev.SampleLevel(lin, x, 0).rgb; float s = dot(dif(a0, b0), 1); c = lerp(a0, c, smoothstep(0.015, 0.05, s));\n"   // unchanged pixels (instruments, menus) stay as they are
"  return float4(c, 1); }\n"
// ---- motion blur (--motionblur[=0..2], ini motionblur=1): every pixel is averaged along its own way since the last picture, as a film camera with a half-open shutter sees it.
// What stands still on the screen (instruments, the own car) stays sharp and does not smear into the rest. tt.x = shutter, 0.5 = half of the time between two pictures.
"float mv8(float2 u) { return smoothstep(0.02, 0.06, dot(dif(Cur.SampleLevel(lin, u, 0).rgb, Prev.SampleLevel(lin, u, 0).rgb), 1)); }\n"
"float4 ps_mblur(VO i) : SV_Target { float2 x = i.uv, px = float2(1920, 1080); float3 c0 = Cur.SampleLevel(lin, x, 0).rgb; float4 f = FV.SampleLevel(lin, x, 0); float2 d = f.xy * tt.x; float l = length(d * px);\n"
"  if (l < 0.6) return float4(c0, 1);\n"
"  float trust = saturate(1.6 - length((f.xy + FV.SampleLevel(lin, x + f.xy, 0).zw) * px) * 0.2) ; d *= min(1, 36 / l) * lerp(0.35, 1, trust); l = length(d * px);\n"   // long and doubtful ways are shortened
"  float n = frac(52.9829189 * frac(dot(i.p.xy, float2(0.06711056, 0.00583715)))) - 0.5; float me = mv8(x); if (me <= 0) return float4(c0, 1); float3 s = c0; float w = 1;\n"
"  [loop] for (int k = 0; k < 11; k++) { float2 u = x + d * ((k + 0.5 + n) / 11 - 0.5); if (any(u < 0) || any(u > 1)) continue; float a = saturate(length(FV.SampleLevel(lin, u, 0).xy * tt.x * px) / l * 1.5 - 0.25) * mv8(u); s += Cur.SampleLevel(lin, u, 0).rgb * a; w += a; }\n"
"  return float4(lerp(c0, s / w, me), 1); }\n";

enum { NSLOT = 4, NGEN = 3 };
struct PSlot { ID3D11Texture2D *tI[NGEN], *tC; int hasI; bool busy; float interval; };   // hasI: generated pictures in this slot
static struct {
    float mb = -1; ID3D11PixelShader* mblur; ID3D11Texture2D* mbT[2]; ID3D11ShaderResourceView* mbS[2]; ID3D11RenderTargetView* mbR[2]; bool mbOk[2]; ID3D11Buffer* mbcb;   // motion blur
    bool tried, on; int fg, up, aa; ID3D11PixelShader *flow, *fi; ID3D11Texture2D* fv; ID3D11ShaderResourceView* fvSrv; ID3D11RenderTargetView* fvRtv; ID3D11Buffer* tcb[NGEN]; bool ofPrev;   // fg: generated pictures per real one
    HWND hwnd; IDXGISwapChain1* sc; uint32_t scw, sch; UINT scflags;
    ID3D11DeviceContext* dc;
    ID3D11VertexShader* vs; ID3D11PixelShader *luma, *blit, *me, *interp, *fps; ID3D11Buffer* fcb; ID3D11SamplerState* smp; ID3D11Buffer* cb;
    ID3D11Texture2D *color[2]; ID3D11ShaderResourceView* colorSrv[2];
    ID3D11Texture2D *lum[2]; ID3D11ShaderResourceView* lumSrv[2]; ID3D11RenderTargetView* lumRtv[2];
    ID3D11Texture2D* mv; ID3D11ShaderResourceView* mvSrv; ID3D11RenderTargetView* mvRtv;
    uint32_t sw, sh, lw, lh, bw, bh;      // source size, luma size, block grid
    PSlot slot[NSLOT]; ID3D11RenderTargetView *rtI[NSLOT][NGEN], *rtC[NSLOT];
    int parity; bool prevValid; uint64_t lastFlip; double ema;
    CRITICAL_SECTION cs; HANDLE ev, thr; int q[NSLOT], qn; volatile LONG quit;
    uint32_t frames, generated, dropped; int dumpAt, lastslot;
} P;
static int g_nofps = -1;
static float mblur_str() { if (P.mb < 0) { const char* q = strstr(opts(), "--motionblur"); P.mb = !q ? 0 : q[12] == '=' ? (float)atof(q + 13) : 1; if (!(P.mb >= 0 && P.mb <= 2)) P.mb = 1; } return P.mb; }

static void pres_free_slots() {
    for (int i = 0; i < NSLOT; i++) {
        for (int k = 0; k < NGEN; k++) { if (P.rtI[i][k]) P.rtI[i][k]->Release(); if (P.slot[i].tI[k]) P.slot[i].tI[k]->Release(); P.rtI[i][k] = NULL; }
        if (P.rtC[i]) P.rtC[i]->Release(); if (P.slot[i].tC) P.slot[i].tC->Release();
        P.rtC[i] = NULL; memset(&P.slot[i], 0, sizeof P.slot[i]);
    }
}
static bool pres_make_slots(uint32_t w, uint32_t h) {
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET;
    for (int i = 0; i < NSLOT; i++) {
        if (FAILED(dev->CreateTexture2D(&d, NULL, &P.slot[i].tC))) return false;
        dev->CreateRenderTargetView(P.slot[i].tC, NULL, &P.rtC[i]);
    }
    return true;
}
static bool pres_gen_target(int i, int k) {   // generated pictures: made on first use
    if (P.rtI[i][k]) return true; D3D11_TEXTURE2D_DESC d; P.slot[i].tC->GetDesc(&d); if (FAILED(dev->CreateTexture2D(&d, NULL, &P.slot[i].tI[k]))) return false;
    return SUCCEEDED(dev->CreateRenderTargetView(P.slot[i].tI[k], NULL, &P.rtI[i][k]));
}
static void pres_free_src() {
    for (int i = 0; i < 2; i++) {
        if (P.mbS[i]) P.mbS[i]->Release(); if (P.mbR[i]) P.mbR[i]->Release(); if (P.mbT[i]) P.mbT[i]->Release(); P.mbS[i] = NULL; P.mbR[i] = NULL; P.mbT[i] = NULL; P.mbOk[i] = false;
        if (P.colorSrv[i]) P.colorSrv[i]->Release(); if (P.color[i]) P.color[i]->Release();
        if (P.lumSrv[i]) P.lumSrv[i]->Release(); if (P.lumRtv[i]) P.lumRtv[i]->Release(); if (P.lum[i]) P.lum[i]->Release();
        P.colorSrv[i] = NULL; P.color[i] = NULL; P.lumSrv[i] = NULL; P.lumRtv[i] = NULL; P.lum[i] = NULL;
    }
    if (P.mvSrv) P.mvSrv->Release(); if (P.mvRtv) P.mvRtv->Release(); if (P.mv) P.mv->Release(); P.mvSrv = NULL; P.mvRtv = NULL; P.mv = NULL;
}
static bool pres_make_src(uint32_t w, uint32_t h, float hs, float vs) {
    pres_free_src(); P.sw = w; P.sh = h; P.lw = (rnd(w / hs) + 1) / 2; P.lh = (rnd(h / vs) + 1) / 2; P.bw = (P.lw + 7) / 8; P.bh = (P.lh + 7) / 8; P.prevValid = false;
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1;
    for (int i = 0; i < 2; i++) {
        d.Width = w; d.Height = h; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &P.color[i]))) return false; dev->CreateShaderResourceView(P.color[i], NULL, &P.colorSrv[i]);
        d.Width = P.lw; d.Height = P.lh; d.Format = DXGI_FORMAT_R8_UNORM; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &P.lum[i]))) return false; dev->CreateShaderResourceView(P.lum[i], NULL, &P.lumSrv[i]); dev->CreateRenderTargetView(P.lum[i], NULL, &P.lumRtv[i]);
    }
    d.Width = P.bw; d.Height = P.bh; d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (FAILED(dev->CreateTexture2D(&d, NULL, &P.mv))) return false; dev->CreateShaderResourceView(P.mv, NULL, &P.mvSrv); dev->CreateRenderTargetView(P.mv, NULL, &P.mvRtv);
    return true;
}

static bool pres_mb_target(int i) {   // blurred pictures: made on first use
    if (P.mbR[i]) return true; D3D11_TEXTURE2D_DESC d; P.color[i]->GetDesc(&d); d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    return SUCCEEDED(dev->CreateTexture2D(&d, NULL, &P.mbT[i])) && SUCCEEDED(dev->CreateShaderResourceView(P.mbT[i], NULL, &P.mbS[i])) && SUCCEEDED(dev->CreateRenderTargetView(P.mbT[i], NULL, &P.mbR[i]));
}
static volatile LONG P_shown; static int P_hz;   // pictures handed to the screen; refresh rate of the screen
static void pres_present_tex(ID3D11Texture2D* t) {
    InterlockedIncrement(&P_shown);
    EnterCriticalSection(&P.cs);
    ID3D11Texture2D* bb = NULL;
    if (P.sc && SUCCEEDED(P.sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb))) {
        ctx->CopyResource(bb, t); bb->Release();
        // vsync (ini / F9, window.cpp): without the tearing flag the desktop shows whole frames only, the newest one, and Present does not block
        dl_present_lock(true); dl_swapchain(P.sc)->Present(0, (P.scflags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) && GetPropA(P.hwnd, "gt5p_novsync") ? DXGI_PRESENT_ALLOW_TEARING : 0); dl_present_lock(false);
    }
    LeaveCriticalSection(&P.cs);
}
static void pres_sleep_until(uint64_t t) {
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    for (;;) { uint64_t n = qpc(); if (n >= t) return; double ms = (double)(t - n) * 1000.0 / f.QuadPart; if (ms > 1.5) Sleep(1); else YieldProcessor(); }
}
static DWORD WINAPI pres_thread(void*) {
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    while (!P.quit) {
        if (WaitForSingleObject(P.ev, 100) != WAIT_OBJECT_0) continue;
        for (;;) {
            EnterCriticalSection(&P.cs); int s = -1;
            if (P.qn) { s = P.q[0]; for (int i = 1; i < P.qn; i++) P.q[i - 1] = P.q[i]; P.qn--; }
            LeaveCriticalSection(&P.cs);
            if (s < 0) break;
            PSlot& sl = P.slot[s]; uint64_t t0 = qpc();
            for (int k = 0; k < sl.hasI; k++) { pres_present_tex(sl.tI[k]); pres_sleep_until(t0 + (uint64_t)(sl.interval * (k + 1) / (sl.hasI + 1) * f.QuadPart)); }
            pres_present_tex(sl.tC);
            sl.busy = false;
        }
    }
    return 0;
}
static HWND own_window() {   // by class and process: FindWindow alone picks up a second running copy of the game
    for (HWND h = NULL; (h = FindWindowExA(NULL, h, "gt5p", NULL));) { DWORD pid = 0; GetWindowThreadProcessId(h, &pid); if (pid == GetCurrentProcessId()) return h; }
    return NULL;
}
static int pres_ngen() { int n = P.fg, m = P_hz > 0 ? (P_hz + 5) / 60 - 1 : n; return n > m ? m > 1 ? m : 1 : n; }   // never more pictures than the screen can show
static bool pres_init() {
    P.tried = true;
    const char* cl = opts();
    { const char* q = strstr(cl, "--framegen"); P.fg = !q ? 0 : q[10] == '=' ? atoi(q + 11) : 1; if (P.fg < 0) P.fg = 0; if (P.fg > NGEN) P.fg = NGEN; }
    P.up = strstr(cl, "--upscale") && !strstr(cl, "--upscale=0"); P.aa = strstr(cl, "--fxaa") && !strstr(cl, "--fxaa=0");
    if (!P.fg && !P.up && !P.aa && mblur_str() <= 0 && !strstr(cl, "--dxpresent") && g_res <= 1 && !g_dbg) return false;
    P.hwnd = own_window(); if (!P.hwnd) { P.tried = false; return false; }   // window thread not up yet: retry at the next flip
    { const char* d = strstr(cl, "--fgdump="); P.dumpAt = d ? atoi(d + 9) : 0; }
    ID3D11Multithread* mt = NULL; if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11Multithread), (void**)&mt))) { mt->SetMultithreadProtected(TRUE); mt->Release(); }
    IDXGIDevice* dd = NULL; IDXGIAdapter* ad = NULL; IDXGIFactory2* fac = NULL;
    if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dd)) || FAILED(dd->GetAdapter(&ad)) || FAILED(ad->GetParent(__uuidof(IDXGIFactory2), (void**)&fac))) { logf_("[FG] no DXGI factory\n"); return false; }
    { MONITORINFOEXA mi; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi; DEVMODEA dm; memset(&dm, 0, sizeof dm); dm.dmSize = sizeof dm; if (GetMonitorInfoA(MonitorFromWindow(P.hwnd, MONITOR_DEFAULTTONEAREST), (MONITORINFO*)&mi) && EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) P_hz = (int)dm.dmDisplayFrequency; if (P_hz < 30) P_hz = 0; logf_("[FG] screen %d Hz, up to %d added pictures\n", P_hz, P.fg ? pres_ngen() : 0); }
    RECT rc; GetClientRect(P.hwnd, &rc); P.scw = rc.right; P.sch = rc.bottom; if (!P.scw || !P.sch) { P.tried = false; return false; }
    BOOL tear = FALSE; IDXGIFactory5* f5 = NULL;
    if (SUCCEEDED(fac->QueryInterface(__uuidof(IDXGIFactory5), (void**)&f5))) { f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tear, sizeof tear); f5->Release(); }
    P.scflags = tear ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    DXGI_SWAP_CHAIN_DESC1 sd; memset(&sd, 0, sizeof sd);
    sd.Width = P.scw; sd.Height = P.sch; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 3; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; sd.Scaling = DXGI_SCALING_STRETCH; sd.Flags = P.scflags;
    HRESULT hr = fac->CreateSwapChainForHwnd(dev, P.hwnd, &sd, NULL, NULL, &P.sc);
    if (SUCCEEDED(hr)) fac->MakeWindowAssociation(P.hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    fac->Release(); ad->Release(); dd->Release();
    if (FAILED(hr)) { logf_("[FG] CreateSwapChain failed %08x\n", (unsigned)hr); return false; }
    if (FAILED(dev->CreateDeferredContext(0, &P.dc))) { logf_("[FG] no deferred context\n"); return false; }
    ID3DBlob *code = NULL, *err = NULL;
    auto mk = [&](const char* entry, const char* tgt, void** out) -> bool {
        if (FAILED(D3DCompile(PRES_SRC, strlen(PRES_SRC), NULL, NULL, NULL, entry, tgt, 0, 0, &code, &err))) { logf_("[FG] %s: %s\n", entry, err ? (char*)err->GetBufferPointer() : "?"); return false; }
        HRESULT h = tgt[0] == 'v' ? dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, (ID3D11VertexShader**)out) : dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, (ID3D11PixelShader**)out);
        code->Release(); return SUCCEEDED(h); };
    if (!mk("vs", "vs_5_0", (void**)&P.vs) || !mk("ps_luma", "ps_5_0", (void**)&P.luma) || !mk("ps_blit", "ps_5_0", (void**)&P.blit) || !mk("ps_me", "ps_5_0", (void**)&P.me) || !mk("ps_interp", "ps_5_0", (void**)&P.interp) || !mk("ps_fps", "ps_5_0", (void**)&P.fps)
        || !mk("ps_flow", "ps_5_0", (void**)&P.flow) || !mk("ps_fi", "ps_5_0", (void**)&P.fi) || !mk("ps_mblur", "ps_5_0", (void**)&P.mblur)) return false;
    D3D11_SAMPLER_DESC sm; memset(&sm, 0, sizeof sm); sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sm.MaxLOD = 1000;
    dev->CreateSamplerState(&sm, &P.smp);
    D3D11_BUFFER_DESC bd; memset(&bd, 0, sizeof bd); bd.ByteWidth = 32; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&bd, NULL, &P.cb); dev->CreateBuffer(&bd, NULL, &P.fcb); bd.ByteWidth = 16; for (auto& b : P.tcb) dev->CreateBuffer(&bd, NULL, &b); dev->CreateBuffer(&bd, NULL, &P.mbcb);
    { D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = OF_W / OF_G; d.Height = OF_H / OF_G; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1; d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
      if (FAILED(dev->CreateTexture2D(&d, NULL, &P.fv))) return false; dev->CreateShaderResourceView(P.fv, NULL, &P.fvSrv); dev->CreateRenderTargetView(P.fv, NULL, &P.fvRtv); }
    if (!pres_make_slots(P.scw, P.sch)) return false;
    InitializeCriticalSection(&P.cs); P.ev = CreateEventA(NULL, FALSE, FALSE, NULL); P.thr = CreateThread(NULL, 0, pres_thread, NULL, 0, NULL);
    SetPropA(P.hwnd, "gt5p_dx", (HANDLE)1);   // tells the window thread to stop its GDI blit
    logf_("[FG] direct present on (%ux%u, tearing %d), frame generation %s\n", P.scw, P.sch, (int)tear, P.fg ? "on" : "off"); if (P.fg || mblur_str() > 0) of_init();
    return true;
}
static void pres_dump(ID3D11Texture2D* t, const char* name) {
    D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); if (d.Format >= DXGI_FORMAT_BC1_TYPELESS && d.Format <= DXGI_FORMAT_BC7_UNORM_SRGB) return;   // block-compressed: not 4 bytes a pixel
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = NULL; if (FAILED(dev->CreateTexture2D(&d, NULL, &st))) return;
    ctx->CopyResource(st, t); D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
        FILE* f = fopen(name, "wb"); if (f) {
            uint32_t sz = 54 + d.Width * d.Height * 4; uint8_t h[54] = {'B', 'M'}; memcpy(h + 2, &sz, 4); h[10] = 54; h[14] = 40; memcpy(h + 18, &d.Width, 4); int32_t nh = -(int32_t)d.Height; memcpy(h + 22, &nh, 4); h[26] = 1; h[28] = 32;
            fwrite(h, 1, 54, f);
            for (uint32_t y = 0; y < d.Height; y++) { const uint8_t* r = (const uint8_t*)m.pData + y * m.RowPitch; for (uint32_t x = 0; x < d.Width; x++) { uint8_t px[4] = {r[x * 4 + 2], r[x * 4 + 1], r[x * 4], 255}; fwrite(px, 1, 4, f); } }
            fclose(f); }
        ctx->Unmap(st, 0); }
    st->Release();
}
// called from gpu_flip with the display surface texture; dw x dh is the display size in guest rows, vs the surface's vertical supersampling
static void pres_flip(Surf& s, uint32_t dw, uint32_t dh, float vs, float hs) {
    if (!P.tried && !pres_init()) { if (P.tried) P.tried = true; return; }
    if (!P.sc || !dw || !dh || !s.t) return;
    uint32_t sw = rnd(dw * hs), sh = rnd(dh * vs); if (sw > s.w) sw = s.w; if (sh > s.h) sh = s.h;
    RECT rc; GetClientRect(P.hwnd, &rc); uint32_t cw = rc.right, ch = rc.bottom; if (!cw || !ch) return;
    if (cw != P.scw || ch != P.sch) {      // window resized: wait for the presenter to drain, then rebuild the swapchain buffers and slots
        for (int i = 0; i < 200; i++) { EnterCriticalSection(&P.cs); bool idle = !P.qn; for (int k = 0; k < NSLOT; k++) if (P.slot[k].busy) idle = false; if (idle) break; LeaveCriticalSection(&P.cs); Sleep(1); }
        pres_free_slots();
        if (SUCCEEDED(dl_swapchain(P.sc)->ResizeBuffers(0, cw, ch, DXGI_FORMAT_UNKNOWN, P.scflags))) { P.scw = cw; P.sch = ch; pres_make_slots(cw, ch); }
        LeaveCriticalSection(&P.cs);
        if (!P.slot[0].tC) return;
    }
    if (sw != P.sw || sh != P.sh || !P.color[0]) { if (!pres_make_src(sw, sh, hs, vs)) return; }
    uint64_t now = qpc(); LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
    double dt = P.lastFlip ? (double)(now - P.lastFlip) / fq.QuadPart : 0; P.lastFlip = now;
    if (dt > 0.0 && dt < 0.2) P.ema = P.ema ? P.ema * 0.8 + dt * 0.2 : dt;
    int cur = P.parity, prev = cur ^ 1; P.parity ^= 1; P.frames++;
    ID3D11DeviceContext* c = P.dc;
    D3D11_BOX box = {0, 0, 0, sw, sh, 1};
    int slot = -1; EnterCriticalSection(&P.cs); for (int i = 0; i < NSLOT; i++) if (!P.slot[i].busy) { slot = i; break; } LeaveCriticalSection(&P.cs);
    if (slot < 0) { P.dropped++; P.prevValid = false; ctx->CopySubresourceRegion(P.color[cur], 0, 0, 0, 0, s.t, 0, &box); return; }
    bool fg = P.fg && P.prevValid && P.ema > 0.004 && P.ema < 0.05 && dt > 0.002 && dt < 0.08;
    float cbv[8] = {(float)P.lw, (float)P.lh, (float)P.bw, (float)P.bh, (float)sw, (float)sh, (float)((P.up ? 1 : 0) | (P.aa && !dl_active() ? 2 : 0)), 0.6f};
    c->UpdateSubresource(P.cb, 0, NULL, cbv, 0, 0);
    c->CopySubresourceRegion(P.color[cur], 0, 0, 0, 0, s.t, 0, &box);
    auto setup = [&] {
        c->IASetInputLayout(NULL); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(P.vs, NULL, 0); c->PSSetConstantBuffers(0, 1, &P.cb); c->PSSetSamplers(0, 1, &P.smp);
        c->OMSetBlendState(NULL, NULL, 0xFFFFFFFF); c->OMSetDepthStencilState(NULL, 0); c->RSSetState(NULL); };
    setup();
    auto pass = [&](ID3D11RenderTargetView* rtv, ID3D11PixelShader* ps, uint32_t w, uint32_t h, float x0, float y0, float vw, float vh, bool clear) {
        ID3D11ShaderResourceView* none[8] = {}; c->PSSetShaderResources(0, 8, none);
        c->OMSetRenderTargets(1, &rtv, NULL); D3D11_VIEWPORT vp = {x0, y0, vw, vh, 0, 1}; c->RSSetViewports(1, &vp);
        D3D11_RECT r = {0, 0, (LONG)w, (LONG)h}; c->RSSetScissorRects(1, &r);
        if (clear) { float z[4] = {0, 0, 0, 1}; c->ClearRenderTargetView(rtv, z); }
        c->PSSetShader(ps, NULL, 0);
    };
    bool mb = mblur_str() > 0 && g_frame - g_race_frame < 3, flow = P.prevValid && dt > 0.002 && dt < 0.08, of = (P.fg || mb) && of_init();
    if (of) {   // the engine works on the immediate context: draw its input, submit, let it run, then record the rest
        pass(OF.inRtv[cur], P.blit, OF_W, OF_H, 0, 0, OF_W, OF_H, false);
        { float v[8]; memcpy(v, cbv, sizeof v); v[6] = 0; c->UpdateSubresource(P.cb, 0, NULL, v, 0, 0); ID3D11ShaderResourceView* t0 = P.colorSrv[cur]; c->PSSetShaderResources(0, 1, &t0); c->Draw(3, 0); }
        { ID3D11ShaderResourceView* none[8] = {}; c->PSSetShaderResources(0, 8, none); ID3D11RenderTargetView* nr = NULL; c->OMSetRenderTargets(1, &nr, NULL); }
        ID3D11CommandList* cl = NULL; c->FinishCommandList(FALSE, &cl); if (cl) { ctx->ExecuteCommandList(cl, TRUE); cl->Release(); }
        if (flow && P.ofPrev) of = of_run(cur, prev); else fg = flow = false;
        P.ofPrev = true; setup(); c->UpdateSubresource(P.cb, 0, NULL, cbv, 0, 0);
    } else P.ofPrev = false;
    // luma of the new frame
    if (!of) pass(P.lumRtv[cur], P.luma, P.lw, P.lh, 0, 0, (float)P.lw, (float)P.lh, false);
    if (!of) { ID3D11ShaderResourceView* t0 = P.colorSrv[cur]; c->PSSetShaderResources(0, 1, &t0); c->Draw(3, 0); }
    // letterboxed viewport on the window-sized output
    float ar = (float)dw / dh, vw = (float)P.scw, vh = vw / ar; if (vh > P.sch) { vh = (float)P.sch; vw = vh * ar; }
    float vx = ((float)P.scw - vw) * 0.5f, vy = ((float)P.sch - vh) * 0.5f;
    PSlot& sl = P.slot[slot]; sl.hasI = 0; sl.busy = true; sl.interval = (float)P.ema;
    P.mbOk[cur] = false;
    if (of && flow && (fg || mb)) { pass(P.fvRtv, P.flow, OF_W / OF_G, OF_H / OF_G, 0, 0, OF_W / OF_G, OF_H / OF_G, false); c->PSSetShaderResources(5, 2, OF.mvSrv); c->Draw(3, 0); }
    if (of && flow && mb && pres_mb_target(cur)) {
        float t[4] = {0.5f * mblur_str(), 0, 0, 0}; c->UpdateSubresource(P.mbcb, 0, NULL, t, 0, 0);
        pass(P.mbR[cur], P.mblur, sw, sh, 0, 0, (float)sw, (float)sh, false); c->PSSetConstantBuffers(2, 1, &P.mbcb);
        ID3D11ShaderResourceView* s2[2] = {P.colorSrv[cur], P.colorSrv[prev]}; c->PSSetShaderResources(0, 2, s2); c->PSSetShaderResources(7, 1, &P.fvSrv); c->Draw(3, 0); P.mbOk[cur] = true;
    }
    ID3D11ShaderResourceView *show = P.mbOk[cur] ? P.mbS[cur] : P.colorSrv[cur], *was = P.mbOk[prev] ? P.mbS[prev] : P.colorSrv[prev];
    if (fg && of) {
        const int ng = pres_ngen(); for (int k = 0; k < ng && pres_gen_target(slot, k); k++) {
            float t[4] = {(float)(k + 1) / (ng + 1), 0, 0, 0}; c->UpdateSubresource(P.tcb[k], 0, NULL, t, 0, 0);
            pass(P.rtI[slot][k], P.fi, P.scw, P.sch, vx, vy, vw, vh, true); c->PSSetConstantBuffers(2, 1, &P.tcb[k]);
            ID3D11ShaderResourceView* s2[2] = {show, was}; c->PSSetShaderResources(0, 2, s2); c->PSSetShaderResources(7, 1, &P.fvSrv); c->Draw(3, 0);
            sl.hasI = k + 1; P.generated++;
        }
    } else if (fg && pres_gen_target(slot, 0)) {
        pass(P.mvRtv, P.me, P.bw, P.bh, 0, 0, (float)P.bw, (float)P.bh, false);
        { ID3D11ShaderResourceView* t[4] = {NULL, NULL, P.lumSrv[cur], P.lumSrv[prev]}; c->PSSetShaderResources(0, 4, t); c->Draw(3, 0); }
        pass(P.rtI[slot][0], P.interp, P.scw, P.sch, vx, vy, vw, vh, true);
        { ID3D11ShaderResourceView* t[5] = {P.colorSrv[cur], P.colorSrv[prev], NULL, NULL, P.mvSrv}; c->PSSetShaderResources(0, 5, t); c->Draw(3, 0); }
        sl.hasI = 1; P.generated++;
    }
    pass(P.rtC[slot], P.blit, P.scw, P.sch, vx, vy, vw, vh, true);
    { ID3D11ShaderResourceView* t0 = show; c->PSSetShaderResources(0, 1, &t0); c->Draw(3, 0); }
    if (g_nofps < 0) g_nofps = strstr(opts(), "--nofps") != NULL;
    if (!g_nofps) {   // game frames per second (generated frames not counted), top right
        static uint64_t f0; static uint32_t fn, fv, fs; static LONG sh0; fn++; if (!f0) f0 = now; if (now - f0 >= (uint64_t)fq.QuadPart) { fv = (uint32_t)(fn * (double)fq.QuadPart / (now - f0) + 0.5); if (fv > 999) fv = 999; LONG q = P_shown; fs = (uint32_t)((q - sh0) * (double)fq.QuadPart / (now - f0) + 0.5); if (fs > 999) fs = 999; sh0 = q; f0 = now; fn = 0; }
        float px = (float)(int)(vh / 240 + 0.5f); if (px < 2) px = 2;
        for (int g = 0; g < (P.fg && fs ? 2 : 1); g++) {   // yellow = the game, green to its left = with the generated pictures, as counted at the screen
            uint32_t v = g ? fs : fv; struct { uint32_t d[4]; float o[4]; } fc = {{v >= 100 ? v / 100 : 15, v >= 10 ? v / 10 % 10 : 15, v % 10, 0}, {vx + vw - (g ? 28 : 14) * px, vy + 3 * px, px, (float)g}};
            c->UpdateSubresource(P.fcb, 0, NULL, &fc, 0, 0); c->PSSetConstantBuffers(1, 1, &P.fcb); c->PSSetShader(P.fps, NULL, 0); c->OMSetRenderTargets(1, &P.rtC[slot], NULL); c->Draw(3, 0);
            for (int k = 0; k < sl.hasI; k++) { c->OMSetRenderTargets(1, &P.rtI[slot][k], NULL); c->Draw(3, 0); }
        }
    }
    dbg_draw_menu(c, P.rtC[slot], P.rtI[slot], sl.hasI, vx, vy, vh); P.lastslot = slot;
    { ID3D11ShaderResourceView* none[8] = {}; c->PSSetShaderResources(0, 8, none); ID3D11RenderTargetView* nr = NULL; c->OMSetRenderTargets(1, &nr, NULL); }
    ID3D11CommandList* cl = NULL; c->FinishCommandList(FALSE, &cl);
    if (cl) { ctx->ExecuteCommandList(cl, TRUE); cl->Release(); }
    P.prevValid = true;
    if (P.dumpAt && (int)P.frames >= P.dumpAt && (P.frames - P.dumpAt) % 200 == 0 && P.frames - P.dumpAt < 1800) { char n[48]; snprintf(n, sizeof n, "fg_interp_%u.bmp", P.frames); if (sl.hasI) pres_dump(sl.tI[0], n); snprintf(n, sizeof n, "fg_real_%u.bmp", P.frames); pres_dump(sl.tC, n); logf_("[FG] dumped frame %u\n", P.frames); }
    EnterCriticalSection(&P.cs); P.q[P.qn++] = slot; LeaveCriticalSection(&P.cs); SetEvent(P.ev);
    static uint64_t lastlog; if (now - lastlog > (uint64_t)fq.QuadPart * 5) { lastlog = now; logf_("[FG] frames %u generated %u dropped %u, game %.1f fps\n", P.frames, P.generated, P.dropped, P.ema > 0 ? 1.0 / P.ema : 0.0); }
}
