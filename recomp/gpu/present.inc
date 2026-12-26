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
"SamplerState lin : register(s0); Texture2D<float4> Full : register(t8); Texture2D<float4> Base : register(t9); Texture2D<float4> XD : register(t10); Texture2D<float> XZ : register(t11); Texture2D<float4> XM : register(t12); Texture2D<float4> Full0 : register(t13); Texture2D<float4> XP : register(t15); Texture2D<float4> Base0 : register(t14);\n"   // finished picture, the same without instruments, exact motion new -> old and depth (dlss.inc)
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
"float ins(float2 u) { return all(u > 0.002) && all(u < 0.998) ? 1 : 0; }\n"
"float3 dif(float3 x, float3 y) { return abs(x - y); }\n"
// Did anything change around here? Asked pixel by pixel the answer was yes and no in turns along a bright edge that moved a little, and the edge came out as a row of dots (dark dashes on a sunlit roof).
"float chg(float2 x) { float m = 0; [unroll] for (int k = 0; k < 9; k++) { float2 u = x + float2(k % 3 - 1, k / 3 - 1) * 1.6 / float2(1920, 1080); m = max(m, dot(dif(Cur.SampleLevel(lin, u, 0).rgb, Prev.SampleLevel(lin, u, 0).rgb), 1)); } return m; }\n"
"float3 hud(float3 c, float2 x) { float3 f = Full.SampleLevel(lin, x, 0).rgb, b = Base.SampleLevel(lin, x, 0).rgb, b0 = Base0.SampleLevel(lin, x, 0).rgb;\n"
// f = b * k + colour of the instrument. k from one picture: 0 when it is lighter than the scene, f / b when darker. Where the scene behind changed since the picture before, the two give k exactly
// (white digits on a white number plate cannot be told apart in one picture).
"  float3 e = f - b, d = b - b0, k = saturate((f + 0.004) / (b + 0.004));\n"
// lighter than the scene: a digit on a dark dial. Its colour I = the lightest around here, the dial lets K0 through (its darkest place around here); a soft edge is a mix of both. Treated as solid it left hollow digits over white road markings.
"  [branch] if (max(e.r, max(e.g, e.b)) > 0.012) { float3 I = f, K0 = 1; float lo = 0; [unroll] for (int j = 0; j < 12; j++) { float a = j * 0.785398; float2 u = x + float2(cos(a), sin(a)) * (j < 8 ? 2.5 : 5) * (j < 8 ? 1 : float2(1.4142, 1.4142)) / float2(1920, 1080);\n"
"      float3 ff = Full.SampleLevel(lin, u, 0).rgb, bb = Base.SampleLevel(lin, u, 0).rgb; I = max(I, ff); float s = dot(ff - bb, 1); if (s < lo) { lo = s; K0 = saturate((ff + 0.004) / (bb + 0.004)); } }\n"
"    k = K0 * saturate((I - f) / max(I - b * K0, 0.02)); }\n"
"  if (tt.z > 0) { float dd = dot(d, d); float3 g = f - Full0.SampleLevel(lin, x, 0).rgb; k = lerp(k, saturate(dot(g, d) / max(dd, 1e-5)), smoothstep(0.01, 0.04, dd)); }\n"
"   return saturate(f + (c - b) * k); }\n"   // instruments, text and menus always come from the finished picture
"float4 ps_hud(VO i) : SV_Target { return float4(hud(Cur.SampleLevel(lin, i.uv, 0).rgb, i.uv), 1); }\n"
// interpolation with exact motion: which point y of the new picture is at x at the moment t? y + (1 - t) * motion(y) = x. Several starting points, the nearest surface wins.
"cbuffer X : register(b3) { float4 xz; };\n"   // xz.x, xz.y: metres = y / (depth - x); zw = size of the motion picture
// XD = motion and distance of the NEAREST surface in 3x3 pixels: a smoothed edge pixel shows mostly the colour of the car but may carry the motion of the road, and left an outline of the car behind.
"float dw(int2 p) { float d = XZ.Load(int3(p, 0)) - xz.x, w = xz.y / (abs(d) < 1e-9 ? 1e-9 : d); return w <= 0 || w > 1e5 ? 1e5 : w; }\n"
"float4 ps_dil(VO i) : SV_Target { int2 p = int2(i.p.xy), m = int2(xz.zw) - 1, b = p; float bw = dw(p); [unroll] for (int k = 0; k < 9; k++) { int2 q = clamp(p + int2(k % 3 - 1, k / 3 - 1), 0, m); float w = dw(q); if (w < bw * 0.98) { bw = w; b = q; } } float4 m4 = XM.Load(int3(b, 0)); return float4(m4.xy, bw, m4.z); }\n"
"float4 xd(float2 u) { return XD.Load(int3(clamp(int2(u * xz.zw), 0, int2(xz.zw) - 1), 0)); }\n"
"float xw(float2 u) { return xd(u).z; }\n"
// beyond the edge of the picture the motion goes on as it changes just inside (road under the car, walls beside it)
"float2 xm(float2 u) { float2 e = clamp(u, 0.004, 0.996); if (all(u == saturate(u))) return xd(u).xy; float2 g = u - e, s = float2(g.x > 0 ? -0.02 : 0.02, g.y > 0 ? -0.03 : 0.03) * (g != 0); float4 a = xd(e), b = xd(e + s);\n"
"  if (abs(a.z - b.z) > 0.4 * min(a.z, b.z)) return a.xy; float l = max(length(s), 1e-5); return a.xy + (a.xy - b.xy) * min(length(g) / l, 4); }\n"
"bool alien(float2 z, float2 v) { float2 m = xm(saturate(z)); float a = length(m), b = length(v); return b > 0.002 && (a < 0.2 * b || dot(m, v) < 0.6 * a * b); }\n"   // something that moves differently (the own car) covered this place in the old picture. The road moves less and less towards the horizon: only a much slower or sideways motion counts
// XP = motion and distance of the picture before (nothing bound: 0 = not known). A place in the old picture counts only when the same surface was there; otherwise the edge of the car came along as a thin line beside it.
"float4 pd(float2 u) { return XP.Load(int3(clamp(int2(u * xz.zw), 0, int2(xz.zw) - 1), 0)); }\n"
"float pw(float2 u) { return pd(u).z; }\n"
"bool same(float2 z, float w) { float p = pw(z), e = 0.07 + 0.001 * min(w, 300); return p <= 0 || (p > (1 - e) * w && p < (1 + e) * w) || (p > 5e4 && w > 5e4); }\n"   // w = distance this point had in the picture before
// background beside a car: the smoothed and blurred edge has the colour of the car in it, so look 3 pixels around as well
// Distance alone is not enough: the road beside a bumper is as far away as the bumper. It has to MOVE like the background (m) as well, not like the near thing (n).
"bool bgm(float4 d, float w, float2 m, float2 n) { return d.z > 0.75 * w && length((d.xy - m) * float2(1920, 1080)) < 0.4 * length((d.xy - n) * float2(1920, 1080)); }\n"
"bool clr(float2 u, float w, float2 m, float2 n) { bool r = ins(u) > 0; [unroll] for (int k = 0; k < 4; k++) r = r && bgm(xd(u + float2(k & 1 ? 3 : -3, k & 2 ? 3 : -3) / float2(1920, 1080)), w, m, n); return r; }\n"
"bool clp(float2 u, float w, float2 m, float2 n) { bool r = ins(u) > 0; [unroll] for (int k = 0; k < 4; k++) r = r && bgm(pd(u + float2(k & 1 ? 3 : -3, k & 2 ? 3 : -3) / float2(1920, 1080)), w, m, n); return r; }\n"
"float3 mean9(Texture2D T, float2 u) { float3 s = 0; [unroll] for (int k = 0; k < 9; k++) s += T.SampleLevel(lin, u + float2(k % 3 - 1, k / 3 - 1) * 2.5 / float2(1920, 1080), 0).rgb; return s / 9; }\n"
"float4 ps_fx(VO i) : SV_Target { float t = tt.x; float2 x = i.uv, px = float2(1920, 1080), by = x; float bw = 1e9, far = -1, near = 1e9; float2 fv = 0, nv = 0, bn = x; float br = 1e9; float2 bv = 0; bool ok = false, crack = false; float still = 1e9, xz0 = xw(x);\n"
"  static const float2 O[19] = {float2(0,0), float2(6,0), float2(-6,0), float2(0,6), float2(0,-6), float2(20,8), float2(-20,8), float2(20,-8), float2(-20,-8), float2(48,0), float2(-48,0), float2(0,36), float2(0,-36), float2(110,0), float2(-110,0), float2(200,0), float2(-200,0), float2(0,90), float2(0,-90)};\n"
"  [loop] for (int k = 0; k < 19; k++) { float2 u = saturate(x + O[k] / px), v = xm(u); float w = xw(u); if (k < 9 && w > far) { far = w; fv = v; } if (k < 13 && w < near) { near = w; nv = v; } if (w < 1.15 * xz0) still = min(still, length(v * px));\n"
"    if (k > 12 && length(v * px) < 40) continue; if (ok && length((v - bv) * px) < 1.5) continue;\n"   // moves like what was found already: leads to the same place, and that is nearly every pixel; the far ones only for something fast right in front of the camera
"    float2 y = x - (1 - t) * v; y = x - (1 - t) * xm(y); y = x - (1 - t) * xm(y); y = x - (1 - t) * xm(y); float2 q = xm(y); float r = length((y + (1 - t) * q - x) * px);\n"
"    if (r < 0.9 + 0.02 * length(q * px) && all(y >= -0.2) && all(y <= 1.2)) { float yw = xw(y); if (yw < bw * 0.98) { bw = yw; by = y; bv = q; ok = true; } }\n"   // close and fast surfaces stretch: a little more room there
"    if (r < br && all(y >= 0) && all(y <= 1)) { br = r; bn = y; } }\n"
"  if (!ok && br < 12 && (tt.y == 1 || br < 2.2 || xw(bn) > 0.7 * far)) { by = bn; ok = true; crack = true; }\n"   // a crack in a stretched surface. Not when something near covers something far there: that hole gets the old picture's background, or a lamp post shows twice
"  float bw0 = xd(saturate(by)).w;\n"
"  float3 c = 0; bool got = false; if (tt.y != 1 && pw(x) > 0 && (!ok || (near < 0.75 * bw && length((nv - xm(by)) * px) > 2.5 && ((crack && br >= 2.2) || !same(by + xm(by), bw0))))) { float2 b0 = ok ? by : x - (1 - t) * fv, z0 = ok ? by + xm(by) : x + t * fv; float w = ok ? bw : far; float2 m = ok ? xm(by) : fv;\n"   // shown by one picture only. Near and far moving alike uncover nothing: there the search only brought specks from beside
"    static const float2 R[21] = {float2(0,0), float2(3,0), float2(-3,0), float2(0,3), float2(0,-3), float2(5,5), float2(-5,5), float2(5,-5), float2(-5,-5), float2(9,0), float2(-9,0), float2(0,9), float2(0,-9), float2(15,0), float2(-15,0), float2(0,15), float2(0,-15), float2(24,0), float2(-24,0), float2(0,24), float2(0,-24)};\n"
"    if (ins(b0) + ins(z0) > 0) [loop] for (int k = 0; k < (near < 1.5 ? 9 : 21) && !got; k++) { float2 b = b0 + R[k] / px, a = z0 + R[k] / px; if (clr(b, w, m, nv)) { c = Cur.SampleLevel(lin, b, 0).rgb; got = true; } else if (clp(a, w, m, nv)) { c = Prev.SampleLevel(lin, a, 0).rgb; got = true; } } }\n"
"  if (got) {}\n"
"  else if (ok && any(by != saturate(by))) { float2 z = by + xm(by); if (tt.y != 1 && alien(z, xm(by))) { c = Cur.SampleLevel(lin, x, 0).rgb; bw = 1e9; } else if (all(z > 0.002) && z.x < 0.998 && z.y < 0.998) c = Prev.SampleLevel(lin, z, 0).rgb; else c = Cur.SampleLevel(lin, saturate(by), 0).rgb; }\n"   // already out of the new picture: the old one has it
"  else if (ok) { float2 v = xm(by), z = by + v; float3 n = Cur.SampleLevel(lin, by, 0).rgb, o = Prev.SampleLevel(lin, z, 0).rgb; float e = dot(dif(n, o), 1); c = lerp(n, lerp(o, n, t), ins(z) * (1 - smoothstep(0.08, 0.25, e)) * (same(z, bw0) ? 1 : 0));\n"
"    if (tt.y != 1 && near < 0.75 * bw && same(z, bw0) && ins(z) > 0) { bool cn = clr(by, bw, v, nv), co = clp(z, bw, v, nv); if (co && !cn) c = o; else if (cn && !co) c = n; } }\n"   // motion blur smears a car some pixels onto the road: take the picture that is clean here, or the smear stays behind as a line of its own   // was hidden or changed since: only the new picture knows it
"  else if (tt.y != 1 && near < 1.5 && (xz0 > 1.5 || pw(x) > 1.5)) c = xz0 > 1.5 ? Cur.SampleLevel(lin, x, 0).rgb : Prev.SampleLevel(lin, x, 0).rgb;\n"   // a side window narrower than the way of the landscape behind it: neither picture shows this point. Whole pieces of one picture, no search for crumbs
"  else { float2 z = x + t * fv, zc = x - (1 - t) * fv; c = tt.y != 1 && alien(z, fv) ? Cur.SampleLevel(lin, x, 0).rgb : ins(z) ? Prev.SampleLevel(lin, z, 0).rgb : Cur.SampleLevel(lin, saturate(x - (1 - t) * fv), 0).rgb; }\n"   // only the old picture shows this place: background that is being covered
"  float3 a0 = Cur.SampleLevel(lin, x, 0).rgb; float keep = 0, lm = length(xm(x) * px); [branch] if (lm > 4 && bw > 0.9 * xz0 && still < 0.3 * lm) { float3 mA = mean9(Cur, x), mC = ok ? mean9(Cur, saturate(by)) : c; float moved = tt.y == 1 ? 1 : smoothstep(0.04, 0.12, dot(dif(mC, mA), 1)) * smoothstep(4, 10, lm);\n"   // averages: single pixels of moving asphalt made the edge of a shadow fray
"    [branch] if (moved > 0) keep = (1 - smoothstep(0.02, 0.07, dot(dif(mA, mean9(Prev, x)), 1))) * moved * (1 - smoothstep(0.35, 0.6, dot(dif(c, a0), 1))); }\n"   // a shadow stays with its car (something near here that hardly moves on the screen; while the camera pans nothing does, and the rule tore windows and walls), not with the road it lies on: same brightness here in both pictures, another one where the road point came from
"  if (tt.y != 1 && (xz0 < 1.5 || max(xw(saturate(x + float2(0, 60 / px.y))), xw(saturate(x - float2(0, 60 / px.y)))) < 1.5)) keep = max(keep, 1 - smoothstep(0.03, 0.09, chg(x)));\n"   // the cockpit (its screens write no depth, so look above and below too): what did not change there did not move either
"  if (tt.y == 2) return float4(c, 1); if (tt.y == 3) return float4(got ? 1 : crack ? 0.5 : 0, ok ? (same(by + xm(by), bw0) ? 0 : 0.5) : 1, keep, 1);\n"
"  c = lerp(c, a0, keep);\n"
"  return float4(hud(c, x), 1); }\n"
"float4 ps_flow(VO i) : SV_Target { int2 p = int2(i.p.xy); return float4(med(FlowC, p) / float2(32 * 1920, 32 * 1080), med(FlowP, p) / float2(32 * 1920, 32 * 1080)); }\n"
"float4 ps_fi(VO i) : SV_Target { float t = tt.x; float2 x = i.uv;\n"
"  float2 y = x, z = x; [unroll] for (int k = 0; k < 4; k++) { y = x - (1 - t) * FV.SampleLevel(lin, y, 0).xy; z = x - t * FV.SampleLevel(lin, z, 0).zw; }\n"   // where this point sits in the new picture (y) and in the old one (z)
"  float2 fy = FV.SampleLevel(lin, y, 0).xy, fz = FV.SampleLevel(lin, z, 0).zw;\n"
"  float3 c1 = Cur.SampleLevel(lin, y, 0).rgb, p1 = Prev.SampleLevel(lin, y + fy, 0).rgb, p2 = Prev.SampleLevel(lin, z, 0).rgb, c2 = Cur.SampleLevel(lin, z + fz, 0).rgb;\n"
"  float2 px = float2(1920, 1080); float r1 = length((fy + FV.SampleLevel(lin, y + fy, 0).zw) * px), r2 = length((fz + FV.SampleLevel(lin, z + fz, 0).xy) * px);\n"   // round trip error: large where something appears or disappears
"  float e1 = dot(dif(c1, p1), 1) + r1 * 0.04, e2 = dot(dif(c2, p2), 1) + r2 * 0.04;\n"
"  float o1 = saturate(1.6 - r1 * 0.35) * ins(y + fy), o2 = saturate(1.6 - r2 * 0.35) * ins(z + fz); e1 += 3 * (1 - ins(y)); e2 += 3 * (1 - ins(z));\n"   // nothing to take from beyond the edge of the screen
"  float3 m1 = lerp(c1, lerp(p1, c1, t), o1), m2 = lerp(p2, lerp(p2, c2, t), o2);\n"   // no counterpart in the other picture: use the one that has it
"  float w1 = 1 / (0.02 + e1 * e1), w2 = 1 / (0.02 + e2 * e2); float3 c = (m1 * w1 + m2 * w2) / (w1 + w2);\n"
"  float3 a0 = Cur.SampleLevel(lin, x, 0).rgb; c = lerp(a0, c, smoothstep(0.02, 0.06, chg(x))); if (tt.w > 0) c = hud(c, x);\n"   // unchanged pixels (instruments, menus) stay as they are
"  return float4(c, 1); }\n"
// ---- motion blur (--motionblur[=0..2], ini motionblur=1): every pixel is averaged along its own way since the last picture, as a film camera with a half-open shutter sees it.
// What stands still on the screen (instruments, the own car) stays sharp and does not smear into the rest. tt.x = shutter, 0.5 = half of the time between two pictures.
"float mv8(float2 u) { return tt.z > 0 ? 1 : smoothstep(0.02, 0.06, dot(dif(Cur.SampleLevel(lin, u, 0).rgb, Prev.SampleLevel(lin, u, 0).rgb), 1)); }\n"
"float4 ps_mblur(VO i) : SV_Target { float2 x = i.uv, px = float2(1920, 1080); float3 c0 = Cur.SampleLevel(lin, x, 0).rgb; float4 f = FV.SampleLevel(lin, x, 0); if (tt.y > 0) f = float4(xm(x), 0, 0); float2 d = f.xy * tt.x; float l = length(d * px);\n"
"  if (l < 0.6) return float4(c0, 1);\n"
"  float trust = tt.y > 0 ? 1 : saturate(1.6 - length((f.xy + FV.SampleLevel(lin, x + f.xy, 0).zw) * px) * 0.2) ; d *= min(1, 36 / l) * lerp(0.35, 1, trust); l = length(d * px);\n"   // long and doubtful ways are shortened
"  float n = frac(52.9829189 * frac(dot(i.p.xy, float2(0.06711056, 0.00583715)))) - 0.5; float me = mv8(x); if (me <= 0) return float4(c0, 1); float3 s = c0; float w = 1;\n"
"  [loop] for (int k = 0; k < 11; k++) { float2 u = x + d * ((k + 0.5 + n) / 11 - 0.5); if (any(u < 0) || any(u > 1)) continue; float a = saturate(length((tt.y > 0 ? xm(u) : FV.SampleLevel(lin, u, 0).xy) * tt.x * px) / l * 1.5 - 0.25) * mv8(u); s += Cur.SampleLevel(lin, u, 0).rgb * a; w += a; }\n"
"  return float4(lerp(c0, s / w, me), 1); }\n";

