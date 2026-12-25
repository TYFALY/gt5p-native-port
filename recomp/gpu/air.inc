// Air of a race scene, drawn onto the finished 3D picture before colour grading. Included by gpu.cpp before grade.inc.
//   --fog[=0..2]  height fog that thickens over the ground and glows towards the sun, with light shafts where buildings and trees leave gaps
//   --flare[=0..2] lens flare while the sun itself is in view
//   --dust[=0..2]  dust and grass behind cars that drive beside the asphalt (soft particles; follows the cars found by dlss.inc, so it needs DLSS on)
// Everything works from the depth buffer in metres; the direction of the sun comes from the car paint program's light constant (world axes).
struct Dust { float q[3], age, seed; };   // q: place in the picture times depth, and depth (as dlss.inc)
static struct { float fog = -1, flare = -1, dust = -1; bool tried, ok; ID3D11PixelShader *ps, *pd; ID3D11VertexShader* vd; ID3D11Buffer *cb, *db; ID3D11BlendState* bs; ID3D11SamplerState* ss; ID3D11Texture2D* copy; ID3D11ShaderResourceView* csrv; uint32_t w, h;
    float ax[9], sum[9], sun[3]; uint64_t axf, frame, sunf; Dust d[2048]; int nd; uint32_t rnd; } AIR;   // ax: world x, y, z as seen by the camera
