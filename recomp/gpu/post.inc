// Finishing of the DLSS picture, before the game puts its instruments on top. Included by gpu.cpp before dl_picture is used (from dlss.inc).
//   --sharpen=0..1 (ini sharpen): contrast-adaptive sharpening (the RCAS step of AMD's FidelityFX Super Resolution 1, MIT): never beyond the brightest and darkest neighbour, so no halos.
//   --dof=0..2 (ini dof): background blur of a long lens. Only the TV cameras of replays and race intros have one (15-32 degrees); while driving the angle is wide and nothing happens.
static struct { float sharp = -1, dof = -1; bool tried, ok; ID3D11PixelShader* ps; ID3D11Buffer* cb; ID3D11SamplerState* smp; ID3D11Texture2D* t; ID3D11ShaderResourceView* srv; ID3D11RenderTargetView* rtv; uint32_t w, h; uint64_t frame, seen; float focus, want; } PO;
static float opt_real(const char* key, float def, float one, float top) { const char* c = strstr(opts(), key); size_t n = strlen(key); if (!c) return def; float v = c[n] == '=' ? (float)atof(c + n + 1) : one; return v >= 0 && v <= top ? v : one; }
static float sharp_str() { if (PO.sharp < 0) PO.sharp = opt_real("--sharpen", 0, 0.6f, 1); return PO.sharp; }
static float dof_str() { if (PO.dof < 0) PO.dof = opt_real("--dof", 0, 1, 2); return PO.dof; }
static const char* PO_SRC = R"HLSL(
cbuffer C : register(b0) { float4 z; float4 s; float4 f; };   // z.xy: metres = z.y / (depth - z.x), zw = size of the depth picture ; s = size of the picture, sharpening, - ; f = focus in metres, blur in pixels at infinity, most pixels
Texture2D<float4> S : register(t0); Texture2D<float> Z : register(t1); SamplerState ln : register(s0);
float dist(float2 uv) { float d = Z.Load(int3(clamp(int2(uv * z.zw), 0, int2(z.zw) - 1), 0)) - z.x, w = z.y / (abs(d) < 1e-9 ? 1e-9 : d); return w <= 0 || w > 1e5 ? 1e5 : w; }
float coc(float w) { float c = f.y * abs(1 - f.x / w); return clamp(c - 0.6, 0, f.z); }   // a little depth of field stays perfectly sharp
float3 sharpen(int2 p, float3 e) { int2 m = int2(s.xy) - 1; float3 b = S.Load(int3(clamp(p + int2(0, -1), 0, m), 0)).rgb, d = S.Load(int3(clamp(p + int2(-1, 0), 0, m), 0)).rgb, g = S.Load(int3(clamp(p + int2(1, 0), 0, m), 0)).rgb, h = S.Load(int3(clamp(p + int2(0, 1), 0, m), 0)).rgb;
  float3 lo = min(min(b, d), min(g, h)), hi = max(max(b, d), max(g, h)), a = min(lo, e) / max(4 * hi, 1e-4), c = (1 - max(hi, e)) / min(4 * lo - 4, -1e-4), l = max(-a, c); float k = max(-0.1875, min(max(l.r, max(l.g, l.b)), 0)) * s.z;
  float3 L = float3(0.5, 1, 0.5); float bl = dot(b, L), dl = dot(d, L), el = dot(e, L), gl = dot(g, L), hl = dot(h, L), n = 0.25 * (bl + dl + gl + hl) - el, r = max(max(max(bl, dl), max(gl, hl)), el) - min(min(min(bl, dl), min(gl, hl)), el); k *= 1 - 0.5 * saturate(abs(n) / max(r, 1e-4));   // single grains are not made stronger
  return saturate((k * (b + d + g + h) + e) / (4 * k + 1)); }