static uint64_t P_tidyT; static bool P_idle;   // P_idle: a redraw of a paused game, not a new picture
enum { NSLOT = 4, NGEN = 3 };
struct PSlot { ID3D11Texture2D *tI[NGEN], *tC, *dI[NGEN], *dC; int hasI; bool busy; float interval; uint64_t made, shown; };   // hasI: generated pictures in this slot
static struct {
    float mb = -1; ID3D11PixelShader* mblur; ID3D11Texture2D* mbT[2]; ID3D11ShaderResourceView* mbS[2]; ID3D11RenderTargetView* mbR[2]; bool mbOk[2]; ID3D11Buffer *mbcb, *xcb; ID3D11PixelShader *fx, *hud;   // motion blur
    ID3D11Texture2D *base[2], *comp; ID3D11ShaderResourceView *baseS[2], *compS; ID3D11RenderTargetView* compR; bool baseOk[2]; uint32_t baseOff; bool baseNew;   // the picture without instruments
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
    CRITICAL_SECTION cs, scs; HANDLE ev, thr; int q[NSLOT], qn; volatile LONG quit;
    uint32_t frames, generated, dropped; int dumpAt, lastslot; bool dumpNow; ID3D11PixelShader* dil; ID3D11Texture2D* xd[2]; ID3D11ShaderResourceView* xdS[2]; ID3D11RenderTargetView* xdR[2];
    // The display has a device of its own (d2, c2): Present works for about 3 ms inside the driver with the context locked, and three pictures a frame kept the game's drawing waiting.
    // The pictures are shared; fence fA: picture ready (game -> display), fB: picture copied (display -> game). d2 == dev when the system cannot do that.
    ID3D11Device* d2; ID3D11DeviceContext* c2; ID3D11DeviceContext4 *c4, *c24; ID3D11Fence *fA, *fA2, *fB, *fB2; HANDLE fe; uint64_t nA, nB; double period; bool xdOk[2];
} P;
// Debug command "presload FILE": the shaders of this file from a text file into the running game (tools/presload.py writes it from present.inc). Seconds instead of a build and a race start.
static void pres_reload(const char* file, std::string& o) {
    std::string t; if (FILE* f = fopen(file, "rb")) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) t.append(b, n); fclose(f); } if (t.empty()) { o += "error: no such file\n"; return; }
    struct { const char* e; ID3D11PixelShader** p; } L[] = {{"ps_blit", &P.blit}, {"ps_flow", &P.flow}, {"ps_fi", &P.fi}, {"ps_mblur", &P.mblur}, {"ps_fx", &P.fx}, {"ps_hud", &P.hud}, {"ps_dil", &P.dil}};
    for (auto& l : L) { ID3DBlob *c = NULL, *e = NULL; ID3D11PixelShader* q = NULL; if (FAILED(D3DCompile(t.data(), t.size(), NULL, NULL, NULL, l.e, "ps_5_0", 0, 0, &c, &e))) { o += std::string("error: ") + l.e + " " + (e ? (char*)e->GetBufferPointer() : "?") + "\n"; continue; }
        if (SUCCEEDED(dev->CreatePixelShader(c->GetBufferPointer(), c->GetBufferSize(), NULL, &q))) { *l.p = q; o += std::string(l.e) + " "; } c->Release(); } o += "loaded\n";   // the old ones stay: the display may still use them
}
static int g_nofps = -1; static bool g_nofx = false;   // g_nofx: optical flow even where the exact motion is known (comparison)
// How much of the blur to keep: when the game skips a moment (a hiccup) or cuts, the camera jumps and one picture would be smeared from edge to edge. Way of five points 40 m ahead, in 1920x1080 pixels, against what it was before.
static float mblur_calm() {
    static float was; static uint64_t at; const double* m = DL.cam[0]; double sum = 0; static const float U[5][2] = {{0.5f, 0.5f}, {0.2f, 0.5f}, {0.8f, 0.5f}, {0.5f, 0.2f}, {0.5f, 0.8f}};
    for (int i = 0; i < 5; i++) { double q[3], w = 40, x = U[i][0] * w, y = U[i][1] * w; for (int k = 0; k < 3; k++) q[k] = m[k * 4] * x + m[k * 4 + 1] * y + m[k * 4 + 2] * w + m[k * 4 + 3]; if (q[2] < 1) return 0; double dx = (q[0] / q[2] - U[i][0]) * 1920, dy = (q[1] / q[2] - U[i][1]) * 1080; sum += sqrt(dx * dx + dy * dy); }
    const float way = (float)(sum / 5), top = g_frame - at < 8 ? 1.3f * was + 3 : 6; at = g_frame; was = way < top ? way : top; static int nl; if (way > top * 2 && nl < 30) { nl++; logf_("[MBLUR] jump: %.0f pixels, %.0f expected\n", way, top); } return way > top ? top / way : 1;
}
static float mblur_str() { if (P.mb < 0) { const char* q = strstr(opts(), "--motionblur"); P.mb = !q ? 0 : q[12] == '=' ? (float)atof(q + 13) : 1; if (!(P.mb >= 0 && P.mb <= 2)) P.mb = 1; } return P.mb; }