static float air_opt(float& v, const char* name) { if (v < 0) { const char* c = strstr(opts(), name); size_t n = strlen(name); v = !c ? 0.f : c[n] == '=' ? (float)atof(c + n + 1) : 1.f; if (!(v >= 0 && v <= 2)) v = 1; } return v; }
static void air_parse();
static float fog_str() { air_parse(); return AIR.fog; }   // not air_opt: "--fogfix" starts the same
static void dl_prepare();
static float flare_str() { return air_opt(AIR.flare, "--flare"); }
static float dust_str() { return air_opt(AIR.dust, "--dust"); }
static void air_parse() { if (AIR.fog < 0) { AIR.fog = 0; for (const char* c = opts(); (c = strstr(c, "--fog")); c += 5) if (c[5] == '=') AIR.fog = (float)atof(c + 6); else if (c[5] <= ' ') AIR.fog = 1; if (!(AIR.fog >= 0 && AIR.fog <= 2)) AIR.fog = 1; } flare_str(); dust_str(); }
// every solid draw of the main camera: the axes of the model it belongs to (track pieces share the axes of the world and are by far the largest part)
static void air_axes(uint32_t ntris) {
    if (g_cam.at >= 508) return; const float* K = (const float*)g_vconst + g_cam.at * 4; if (AIR.axf != g_frame) { AIR.axf = g_frame; for (int a = 0; a < 3; a++) { float* s = AIR.sum + a * 3; float l = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]); if (l > 1) for (int i = 0; i < 3; i++) AIR.ax[a * 3 + i] = s[i] / l; } memset(AIR.sum, 0, sizeof AIR.sum); }
    for (int a = 0; a < 3; a++) { AIR.sum[a * 3] += K[a] * g_cam.tx * ntris; AIR.sum[a * 3 + 1] += K[4 + a] * g_cam.ty * ntris; AIR.sum[a * 3 + 2] += K[12 + a] * ntris; }
}
static void air_sun(const float* k) {   // some materials have a lamp of their own: the direction most of them agree on wins
    float l = sqrtf(k[0] * k[0] + k[1] * k[1] + k[2] * k[2]); if (!(l > 0.9f && l < 1.1f && k[1] > 0.02f && k[1] < 0.985f * l)) return; static float c[3]; static int n; float d = (c[0] * k[0] + c[1] * k[1] + c[2] * k[2]) / l;
    if (d > 0.9995f) { if (n < 400) n++; } else if (--n <= 0) { n = 1; for (int i = 0; i < 3; i++) c[i] = k[i] / l; }
    if (n >= 60) { if (c[0] != AIR.sun[0] || c[2] != AIR.sun[2]) { static int nl; if (nl++ < 12) logf_("[AIR] sun %.3f %.3f %.3f\n", c[0], c[1], c[2]); } memcpy(AIR.sun, c, 12); AIR.sunf = g_frame; }
}
static const char* AIR_SRC = R"HLSL(
cbuffer C : register(b0) { float4 cam; float4 mir; float4 up; float4 sun; float4 tn; };   // cam = depth to metres, fog, flare; mir = mirror; up = up as seen by the camera, dust; sun = direction, 1 = known; tn = half width and height at 1 m, picture size
cbuffer D : register(b1) { float4 P[2048]; };
Texture2D<float4> S : register(t0); Texture2D<float> Z : register(t1); SamplerState ln : register(s0);
float lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
float zm(float2 uv) { return cam.y / min(Z.SampleLevel(ln, uv, 0) - cam.x, -1e-7); }
float zl(int2 p) { return cam.y / min(Z.Load(int3(p, 0)) - cam.x, -1e-7); }
bool inm(float2 u) { return u.x > mir.x && u.y > mir.y && u.x < mir.z && u.y < mir.w; }
float3 ray(float2 uv) { return float3((uv.x * 2 - 1) * tn.x, (1 - uv.y * 2) * tn.y, 1); }
float4 ps_air(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
  float3 c = S.Load(int3(sp.xy, 0)).rgb; if (inm(uv)) return float4(c, 1);
  float z = min(zl(int2(sp.xy)), 3000), sky = smoothstep(1500, 2500, z); float3 r = ray(uv), d = normalize(r); float len = z * length(r), fog = cam.z, fl = cam.w;
  float m = sun.w * saturate(dot(d, sun.xyz)), vis = 0, facing = sun.w * smoothstep(-0.1, 0.3, sun.z); float2 su = float2(sun.x / (tn.x * max(sun.z, 0.05)), -sun.y / (tn.y * max(sun.z, 0.05))) * 0.5 + 0.5;
  float n = frac(52.9829189 * frac(dot(sp.xy, float2(0.06711056, 0.00583715))));
  if (facing > 0 && fog > 0) { float2 st = (su - uv); float l = length(st); st *= min(1, 0.7 / max(l, 1e-3)) / 20;   // how open the way to the sun is, along the picture
    [unroll] for (int i = 0; i < 20; i++) { float2 q = uv + st * (i + n); if (any(q < 0) || any(q > 1)) { vis += 0.5; continue; } vis += inm(q) ? 0.5 : smoothstep(700, 1500, zm(q)); } vis /= 20; }
  float3 amb = S.SampleLevel(ln, float2(0.5, 0.08), 0).rgb * 0 + float3(0.62, 0.68, 0.76), gold = float3(1.0, 0.86, 0.64);
  float h0 = 1.3, H = 14, dy = dot(d, up.xyz) * len, k = dy / H, dens = exp(-h0 / H) * (abs(k) < 1e-3 ? 1 : (1 - exp(-max(k, -8))) / k);   // thickness of the layer over the ground on this way
  float tau = fog * dens * max(len - 12, 0) * 0.0019; float a = (1 - exp(-tau)) * (1 - 0.75 * sky);
  float3 air = amb * 0.62 + gold * (0.55 * pow(m, 6) + 0.15 * m) * lerp(0.35, 1.5, vis) * facing; c = lerp(c, min(air, 1), min(a, 0.7));
  c += gold * fog * facing * vis * (0.30 * pow(m, 5) + 0.15 * pow(m, 40)) * (1 - c) * smoothstep(3, 60, len);   // the shafts themselves
  if (fl > 0 && sun.z > 0.05 && sun.w > 0 && all(su > -0.05) && all(su < 1.05)) { float o = 0; [unroll] for (int y = -1; y <= 1; y++) [unroll] for (int x = -1; x <= 1; x++) { float2 q = su + float2(x, y) * float2(0.004, 0.007); o += all(q > 0) && all(q < 1) && !inm(q) ? smoothstep(1500, 2500, zm(q)) : 0; } o /= 9;
    if (o > 0) { float2 asp = float2(tn.x / tn.y, 1), p = (uv - su) * asp, ax = (0.5 - su); float g = length(p); float3 f = gold * (0.35 * exp(-g * 14) + 0.05 * exp(-g * 3)) + float3(0.5, 0.7, 1) * 0.10 * exp(-abs(p.y) * 160) * exp(-abs(p.x) * 3);
      static const float4 G[5] = { float4(0.6, 0.035, 0.05, 0), float4(1.25, 0.06, 0.035, 1), float4(1.6, 0.02, 0.06, 2), float4(2.05, 0.10, 0.025, 1), float4(2.4, 0.045, 0.04, 0) }; static const float3 T3[3] = { float3(1, 0.7, 0.4), float3(0.4, 0.9, 0.7), float3(0.5, 0.6, 1) };
      [unroll] for (int i = 0; i < 5; i++) { float q = length((uv - su - ax * G[i].x) * asp) / G[i].y; f += T3[(int)G[i].w] * G[i].z * smoothstep(1, 0.85, q) * (0.4 + 0.6 * q * q); }
      c += f * fl * o * (1 - c); } }
  return float4(saturate(c + (n - 0.5) / 255), 1); }
