// Contact shade: ground-truth ambient occlusion (GTAO: horizon angles in slices around every pixel, integrated exactly) on the finished 3D scene
// (--ssao[=strength], ini ssao=1). Runs just before the ray traced light of rtgi.inc / dxr.inc, with the game's real camera (find_camera), so distances are metres,
// and before the HUD. With ray tracing on it only covers the last half metre (gaps between panels, wheels in their arches, kerbs, tyres on the road),
// which the half-size rays are too coarse for; without it the radius is wider. --ssao_rad=metres sets it by hand.
#include <math.h>
static struct { bool tried, ok; float str, rad; uint64_t frame; ID3D11VertexShader* vs; ID3D11PixelShader *lin, *ao, *blur, *app; ID3D11BlendState* bs; ID3D11SamplerState *pt, *ln; ID3D11Buffer* cb;
    ID3D11Texture2D* t[4]; ID3D11RenderTargetView* rtv[4]; ID3D11ShaderResourceView* srv[4]; uint32_t w, h; } SSAO;
static const char* SSAO_SRC = R"HLSL(
cbuffer C : register(b0) { float4 cam; float4 p; float4 mir; float4 q; };   // cam as in rtgi.inc ; p = 1/w, 1/h, radius in metres, strength ; mir = mirror ; q = largest radius in pixels, menu
Texture2D<float> Z : register(t0); Texture2D<float> L : register(t1); Texture2D<float> A : register(t2); Texture2D<float4> S : register(t3);
SamplerState pt : register(s0); SamplerState ln : register(s1);
float4 vs(uint id : SV_VertexID, out float2 uv : TEXCOORD0) : SV_Position { float2 t = float2((id << 1) & 2, id & 2); uv = t; return float4(t * float2(2, -2) + float2(-1, 1), 0, 1); }
float3 at(float2 uv, float z) { return float3((uv.x * 2 - 1) * cam.x * z, (1 - uv.y * 2) * cam.y * z, z); }
bool inmir(float2 uv) { return uv.x > mir.x && uv.y > mir.y && uv.x < mir.z && uv.y < mir.w; }
void ps_lin(float4 sp : SV_Position, float2 uv : TEXCOORD0, out float z : SV_Target0, out float4 c : SV_Target1) { z = min(cam.w / min(Z.SampleLevel(pt, uv, 0) - cam.z, -1e-7), 5000); c = S.SampleLevel(ln, uv, 0); }
static const float BAYER[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };   // fixed 4x4 pattern: nothing flickers, the 4x4 blur takes it out completely
float ps_ao(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
  float z = L.SampleLevel(pt, uv, 0); if (z > 160 || z < 0.7 || inmir(uv)) return 1;
  float3 P = at(uv, z); float2 dx = float2(p.x, 0), dy = float2(0, p.y);
  float3 a = at(uv + dx, L.SampleLevel(pt, uv + dx, 0)) - P, b = P - at(uv - dx, L.SampleLevel(pt, uv - dx, 0)); if (abs(a.z) > abs(b.z)) a = b;
  float3 c = at(uv + dy, L.SampleLevel(pt, uv + dy, 0)) - P, d = P - at(uv - dy, L.SampleLevel(pt, uv - dy, 0)); if (abs(c.z) > abs(d.z)) c = d;
  float3 N = normalize(cross(a, c)), V = -normalize(P); if (dot(N, V) < 0) N = -N;
  float R = p.z * clamp(z / 12, 1, 4);   // far away a fixed radius would be less than a pixel
  float2 pix = R / (z * 2 * cam.xy); float px = pix.y / p.y; if (px < 1.5) return 1; float k = min(1, q.x / px); pix *= k; R *= k;
  uint2 cell = uint2(sp.xy) & 3; float n0 = (BAYER[cell.y * 4 + cell.x] + 0.5) / 16, n1 = (BAYER[cell.x * 4 + (cell.y ^ 1)] + 0.5) / 16, vis = 0;
  const float bias = 0.008 + 0.0012 * z;   // painted lines lie a little above the road, and depth has steps: what barely sticks out does not shade
  [loop] for (int s = 0; s < 3; s++) { float ph = (s + n0) * 1.0471976, sn, cs; sincos(ph, sn, cs);
    float3 D = float3(cs, sn, 0), O = D - dot(D, V) * V, X = normalize(cross(O, V)), pn = N - X * dot(N, X); float pl = length(pn), cn = saturate(dot(pn, V) / max(pl, 1e-4)), n = sign(dot(O, pn)) * acos(cn);
    float2 h = float2(cos(n + 1.5707963), cos(n - 1.5707963)), lo = h;
    [loop] for (int j = 0; j < 6; j++) { float t = (j + n1) / 6; t = t * t; float2 o = float2(cs, -sn) * (pix * t + p.xy * 1.2);
      float2 u0 = uv + o, u1 = uv - o; float3 q0 = at(u0, L.SampleLevel(pt, u0, 0)) - P, q1 = at(u1, L.SampleLevel(pt, u1, 0)) - P;
      float l0 = length(q0), l1 = length(q1); float2 w = saturate(2 - 2 * float2(l0, l1) / R) * saturate(float2(dot(q0, N), dot(q1, N)) / bias - 1);   // full weight for the near half, then fading out: no dark seams around cars far in front of a wall
      float2 g = lerp(lo, float2(dot(q0, V) / max(l0, 1e-4), dot(q1, V) / max(l1, 1e-4)), w);
      h = g > h ? g : lerp(h, g, 0.08); h = max(h, lo); }   // thin things (poles, mirrors, wings) do not block everything behind them
    float h0 = n + max(-acos(clamp(h.y, -1, 1)) - n, -1.5707963), h1 = n + min(acos(clamp(h.x, -1, 1)) - n, 1.5707963);
    vis += pl * 0.25 * (cn + 2 * h0 * sin(n) - cos(2 * h0 - n) + cn + 2 * h1 * sin(n) - cos(2 * h1 - n)); }
  vis = saturate(vis / 3); return lerp(vis, 1, max(smoothstep(100, 160, z), 1 - smoothstep(0.7, 1.6, z))); }