static bool pres_dev2(IDXGIAdapter* ad) {
    P.d2 = dev; P.c2 = ctx; if (!strstr(opts(), "--twodevices")) return false;   // off: with one added picture London lost 1 to 2 fps (NOTES ax)
    ID3D11Device* d = NULL; ID3D11DeviceContext* c = NULL; ID3D11Device5 *a5 = NULL, *b5 = NULL; D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0; HANDLE h = NULL; HRESULT hr;
    if (FAILED(hr = D3D11CreateDevice(ad, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, &fl, 1, D3D11_SDK_VERSION, &d, NULL, &c)) || FAILED(hr = dev->QueryInterface(__uuidof(ID3D11Device5), (void**)&a5)) || FAILED(hr = d->QueryInterface(__uuidof(ID3D11Device5), (void**)&b5))
        || FAILED(hr = rctx->QueryInterface(__uuidof(ID3D11DeviceContext4), (void**)&P.c4)) || FAILED(hr = c->QueryInterface(__uuidof(ID3D11DeviceContext4), (void**)&P.c24))) { logf_("[FG] no second device (%08x)\n", (unsigned)hr); return false; }
    ID3D11Fence** f[2][2] = {{&P.fA, &P.fA2}, {&P.fB, &P.fB2}};
    for (auto& q : f) { if (FAILED(hr = a5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, __uuidof(ID3D11Fence), (void**)q[0])) || FAILED(hr = (*q[0])->CreateSharedHandle(NULL, GENERIC_ALL, NULL, &h)) || FAILED(hr = b5->OpenSharedFence(h, __uuidof(ID3D11Fence), (void**)q[1]))) { logf_("[FG] no shared fence (%08x)\n", (unsigned)hr); return false; } CloseHandle(h); }
    { ID3D11Multithread* m = NULL; if (SUCCEEDED(c->QueryInterface(__uuidof(ID3D11Multithread), (void**)&m))) { m->SetMultithreadProtected(TRUE); m->Release(); } }
    a5->Release(); b5->Release(); P.fe = CreateEventA(NULL, FALSE, FALSE, NULL); P.d2 = d; P.c2 = c; logf_("[FG] display on its own device\n"); return true;
}
// Streamline tidies up inside the Present of the device it knows, and that one no longer shows anything: a swap chain of 8x8 pixels without a window is presented once per picture instead.
static void pres_tidy() {
    static IDXGISwapChain1* sc; static bool bad; if (bad || P.d2 == dev || !dl_active()) return;
    if (!sc) { IDXGIDevice* dd = NULL; IDXGIAdapter* ad = NULL; IDXGIFactory2* fac = NULL; HRESULT hr = dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dd); if (SUCCEEDED(hr)) hr = dd->GetAdapter(&ad); if (SUCCEEDED(hr)) hr = ad->GetParent(__uuidof(IDXGIFactory2), (void**)&fac);
        DXGI_SWAP_CHAIN_DESC1 sd; memset(&sd, 0, sizeof sd); sd.Width = sd.Height = 8; sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 2; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL; sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        if (SUCCEEDED(hr)) hr = fac->CreateSwapChainForComposition(dev, &sd, NULL, &sc); if (fac) fac->Release(); if (ad) ad->Release(); if (dd) dd->Release(); logf_("[FG] tidy-up display %08x\n", (unsigned)hr); if (FAILED(hr)) { bad = true; return; } }
    const uint64_t t = qpc(); dl_present_lock(true); dl_swapchain(sc)->Present(0, DXGI_PRESENT_DO_NOT_WAIT); dl_present_lock(false); P_tidyT += qpc() - t;
}
static bool pres_tex(const D3D11_TEXTURE2D_DESC& d0, ID3D11Texture2D** t, ID3D11Texture2D** t2) {
    D3D11_TEXTURE2D_DESC d = d0; if (P.d2 != dev) d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED; HRESULT hr = dev->CreateTexture2D(&d, NULL, t); if (FAILED(hr)) return false; if (P.d2 == dev) { *t2 = *t; (*t)->AddRef(); return true; }
    IDXGIResource1* x = NULL; HANDLE h = NULL; ID3D11Device1* d1 = NULL; if (SUCCEEDED(hr = (*t)->QueryInterface(__uuidof(IDXGIResource1), (void**)&x))) hr = x->CreateSharedHandle(NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, &h);
    if (SUCCEEDED(hr) && SUCCEEDED(hr = P.d2->QueryInterface(__uuidof(ID3D11Device1), (void**)&d1))) hr = d1->OpenSharedResource1(h, __uuidof(ID3D11Texture2D), (void**)t2);
    if (x) x->Release(); if (d1) d1->Release(); if (h) CloseHandle(h); if (FAILED(hr)) logf_("[FG] picture not shared (%08x)\n", (unsigned)hr); return SUCCEEDED(hr);
}
static void pres_free_slots() {
    for (int i = 0; i < NSLOT; i++) {
        for (int k = 0; k < NGEN; k++) { if (P.rtI[i][k]) P.rtI[i][k]->Release(); if (P.slot[i].tI[k]) P.slot[i].tI[k]->Release(); if (P.slot[i].dI[k]) P.slot[i].dI[k]->Release(); P.rtI[i][k] = NULL; }
        if (P.rtC[i]) P.rtC[i]->Release(); if (P.slot[i].tC) P.slot[i].tC->Release(); if (P.slot[i].dC) P.slot[i].dC->Release();
        P.rtC[i] = NULL; memset(&P.slot[i], 0, sizeof P.slot[i]);
    }
}
static bool pres_make_slots(uint32_t w, uint32_t h) {
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET;
    for (int i = 0; i < NSLOT; i++) {
        if (!pres_tex(d, &P.slot[i].tC, &P.slot[i].dC)) return false;
        dev->CreateRenderTargetView(P.slot[i].tC, NULL, &P.rtC[i]);
    }
    return true;
}
static bool pres_gen_target(int i, int k) {   // generated pictures: made on first use
    if (P.rtI[i][k]) return true; D3D11_TEXTURE2D_DESC d; P.slot[i].tC->GetDesc(&d); d.MiscFlags = 0; if (!pres_tex(d, &P.slot[i].tI[k], &P.slot[i].dI[k])) return false;
    return SUCCEEDED(dev->CreateRenderTargetView(P.slot[i].tI[k], NULL, &P.rtI[i][k]));
}
static void pres_free_src() {
    for (int i = 0; i < 2; i++) {
        if (P.mbS[i]) P.mbS[i]->Release(); if (P.mbR[i]) P.mbR[i]->Release(); if (P.mbT[i]) P.mbT[i]->Release(); P.mbS[i] = NULL; P.mbR[i] = NULL; P.mbT[i] = NULL; P.mbOk[i] = false;
        if (P.colorSrv[i]) P.colorSrv[i]->Release(); if (P.color[i]) P.color[i]->Release();
        if (P.lumSrv[i]) P.lumSrv[i]->Release(); if (P.lumRtv[i]) P.lumRtv[i]->Release(); if (P.lum[i]) P.lum[i]->Release();
        if (P.baseS[i]) P.baseS[i]->Release(); if (P.base[i]) P.base[i]->Release(); P.baseS[i] = NULL; P.base[i] = NULL; P.baseOk[i] = false;
        P.colorSrv[i] = NULL; P.color[i] = NULL; P.lumSrv[i] = NULL; P.lumRtv[i] = NULL; P.lum[i] = NULL;
    }
    if (P.compS) P.compS->Release(); if (P.compR) P.compR->Release(); if (P.comp) P.comp->Release(); P.compS = NULL; P.compR = NULL; P.comp = NULL; P.baseNew = false;
    if (P.mvSrv) P.mvSrv->Release(); if (P.mvRtv) P.mvRtv->Release(); if (P.mv) P.mv->Release(); P.mvSrv = NULL; P.mvRtv = NULL; P.mv = NULL;
}
static bool pres_make_src(uint32_t w, uint32_t h, float hs, float vs) {
    pres_free_src(); P.sw = w; P.sh = h; P.lw = (rnd(w / hs) + 1) / 2; P.lh = (rnd(h / vs) + 1) / 2; P.bw = (P.lw + 7) / 8; P.bh = (P.lh + 7) / 8; P.prevValid = false;
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d);
    d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1;
    for (int i = 0; i < 2; i++) {
        d.Width = w; d.Height = h; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &P.color[i]))) return false; dev->CreateShaderResourceView(P.color[i], NULL, &P.colorSrv[i]);
        if (FAILED(dev->CreateTexture2D(&d, NULL, &P.base[i]))) return false; dev->CreateShaderResourceView(P.base[i], NULL, &P.baseS[i]);
        d.Width = P.lw; d.Height = P.lh; d.Format = DXGI_FORMAT_R8_UNORM; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &P.lum[i]))) return false; dev->CreateShaderResourceView(P.lum[i], NULL, &P.lumSrv[i]); dev->CreateRenderTargetView(P.lum[i], NULL, &P.lumRtv[i]);
    }
    d.Width = P.bw; d.Height = P.bh; d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (FAILED(dev->CreateTexture2D(&d, NULL, &P.mv))) return false; dev->CreateShaderResourceView(P.mv, NULL, &P.mvSrv); dev->CreateRenderTargetView(P.mv, NULL, &P.mvRtv);
    d.Width = w; d.Height = h; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; if (FAILED(dev->CreateTexture2D(&d, NULL, &P.comp))) return false; dev->CreateShaderResourceView(P.comp, NULL, &P.compS); dev->CreateRenderTargetView(P.comp, NULL, &P.compR);
    return true;
}