float4 ps(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target { int2 p = int2(sp.xy); float3 e = S.Load(int3(p, 0)).rgb, o = s.z > 0 ? sharpen(p, e) : e;
  [branch] if (f.y > 0) { float w0 = dist(uv), c0 = coc(w0), a = 1, big = c0, rot = 6.2831853 * frac(52.9829189 * frac(dot(sp.xy, float2(0.06711056, 0.00583715)))); float3 q = e; float near = 0;
    [loop] for (int k = 0; k < 40; k++) { float r = sqrt((k + 0.5) / 40) * f.z, t = k * 2.3999632 + rot; float2 u = uv + r * float2(cos(t), sin(t)) / s.xy; if (any(u != saturate(u))) continue; float w = dist(u), c = coc(w);
      if (w > w0 * 0.98) c = min(c, c0);   // what lies behind does not spread over a sharp thing in front of it
      float g = saturate(c - r + 1); q += S.SampleLevel(ln, u, 0).rgb * g; a += g; if (w <= w0 * 0.98) near = max(near, saturate(c - r)); }
    o = lerp(o, q / a, max(saturate(c0 - 0.2), near * 0.8)); }
  return float4(o, 1); }
)HLSL";
static ID3D11PixelShader* po_compile(const char* t, size_t n, std::string* err) { ID3DBlob *b = NULL, *e = NULL; ID3D11PixelShader* p = NULL; if (FAILED(D3DCompile(t, n, "post", NULL, NULL, "ps", "ps_5_0", 0, 0, &b, &e))) { if (e) { logf_("[POST] %s\n", (char*)e->GetBufferPointer()); if (err) *err += (char*)e->GetBufferPointer(); } return NULL; } dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &p); b->Release(); return p; }
// Focus = the car the camera follows: of all objects that move differently from the landscape the one nearest to the middle of the picture. While nothing moves (grid) or no car is there the focus stays.
static double po_focus() {
    double best = 1e9, w = 0; for (int i = 1; i <= DL.n[DL.cur]; i++) { const DObj& o = DL.obj[DL.cur][i]; if (o.mir || o.link < 0 || o.draws < 4 || !(o.m[11] > 1.5f && o.m[11] < 400)) continue; double R[12]; for (int k = 0; k < 12; k++) R[k] = DL_cb[2 + i * 3 + k / 4][k & 3]; if (dl_diff(R, DL.cam[0]) < 1.5e-3) continue;
        double u = o.m[3] / o.m[11] - 0.5, v = o.m[7] / o.m[11] - 0.5, s = sqrt(u * u * 3.2 + v * v) + 0.02 * log(o.m[11]); if (fabs(u) < 0.6 && fabs(v) < 0.6 && s < best) { best = s; w = o.m[11]; } }
    return w;
}
static ID3D11ShaderResourceView* po_run(ID3D11ShaderResourceView* src, ID3D11ShaderResourceView* z, const float* zk, uint32_t zw, uint32_t zh, uint32_t w, uint32_t h, bool cut) {
    if (PO.frame == g_frame) return PO.srv; float px = 0; const float top = h / 90.f;
    if (dof_str() > 0 && z && g_cam.ty > 0) { const float lens = (0.32f - g_cam.ty) / 0.05f;   // tan(fov / 2): 0.32 = 35.5 degrees
        if (lens > 0) { double q = po_focus(); if (q > 0) PO.want = (float)q; const bool fresh = cut || g_frame - PO.seen > 3; PO.seen = g_frame; if (fresh && q <= 0) PO.want = 0; PO.focus = fresh || PO.focus <= 0 ? PO.want : PO.focus * powf(PO.want / PO.focus, 0.15f);
            if (PO.focus > 0) px = 0.05f * dof_str() * (lens < 1 ? lens : 1) * h / (PO.focus * 2 * g_cam.ty) * 0.5f; } }
    if (sharp_str() <= 0 && px < 0.7f) return NULL;
    if (!PO.tried) { PO.tried = true; PO.ps = po_compile(PO_SRC, strlen(PO_SRC), NULL); D3D11_BUFFER_DESC b; memset(&b, 0, sizeof b); b.ByteWidth = 48; b.BindFlags = D3D11_BIND_CONSTANT_BUFFER; D3D11_SAMPLER_DESC q; memset(&q, 0, sizeof q); q.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; q.AddressU = q.AddressV = q.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; PO.ok = PO.ps && SUCCEEDED(dev->CreateBuffer(&b, NULL, &PO.cb)) && SUCCEEDED(dev->CreateSamplerState(&q, &PO.smp)); logf_("[POST] sharpen %.2f, background blur %.2f\n", PO.sharp, PO.dof); } if (!PO.ok) return NULL;
    if (!PO.t || PO.w != w || PO.h != h) { if (PO.rtv) PO.rtv->Release(); if (PO.srv) PO.srv->Release(); if (PO.t) PO.t->Release(); PO.t = NULL; PO.srv = NULL; PO.rtv = NULL; D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.SampleDesc.Count = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &PO.t)) || FAILED(dev->CreateShaderResourceView(PO.t, NULL, &PO.srv)) || FAILED(dev->CreateRenderTargetView(PO.t, NULL, &PO.rtv))) { PO.ok = false; return NULL; } PO.w = w; PO.h = h; }
    float c[12] = {zk[0], zk[1], (float)zw, (float)zh, (float)w, (float)h, sharp_str(), 0, PO.focus > 0 ? PO.focus : 1, px < 0.7f ? 0 : px, px < top ? px + 1 : top, 0}; if (px >= 0.7f) c[10] = top;
    ctx->ClearState(); ctx->UpdateSubresource(PO.cb, 0, NULL, c, 0, 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader(DL.vs, NULL, 0); ctx->PSSetConstantBuffers(0, 1, &PO.cb); ctx->PSSetSamplers(0, 1, &PO.smp);
    ID3D11ShaderResourceView* in[2] = {src, z}; ctx->PSSetShaderResources(0, 2, in); D3D11_VIEWPORT v = {0, 0, (float)w, (float)h, 0, 1}; ctx->RSSetViewports(1, &v); ctx->OMSetRenderTargets(1, &PO.rtv, NULL); ctx->PSSetShader(PO.ps, NULL, 0); ctx->Draw(3, 0); ctx->ClearState(); PO.frame = g_frame; return PO.srv;
}
