// Screen-space ray-traced ambient light and glossy reflections (--rtgi[=strength], ini rtgi=1). Just before the game composites its 3D scene into the display picture,
// 8 rays per half-resolution pixel are marched through the scene's depth buffer: rays that hit something nearby darken the pixel (contact shadows under
// cars, kerbs, barriers) and pick up the colour of what they hit (one light bounce). Uses the game's real camera (find_camera), so distances are metres.
// It only knows what is on screen: this is not path tracing of the full world. The HUD is drawn later and the mirror is masked out. Included by gpu.cpp.
static struct { bool tried, ok; float str; uint64_t frame; ID3D11VertexShader* vs; ID3D11PixelShader *geo, *nrm, *ao, *aob, *ref, *refb, *app; ID3D11BlendState* bs; ID3D11SamplerState *pt, *ln; ID3D11Buffer* cb;
    ID3D11Texture2D* t[6]; ID3D11RenderTargetView* rtv[6]; ID3D11ShaderResourceView* srv[6]; uint32_t w, h; ID3D11Query *qd, *q[10]; } RT;
static float g_mirror[4];   // viewport of the last non-main camera drawn into the scene, in 0..1 of the scene (rear-view mirror)
static const char* RT_SRC = R"HLSL(
cbuffer C : register(b0) { float4 cam; float4 zp; float4 mir; float4 pad; };   // cam = tanx, tany, zoff + zscl * A, zscl * B ; zp = 1/w, 1/h of the trace targets, strength, blur step ; mir = mirror rect
Texture2D<float> Z : register(t0); Texture2D<float4> S : register(t1); Texture2D<float4> G : register(t2); Texture2D<float4> A : register(t3); Texture2D<float4> F : register(t4);
SamplerState pt : register(s0); SamplerState ln : register(s1);
float zv(float2 uv) { return cam.w / min(Z.SampleLevel(pt, uv, 0) - cam.z, -1e-7); }
float zg(float2 uv) { return G.SampleLevel(pt, uv, 0).w; }
float3 at(float2 uv, float z) { return float3((uv.x * 2 - 1) * cam.x * z, (1 - uv.y * 2) * cam.y * z, z); }
float2 proj(float3 q) { return float2(q.x / (cam.x * q.z) * 0.5 + 0.5, 0.5 - q.y / (cam.y * q.z) * 0.5); }
float lum(float3 c) { return dot(c, float3(0.3, 0.6, 0.1)); }
bool inmir(float2 uv) { return uv.x > mir.x && uv.y > mir.y && uv.x < mir.z && uv.y < mir.w; }
// closer than 0.6 m is the player's own cockpit / bonnet; beyond 250 m is scenery backdrop and sky: both stay untouched
bool skip(float z, float2 uv) { return z > 250 || z < 0.6 || inmir(uv); }
static const float BAYER[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };   // fixed 4x4 pattern: no temporal noise, removed by the blur
float bay(float2 sp) { uint2 p = uint2(sp) & 3; return (BAYER[p.y * 4 + p.x] + 0.5) / 16; }
float4 vs(uint id : SV_VertexID, out float2 uv : TEXCOORD0) : SV_Position { float2 t = float2((id << 1) & 2, id & 2); uv = t; return float4(t * float2(2, -2) + float2(-1, 1), 0, 1); }
// view-space normal from depth + linear depth
float4 ps_geo(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
  float z = zv(uv); float3 P = at(uv, z); float2 dx = float2(zp.x * 1.5, 0), dy = float2(0, zp.y * 1.5);
  float3 a = at(uv + dx, zv(uv + dx)) - P, b = P - at(uv - dx, zv(uv - dx)); if (abs(a.z) > abs(b.z)) a = b;
  float3 c = at(uv + dy, zv(uv + dy)) - P, d = P - at(uv - dy, zv(uv - dy)); if (abs(c.z) > abs(d.z)) c = d;
  float3 N = normalize(cross(a, c)); if (dot(N, P) > 0) N = -N;
  return float4(N, z); }
// edge-aware normal smoothing, so that reflections do not show the model's facets
float4 ps_nrm(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
  float4 c = G.SampleLevel(pt, uv, 0); float3 n = c.xyz;
  [unroll] for (int y = -2; y <= 2; y++) [unroll] for (int x = -2; x <= 2; x++) { float4 q = G.SampleLevel(pt, uv + float2(x, y) * zp.xy * zp.w, 0);
    float k = saturate(1 - abs(q.w - c.w) / (0.02 * c.w + 0.02)) * pow(saturate(dot(q.xyz, c.xyz)), 8); n += q.xyz * k; }
  return float4(normalize(n), c.w); }