struct V { float4 p : SV_Position; float2 q : TEXCOORD0; nointerpolation float4 col : TEXCOORD1; nointerpolation float2 zs : TEXCOORD2; };
V vs_d(uint id : SV_VertexID) { V o; o.p = float4(2, 2, 0, 1); o.q = 0; o.col = 0; o.zs = 0; float4 P0 = P[id / 6]; uint k = id % 6; float2 e = float2(k == 1 || k == 2 || k == 4, k == 2 || k == 4 || k == 5) * 2 - 1;
  float w = P0.z, age = frac(P0.w), seed = floor(P0.w); if (w < 1.5 || w > 160) return o; float2 g = P0.xy / w; if (any(g < 0.002) || any(g > 0.998) || inm(g)) return o;
  if (abs(zm(g) - w) > 0.05 * w + 1.5) return o;   // the ground here is hidden
  float3 c = (S.SampleLevel(ln, g, 0).rgb * 2 + S.SampleLevel(ln, g + float2(0.4 / (tn.x * w) * 0.5, 0), 0).rgb + S.SampleLevel(ln, g - float2(0.4 / (tn.x * w) * 0.5, 0), 0).rgb) / 4; float soil = smoothstep(0.22, 0.45, (max(c.r, c.g) - c.b) / (lum(c) + 0.03)) * smoothstep(0.68, 0.8, c.g / (c.r + 0.01)); if (soil <= 0) return o;
  float R = lerp(0.35, 1.7, sqrt(age)), a = soil * up.w * 0.34 * smoothstep(0, 0.08, age) * (1 - age) * (1 - age); float2 r = R / (2 * tn.xy * w); float2 m = g + float2(up.x / tn.x, -up.y / tn.y) * (R * 0.55) / (2 * w);
  float2 uv = m + e * r; o.p = float4(uv.x * 2 - 1, 1 - uv.y * 2, 0, 1); o.q = e; o.col = float4(lerp(c, lum(c) * float3(1.18, 1.0, 0.76), 0.7) * 1.35 + 0.05, a); o.zs = float2(w, seed); return o; }