// 4x4 box = exactly one pattern; only pixels on the same surface
float ps_blur(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
  float z = L.SampleLevel(pt, uv, 0), zx = L.SampleLevel(pt, uv + float2(p.x, 0), 0) - z, zx2 = z - L.SampleLevel(pt, uv - float2(p.x, 0), 0), zy = L.SampleLevel(pt, uv + float2(0, p.y), 0) - z, zy2 = z - L.SampleLevel(pt, uv - float2(0, p.y), 0);
  float2 g = float2(abs(zx) < abs(zx2) ? zx : zx2, abs(zy) < abs(zy2) ? zy : zy2); if (abs(g.x) > 0.05 * z) g.x = 0; if (abs(g.y) > 0.05 * z) g.y = 0; float s = 0, w = 0;
  [unroll] for (int y = -2; y <= 1; y++) [unroll] for (int x = -2; x <= 1; x++) { float2 u = uv + float2(x, y) * p.xy; float k = exp(-abs(L.SampleLevel(pt, u, 0) - z - dot(g, float2(x, y))) / (0.004 * z + 0.006)) + 1e-4; s += A.SampleLevel(pt, u, 0) * k; w += k; }
  return s / w; }
float4 ps_app(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
  float z = min(cam.w / min(Z.SampleLevel(pt, uv, 0) - cam.z, -1e-7), 5000), s = 0, w = 0; float2 c = uv / p.xy - 0.5, f = frac(c); c = floor(c) + 0.5;
  [unroll] for (int i = 0; i < 4; i++) { float2 o = float2(i & 1, i >> 1), u = (c + o) * p.xy; float k = (abs(1 - o.x - f.x) * abs(1 - o.y - f.y) + 0.01) / (1e-3 + abs(L.SampleLevel(pt, u, 0) - z) / z); s += A.SampleLevel(pt, u, 0) * k; w += k; }
  float a = s / w; float3 own = saturate(S.SampleLevel(ln, uv, 0).rgb), al = own * own * 0.8;   // light bounces between bright surfaces: their corners are less dark, and keep their colour
  float3 m = max(a, ((2.0404 * al - 0.3324) * a - 4.7951 * al + 0.6417) * a * a + (2.7552 * al + 0.6903) * a);
  m = lerp(m, 1, 0.45 * smoothstep(0.45, 0.95, dot(own, float3(0.3, 0.6, 0.1))));   // sunlit: only the light from the sky is blocked
  return q.y ? float4(a.xxx, 1) : float4(pow(saturate(m), p.w), 1); }
)HLSL";
static float ssao_arg(const char* name, float def) { const char* c = opts(); const char* p = strstr(c, name); return p ? (float)atof(p + strlen(name)) : def; }
static void ssao_parse() {
    const char* c = opts(); const char* f = strstr(c, "--ssao"); while (f && f[6] == '_') f = strstr(f + 6, "--ssao");   // --ssao_rad= alone does not switch it on
    static bool parsed; if (!parsed) { parsed = true; SSAO.str = !f ? 0.f : f[6] == '=' ? (float)atof(f + 7) : 1.f; if (!(SSAO.str >= 0 && SSAO.str <= 3)) SSAO.str = 1.f; SSAO.rad = ssao_arg("--ssao_rad=", 0); }
}
static bool ssao_init() {
    ssao_parse(); if (SSAO.str <= 0) return false;
    if (SSAO.tried) return SSAO.ok; SSAO.tried = true;
    auto mk = [&](const char* ep, const char* tgt, void** out) -> bool {
        ID3DBlob *b = NULL, *e = NULL; if (FAILED(D3DCompile(SSAO_SRC, strlen(SSAO_SRC), "ssao", NULL, NULL, ep, tgt, 0, 0, &b, &e))) { if (e) logf_("[SSAO] %s: %s\n", ep, (char*)e->GetBufferPointer()); return false; }
        HRESULT hr = tgt[0] == 'v' ? dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, (ID3D11VertexShader**)out) : dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, (ID3D11PixelShader**)out);
        b->Release(); return SUCCEEDED(hr); };
    if (!mk("vs", "vs_5_0", (void**)&SSAO.vs) || !mk("ps_lin", "ps_5_0", (void**)&SSAO.lin) || !mk("ps_ao", "ps_5_0", (void**)&SSAO.ao) || !mk("ps_blur", "ps_5_0", (void**)&SSAO.blur) || !mk("ps_app", "ps_5_0", (void**)&SSAO.app)) return false;
    D3D11_BLEND_DESC bd; memset(&bd, 0, sizeof bd); auto& b = bd.RenderTarget[0]; b.BlendEnable = TRUE; b.SrcBlend = D3D11_BLEND_ZERO; b.DestBlend = D3D11_BLEND_SRC_COLOR; b.BlendOp = D3D11_BLEND_OP_ADD;
    b.SrcBlendAlpha = D3D11_BLEND_ZERO; b.DestBlendAlpha = D3D11_BLEND_ONE; b.BlendOpAlpha = D3D11_BLEND_OP_ADD; b.RenderTargetWriteMask = 7; dev->CreateBlendState(&bd, &SSAO.bs);
    D3D11_SAMPLER_DESC sd; memset(&sd, 0, sizeof sd); sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; dev->CreateSamplerState(&sd, &SSAO.pt);
    sd.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT; dev->CreateSamplerState(&sd, &SSAO.ln);
    D3D11_BUFFER_DESC cbd; memset(&cbd, 0, sizeof cbd); cbd.ByteWidth = 64; cbd.Usage = D3D11_USAGE_DEFAULT; cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&cbd, NULL, &SSAO.cb);
    logf_("[SSAO] on: strength %.2f\n", SSAO.str);
    return SSAO.ok = true;
}
static void ssao_apply(Surf& scene) {   // scene: the colour target of the 3D scene, about to be composited into the picture
    if (SSAO.frame == g_frame || !ssao_init() || !g_scene_ds || g_scene_ds_frame != g_frame || g_cam.frame != g_frame || !g_scene_ds->used || !g_scene_ds->zsrv || g_scene_ds->w != scene.w || g_scene_ds->h != scene.h) return;
    SSAO.frame = g_frame; Surf& z = *g_scene_ds; uint32_t h = scene.h; while (h > 1600) h = (h + 1) / 2; const uint32_t w = h * 16 / 9;
    if (SSAO.w != w || SSAO.h != h || !SSAO.t[0]) {
        for (int i = 0; i < 4; i++) { if (SSAO.rtv[i]) SSAO.rtv[i]->Release(); if (SSAO.srv[i]) SSAO.srv[i]->Release(); if (SSAO.t[i]) SSAO.t[i]->Release(); SSAO.rtv[i] = NULL; SSAO.srv[i] = NULL; SSAO.t[i] = NULL;
            D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = i == 3 ? DXGI_FORMAT_R8G8B8A8_UNORM : i ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R32_FLOAT; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(dev->CreateTexture2D(&d, NULL, &SSAO.t[i]))) { SSAO.t[0] = NULL; SSAO.ok = false; return; }
            dev->CreateRenderTargetView(SSAO.t[i], NULL, &SSAO.rtv[i]); dev->CreateShaderResourceView(SSAO.t[i], NULL, &SSAO.srv[i]); }
        SSAO.w = w; SSAO.h = h;
    }
    static int view = -1; if (view < 0) view = getenv("GT5P_AOVIEW") != NULL;   // debug: the shade alone
    const bool menu = ((scene.sfmt >> 12) & 0xF) == 0; const float str = SSAO.str * (menu ? 1.f : 1.6f);
    float c[16] = {g_cam.tx, g_cam.ty, g_cam.zo + g_cam.zs * g_cam.A, g_cam.zs * g_cam.B, 1.f / w, 1.f / h, SSAO.rad > 0 ? SSAO.rad : RT.str > 0 ? 0.9f : 1.4f, str, g_mirror[0], g_mirror[1], g_mirror[2], g_mirror[3], h / 9.f, (float)view};
    if (menu) memset(c + 8, 0, 16);
    ID3D11ShaderResourceView* const zs = gz_view(z); ctx->ClearState(); ctx->UpdateSubresource(SSAO.cb, 0, NULL, c, 0, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader(SSAO.vs, NULL, 0); ctx->PSSetConstantBuffers(0, 1, &SSAO.cb); ID3D11SamplerState* sm[2] = {SSAO.pt, SSAO.ln}; ctx->PSSetSamplers(0, 2, sm);
    auto pass = [&](ID3D11RenderTargetView* out, uint32_t ow, uint32_t oh, ID3D11PixelShader* ps, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b, ID3D11ShaderResourceView* d, ID3D11ShaderResourceView* e) {
        ID3D11ShaderResourceView *n[4] = {}, *in[4] = {a, b, d, e}; ctx->PSSetShaderResources(0, 4, n); ID3D11RenderTargetView* o[2] = {out, SSAO.rtv[3]}; ctx->OMSetRenderTargets(ps == SSAO.lin ? 2 : 1, o, NULL); D3D11_VIEWPORT v = {0, 0, (float)ow, (float)oh, 0, 1}; ctx->RSSetViewports(1, &v);
        ctx->PSSetShaderResources(0, 4, in); ctx->PSSetShader(ps, NULL, 0); ctx->Draw(3, 0); };
    pass(SSAO.rtv[0], w, h, SSAO.lin, zs, NULL, NULL, scene.srv);
    pass(SSAO.rtv[1], w, h, SSAO.ao, NULL, SSAO.srv[0], NULL, NULL);
    pass(SSAO.rtv[2], w, h, SSAO.blur, NULL, SSAO.srv[0], SSAO.srv[1], NULL);
    float bf[4] = {1, 1, 1, 1}; ctx->OMSetBlendState(SSAO.bs, bf, 0xFFFFFFFF); if (view) { float one[4] = {0.3f, 0.3f, 0.3f, 1}; ctx->ClearRenderTargetView(scene.rtv, one); }
    pass(scene.rtv, scene.w, scene.h, SSAO.app, zs, SSAO.srv[0], SSAO.srv[2], SSAO.srv[3]);
    ctx->ClearState();
}