static bool pres_mb_target(int i) {   // blurred pictures: made on first use
    if (P.mbR[i]) return true; D3D11_TEXTURE2D_DESC d; P.color[i]->GetDesc(&d); d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    return SUCCEEDED(dev->CreateTexture2D(&d, NULL, &P.mbT[i])) && SUCCEEDED(dev->CreateShaderResourceView(P.mbT[i], NULL, &P.mbS[i])) && SUCCEEDED(dev->CreateRenderTargetView(P.mbT[i], NULL, &P.mbR[i]));
}
static volatile uint64_t P_presT; static uint32_t P_busy; static volatile LONG P_shown; static int P_hz;   // pictures handed to the screen; refresh rate of the screen
// The game's drawing thread needs the queue lock, the context and (for DLSS) DL_lock: never wait for the screen while holding one of them. A full queue answers at once and is asked again.
// Film (debug command "film N"): the next N pictures exactly as they go to the screen, generated ones too, kept on the card's side until the last one is in
struct { ID3D11Texture2D* t[240]; uint8_t gen[240]; double at[240]; volatile int want, n; } FM;
static void film_add(ID3D11Texture2D* t, int gen) {
    if (FM.n >= FM.want) return; D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); FM.at[FM.n] = (double)qpc() / f.QuadPart; FM.gen[FM.n] = (uint8_t)gen; if (FAILED(P.d2->CreateTexture2D(&d, NULL, &FM.t[FM.n]))) { FM.want = FM.n; return; } P.c2->CopyResource(FM.t[FM.n], t); FM.n++;
}
static void pres_present_tex(ID3D11Texture2D* t, int gen = 0) {
    InterlockedIncrement(&P_shown);
    EnterCriticalSection(&P.scs);
    ID3D11Texture2D* bb = NULL;
    if (P.sc && SUCCEEDED(P.sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb))) {
        P.c2->CopyResource(bb, t); bb->Release(); if (FM.want && !(g_dbg && g_dbg->knob[9] == 5)) film_add(t, gen);
        // vsync (ini / F9, window.cpp): without the tearing flag the desktop shows whole frames only, the newest one, and Present does not block
        const UINT fl = (P.scflags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) && GetPropA(P.hwnd, "gt5p_novsync") ? DXGI_PRESENT_ALLOW_TEARING : 0;
        for (int i = 0;; i++) {
            const uint64_t tp = qpc(); const bool one = P.d2 == dev; if (one) dl_present_lock(true); HRESULT hr = (one ? dl_swapchain(P.sc) : P.sc)->Present(0, fl | (i < 60 ? DXGI_PRESENT_DO_NOT_WAIT : 0)); if (one) dl_present_lock(false); P_presT += qpc() - tp;
            if (hr != DXGI_ERROR_WAS_STILL_DRAWING) break; P_busy++; Sleep(1);
        }
    }
    LeaveCriticalSection(&P.scs);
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
            PSlot& sl = P.slot[s]; const double tick = 1.0 / f.QuadPart;
            if (P.d2 != dev && sl.made) { if (P.fA2->GetCompletedValue() < sl.made && SUCCEEDED(P.fA2->SetEventOnCompletion(sl.made, P.fe))) WaitForSingleObject(P.fe, 200); P.c24->Wait(P.fA2, sl.made); }
            // An even clock: pictures arrive a few ms early or late, shown the moment they came they stood 3 to 14 ms. `beat` follows the arrivals slowly, every picture goes out on it.
            static double beat; const double now = qpc() * tick, T = P.period > 0.004 && P.period < 0.05 ? P.period : 1 / 60.0; beat += T; const double off = now - beat; if (off > T || off < -T) beat = now; else beat += off * (off > 0 ? 0.25 : 0.08);
            int n = sl.hasI; EnterCriticalSection(&P.cs); if (P.qn) n = 0; LeaveCriticalSection(&P.cs);   // already the next one waiting: catch up
            const double go = beat + (sl.hasI ? 0.002 : 0);
            for (int k = 0; k < n; k++) { pres_sleep_until((uint64_t)((go + T * k / (n + 1)) * f.QuadPart)); pres_present_tex(sl.dI[k], k + 1); }
            if (n) pres_sleep_until((uint64_t)((go + T * n / (n + 1)) * f.QuadPart)); pres_present_tex(sl.dC);
            if (P.d2 != dev) { P.c24->Signal(P.fB2, sl.shown = ++P.nB); P.c2->Flush(); }
            sl.busy = false;
        }
    }
    return 0;
}
static HWND own_window() {   // by class and process: FindWindow alone picks up a second running copy of the game
    for (HWND h = NULL; (h = FindWindowExA(NULL, h, "gt5p", NULL));) { DWORD pid = 0; GetWindowThreadProcessId(h, &pid); if (pid == GetCurrentProcessId()) return h; }
    return NULL;
}
// Added pictures per real one, never more than the screen can show. Races can run above 60 (--maxfps), so the real rate counts; a new number has to hold for 40 pictures, or the output would jump.
static int g_ngen = -1;
static void pres_ngen_tick() {
    static int want = -1, held = 0; int n = P.fg;
    if (P_hz > 0) { int m = P.ema > 0 && P.ema < 1 / 62.0 ? (int)(P_hz * 1.06 * P.ema) - 1 : (P_hz + 5) / 60 - 1; if (m < 1 && !(P.ema > 0 && P.ema < 1 / 62.0)) m = 1; if (m < 0) m = 0; if (n > m) n = m; }
    if (n != want) { want = n; held = 0; } else if (++held >= 40 || g_ngen < 0) g_ngen = n;
}
static int pres_ngen() { return g_ngen < 0 || g_ngen > P.fg ? P.fg : g_ngen; }
static bool pres_init() {
    P.tried = true;
    const char* cl = opts();
    { const char* q = strstr(cl, "--framegen"); P.fg = !q ? 0 : q[10] == '=' ? atoi(q + 11) : 1; if (P.fg < 0) P.fg = 0; if (P.fg > NGEN) P.fg = NGEN; }
    P.up = strstr(cl, "--upscale") && !strstr(cl, "--upscale=0"); P.aa = strstr(cl, "--fxaa") && !strstr(cl, "--fxaa=0");
    if (!P.fg && !P.up && !P.aa && mblur_str() <= 0 && !strstr(cl, "--dxpresent") && g_res <= 1 && !g_dbg) return false;
    P.hwnd = own_window(); if (!P.hwnd) { P.tried = false; return false; }   // window thread not up yet: retry at the next flip
    { const char* d = strstr(cl, "--fgdump="); P.dumpAt = d ? atoi(d + 9) : 0; }
    { ID3D11Multithread* m = NULL; HRESULT onDev = dev->QueryInterface(__uuidof(ID3D11Multithread), (void**)&m); if (m) m->Release(); m = NULL;   // the interface belongs to the context; asking the device alone left the driver unprotected
      if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11Multithread), (void**)&m))) { m->SetMultithreadProtected(TRUE); g_ctxmt = m; }
      logf_("[FG] context lock %s (device answered %08X)\n", g_ctxmt ? "on" : "MISSING", (unsigned)onDev); }
    IDXGIDevice* dd = NULL; IDXGIAdapter* ad = NULL; IDXGIFactory2* fac = NULL;
    if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dd)) || FAILED(dd->GetAdapter(&ad)) || FAILED(ad->GetParent(__uuidof(IDXGIFactory2), (void**)&fac))) { logf_("[FG] no DXGI factory\n"); return false; }
    { MONITORINFOEXA mi; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi; DEVMODEA dm; memset(&dm, 0, sizeof dm); dm.dmSize = sizeof dm; if (GetMonitorInfoA(MonitorFromWindow(P.hwnd, MONITOR_DEFAULTTONEAREST), (MONITORINFO*)&mi) && EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) P_hz = (int)dm.dmDisplayFrequency; if (P_hz < 30) P_hz = 0; logf_("[FG] screen %d Hz, up to %d added pictures\n", P_hz, P.fg ? pres_ngen() : 0); }
    RECT rc; GetClientRect(P.hwnd, &rc); P.scw = rc.right; P.sch = rc.bottom; if (!P.scw || !P.sch) { P.tried = false; return false; }
    BOOL tear = FALSE; IDXGIFactory5* f5 = NULL;
    if (SUCCEEDED(fac->QueryInterface(__uuidof(IDXGIFactory5), (void**)&f5))) { f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tear, sizeof tear); f5->Release(); }
    P.scflags = tear ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    DXGI_SWAP_CHAIN_DESC1 sd; memset(&sd, 0, sizeof sd);
    sd.Width = P.scw; sd.Height = P.sch; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 3 + P.fg * 2; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; sd.Scaling = DXGI_SCALING_STRETCH; sd.Flags = P.scflags;
    pres_dev2(ad); HRESULT hr = fac->CreateSwapChainForHwnd(P.d2, P.hwnd, &sd, NULL, NULL, &P.sc);
    if (SUCCEEDED(hr)) fac->MakeWindowAssociation(P.hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    fac->Release(); ad->Release(); dd->Release();
    if (FAILED(hr)) { logf_("[FG] CreateSwapChain failed %08x\n", (unsigned)hr); return false; }
    // Present waits when its queue is full, and it does that holding the lock of the context: the game could not draw meanwhile (47 instead of 60 fps with two added pictures)
    { IDXGIDevice1* d1 = NULL; if (SUCCEEDED(P.d2->QueryInterface(__uuidof(IDXGIDevice1), (void**)&d1))) { d1->SetMaximumFrameLatency(3 * (P.fg + 1)); d1->Release(); } }
    if (FAILED(dev->CreateDeferredContext(0, &P.dc))) { logf_("[FG] no deferred context\n"); return false; }
    ID3DBlob *code = NULL, *err = NULL;
    auto mk = [&](const char* entry, const char* tgt, void** out) -> bool {
        if (FAILED(D3DCompile(PRES_SRC, strlen(PRES_SRC), NULL, NULL, NULL, entry, tgt, 0, 0, &code, &err))) { logf_("[FG] %s: %s\n", entry, err ? (char*)err->GetBufferPointer() : "?"); return false; }
        HRESULT h = tgt[0] == 'v' ? dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, (ID3D11VertexShader**)out) : dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, (ID3D11PixelShader**)out);
        code->Release(); return SUCCEEDED(h); };
    if (!mk("vs", "vs_5_0", (void**)&P.vs) || !mk("ps_luma", "ps_5_0", (void**)&P.luma) || !mk("ps_blit", "ps_5_0", (void**)&P.blit) || !mk("ps_me", "ps_5_0", (void**)&P.me) || !mk("ps_interp", "ps_5_0", (void**)&P.interp) || !mk("ps_fps", "ps_5_0", (void**)&P.fps)
        || !mk("ps_flow", "ps_5_0", (void**)&P.flow) || !mk("ps_fi", "ps_5_0", (void**)&P.fi) || !mk("ps_mblur", "ps_5_0", (void**)&P.mblur) || !mk("ps_fx", "ps_5_0", (void**)&P.fx) || !mk("ps_hud", "ps_5_0", (void**)&P.hud) || !mk("ps_dil", "ps_5_0", (void**)&P.dil)) return false;
    D3D11_SAMPLER_DESC sm; memset(&sm, 0, sizeof sm); sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sm.MaxLOD = 1000;
    dev->CreateSamplerState(&sm, &P.smp);
    D3D11_BUFFER_DESC bd; memset(&bd, 0, sizeof bd); bd.ByteWidth = 32; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&bd, NULL, &P.cb); dev->CreateBuffer(&bd, NULL, &P.fcb); bd.ByteWidth = 16; for (auto& b : P.tcb) dev->CreateBuffer(&bd, NULL, &b); dev->CreateBuffer(&bd, NULL, &P.mbcb); dev->CreateBuffer(&bd, NULL, &P.xcb);
    { D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = OF_W / OF_G; d.Height = OF_H / OF_G; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1; d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
      if (FAILED(dev->CreateTexture2D(&d, NULL, &P.fv))) return false; dev->CreateShaderResourceView(P.fv, NULL, &P.fvSrv); dev->CreateRenderTargetView(P.fv, NULL, &P.fvRtv); }
    if (!pres_make_slots(P.scw, P.sch)) return false;
    InitializeCriticalSection(&P.cs); InitializeCriticalSection(&P.scs); P.ev = CreateEventA(NULL, FALSE, FALSE, NULL); P.thr = CreateThread(NULL, 0, pres_thread, NULL, 0, NULL);
    SetPropA(P.hwnd, "gt5p_dx", (HANDLE)1);   // tells the window thread to stop its GDI blit
    logf_("[FG] direct present on (%ux%u, tearing %d), frame generation %s\n", P.scw, P.sch, (int)tear, P.fg ? "on" : "off"); if (P.fg || mblur_str() > 0) of_init();
    return true;
}
static void pres_dump(ID3D11Texture2D* t, const char* name) {
    D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); if (d.Format >= DXGI_FORMAT_BC1_TYPELESS && d.Format <= DXGI_FORMAT_BC7_UNORM_SRGB) return;   // block-compressed: not 4 bytes a pixel
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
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
// the game has just copied its finished 3D scene into the picture and is about to draw the instruments
static bool pres_based(Surf& s) { return P.baseNew && P.baseOff == s.off; }   // the scene has arrived in this picture
// A picture of My Page without the menu over it, for the launcher's background: data\mypage.bmp, 1600x900, each time the page has been open for eight seconds (it fades in slowly).
extern "C" __declspec(dllexport) void gpu_mypage() { SNAP.at = (GetTickCount() + 8000) | 1; }
static void snap_take(Surf& s) {
    int late = SNAP.at ? (int)(GetTickCount() - SNAP.at) : -1; if (late > 4000) SNAP.at = 0;   // another page by now
    if (late < 0 || late > 4000 || s.w < P.sw || s.h < P.sh || P.sw < 1600) return;
    if (!SNAP.t || SNAP.w != P.sw || SNAP.h != P.sh) { if (SNAP.t) SNAP.t->Release(); SNAP.t = NULL; D3D11_TEXTURE2D_DESC d; s.t->GetDesc(&d); d.Width = P.sw; d.Height = P.sh; d.Usage = D3D11_USAGE_STAGING; d.BindFlags = d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; if (FAILED(dev->CreateTexture2D(&d, NULL, &SNAP.t))) { SNAP.at = 0; return; } SNAP.w = P.sw; SNAP.h = P.sh; }
    D3D11_BOX b = {0, 0, 0, P.sw, P.sh, 1}; ctx->CopySubresourceRegion(SNAP.t, 0, 0, 0, 0, s.t, 0, &b); SNAP.taken = true;
}
static DWORD WINAPI snap_write(LPVOID p) {   // area average down to 1600x900, then a 24-bit bmp
    uint8_t* v = (uint8_t*)p; uint32_t w, h; memcpy(&w, v, 4); memcpy(&h, v + 4, 4); const uint8_t* s = v + 8; const uint32_t W = 1600, H = 900; std::vector<uint8_t> o(54 + W * H * 3);
    uint32_t sz = (uint32_t)o.size(); o[0] = 'B'; o[1] = 'M'; memcpy(&o[2], &sz, 4); o[10] = 54; o[14] = 40; memcpy(&o[18], &W, 4); int32_t nh = -(int32_t)H; memcpy(&o[22], &nh, 4); o[26] = 1; o[28] = 24;
    for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) { uint32_t x0 = x * w / W, x1 = (x + 1) * w / W, y0 = y * h / H, y1 = (y + 1) * h / H, c[3] = {}, n = 0; if (x1 <= x0) x1 = x0 + 1; if (y1 <= y0) y1 = y0 + 1;
        for (uint32_t j = y0; j < y1; j++) for (uint32_t i = x0; i < x1; i++, n++) for (int k = 0; k < 3; k++) c[k] += s[(j * w + i) * 4 + k]; for (int k = 0; k < 3; k++) o[54 + (y * W + x) * 3 + k] = (uint8_t)(c[2 - k] / n); }
    if (FILE* f = fopen("data\\mypage.tmp", "wb")) { bool ok = fwrite(o.data(), 1, o.size(), f) == o.size(); ok = !fclose(f) && ok; if (ok) MoveFileExA("data\\mypage.tmp", "data\\mypage.bmp", MOVEFILE_REPLACE_EXISTING); }
    free(v); return 0;
}
static void snap_flip() {   // the picture is finished: what was copied last is the scene as it looks under the menu
    if (!SNAP.taken) return; SNAP.taken = false; SNAP.at = 0; D3D11_MAPPED_SUBRESOURCE m; if (FAILED(ctx->Map(SNAP.t, 0, D3D11_MAP_READ, 0, &m))) return;
    uint8_t* v = (uint8_t*)malloc(8 + (size_t)SNAP.w * SNAP.h * 4); if (v) { memcpy(v, &SNAP.w, 4); memcpy(v + 4, &SNAP.h, 4); for (uint32_t y = 0; y < SNAP.h; y++) memcpy(v + 8 + (size_t)y * SNAP.w * 4, (const uint8_t*)m.pData + (size_t)y * m.RowPitch, SNAP.w * 4); }
    ctx->Unmap(SNAP.t, 0); if (v) { HANDLE t = CreateThread(NULL, 0, snap_write, v, 0, NULL); if (t) CloseHandle(t); else free(v); }
}
static void pres_base(Surf& s) {
    if (!P.sc || !P.base[P.parity] || (!P.fg && mblur_str() <= 0) || s.w < P.sw || s.h < P.sh) return; D3D11_BOX b = {0, 0, 0, P.sw, P.sh, 1};
    ctx->CopySubresourceRegion(P.base[P.parity], 0, 0, 0, 0, s.t, 0, &b); P.baseOff = s.off; P.baseNew = true;
}
// called from gpu_flip with the display surface texture; dw x dh is the display size in guest rows, vs the surface's vertical supersampling
static void pres_flip(Surf& s, uint32_t dw, uint32_t dh, float vs, float hs) {
    static bool bad; if (bad) return; if (!P.tried && !pres_init()) { if (P.tried) { bad = true; if (P.sc) { P.sc->Release(); P.sc = NULL; } } return; }   // set-up failed for good: the window thread keeps its plain copy
    if (!P.sc || !dw || !dh || !s.t) return; snap_flip();
    uint32_t sw = rnd(dw * hs), sh = rnd(dh * vs); if (sw > s.w) sw = s.w; if (sh > s.h) sh = s.h;
    RECT rc; GetClientRect(P.hwnd, &rc); uint32_t cw = rc.right, ch = rc.bottom; if (!cw || !ch) return;
    if (cw != P.scw || ch != P.sch) {      // window resized: wait for the presenter to drain, then rebuild the swapchain buffers and slots
        for (int i = 0; i < 200; i++) { EnterCriticalSection(&P.cs); bool idle = !P.qn; for (int k = 0; k < NSLOT; k++) if (P.slot[k].busy) idle = false; if (idle) break; LeaveCriticalSection(&P.cs); Sleep(1); }
        EnterCriticalSection(&P.scs); pres_free_slots();
        if (SUCCEEDED((P.d2 == dev ? dl_swapchain(P.sc) : P.sc)->ResizeBuffers(0, cw, ch, DXGI_FORMAT_UNKNOWN, P.scflags))) { P.scw = cw; P.sch = ch; pres_make_slots(cw, ch); }
        LeaveCriticalSection(&P.scs); LeaveCriticalSection(&P.cs);
        if (!P.slot[0].tC) return;
    }
    if (sw != P.sw || sh != P.sh || !P.color[0]) { if (!pres_make_src(sw, sh, hs, vs)) return; }
    uint64_t now = qpc(); LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
    double dt = P.lastFlip ? (double)(now - P.lastFlip) / fq.QuadPart : 0; P.lastFlip = now;
    if (dt > 0.0 && dt < 0.2) P.ema = P.ema ? P.ema * 0.8 + dt * 0.2 : dt; if (dt > 0.0 && dt < 0.05) P.period = P.period ? P.period * 0.95 + dt * 0.05 : dt; g_pace = P.ema; pres_ngen_tick();
    int cur = P.parity, prev = cur ^ 1; P.parity ^= 1; P.frames++; P.baseOk[cur] = P.baseNew && P.baseOff == s.off; P.baseNew = false;
    const bool split = P.baseOk[cur] && P.baseOk[prev], exact = split && DL_mvok == g_frame && DL.msrv && DL_zsrv && !g_nofx; P.xdOk[cur] = false;   // split: scene and instruments are known apart; exact: dlss.inc knows how every pixel moved
    static uint32_t xn[5]; xn[exact ? 0 : !split ? (P.baseOk[cur] ? 2 : 1) : DL_mvok != g_frame ? 3 : 4]++; static uint32_t xl; if (g_dbg && g_dbg->knob[9] && !exact && split && xl < 400) { xl++; logf_("[FGX] frame %u base %d %d mv %d last %d began %d scene %d cam %d obj %d pair %d prep %d camframe %d\n", (unsigned)g_frame, P.baseOk[cur], P.baseOk[prev], (int)(DL_mvok - g_frame), (int)(DL.last - g_frame), (int)(DL.began - g_frame), (int)(DL.frame - g_frame), DL.camok[0], DL.n[DL.cur], DL.matched, (int)(DL_prep - g_frame), (int)(g_cam.frame - g_frame)); }
    ID3D11DeviceContext* c = P.dc;
    D3D11_BOX box = {0, 0, 0, sw, sh, 1};
    int slot = -1; EnterCriticalSection(&P.cs); for (int i = 0; i < NSLOT; i++) if (!P.slot[i].busy) { slot = i; break; } LeaveCriticalSection(&P.cs);
    if (slot < 0) { P.dropped++; P.prevValid = false; ctx->CopySubresourceRegion(P.color[cur], 0, 0, 0, 0, s.t, 0, &box); return; }
    bool fg = P.fg && P.prevValid && P.ema > 0.004 && P.ema < 0.05 && dt > 0.002 && dt < 0.08 && (exact || (split && !dl_on()));   // only where the 3D scene is known apart: guessing tore the loading logo and the menus, which do not need it
    float cbv[8] = {(float)P.lw, (float)P.lh, (float)P.bw, (float)P.bh, (float)sw, (float)sh, (float)((P.up ? 1 : 0) | (P.aa && !dl_active() ? 2 : 0)), 0.6f};
    c->UpdateSubresource(P.cb, 0, NULL, cbv, 0, 0);
    c->CopySubresourceRegion(P.color[cur], 0, 0, 0, 0, s.t, 0, &box);
    auto setup = [&] {
        c->IASetInputLayout(NULL); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(P.vs, NULL, 0); c->PSSetConstantBuffers(0, 1, &P.cb); c->PSSetSamplers(0, 1, &P.smp);
        c->OMSetBlendState(NULL, NULL, 0xFFFFFFFF); c->OMSetDepthStencilState(NULL, 0); c->RSSetState(NULL); };
    setup();
    auto pass = [&](ID3D11RenderTargetView* rtv, ID3D11PixelShader* ps, uint32_t w, uint32_t h, float x0, float y0, float vw, float vh, bool clear) {
        ID3D11ShaderResourceView* none[16] = {}; c->PSSetShaderResources(0, 16, none);
        c->OMSetRenderTargets(1, &rtv, NULL); D3D11_VIEWPORT vp = {x0, y0, vw, vh, 0, 1}; c->RSSetViewports(1, &vp);
        D3D11_RECT r = {0, 0, (LONG)w, (LONG)h}; c->RSSetScissorRects(1, &r);
        if (clear) { float z[4] = {0, 0, 0, 1}; c->ClearRenderTargetView(rtv, z); }
        c->PSSetShader(ps, NULL, 0);
    };
    bool mb = mblur_str() > 0 && g_frame - g_race_frame < 3, flow = P.prevValid && dt > 0.002 && dt < 0.08 && P.baseOk[cur] == P.baseOk[prev], of = split && !dl_on() && (P.fg || mb) && !exact && of_init(); if (P.baseOk[cur] != P.baseOk[prev]) fg = false;
    if (of) {   // the engine works on the immediate context: draw its input, submit, let it run, then record the rest
        pass(OF.inRtv[cur], P.blit, OF_W, OF_H, 0, 0, OF_W, OF_H, false);
        { float v[8]; memcpy(v, cbv, sizeof v); v[6] = 0; c->UpdateSubresource(P.cb, 0, NULL, v, 0, 0); ID3D11ShaderResourceView* t0 = split ? P.baseS[cur] : P.colorSrv[cur]; c->PSSetShaderResources(0, 1, &t0); c->Draw(3, 0); }
        { ID3D11ShaderResourceView* none[8] = {}; c->PSSetShaderResources(0, 8, none); ID3D11RenderTargetView* nr = NULL; c->OMSetRenderTargets(1, &nr, NULL); }
        ID3D11CommandList* cl = NULL; c->FinishCommandList(FALSE, &cl); if (cl) { ctx->ExecuteCommandList(cl, TRUE); cl->Release(); }
        if (flow && P.ofPrev) { ctx_lock l; of = of_run(cur, prev); } else fg = flow = false;
        P.ofPrev = true; setup(); c->UpdateSubresource(P.cb, 0, NULL, cbv, 0, 0);
    } else P.ofPrev = false;
    // luma of the new frame
    if (!of) pass(P.lumRtv[cur], P.luma, P.lw, P.lh, 0, 0, (float)P.lw, (float)P.lh, false);
    if (!of) { ID3D11ShaderResourceView* t0 = P.colorSrv[cur]; c->PSSetShaderResources(0, 1, &t0); c->Draw(3, 0); }
    // letterboxed viewport on the window-sized output
    float ar = (float)dw / dh, vw = (float)P.scw, vh = vw / ar; if (vh > P.sch) { vh = (float)P.sch; vw = vh * ar; }
    float vx = ((float)P.scw - vw) * 0.5f, vy = ((float)P.sch - vh) * 0.5f;
    PSlot& sl = P.slot[slot]; if (P.d2 != dev && sl.shown) P.c4->Wait(P.fB, sl.shown); sl.hasI = 0; sl.busy = true; sl.interval = (float)P.ema;
    P.mbOk[cur] = false;
    if (of && flow && (fg || mb)) { pass(P.fvRtv, P.flow, OF_W / OF_G, OF_H / OF_G, 0, 0, OF_W / OF_G, OF_H / OF_G, false); c->PSSetShaderResources(5, 2, OF.mvSrv); c->Draw(3, 0); }
    ID3D11ShaderResourceView *raw = split ? P.baseS[cur] : P.colorSrv[cur], *raw0 = split ? P.baseS[prev] : P.colorSrv[prev], *old[2] = {split ? P.colorSrv[prev] : NULL, split ? P.baseS[prev] : NULL}, *extra[4] = {P.colorSrv[cur], P.baseS[cur], NULL, exact ? DL_zsrv : NULL};
    if (exact) { D3D11_TEXTURE2D_DESC q; DL.mv->GetDesc(&q); float v[4] = {DL_cb[0][0], DL_cb[0][1], (float)q.Width, (float)q.Height}; c->UpdateSubresource(P.xcb, 0, NULL, v, 0, 0); c->PSSetConstantBuffers(3, 1, &P.xcb);
        for (int j = 0; j < 2; j++) { D3D11_TEXTURE2D_DESC o; if (P.xd[j]) P.xd[j]->GetDesc(&o); if (!P.xd[j] || o.Width != q.Width || o.Height != q.Height) {
            if (P.xdR[j]) P.xdR[j]->Release(); if (P.xdS[j]) P.xdS[j]->Release(); if (P.xd[j]) P.xd[j]->Release(); P.xd[j] = NULL; P.xdS[j] = NULL; P.xdR[j] = NULL; P.xdOk[j] = false;
            memset(&o, 0, sizeof o); o.Width = q.Width; o.Height = q.Height; o.MipLevels = o.ArraySize = 1; o.SampleDesc.Count = 1; o.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; o.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            if (SUCCEEDED(dev->CreateTexture2D(&o, NULL, &P.xd[j]))) { dev->CreateShaderResourceView(P.xd[j], NULL, &P.xdS[j]); dev->CreateRenderTargetView(P.xd[j], NULL, &P.xdR[j]); } } }
        if (P.xdR[cur]) { pass(P.xdR[cur], P.dil, q.Width, q.Height, 0, 0, (float)q.Width, (float)q.Height, false); c->PSSetShaderResources(11, 1, &DL_zsrv); c->PSSetShaderResources(12, 1, &DL.msrv); c->Draw(3, 0); P.xdOk[cur] = true; }
        extra[2] = P.xdS[cur]; }
    if ((of || exact) && flow && mb && pres_mb_target(cur)) {
        float t[4] = {0.5f * mblur_str() * (exact ? mblur_calm() : 1) / (fg ? pres_ngen() + 1 : 1), exact ? 1.f : 0.f, exact && split ? 1.f : 0.f, 0};   // z: exact motion and no instruments in the picture, so nothing has to be guessed from equal pixels (that left specks at bright edges). The shutter belongs to the pictures on the screen, not to those of the game
        c->UpdateSubresource(P.mbcb, 0, NULL, t, 0, 0);
        pass(P.mbR[cur], P.mblur, sw, sh, 0, 0, (float)sw, (float)sh, false); c->PSSetConstantBuffers(2, 1, &P.mbcb);
        ID3D11ShaderResourceView* s2[2] = {raw, raw0}; c->PSSetShaderResources(0, 2, s2); c->PSSetShaderResources(7, 1, &P.fvSrv); c->PSSetShaderResources(8, 4, extra); c->Draw(3, 0); P.mbOk[cur] = true;
    }
    ID3D11ShaderResourceView *show = P.mbOk[cur] ? P.mbS[cur] : raw, *was = P.mbOk[prev] ? P.mbS[prev] : raw0;
    if (fg && (of || exact)) {
        const int ng = pres_ngen(); for (int k = 0; k < ng && pres_gen_target(slot, k); k++) {
            const bool ab = g_dbg && g_dbg->knob[9]; float t[4] = {ab ? 0.4f : (float)(k + 1) / (ng + 1), ab ? (k ? (float)g_dbg->knob[9] : 0.f) : 0, split ? 1.f : 0.f, split ? 1.f : 0.f}; c->UpdateSubresource(P.tcb[k], 0, NULL, t, 0, 0);
            pass(P.rtI[slot][k], exact ? P.fx : P.fi, P.scw, P.sch, vx, vy, vw, vh, true); c->PSSetConstantBuffers(2, 1, &P.tcb[k]);
            ID3D11ShaderResourceView* s2[2] = {show, was}; c->PSSetShaderResources(0, 2, s2); c->PSSetShaderResources(7, 1, &P.fvSrv); c->PSSetShaderResources(8, 4, extra); c->PSSetShaderResources(13, 2, old); { ID3D11ShaderResourceView* z = exact && P.xdOk[prev] ? P.xdS[prev] : NULL; c->PSSetShaderResources(15, 1, &z); } c->Draw(3, 0);
            sl.hasI = k + 1; P.generated++;
        }
    } else if (fg && pres_gen_target(slot, 0)) {
        pass(P.mvRtv, P.me, P.bw, P.bh, 0, 0, (float)P.bw, (float)P.bh, false);
        { ID3D11ShaderResourceView* t[4] = {NULL, NULL, P.lumSrv[cur], P.lumSrv[prev]}; c->PSSetShaderResources(0, 4, t); c->Draw(3, 0); }
        pass(P.rtI[slot][0], P.interp, P.scw, P.sch, vx, vy, vw, vh, true);
        { ID3D11ShaderResourceView* t[5] = {P.colorSrv[cur], P.colorSrv[prev], NULL, NULL, P.mvSrv}; c->PSSetShaderResources(0, 5, t); c->Draw(3, 0); }
        sl.hasI = 1; P.generated++;
    }
    if (split) { if (!P.mbOk[cur]) show = P.colorSrv[cur]; else { pass(P.compR, P.hud, sw, sh, 0, 0, (float)sw, (float)sh, false); c->PSSetShaderResources(0, 1, &show); c->PSSetShaderResources(8, 4, extra); c->PSSetConstantBuffers(2, 1, &P.mbcb); c->Draw(3, 0); show = P.compS; } }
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
    { ID3D11ShaderResourceView* none[16] = {}; c->PSSetShaderResources(0, 16, none); ID3D11RenderTargetView* nr = NULL; c->OMSetRenderTargets(1, &nr, NULL); }
    ID3D11CommandList* cl = NULL; c->FinishCommandList(FALSE, &cl);
    if (cl) { ctx->ExecuteCommandList(cl, TRUE); cl->Release(); }
    if (P.d2 != dev) { P.c4->Signal(P.fA, sl.made = ++P.nA); ctx->Flush(); pres_tidy(); }
    P.prevValid = true;
    if (FM.want && g_dbg && g_dbg->knob[9] == 5 && !P_idle && P.frames % 3 == 0 && P.baseOk[cur]) film_add(P.mbOk[cur] ? P.mbT[cur] : P.base[cur], false);   // knob 9 5: film the scene without instruments, 20 pictures a second (README animation)
    if (P.dumpNow && !P_idle && g_dbg && g_dbg->knob[9] == 5) { pres_dump(P.baseOk[cur] ? P.base[cur] : P.color[cur], "fg_b.bmp"); P.dumpNow = false; logf_("[FG] clean photo, frame %u\n", P.frames); }   // tools/photo.py: the scene without instruments
    if (P.dumpNow && sl.hasI) { pres_dump(sl.tI[0], "fg_i.bmp"); if (g_dbg && g_dbg->knob[9] && sl.hasI > 1) pres_dump(sl.tI[1], "fg_i1.bmp"); pres_dump(sl.tC, "fg_r.bmp"); if (g_dbg && g_dbg->knob[9]) { pres_dump(P.color[prev], "fg_p.bmp"); if (exact) { dl_dump(P.xd[cur], "fg_xd", 16); dl_who(); if (P.mbOk[prev]) pres_dump(P.mbT[prev], "fg_mp.bmp"); pres_dump(P.mbT[cur], "fg_mc.bmp"); pres_dump(P.base[cur], "fg_b.bmp"); } } P.dumpNow = false; logf_("[FG] dumped now, frame %u generated %d\n", P.frames, (int)sl.hasI); }
    if (P.dumpAt && (int)P.frames >= P.dumpAt && (P.frames - P.dumpAt) % 200 == 0 && P.frames - P.dumpAt < 1800) { char n[48]; snprintf(n, sizeof n, "fg_interp_%u.bmp", P.frames); if (sl.hasI) pres_dump(sl.tI[0], n); snprintf(n, sizeof n, "fg_real_%u.bmp", P.frames); pres_dump(sl.tC, n); logf_("[FG] dumped frame %u\n", P.frames); }
    EnterCriticalSection(&P.cs); P.q[P.qn++] = slot; LeaveCriticalSection(&P.cs); SetEvent(P.ev);
    static uint64_t lastlog; if (now - lastlog > (uint64_t)fq.QuadPart * 5) { lastlog = now; logf_("[FG] exact motion %u, no scene %u, none before %u, motion missing %u, other %u\n", xn[0], xn[1], xn[2], xn[3], xn[4]); static uint64_t pt0; static LONG ps0; logf_("[FG] frames %u generated %u dropped %u, game %.1f fps, Present %.2f ms each, queue full %u times, tidy-up %.2f ms\n", P.frames, P.generated, P.dropped, P.ema > 0 ? 1.0 / P.ema : 0.0, (P_presT - pt0) * 1000.0 / fq.QuadPart / (P_shown - ps0 > 0 ? P_shown - ps0 : 1), P_busy, P_tidyT * 1000.0 / fq.QuadPart / P.frames); pt0 = P_presT; ps0 = P_shown; }
}