float hs(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453); }
float ns(float2 p) { float2 i = floor(p), f = frac(p); f = f * f * (3 - 2 * f); return lerp(lerp(hs(i), hs(i + float2(1, 0)), f.x), lerp(hs(i + float2(0, 1)), hs(i + 1), f.x), f.y); }
float4 ps_d(V i) : SV_Target { float2 uv = i.p.xy / tn.zw; if (inm(uv)) discard; float r = dot(i.q, i.q), n = ns(i.q * 1.6 + i.zs.y * 7.3) * 0.65 + ns(i.q * 4.1 + i.zs.y * 3.1) * 0.35; float a = saturate(1 - r) * smoothstep(0.15, 0.75, n + 0.35 * (1 - r)); a *= saturate((zl(int2(i.p.xy)) - i.zs.x + 0.7) / 1.2); return float4(saturate(i.col.rgb), a * i.col.a); }
)HLSL";
static bool air_init() {
    if (AIR.tried) return AIR.ok; AIR.tried = true; if (!grade_init()) return false; static const char* const E[3][2] = {{"ps_air", "ps_5_0"}, {"ps_d", "ps_5_0"}, {"vs_d", "vs_5_0"}};
    for (int i = 0; i < 3; i++) { ID3DBlob *b = NULL, *e = NULL; if (FAILED(D3DCompile(AIR_SRC, strlen(AIR_SRC), "air", NULL, NULL, E[i][0], E[i][1], 0, 0, &b, &e))) { if (e) logf_("[AIR] %s\n", (char*)e->GetBufferPointer()); return false; }
        HRESULT hr = i == 2 ? dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &AIR.vd) : dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, i ? &AIR.pd : &AIR.ps); b->Release(); if (FAILED(hr)) return false; }
    D3D11_BUFFER_DESC cd = {80, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}; dev->CreateBuffer(&cd, NULL, &AIR.cb); cd.ByteWidth = 2048 * 16; dev->CreateBuffer(&cd, NULL, &AIR.db);
    D3D11_BLEND_DESC bd; memset(&bd, 0, sizeof bd); auto& q = bd.RenderTarget[0]; q.BlendEnable = TRUE; q.SrcBlend = D3D11_BLEND_SRC_ALPHA; q.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; q.BlendOp = q.BlendOpAlpha = D3D11_BLEND_OP_ADD; q.SrcBlendAlpha = D3D11_BLEND_ZERO; q.DestBlendAlpha = D3D11_BLEND_ONE; q.RenderTargetWriteMask = 7; dev->CreateBlendState(&bd, &AIR.bs);
    D3D11_SAMPLER_DESC sd; memset(&sd, 0, sizeof sd); sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; dev->CreateSamplerState(&sd, &AIR.ss);
    logf_("[AIR] fog %.2f flare %.2f dust %.2f\n", AIR.fog, AIR.flare, AIR.dust); return AIR.ok = AIR.bs && AIR.db && AIR.cb && AIR.ss;
}
static void air_apply(Surf& scene) {
    air_parse(); if ((AIR.fog <= 0 && AIR.flare <= 0 && AIR.dust <= 0) || AIR.frame == g_frame) return; Surf* z = g_scene_ds;
    if (!z || !z->used || !z->zsrv || g_scene_ds_frame != g_frame || g_cam.frame != g_frame || z->w != scene.w || z->h != scene.h || !air_init()) return; AIR.frame = g_frame; dl_prepare();
    if (!AIR.copy || AIR.w != scene.w || AIR.h != scene.h) { if (AIR.csrv) AIR.csrv->Release(); if (AIR.copy) AIR.copy->Release(); AIR.csrv = NULL; AIR.copy = NULL; D3D11_TEXTURE2D_DESC d; scene.t->GetDesc(&d); d.BindFlags = D3D11_BIND_SHADER_RESOURCE; if (FAILED(dev->CreateTexture2D(&d, NULL, &AIR.copy))) { AIR.ok = false; return; }
        D3D11_SHADER_RESOURCE_VIEW_DESC v; scene.srv->GetDesc(&v); if (FAILED(dev->CreateShaderResourceView(AIR.copy, &v, &AIR.csrv))) { AIR.copy->Release(); AIR.copy = NULL; AIR.ok = false; return; } AIR.w = scene.w; AIR.h = scene.h; }
    const float* A = AIR.ax; float s[3]; for (int i = 0; i < 3; i++) s[i] = A[i] * AIR.sun[0] + A[3 + i] * AIR.sun[1] + A[6 + i] * AIR.sun[2]; float sl = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]); { static const char* t = getenv("GT5P_SUNTEST"); if (t) { s[0] = 0.12f; s[1] = 0.16f; s[2] = 0.98f; sl = 1; } }   // look into the sun, for tests
    const bool ok = AIR.sunf && AIR.sunf + 600 > g_frame && sl > 0.5f;
    float c[20] = {g_cam.zo + g_cam.zs * g_cam.A, g_cam.zs * g_cam.B, AIR.fog, AIR.flare, g_mirror[0], g_mirror[1], g_mirror[2], g_mirror[3], A[3], A[4], A[5], AIR.dust, ok ? s[0] / sl : 0, ok ? s[1] / sl : 0, ok ? s[2] / sl : 1, ok ? 1.f : 0.f, g_cam.tx, g_cam.ty, (float)scene.w, (float)scene.h};
    ctx->ClearState(); ctx->UpdateSubresource(AIR.cb, 0, NULL, c, 0, 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); D3D11_VIEWPORT v = {0, 0, (float)scene.w, (float)scene.h, 0, 1}; ctx->RSSetViewports(1, &v); ID3D11ShaderResourceView* in[2] = {AIR.csrv, z->zsrv};
    ID3D11Buffer* b[2] = {AIR.cb, AIR.db}; ctx->VSSetConstantBuffers(0, 2, b); ctx->PSSetConstantBuffers(0, 2, b); ctx->VSSetSamplers(0, 1, &AIR.ss); ctx->PSSetSamplers(0, 1, &AIR.ss);
    if (AIR.dust > 0 && AIR.nd) { static float p[2048][4]; for (int i = 0; i < AIR.nd; i++) { memcpy(p[i], AIR.d[i].q, 12); p[i][3] = AIR.d[i].seed + (AIR.d[i].age < 0.999f ? AIR.d[i].age : 0.999f); } ctx->UpdateSubresource(AIR.db, 0, NULL, p, 0, 0);
        ctx->CopyResource(AIR.copy, scene.t); ctx->OMSetRenderTargets(1, &scene.rtv, NULL); ctx->VSSetShaderResources(0, 2, in); ctx->PSSetShaderResources(0, 2, in); float f[4] = {}; ctx->OMSetBlendState(AIR.bs, f, ~0u); ctx->VSSetShader(AIR.vd, NULL, 0); ctx->PSSetShader(AIR.pd, NULL, 0); ctx->Draw(AIR.nd * 6, 0); ctx->OMSetBlendState(NULL, NULL, ~0u); }
    if (AIR.fog > 0 || AIR.flare > 0) { ID3D11ShaderResourceView* no[2] = {}; ctx->OMSetRenderTargets(0, NULL, NULL); ctx->PSSetShaderResources(0, 2, no); ctx->VSSetShaderResources(0, 2, no); ctx->CopyResource(AIR.copy, scene.t); ctx->OMSetRenderTargets(1, &scene.rtv, NULL); ctx->PSSetShaderResources(0, 2, in); ctx->VSSetShader(RT.vs, NULL, 0); ctx->PSSetShader(AIR.ps, NULL, 0); ctx->Draw(3, 0); }
    ctx->ClearState();
}
// after dlss.inc has paired the objects of this picture with those of the one before: carry the dust along with the camera and let moving cars raise more
static void air_dust(const double* cam, bool ok, const float (*car)[4], int nc) {   // cam: place now -> place before; car: place of a moving object (u*w, v*w, w) and its speed in metres per picture
    if (dust_str() <= 0 || !ok) { AIR.nd = 0; return; } double a = cam[0], b = cam[1], c = cam[2], d = cam[4], e = cam[5], f = cam[6], g = cam[8], h = cam[9], i = cam[10], A = e * i - f * h, B = f * g - d * i, C = d * h - e * g, det = a * A + b * B + c * C; if (fabs(det) < 1e-12) { AIR.nd = 0; return; }
    double I[9] = {A / det, (c * h - b * i) / det, (b * f - c * e) / det, B / det, (a * i - c * g) / det, (c * d - a * f) / det, C / det, (b * g - a * h) / det, (a * e - b * d) / det}; int n = 0; const float* u = AIR.ax + 3; float up[3] = {u[0] / (2 * g_cam.tx) + u[2] / 2, -u[1] / (2 * g_cam.ty) + u[2] / 2, u[2]};
    for (int k = 0; k < AIR.nd; k++) { Dust p = AIR.d[k]; if ((p.age += 1 / 48.f) >= 1) continue; double q[3] = {p.q[0] - cam[3], p.q[1] - cam[7], p.q[2] - cam[11]}; for (int r = 0; r < 3; r++) p.q[r] = (float)(I[r * 3] * q[0] + I[r * 3 + 1] * q[1] + I[r * 3 + 2] * q[2]); AIR.d[n++] = p; }
    for (int k = 0; k < nc && n < 2048; k++) { Dust p; for (int r = 0; r < 3; r++) p.q[r] = car[k][r] - up[r] * 0.25f; AIR.rnd = AIR.rnd * 1664525u + 1013904223u; p.seed = (float)(AIR.rnd >> 24); p.age = 0; AIR.d[n++] = p; }
    AIR.nd = n; { static int nl; if (nl < 20 && g_frame % 300 == 0) { nl++; logf_("[AIR] dust %d from %d wheels and cars\n", n, nc); } }
}