// ambient light: rgb = bounced light to add, a = how much of the sky the point sees
float4 ps_ao(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
  float4 g = G.SampleLevel(pt, uv, 0); if (skip(g.w, uv)) return float4(0, 0, 0, 1);
  float3 P = at(uv, g.w), N = g.xyz;
  float3 T = normalize(abs(N.y) < 0.9 ? cross(N, float3(0, 1, 0)) : cross(N, float3(1, 0, 0))), B = cross(N, T);
  float n0 = bay(sp.xy), n1 = bay(sp.yx + float2(1, 2)), occ = 0; float3 gi = 0; float R = clamp(P.z * 0.45, 2.0, 9.0); P += N * (0.004 * P.z + 0.01);
  [loop] for (int r = 0; r < 8; r++) { float u = (r + n0) / 8, ph = 6.2831853 * frac(r * 0.61803399 + n1), sr = sqrt(u); float3 D = T * (cos(ph) * sr) + B * (sin(ph) * sr) + N * sqrt(1 - u);
    float len = (r & 1) ? min(R, 1.8) : R;   // half the rays are short: dense contact shade under cars and in corners; half are wide
    [loop] for (int s = 0; s < 8; s++) { float t = len * pow((s + 0.25 + 0.75 * n1) / 8, 1.7); float3 q = P + D * t; if (q.z < 0.1) break;
      float2 h = proj(q); if (any(h < 0) || any(h > 1) || inmir(h)) break;
      float dz = q.z - zg(h); float th = 0.35 + t * 0.7; if (dz > 0.006 * q.z && dz < th + 2.0) { float k = saturate(1.15 - 0.8 * t / len) * saturate(1 - (dz - th) / 2.0); occ += k; gi += S.SampleLevel(ln, h, 0).rgb * k; break; } } }
  float fade = saturate((250 - P.z) / 120); float3 own = S.SampleLevel(ln, uv, 0).rgb;
  gi /= 8; gi = lerp(lum(gi).xxx, gi, 0.2);   // mostly brightness, see dxr.hlsl
  
  return float4(gi * (own * 1.6 + 0.01) * fade, 1 - occ / 8 * fade); }
// reflection: rgb = reflected colour * weight, a = weight (0 where the ray finds nothing)
float4 ps_ref(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
  float4 g = G.SampleLevel(pt, uv, 0); if (skip(g.w, uv) || g.w > 120) return 0;
  float3 P = at(uv, g.w), N = g.xyz, V = normalize(P), R = reflect(V, N);
  float flatk = smoothstep(0.8, 0.97, N.y);   // road / ground versus paint, glass, walls
  float cosv = saturate(dot(-V, N)), fr = pow(1 - cosv, 4);
  float w = lerp((0.14 + 0.22 * fr) * saturate(1 + N.y * 3), 0, flatk);   // no mirror image on the ground: dry asphalt is rough
  w *= max(flatk, saturate(1 + R.y * 6));   // walls mirroring the ground below them only smear the road texture over themselves
  if (w < 0.035) return 0;   // barely visible: no ray (most of the near road)
  float len = 40; if (R.z < 0) len = min(len, (P.z - 0.3) / -R.z);
  float3 O = P + N * (0.008 * P.z + 0.04), E = O + R * len; float2 a = proj(O), b = proj(E);
  float2 ext = b - a; float2 lim = (ext > 0 ? 1 - a : a) / max(abs(ext), 1e-5); float tmax = saturate(min(lim.x, lim.y) * 1.02);
  float iz0 = 1 / O.z, iz1 = 1 / E.z, j = bay(sp.xy), prev = 0, hitk = 0; float2 h = a; bool hit = false, sky = false; float zprev = O.z;
  [loop] for (int s = 0; s < 28; s++) { float f = tmax * pow((s + j) / 28, 1.5); h = a + ext * f; if (any(h < 0) || any(h > 1) || inmir(h)) break;
    float rz = 1 / lerp(iz0, iz1, f), sz = zg(h), dz = rz - sz; sky = sz > 250;
    if (dz > 0.008 * rz + 0.03 && dz < abs(rz - zprev) * 1.5 + 0.4 && dot(G.SampleLevel(pt, h, 0).xyz, R) < -0.1) { float lo = prev, hi = f;
      [unroll] for (int k = 0; k < 4; k++) { float m = (lo + hi) * 0.5; if (1 / lerp(iz0, iz1, m) > zg(a + ext * m)) hi = m; else lo = m; }
      h = a + ext * hi; hit = true; hitk = 1 - smoothstep(0.6, 1.0, hi / max(tmax, 1e-3)); break; }
    prev = f; zprev = rz; }
  if (!hit) { h = clamp(h, 0.002, 0.998); if (sky && R.y > 0.15) hitk = 0.5 * saturate((R.y - 0.15) * 4); else return 0; }   // ray ends in the sky: a fainter sky reflection
  float2 e = saturate(min(h, 1 - h) / 0.08); float conf = e.x * e.y * hitk * saturate((R.z + 0.6) * 2) * saturate((120 - P.z) / 60);
  w *= conf; return float4(min(S.SampleLevel(ln, h, 0).rgb, 1.5) * w, w); }
