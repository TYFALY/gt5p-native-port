#include <math.h>
// Screen-space ambient occlusion on the finished display image (--ssao[=strength], ini ssao=1).
// The 3D scene's depth buffer (largest depth surface written this frame) is still intact at flip time; we rebuild view-space positions from it
// (projection guessed: --ssao_near/--ssao_far/--ssao_fov), take 20 hemisphere samples, blur depth-aware and multiply the result onto the display surface.
static struct { bool tried, ok; float str, rad, nr, fr, fov; ID3D11PixelShader *ao, *app; ID3D11BlendState* bs; ID3D11SamplerState* pt; ID3D11Buffer* cb; ID3D11Texture2D* t; ID3D11RenderTargetView* rtv; ID3D11ShaderResourceView* srv; uint32_t w, h; } SSAO;
static float ssao_arg(const char* name, float def) { const char* c = opts(); const char* p = strstr(c, name); return p ? (float)atof(p + strlen(name)) : def; }
static const char* SSAO_SRC =
"cbuffer C : register(b0) { float4 p; float4 q; };\n"     // p = near, far, radius, strength ; q = tanX, tanY, 1/w, 1/h
"Texture2D<float> Z : register(t0); Texture2D<float> A : register(t1); SamplerState pt : register(s0);\n"
"float3 vpos(float2 uv) { float d = Z.SampleLevel(pt, uv, 0); float zl = p.x * p.y / (p.y - d * (p.y - p.x)); return float3((uv.x * 2 - 1) * q.x * zl, (1 - uv.y * 2) * q.y * zl, zl); }\n"
"float ign(float2 s) { return frac(52.9829189 * frac(dot(s, float2(0.06711056, 0.00583715)))); }\n"
"float4 vs(uint id : SV_VertexID, out float2 uv : TEXCOORD0) : SV_Position { float2 t = float2((id << 1) & 2, id & 2); uv = t; return float4(t * float2(2, -2) + float2(-1, 1), 0, 1); }\n"
"float ps_ao(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
"  float d = Z.SampleLevel(pt, uv, 0); if (d >= 0.99999) return 1;\n"
"  float3 P = vpos(uv);\n"
"  float3 px = vpos(uv + float2(q.z, 0)) - P, nx = P - vpos(uv - float2(q.z, 0)); if (abs(px.z) > abs(nx.z)) px = nx;\n"
"  float3 py = vpos(uv + float2(0, q.w)) - P, ny = P - vpos(uv - float2(0, q.w)); if (abs(py.z) > abs(ny.z)) py = ny;\n"
"  float3 N = normalize(cross(py, px)); if (N.z > 0) N = -N;\n"
"  float rot = ign(sp.xy) * 6.2831853, rad = p.z * clamp(P.z / 12.0, 0.35, 3.0), occ = 0;\n"
"  float3 T = normalize(abs(N.y) < 0.9 ? cross(N, float3(0, 1, 0)) : cross(N, float3(1, 0, 0))), B = cross(N, T);\n"
"  [unroll] for (int i = 0; i < 20; i++) {\n"
"    float a = (i + 0.5) / 20, r = sqrt(a) , ph = i * 2.39996323 + rot;\n"
"    float3 dir = T * (cos(ph) * r) + B * (sin(ph) * r) + N * (0.35 + 0.65 * sqrt(max(1 - a, 0.0)));\n"
"    float3 S = P + dir * rad * (0.25 + 0.75 * a);\n"
"    float2 suv = float2(S.x / (S.z * q.x) * 0.5 + 0.5, 0.5 - S.y / (S.z * q.y) * 0.5);\n"
"    float sz = p.x * p.y / (p.y - Z.SampleLevel(pt, suv, 0) * (p.y - p.x));\n"
"    float dz = S.z - sz; occ += (dz > (0.12 + 0.1 * (1 - N.z * N.z)) * rad && dz < rad * 1.2 ? 1 : 0) * saturate(1 - dz / (rad * 1.2));\n"
"  }\n"
"  return saturate(1 - occ / 20 * p.w); }\n"
"float4 ps_app(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
"  float zc = Z.SampleLevel(pt, uv, 0); if (zc >= 0.99999) return 1;\n"
"  float lc = p.x * p.y / (p.y - zc * (p.y - p.x)), s = 0, w = 0;\n"
"  [unroll] for (int y = -3; y <= 3; y++) [unroll] for (int x = -3; x <= 3; x++) { float2 o = uv + float2(x * q.z, y * q.w) * 1.5;\n"
"    float l = p.x * p.y / (p.y - Z.SampleLevel(pt, o, 0) * (p.y - p.x)); float k = exp(-abs(l - lc) / (lc * 0.02 + 0.02)) * exp(-(x * x + y * y) / 10.0);\n"
"    s += A.SampleLevel(pt, o, 0) * k; w += k; }\n"
"  float a = s / max(w, 1e-4); return float4(a, a, a, 1); }\n";
static void ssao_parse() {
    const char* c = opts(); const char* f = strstr(c, "--ssao"); while (f && f[6] == '_') f = strstr(f + 6, "--ssao");   // --ssao_rad= alone does not switch it on
    static bool parsed; if (!parsed) { parsed = true; SSAO.str = !f || strstr(c, "--ssao=0") ? 0.f : ssao_arg("--ssao=", 1.0f); if (SSAO.str < 0) SSAO.str = 1.0f; }
}
static bool ssao_init() {
    ssao_parse(); if (SSAO.str <= 0) return false;
    if (SSAO.tried) return SSAO.ok; SSAO.tried = true;
    SSAO.rad = ssao_arg("--ssao_rad=", 0.6f); SSAO.nr = ssao_arg("--ssao_near=", 0.5f); SSAO.fr = ssao_arg("--ssao_far=", 3000.f); SSAO.fov = ssao_arg("--ssao_fov=", 45.f);
    auto mk = [&](const char* ep, const char* tgt, void** out) -> bool {
        ID3DBlob *b = NULL, *e = NULL; if (FAILED(D3DCompile(SSAO_SRC, strlen(SSAO_SRC), "ssao", NULL, NULL, ep, tgt, 0, 0, &b, &e))) { if (e) logf_("[SSAO] %s: %s\n", ep, (char*)e->GetBufferPointer()); return false; }
        HRESULT hr = tgt[0] == 'v' ? dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, (ID3D11VertexShader**)out) : dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, (ID3D11PixelShader**)out);
        b->Release(); return SUCCEEDED(hr); };
    extern ID3D11VertexShader* g_ssao_vs; if (!mk("vs", "vs_5_0", (void**)&g_ssao_vs) || !mk("ps_ao", "ps_5_0", (void**)&SSAO.ao) || !mk("ps_app", "ps_5_0", (void**)&SSAO.app)) return false;
    D3D11_BLEND_DESC bd; memset(&bd, 0, sizeof bd); bd.RenderTarget[0].BlendEnable = TRUE; bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ZERO; bd.RenderTarget[0].DestBlend = D3D11_BLEND_SRC_COLOR;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD; bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; bd.RenderTarget[0].RenderTargetWriteMask = 7;
    dev->CreateBlendState(&bd, &SSAO.bs);
    D3D11_SAMPLER_DESC sd; memset(&sd, 0, sizeof sd); sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; dev->CreateSamplerState(&sd, &SSAO.pt);
    D3D11_BUFFER_DESC cbd; memset(&cbd, 0, sizeof cbd); cbd.ByteWidth = 32; cbd.Usage = D3D11_USAGE_DEFAULT; cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&cbd, NULL, &SSAO.cb);
    logf_("[SSAO] on: strength %.2f radius %.2f near %.2f far %.0f fov %.0f\n", SSAO.str, SSAO.rad, SSAO.nr, SSAO.fr, SSAO.fov);
    return SSAO.ok = true;
}
ID3D11VertexShader* g_ssao_vs;
static void ssao_apply(Surf& s) {
    if (!ssao_init() || !g_scene_ds || g_scene_ds_frame + 1 < g_frame || !g_scene_ds->used || !g_scene_ds->zsrv || !s.rtv) return;
    Surf& z = *g_scene_ds;
    if (SSAO.w != s.w || SSAO.h != s.h || !SSAO.t) {
        if (SSAO.t) { SSAO.t->Release(); SSAO.rtv->Release(); SSAO.srv->Release(); }
        D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = s.w; d.Height = s.h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &SSAO.t))) { SSAO.t = NULL; return; }
        dev->CreateRenderTargetView(SSAO.t, NULL, &SSAO.rtv); dev->CreateShaderResourceView(SSAO.t, NULL, &SSAO.srv); SSAO.w = s.w; SSAO.h = s.h;
    }
    float ty = (float)tan(SSAO.fov * 0.5 * 3.14159265 / 180.0), tx = ty * 16.f / 9.f;
    float cbv[8] = {SSAO.nr, SSAO.fr, SSAO.rad, SSAO.str, tx, ty, 1.f / z.w, 1.f / z.h};
    ctx->ClearState();
    ctx->UpdateSubresource(SSAO.cb, 0, NULL, cbv, 0, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader(g_ssao_vs, NULL, 0); ctx->PSSetConstantBuffers(0, 1, &SSAO.cb); ctx->PSSetSamplers(0, 1, &SSAO.pt);
    D3D11_VIEWPORT vp = {0, 0, (float)s.w, (float)s.h, 0, 1}; ctx->RSSetViewports(1, &vp);
    ctx->OMSetRenderTargets(1, &SSAO.rtv, NULL); ctx->PSSetShader(SSAO.ao, NULL, 0); ctx->PSSetShaderResources(0, 1, &z.zsrv); ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none[2] = {}; ctx->PSSetShaderResources(0, 2, none);
    float bf[4] = {1, 1, 1, 1};
    ctx->OMSetRenderTargets(1, &s.rtv, NULL); ctx->OMSetBlendState(SSAO.bs, bf, 0xFFFFFFFF); ctx->PSSetShader(SSAO.app, NULL, 0);
    ID3D11ShaderResourceView* v[2] = {z.zsrv, SSAO.srv}; ctx->PSSetShaderResources(0, 2, v); ctx->Draw(3, 0);
    ctx->PSSetShaderResources(0, 2, none); ctx->ClearState();
}
