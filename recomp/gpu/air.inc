// Air of a race scene, drawn onto the finished 3D picture before colour grading. Included by gpu.cpp before grade.inc.
//   --flare[=0..2] lens flare while the sun itself is in view
// Everything works from the depth buffer in metres; the direction of the sun comes from the car paint program's light constant (world axes).
static struct { float flare = -1; bool tried, ok; ID3D11PixelShader* ps; ID3D11Buffer* cb; ID3D11SamplerState* ss; ID3D11Texture2D* copy; ID3D11ShaderResourceView* csrv; uint32_t w, h;
    float ax[9], sum[9], sun[3]; uint64_t axf, frame, sunf; } AIR;   // ax: world x, y, z as seen by the camera
static float air_opt(float& v, const char* name) { if (v < 0) { const char* c = strstr(opts(), name); size_t n = strlen(name); v = !c ? 0.f : c[n] == '=' ? (float)atof(c + n + 1) : 1.f; if (!(v >= 0 && v <= 2)) v = 1; } return v; }
static void air_parse();

static float flare_str() { return air_opt(AIR.flare, "--flare"); }
static void air_parse() { flare_str(); }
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
cbuffer C : register(b0) { float4 cam; float4 mir; float4 up; float4 sun; float4 tn; };   // cam = depth to metres, unused, flare; mir = mirror; up = up as seen by the camera, unused; sun = direction, 1 = known; tn = half width and height at 1 m, picture size
Texture2D<float4> S : register(t0); Texture2D<float> Z : register(t1); SamplerState ln : register(s0);
float lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
float zm(float2 uv) { return cam.y / min(Z.SampleLevel(ln, uv, 0) - cam.x, -1e-7); }
float zl(int2 p) { return cam.y / min(Z.Load(int3(p, 0)) - cam.x, -1e-7); }
bool inm(float2 u) { return u.x > mir.x && u.y > mir.y && u.x < mir.z && u.y < mir.w; }
float3 ray(float2 uv) { return float3((uv.x * 2 - 1) * tn.x, (1 - uv.y * 2) * tn.y, 1); }
float4 ps_air(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
  float3 c = S.Load(int3(sp.xy, 0)).rgb; if (inm(uv)) return float4(c, 1);
  float fl = cam.w; float2 su = float2(sun.x / (tn.x * max(sun.z, 0.05)), -sun.y / (tn.y * max(sun.z, 0.05))) * 0.5 + 0.5; float n = frac(52.9829189 * frac(dot(sp.xy, float2(0.06711056, 0.00583715)))); const float3 gold = float3(1.0, 0.86, 0.64);
  if (fl > 0 && sun.z > 0.05 && sun.w > 0 && all(su > -0.05) && all(su < 1.05)) { float o = 0; [unroll] for (int y = -1; y <= 1; y++) [unroll] for (int x = -1; x <= 1; x++) { float2 q = su + float2(x, y) * float2(0.004, 0.007); o += all(q > 0) && all(q < 1) && !inm(q) ? smoothstep(1500, 2500, zm(q)) : 0; } o /= 9;
    if (o > 0) { float2 asp = float2(tn.x / tn.y, 1), p = (uv - su) * asp, ax = (0.5 - su); float g = length(p); float3 f = gold * (0.35 * exp(-g * 14) + 0.05 * exp(-g * 3)) + float3(0.5, 0.7, 1) * 0.10 * exp(-abs(p.y) * 160) * exp(-abs(p.x) * 3);
      static const float4 G[5] = { float4(0.6, 0.035, 0.05, 0), float4(1.25, 0.06, 0.035, 1), float4(1.6, 0.02, 0.06, 2), float4(2.05, 0.10, 0.025, 1), float4(2.4, 0.045, 0.04, 0) }; static const float3 T3[3] = { float3(1, 0.7, 0.4), float3(0.4, 0.9, 0.7), float3(0.5, 0.6, 1) };
      [unroll] for (int i = 0; i < 5; i++) { float q = length((uv - su - ax * G[i].x) * asp) / G[i].y; f += T3[(int)G[i].w] * G[i].z * smoothstep(1, 0.85, q) * (0.4 + 0.6 * q * q); }
      c += f * fl * o * (1 - c); } }
  return float4(saturate(c + (n - 0.5) / 255), 1); }
)HLSL";
static bool air_init() {
    if (AIR.tried) return AIR.ok; AIR.tried = true; if (!grade_init()) return false; ID3DBlob *b = NULL, *e = NULL;
    if (FAILED(D3DCompile(AIR_SRC, strlen(AIR_SRC), "air", NULL, NULL, "ps_air", "ps_5_0", 0, 0, &b, &e))) { if (e) logf_("[AIR] %s\n", (char*)e->GetBufferPointer()); return false; }
    HRESULT hr = dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &AIR.ps); b->Release(); if (FAILED(hr)) return false;
    D3D11_BUFFER_DESC cd = {80, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}; dev->CreateBuffer(&cd, NULL, &AIR.cb);
    D3D11_SAMPLER_DESC sd; memset(&sd, 0, sizeof sd); sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; dev->CreateSamplerState(&sd, &AIR.ss);
    logf_("[AIR] flare %.2f\n", AIR.flare); return AIR.ok = AIR.cb && AIR.ss;
}
static void air_apply(Surf& scene) {
    air_parse(); if (AIR.flare <= 0 || AIR.frame == g_frame) return; Surf* z = g_scene_ds;
    if (!z || !z->used || !z->zsrv || g_scene_ds_frame != g_frame || g_cam.frame != g_frame || z->w != scene.w || z->h != scene.h || !air_init()) return; AIR.frame = g_frame;
    if (!AIR.copy || AIR.w != scene.w || AIR.h != scene.h) { if (AIR.csrv) AIR.csrv->Release(); if (AIR.copy) AIR.copy->Release(); AIR.csrv = NULL; AIR.copy = NULL; D3D11_TEXTURE2D_DESC d; scene.t->GetDesc(&d); d.BindFlags = D3D11_BIND_SHADER_RESOURCE; if (FAILED(dev->CreateTexture2D(&d, NULL, &AIR.copy))) { AIR.ok = false; return; }
        D3D11_SHADER_RESOURCE_VIEW_DESC v; scene.srv->GetDesc(&v); if (FAILED(dev->CreateShaderResourceView(AIR.copy, &v, &AIR.csrv))) { AIR.copy->Release(); AIR.copy = NULL; AIR.ok = false; return; } AIR.w = scene.w; AIR.h = scene.h; }
    const float* A = AIR.ax; float s[3]; for (int i = 0; i < 3; i++) s[i] = A[i] * AIR.sun[0] + A[3 + i] * AIR.sun[1] + A[6 + i] * AIR.sun[2]; float sl = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]); { static const char* t = getenv("GT5P_SUNTEST"); if (t) { s[0] = 0.12f; s[1] = 0.16f; s[2] = 0.98f; sl = 1; } }   // look into the sun, for tests
    const bool ok = AIR.sunf && AIR.sunf + 600 > g_frame && sl > 0.5f;
    float c[20] = {g_cam.zo + g_cam.zs * g_cam.A, g_cam.zs * g_cam.B, 0, AIR.flare, g_mirror[0], g_mirror[1], g_mirror[2], g_mirror[3], A[3], A[4], A[5], 0, ok ? s[0] / sl : 0, ok ? s[1] / sl : 0, ok ? s[2] / sl : 1, ok ? 1.f : 0.f, g_cam.tx, g_cam.ty, (float)scene.w, (float)scene.h};
    ctx->ClearState(); ctx->UpdateSubresource(AIR.cb, 0, NULL, c, 0, 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); D3D11_VIEWPORT v = {0, 0, (float)scene.w, (float)scene.h, 0, 1}; ctx->RSSetViewports(1, &v); ID3D11ShaderResourceView* in[2] = {AIR.csrv, z->zsrv};
    ctx->PSSetConstantBuffers(0, 1, &AIR.cb); ctx->PSSetSamplers(0, 1, &AIR.ss);
    if (AIR.flare > 0) { ID3D11ShaderResourceView* no[2] = {}; ctx->OMSetRenderTargets(0, NULL, NULL); ctx->PSSetShaderResources(0, 2, no); ctx->CopyResource(AIR.copy, scene.t); ctx->OMSetRenderTargets(1, &scene.rtv, NULL); ctx->PSSetShaderResources(0, 2, in); ctx->VSSetShader(RT.vs, NULL, 0); ctx->PSSetShader(AIR.ps, NULL, 0); ctx->Draw(3, 0); }
    ctx->ClearState();
}