// edge-aware a-trous blurs
float4 blurf(Texture2D<float4> T, float2 uv, int r) {
  float4 c = G.SampleLevel(pt, uv, 0); float2 gr = float2(ddx(c.w), ddy(c.w)); gr = abs(gr) > 0.03 * c.w ? 0 : gr; float w = 0; float4 s = 0;
  [loop] for (int y = -r; y <= r; y++) [loop] for (int x = -r; x <= r; x++) { float2 o = float2(x, y) * zp.w; float2 q = uv + o * zp.xy; float4 m = G.SampleLevel(pt, q, 0);
    float k = exp(-abs(m.w - c.w - dot(gr, o)) / (0.006 * c.w + 0.01)) * pow(saturate(dot(m.xyz, c.xyz)), 4) * exp(-(x * x + y * y) / 6.0) + 1e-5; s += T.SampleLevel(pt, q, 0) * k; w += k; }
  return s / w; }
float4 ps_aob(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target { return blurf(A, uv, 2); }
float4 ps_refb(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target { return blurf(F, uv, 2); }
// composite (dual source blending): picture = add + picture * mul
struct O { float4 add : SV_Target0; float4 mul : SV_Target1; };
O ps_app(float4 sp : SV_Position, float2 uv : TEXCOORD0) {
  O o; o.add = 0; o.mul = 1; float zc = zv(uv); if (skip(zc, uv)) return o;
  float4 s = 0, f4 = 0; float4 gz = G.GatherAlpha(pt, uv);
  if (all(abs(gz - zc) < 0.02 * zc)) { s = A.SampleLevel(ln, uv, 0); }   // smooth depth: one bilinear tap
  else { float w = 0; float2 p = uv / zp.xy - 0.5, f = frac(p); p = floor(p) + 0.5;   // edge: take the neighbours at this pixel's depth
    [unroll] for (int i = 0; i < 4; i++) { float2 of = float2(i & 1, i >> 1), q = (p + of) * zp.xy; float b = abs(1 - of.x - f.x) * abs(1 - of.y - f.y) + 0.01; float k = b / (1e-3 + abs(zg(q) - zc) / zc);
      s += A.SampleLevel(pt, q, 0) * k; w += k; }
    s /= w; }
  f4 = F.SampleLevel(ln, uv, 0);
  f4 = saturate(f4 * zp.z);
  float m = max(pow(saturate(s.a), 2.2 * zp.z), 0.35);   // floor: shade never crushes to black
  o.add = float4(f4.rgb + s.rgb * zp.z, 0); o.mul = float4((m * (1 - f4.a)).xxx, 1); return o; }
)HLSL";
static bool g_rtview = getenv("GT5P_RTVIEW") != NULL;   // debug: show the light factor itself (mid grey = unchanged)
static void rt_parse() {
    static bool parsed; if (!parsed) { parsed = true; const char* c = strstr(opts(), "--rtgi"); RT.str = !c ? 0.f : c[6] == '=' ? (float)atof(c + 7) : 1.f; if (RT.str < 0 || RT.str > 3) RT.str = 1.f; }
}
static bool rt_init() {
    rt_parse(); if (RT.str <= 0) return false;
    if (RT.tried) return RT.ok; RT.tried = true;
    auto mk = [&](const char* ep, const char* tgt, void** out) -> bool { ID3DBlob *b = NULL, *e = NULL;
        if (FAILED(D3DCompile(RT_SRC, strlen(RT_SRC), "rtgi", NULL, NULL, ep, tgt, 0, 0, &b, &e))) { if (e) logf_("[RTGI] %s: %s\n", ep, (char*)e->GetBufferPointer()); return false; }
        HRESULT hr = tgt[0] == 'v' ? dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, (ID3D11VertexShader**)out) : dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, (ID3D11PixelShader**)out);
        b->Release(); return SUCCEEDED(hr); };
    if (!mk("vs", "vs_5_0", (void**)&RT.vs) || !mk("ps_geo", "ps_5_0", (void**)&RT.geo) || !mk("ps_nrm", "ps_5_0", (void**)&RT.nrm) || !mk("ps_ao", "ps_5_0", (void**)&RT.ao) || !mk("ps_aob", "ps_5_0", (void**)&RT.aob)
        || !mk("ps_ref", "ps_5_0", (void**)&RT.ref) || !mk("ps_refb", "ps_5_0", (void**)&RT.refb) || !mk("ps_app", "ps_5_0", (void**)&RT.app)) return false;
    D3D11_BLEND_DESC bd; memset(&bd, 0, sizeof bd); auto& b = bd.RenderTarget[0]; b.BlendEnable = TRUE; b.SrcBlend = D3D11_BLEND_ONE; b.DestBlend = D3D11_BLEND_SRC1_COLOR; b.BlendOp = D3D11_BLEND_OP_ADD;
    b.SrcBlendAlpha = D3D11_BLEND_ZERO; b.DestBlendAlpha = D3D11_BLEND_ONE; b.BlendOpAlpha = D3D11_BLEND_OP_ADD; b.RenderTargetWriteMask = 7; dev->CreateBlendState(&bd, &RT.bs);
    D3D11_SAMPLER_DESC sd; memset(&sd, 0, sizeof sd); sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; dev->CreateSamplerState(&sd, &RT.pt);
    sd.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT; dev->CreateSamplerState(&sd, &RT.ln);
    D3D11_BUFFER_DESC cd; memset(&cd, 0, sizeof cd); cd.ByteWidth = 64; cd.Usage = D3D11_USAGE_DEFAULT; cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&cd, NULL, &RT.cb);
    if (getenv("GT5P_RTTIME")) { D3D11_QUERY_DESC q = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0}; dev->CreateQuery(&q, &RT.qd); q.Query = D3D11_QUERY_TIMESTAMP; for (int i = 0; i < 10; i++) dev->CreateQuery(&q, &RT.q[i]); }
    logf_("[RTGI] on: strength %.2f\n", RT.str); return RT.ok = true;
}
// scene: the colour target the 3D scene was drawn into, about to be sampled by the game's composite draw
static bool dxr_apply(Surf& scene);
static void rt_apply(Surf& scene) {
    if (dxr_apply(scene)) return;   // hardware ray tracing (dxr.inc)
    if (RT.frame == g_frame || !rt_init() || !g_scene_ds || g_scene_ds_frame != g_frame || g_cam.frame != g_frame || !g_scene_ds->used || !g_scene_ds->zsrv || g_scene_ds->w != scene.w || g_scene_ds->h != scene.h) return;
    RT.frame = g_frame; Surf& z = *g_scene_ds; uint32_t w = (rnd(scene.w / surf_hs(scene)) + 1) / 2, h = (scene.h + 1) / 2;
    while (h > 1200) h = (h + 1) / 2;   // supersampled scene: trace at about half the output resolution, not half the scene's
    if (RT.w != w || RT.h != h || !RT.t[0]) {
        for (int i = 0; i < 6; i++) { if (RT.rtv[i]) RT.rtv[i]->Release(); if (RT.srv[i]) RT.srv[i]->Release(); if (RT.t[i]) RT.t[i]->Release(); RT.rtv[i] = NULL; RT.srv[i] = NULL; RT.t[i] = NULL;
            D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; if (i >= 4) { d.Width = (w + 1) / 2; d.Height = (h * 2 + 2) / 3; }
            d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(dev->CreateTexture2D(&d, NULL, &RT.t[i]))) { RT.t[0] = NULL; RT.ok = false; return; }
            dev->CreateRenderTargetView(RT.t[i], NULL, &RT.rtv[i]); dev->CreateShaderResourceView(RT.t[i], NULL, &RT.srv[i]); }
        RT.w = w; RT.h = h;
    }
    ID3D11ShaderResourceView* const zs = gz_view(z); ctx->ClearState(); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader(RT.vs, NULL, 0); ctx->PSSetConstantBuffers(0, 1, &RT.cb);
    ID3D11SamplerState* sm[2] = {RT.pt, RT.ln}; ctx->PSSetSamplers(0, 2, sm);
    // targets: 0 raw normals+depth, 1 smoothed, 2 ambient, 3 ambient blurred, 4 reflection, 5 reflection blurred
    ID3D11ShaderResourceView* in[5] = {zs, scene.srv, NULL, NULL, NULL};
    int nq = 0; bool timing = false;
    uint32_t rw = (w + 1) / 2, rh = (h * 2 + 2) / 3;
    auto pass = [&](ID3D11RenderTargetView* out, uint32_t ow, uint32_t oh, ID3D11PixelShader* ps, float step) {
        float c[16] = {g_cam.tx, g_cam.ty, g_cam.zo + g_cam.zs * g_cam.A, g_cam.zs * g_cam.B, 1.f / w, 1.f / h, RT.str, step, g_mirror[0], g_mirror[1], g_mirror[2], g_mirror[3]};
        ctx->UpdateSubresource(RT.cb, 0, NULL, c, 0, 0); ID3D11ShaderResourceView* n[5] = {}; ctx->PSSetShaderResources(0, 5, n);
        ctx->OMSetRenderTargets(1, &out, NULL); D3D11_VIEWPORT v = {0, 0, (float)ow, (float)oh, 0, 1}; ctx->RSSetViewports(1, &v);
        ctx->PSSetShaderResources(0, 5, in); ctx->PSSetShader(ps, NULL, 0); ctx->Draw(3, 0); if (timing && nq < 10) ctx->End(RT.q[nq++]); };
    for (int it = 0, nit = RT.qd ? 4 : 1; it < nit; it++) {   // GT5P_RTTIME: the last of 4 runs is timed (warm shaders; the picture gets shaded 4 times)
    if (RT.qd && it == nit - 1) { ctx->Begin(RT.qd); ctx->End(RT.q[nq++]); timing = true; }
    ID3D11ShaderResourceView* no[5] = {}; ctx->PSSetShaderResources(0, 5, no); ctx->OMSetBlendState(NULL, NULL, 0xFFFFFFFF); in[1] = scene.srv; in[2] = in[3] = in[4] = NULL;
    pass(RT.rtv[0], w, h, RT.geo, 0);
    in[2] = RT.srv[0]; pass(RT.rtv[1], w, h, RT.nrm, 2);
    in[2] = RT.srv[1]; pass(RT.rtv[2], w, h, RT.ao, 0); pass(RT.rtv[4], rw, rh, RT.ref, 0);
    in[3] = RT.srv[2]; pass(RT.rtv[3], w, h, RT.aob, 1); in[3] = RT.srv[3]; pass(RT.rtv[2], w, h, RT.aob, 2);
    in[3] = NULL; in[4] = RT.srv[4]; pass(RT.rtv[5], rw, rh, RT.refb, 1);
    in[1] = NULL; in[3] = RT.srv[2]; in[4] = RT.srv[5];
    float bf[4] = {1, 1, 1, 1};
    ctx->OMSetBlendState(RT.bs, bf, 0xFFFFFFFF);
    if (g_rtview) { float grey[4] = {0.2f, 0.2f, 0.2f, 1}; ctx->ClearRenderTargetView(scene.rtv, grey); }
    pass(scene.rtv, scene.w, scene.h, RT.app, 0);
    }
    if (RT.qd) { ctx->End(RT.qd); D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj; UINT64 t[10] = {}; while (ctx->GetData(RT.qd, &dj, sizeof dj, 0) == S_FALSE) {} for (int i = 0; i < nq; i++) ctx->GetData(RT.q[i], &t[i], sizeof t[i], 0);
        double k = 1000.0 / dj.Frequency; static const char* const nm[] = {"geo", "normals", "ambient", "reflect", "blur1", "blur2", "rblur", "composite"};
        logf_("[RTGI] %.2f ms (scene %ux%u, trace %ux%u)\n", (t[nq - 1] - t[0]) * k, scene.w, scene.h, w, h); for (int i = 1; i < nq && i <= 8; i++) logf_("[RTGI]   %s %.2f\n", nm[i - 1], (t[i] - t[i - 1]) * k); }
    ctx->ClearState();
}
