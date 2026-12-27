// Remaster look (--grade[=0..2], ini grade=1): bloom and colour grading of the finished 3D scene, before the game puts its HUD on top.
// Works on the picture the game already tone-mapped (8 bit, display-encoded), so it only reshapes it: soft contrast curve, a little more colour in dull areas,
// slightly warm lights and cool shades. Included by gpu.cpp after dxr.inc.
static struct { bool parsed, tried, ok; float str; uint64_t frame; ID3D11PixelShader *down, *app; ID3D11Buffer* cb; ID3D11Texture2D *copy, *small; ID3D11ShaderResourceView *csrv, *ssrv; ID3D11RenderTargetView* srtv; ID3D11SamplerState* tri; uint32_t w, h; } GR;
static float grade_str() { if (!GR.parsed) { GR.parsed = true; const char* c = strstr(opts(), "--grade"); GR.str = !c ? 0.f : c[7] == '=' ? (float)atof(c + 8) : 1.f; if (!(GR.str >= 0 && GR.str <= 2)) GR.str = 1; } return GR.str; }
static const char* GR_SRC = R"HLSL(
#define LIFT 0.65
#define DEEP 1.3   // deep shade on a sunny road was 24 times darker than the sun next to it, real shade is 5-8 times darker
#define DETAIL 0.0
#define SHARP 0.0
cbuffer C : register(b0) { float4 cam; float4 zp; float4 mir; float4 k; };   // cam = zoff + zscl * A, zscl * B, has depth, 1 = race (menus keep neutral greys) ; k.x = brighter shade ; zp = 1/w, 1/h of the scene, strength
Texture2D<float4> S : register(t0); Texture2D<float4> B : register(t1); Texture2D<float> Z : register(t2); SamplerState ln : register(s0);
float lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
float4 ps_down(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target { float2 o = float2(1 / 960.0, 1 / 540.0) * 0.25; float3 c = 0;
  [unroll] for (int y = 0; y < 2; y++) [unroll] for (int x = 0; x < 2; x++) c += S.SampleLevel(ln, uv + o * float2(x * 2 - 1, y * 2 - 1), 0).rgb; c *= 0.25; float l = lum(c); return float4(c, l * l); }   // alpha: for the spread of brightness around a place, see local()
// Local brightness: what the eye does with a shady street under a bright sky. base = brightness of the surroundings, following the edges of large shapes (guided filter: where brightness varies a lot it keeps to the
// pixel itself, so nothing glows around a dark roof). Dark surroundings get up to 1.5 times the light, black stays black, bright places stay as they are; the fine differences on top of base get a little stronger.
float local(float2 uv, float l, float s) { float a = 0, v = 0; [unroll] for (int k = 0; k < 2; k++) { float m = k ? 5 : 3.5; float2 o = exp2(m) * float2(1 / 960.0, 1 / 540.0) * 0.5; float4 q = 0;
    [unroll] for (int y = 0; y < 2; y++) [unroll] for (int x = 0; x < 2; x++) q += B.SampleLevel(ln, uv + o * float2(x * 2 - 1, y * 2 - 1), m); q *= 0.25; float mu = lum(q.rgb), va = max(q.a - mu * mu, 0), g = va / (va + 0.006); a += 0.5 * g; v += 0.5 * (1 - g) * mu; }
  float base = max(a * l + v, 0.004), lift = 1 + s * (LIFT * smoothstep(-0.03, 0.02, base) * (1 - smoothstep(0.14, 0.42, base)) + DEEP * smoothstep(0.0, 0.03, base) * (1 - smoothstep(0.05, 0.17, base))); return lift * pow(clamp(l / base, 0.4, 2.5), DETAIL * s); }
float3 soft(float2 uv, float m) { float2 o = exp2(m) * float2(1 / 960.0, 1 / 540.0) * 0.5; float3 c = 0;   // tent filter hides the blocks of the small levels
  [unroll] for (int y = 0; y < 2; y++) [unroll] for (int x = 0; x < 2; x++) c += B.SampleLevel(ln, uv + o * float2(x * 2 - 1, y * 2 - 1), m).rgb; return c * 0.25; }
float3 glow(float3 c) { float l = max(c.r, max(c.g, c.b)); return c * saturate((l - 0.72) / 0.28) ; }
float4 ps_app(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
  float3 c = S.Load(int3(sp.xy, 0)).rgb; float s = zp.z; bool inm = uv.x > mir.x && uv.y > mir.y && uv.x < mir.z && uv.y < mir.w;
  if (k.x > 0) { float3 n0 = S.Load(int3(sp.xy, 0), int2(0, -1)).rgb, n1 = S.Load(int3(sp.xy, 0), int2(-1, 0)).rgb, n2 = S.Load(int3(sp.xy, 0), int2(1, 0)).rgb, n3 = S.Load(int3(sp.xy, 0), int2(0, 1)).rgb;   // crisper surfaces: less where the contrast is high already
    float3 lo = min(c, min(min(n0, n1), min(n2, n3))), hi = max(c, max(max(n0, n1), max(n2, n3))), am = sqrt(saturate(min(lo, 1 - hi) / max(hi, 1e-3))); float w = -am.g * SHARP * s * zp.w; c = clamp((c + w * (n0 + n1 + n2 + n3)) / (1 + 4 * w), lo - 0.02, hi + 0.02); c = max(c, 0);
    float g = local(uv, lum(c), s * k.x), mxc = max(c.r, max(c.g, c.b)); c *= min(g, max(1, 0.98 / max(mxc, 1e-3))); }
  float3 b = glow(soft(uv, 1)) * 0.30 + glow(soft(uv, 3)) * 0.35 + glow(soft(uv, 4.5)) * 0.35; if (!inm) c = 1 - (1 - c) * (1 - saturate(b * 0.10 * s));
  float l = lum(c), t = l * l * (3 - 2 * l), nl = lerp(l, t, 0.03 * s);   // hardly any: more contrast here looked hard and artificial
  c *= nl / max(l, 1e-4); float mx = max(c.r, max(c.g, c.b)), mn = min(c.r, min(c.g, c.b)), sat = (mx - mn) / max(mx, 1e-3);
  c = lerp(nl.xxx, c, 1 + 0.06 * s * (1 - sat)); c *= lerp(1, lerp(float3(0.975, 1.0, 1.03), float3(1.025, 1.0, 0.975), smoothstep(0.1, 0.8, nl)), s * cam.w);
  float n = frac(52.9829189 * frac(dot(sp.xy, float2(0.06711056, 0.00583715)))) - 0.5;   // hides steps in the sky
  return float4(saturate(c + n / 255), 1); }
)HLSL";
static bool grade_init() {
    if (GR.tried) return GR.ok; GR.tried = true; if (!rt_init() && !RT.vs) { ID3DBlob* b = NULL; if (FAILED(D3DCompile(RT_SRC, strlen(RT_SRC), "rtgi", NULL, NULL, "vs", "vs_5_0", 0, 0, &b, NULL))) return false; dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &RT.vs); b->Release(); }
    for (int i = 0; i < 2; i++) { ID3DBlob *b = NULL, *e = NULL; if (FAILED(D3DCompile(GR_SRC, strlen(GR_SRC), "grade", NULL, NULL, i ? "ps_app" : "ps_down", "ps_5_0", 0, 0, &b, &e))) { if (e) logf_("[GRADE] %s\n", (char*)e->GetBufferPointer()); return false; }
        HRESULT hr = dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, i ? &GR.app : &GR.down); b->Release(); if (FAILED(hr)) return false; }
    D3D11_BUFFER_DESC cd = {64, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}; dev->CreateBuffer(&cd, NULL, &GR.cb);
    D3D11_SAMPLER_DESC sd; memset(&sd, 0, sizeof sd); sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = 99; dev->CreateSamplerState(&sd, &GR.tri);
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = 960; d.Height = 540; d.ArraySize = 1; d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    if (FAILED(dev->CreateTexture2D(&d, NULL, &GR.small)) || FAILED(dev->CreateShaderResourceView(GR.small, NULL, &GR.ssrv)) || FAILED(dev->CreateRenderTargetView(GR.small, NULL, &GR.srtv))) return false;
    logf_("[GRADE] on: strength %.2f\n", GR.str); return GR.ok = true;
}
static void grade_apply(Surf& scene) {
    if (grade_str() <= 0 || GR.frame == g_frame || !grade_init()) return; GR.frame = g_frame;
    if (!GR.copy || GR.w != scene.w || GR.h != scene.h) { if (GR.csrv) GR.csrv->Release(); if (GR.copy) GR.copy->Release(); GR.csrv = NULL; GR.copy = NULL;
        D3D11_TEXTURE2D_DESC d; scene.t->GetDesc(&d); d.BindFlags = D3D11_BIND_SHADER_RESOURCE; if (FAILED(dev->CreateTexture2D(&d, NULL, &GR.copy))) { GR.ok = false; return; }
        D3D11_SHADER_RESOURCE_VIEW_DESC v; scene.srv->GetDesc(&v); if (FAILED(dev->CreateShaderResourceView(GR.copy, &v, &GR.csrv))) { GR.copy->Release(); GR.copy = NULL; GR.ok = false; return; } GR.w = scene.w; GR.h = scene.h; }
    Surf* z = g_scene_ds; bool hz = z && z->used && z->zsrv && g_scene_ds_frame == g_frame && g_cam.frame == g_frame && z->w == scene.w && z->h == scene.h && ((scene.sfmt >> 12) & 0xF) == 3;   // menus are indoor scenes and backdrops: no haze
    ctx->ClearState(); ctx->CopyResource(GR.copy, scene.t); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader(RT.vs, NULL, 0); ctx->PSSetConstantBuffers(0, 1, &GR.cb); ctx->PSSetSamplers(0, 1, &GR.tri);
    float c[16] = {g_cam.zo + g_cam.zs * g_cam.A, g_cam.zs * g_cam.B, hz ? 1.f : 0.f, ((scene.sfmt >> 12) & 0xF) == 3 ? 1.f : 0.f, 1.f / scene.w, 1.f / scene.h, GR.str, dl_on() ? 0.f : 1.f}; if (hz) memcpy(c + 8, g_mirror, 16); c[12] = 1; ctx->UpdateSubresource(GR.cb, 0, NULL, c, 0, 0);
    D3D11_VIEWPORT v = {0, 0, 960, 540, 0, 1}; ctx->RSSetViewports(1, &v); ctx->OMSetRenderTargets(1, &GR.srtv, NULL); ctx->PSSetShaderResources(0, 1, &GR.csrv); ctx->PSSetShader(GR.down, NULL, 0); ctx->Draw(3, 0);
    ctx->OMSetRenderTargets(1, &scene.rtv, NULL); ctx->GenerateMips(GR.ssrv); ID3D11ShaderResourceView* in[3] = {GR.csrv, GR.ssrv, hz ? z->zsrv : NULL}; ctx->PSSetShaderResources(0, 3, in);
    v.Width = (float)scene.w; v.Height = (float)scene.h; ctx->RSSetViewports(1, &v); ctx->PSSetShader(GR.app, NULL, 0); ctx->Draw(3, 0); ctx->ClearState();
}
