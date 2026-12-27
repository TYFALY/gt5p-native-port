// Hardware ray tracing for --rtgi (experimental, only with --dxr=1; otherwise the screen-space version in rtgi.inc is used). Included by gpu.cpp.
// While the game draws its 3D scene, every solid draw also streams its transformed triangles into one buffer (stream output: clip x, y, w, which is view space up
// to the two field-of-view factors). When the game copies the finished scene into its picture, a D3D12 device on the same graphics card builds an acceleration
// structure over these triangles and runs the compute passes of dxr.hlsl: visible surface, ambient light + one bounce, reflections, blur. The scene, the results
// and the triangles are shared between both devices, a shared fence orders the work. The result is blended onto the scene before the game adds its glow and HUD.
// Triangles exist only for what the game draws for this camera: something behind the player is not reflected.
#ifndef WIDL_EXPLICIT_AGGREGATE_RETURNS
#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#endif
#include <d3d12.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include "dxr_shaders.h"
enum { X_CIN, X_ZIN, X_GOUT, X_AO, X_REF, X_G0, X_G1, X_MAT, X_HR, X_A1, X_R1, X_NTEX };   // the first five are shared with D3D11
enum { X_MAXV = 6000000, X_MAXD = 8192, X_RING = 3 };
struct XDraw { uint32_t tri, flags; };
struct XCB { float tan[2], dim[2], inv[2], str; uint32_t ndraw; float up[3]; uint32_t nrays; float mir[4]; float gnd[4]; float rep[4]; uint32_t nref; float skyw, sunk, x1; };
    // gnd: ground reflection straight on, at a glancing angle, its roughness; reflection of paint straight on.  rep: share of the game's own colour that a reflection replaces on paint, on ground; gain of the bounced light; -
    // skyw: how much of the sky the ground mirrors; sunk: how much less shade on bright (sunlit) pixels
static struct {
    int qual = -1; bool tried, ok; uint64_t frame; bool bound; uint32_t nv, nd; float up[3]; XDraw d[X_MAXD]; Surf *rt, *ds; bool dead, menu; float mir[4];
    ID3D11Device5* d5; ID3D11DeviceContext4* c4; ID3D11Fence* f11; ID3D11GeometryShader* so; ID3D11Buffer* vb;
    ID3D11PixelShader *pin, *app; ID3D11Texture2D* t11[5]; ID3D11ShaderResourceView* s11[5]; ID3D11RenderTargetView* r11[5];
    ID3D12Device5* dev; ID3D12CommandQueue* q; ID3D12Fence* f; uint64_t fv; ID3D12CommandAllocator* al[X_RING]; uint64_t alv[X_RING]; ID3D12GraphicsCommandList4* cl; HANDLE ev;
    ID3D12Resource *v12, *t[X_NTEX], *up_buf, *stats, *zero, *blas, *tlas, *scr, *rb; uint8_t* upp; uint64_t as_sz, scr_sz, freq; ID3D12DescriptorHeap* heap; uint32_t inc; ID3D12RootSignature* rs; ID3D12PipelineState* pso[8];
    ID3D12QueryHeap* qh; uint32_t w, h; int idx; bool timing; float ms, blasms, shade = 1.6f, upn[3]; ID3D11Buffer* cb;
} X;
static const char* X_SRC = R"HLSL(
Texture2D<float> Z : register(t0); Texture2D<float4> S : register(t1); SamplerState pt : register(s0); SamplerState ln : register(s1);
cbuffer C : register(b0) { float4 cam; float4 zp; float4 mir; float4 pad; };   // pad: exponent of the shade, which way is up
struct O { float4 c : SV_Target0; float z : SV_Target1; };
O pin(float4 sp : SV_Position, float2 uv : TEXCOORD0) { O o; o.c = S.SampleLevel(ln, uv, 0); o.z = min(cam.w / min(Z.SampleLevel(pt, uv, 0) - cam.z, -1e-7), 60000); return o; }
// blend onto the scene (dual source): picture = add + picture * mul. Half-size results are taken from the neighbours that lie on this pixel's surface.
Texture2D<float4> G : register(t2); Texture2D<float4> A : register(t3); Texture2D<float4> F : register(t4);
struct B { float4 add : SV_Target0; float4 mul : SV_Target1; };
B app(float4 sp : SV_Position, float2 uv : TEXCOORD0) { B o; o.add = 0; o.mul = 1; float z = cam.w / min(Z.SampleLevel(pt, uv, 0) - cam.z, -1e-7);
  if (z > 250 || z < 0.25 || (uv.x > mir.x && uv.y > mir.y && uv.x < mir.z && uv.y < mir.w)) return o;
  float2 p = uv / zp.xy - 0.5, f = frac(p); p = floor(p) + 0.5; float4 a = 0, r = 0, n = 0; float w = 0;
  [unroll] for (int i = 0; i < 4; i++) { float2 of = float2(i & 1, i >> 1), q = (p + of) * zp.xy; float4 g = G.SampleLevel(pt, q, 0); float k = (abs(1 - of.x - f.x) * abs(1 - of.y - f.y) + 0.01) / (0.01 + abs(g.w - z) / z);
    a += A.SampleLevel(pt, q, 0) * k; r += F.SampleLevel(pt, q, 0) * k; n += g * k; w += k; }
  a /= w; r /= w; n /= w; float m = max(pow(saturate(a.a), pad.x * zp.z), 0.2); r = saturate(r * zp.z);
  if (dot(n.xyz, pad.yzw) > 0.9 && r.a > 0.004) { float3 l = float3(0.3, 0.6, 0.1); float2 q = zp.xy * 5; float o = dot(S.SampleLevel(ln, uv, 0).rgb, l), v = 0;   // the stones of the road break the reflection up, or it lies on top like a film
    [unroll] for (int j = 0; j < 4; j++) v += dot(S.SampleLevel(ln, uv + float2(j & 1 ? q.x : -q.x, j & 2 ? q.y : -q.y), 0).rgb, l); float e = clamp((o * 4 + 0.02) / (v + 0.02), 0.5, 2); r = saturate(r * lerp(e, 1, smoothstep(0.25, 0.5, abs(log2(e)))) * saturate(0.35 + o * 4)); }   // not at the edges of painted lines and shadows; weaker where the game drew a shadow
  o.add = float4(r.rgb + a.rgb * zp.z, 0); o.mul = float4((m * (1 - r.a)).xxx, 1);
  if (zp.w > 0) { o.mul = 0; o.add = zp.w == 1 ? float4((m * 0.5).xxx, 0) : zp.w == 2 ? float4(r.rgb, 0) : zp.w == 3 ? float4(n.xyz * 0.5 + 0.5, 0) : float4(a.rgb * 4, 0); }
  return o; }
struct VO { float4 pos : SV_Position; float4 f1 : V0; float4 f2 : V1; float4 f3 : V2; float4 f4 : V3; float4 f5 : V4; float4 f6 : V5; float4 f7 : V6; float4 f8 : V7; float4 f9 : V8; float4 f10 : V9; float4 f11 : V10; float4 f12 : V11; float4 f13 : V12; };
VO so(float4 p : A0) { VO o; o.pos = p; o.f1 = o.f2 = o.f3 = o.f4 = o.f5 = o.f6 = o.f7 = o.f8 = o.f9 = o.f10 = o.f11 = o.f12 = o.f13 = p; return o; }
)HLSL";
static bool x_fail(const char* what, HRESULT hr) { logf_("[DXR] not available: %s (%08x); using the screen-space version\n", what, (unsigned)hr); X.ok = false; return false; }
// Wait until the card has passed fence value v. false = it has not (skip the picture and touch nothing). A wait that gave up after 2 s and went on anyway reset command memory the card
// was still reading: with a full video memory a picture can take that long, and the driver crashed (C0000005 in nvwgf2umx.dll).
static bool x_wait(uint64_t v) {
    static int race = -1; if (race < 0) race = getenv("GT5P_DXRRACE") != NULL; if (race) return true;   // development: brings the old crash back
    Timer tw(g_rowwait);   // counts for the speed guard
    for (int i = 0; X.f->GetCompletedValue() < v; i++) { if (i == 100 || FAILED(X.dev->GetDeviceRemovedReason())) { static int nl; if (nl++ < 20) logf_("[DXR] the card did not finish in 10 s\n"); return false; } X.f->SetEventOnCompletion(v, X.ev); WaitForSingleObject(X.ev, 100); }
    return true;
}
static ID3D12Resource* x_buf(uint64_t n, D3D12_HEAP_TYPE type, D3D12_RESOURCE_FLAGS fl, D3D12_RESOURCE_STATES st, D3D12_HEAP_FLAGS hf = D3D12_HEAP_FLAG_NONE) {
    D3D12_HEAP_PROPERTIES hp = {type}; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = n; d.Height = d.DepthOrArraySize = d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; d.Flags = fl;
    ID3D12Resource* r = NULL; X.dev->CreateCommittedResource(&hp, hf, &d, st, NULL, __uuidof(ID3D12Resource), (void**)&r); return r;
}
static bool x_init() {
    if (X.tried) return X.ok; X.tried = true; HRESULT hr;
    if (FAILED(hr = dev->QueryInterface(__uuidof(ID3D11Device5), (void**)&X.d5)) || FAILED(hr = ctx->QueryInterface(__uuidof(ID3D11DeviceContext4), (void**)&X.c4))) return x_fail("D3D11.4", hr);
    IDXGIDevice* gd = NULL; IDXGIAdapter* ad = NULL; dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&gd); if (!gd || FAILED(hr = gd->GetAdapter(&ad))) return x_fail("adapter", hr); gd->Release();
    HMODULE m = LoadLibraryA("d3d12.dll"); if (!m) return x_fail("d3d12.dll", 0);
    typedef HRESULT (WINAPI* Create)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**); typedef HRESULT (WINAPI* Dbg)(REFIID, void**);
    if (getenv("GT5P_DXRDEBUG")) { Dbg gdb = (Dbg)(void*)GetProcAddress(m, "D3D12GetDebugInterface"); ID3D12Debug* db = NULL; if (gdb && SUCCEEDED(gdb(__uuidof(ID3D12Debug), (void**)&db))) { db->EnableDebugLayer(); logf_("[DXR] debug layer on\n"); } else logf_("[DXR] no debug layer on this PC\n"); }
    Create cr = (Create)(void*)GetProcAddress(m, "D3D12CreateDevice"); if (!cr || FAILED(hr = cr(ad, D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device5), (void**)&X.dev))) return x_fail("D3D12 device", hr); ad->Release();
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {}; X.dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof o5); if (o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) return x_fail("no ray tracing hardware", o5.RaytracingTier);
    D3D12_FEATURE_DATA_SHADER_MODEL sm = {(D3D_SHADER_MODEL)0x66}; if (FAILED(X.dev->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof sm)) || sm.HighestShaderModel < 0x66) return x_fail("shader model", sm.HighestShaderModel);
    D3D12_COMMAND_QUEUE_DESC qd = {}; qd.Type = getenv("GT5P_DXRDIRECT") ? D3D12_COMMAND_LIST_TYPE_DIRECT : D3D12_COMMAND_LIST_TYPE_COMPUTE; qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
    if (FAILED(hr = X.dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&X.q))) return x_fail("queue", hr);
    for (int i = 0; i < X_RING; i++) if (FAILED(hr = X.dev->CreateCommandAllocator(qd.Type, __uuidof(ID3D12CommandAllocator), (void**)&X.al[i]))) return x_fail("allocator", hr);
    if (FAILED(hr = X.dev->CreateCommandList(0, qd.Type, X.al[0], NULL, __uuidof(ID3D12GraphicsCommandList4), (void**)&X.cl))) return x_fail("command list", hr); X.cl->Close();
    HANDLE h = NULL; if (FAILED(hr = X.dev->CreateFence(0, D3D12_FENCE_FLAG_SHARED, __uuidof(ID3D12Fence), (void**)&X.f)) || FAILED(hr = X.dev->CreateSharedHandle(X.f, NULL, GENERIC_ALL, NULL, &h)) || FAILED(hr = X.d5->OpenSharedFence(h, __uuidof(ID3D11Fence), (void**)&X.f11))) return x_fail("shared fence", hr);
    CloseHandle(h); X.ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    // the triangles: a D3D11 stream-output buffer that D3D12 reads in place (sharing works only in this direction and only with the old kind of handle)
    D3D11_BUFFER_DESC bd; memset(&bd, 0, sizeof bd); bd.ByteWidth = X_MAXV * 12; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_SHADER_RESOURCE; bd.MiscFlags = D3D11_RESOURCE_MISC_SHARED; IDXGIResource* gr = NULL;
    if (FAILED(hr = dev->CreateBuffer(&bd, NULL, &X.vb)) || FAILED(hr = X.vb->QueryInterface(__uuidof(IDXGIResource), (void**)&gr)) || FAILED(hr = gr->GetSharedHandle(&h)) || FAILED(hr = X.dev->OpenSharedHandle(h, __uuidof(ID3D12Resource), (void**)&X.v12))) return x_fail("shared buffer", hr); gr->Release();
    auto comp = [&](const char* ep, const char* tgt) { ID3DBlob *b = NULL, *e = NULL; if (FAILED(D3DCompile(X_SRC, strlen(X_SRC), "dxr", NULL, NULL, ep, tgt, 0, 0, &b, &e)) && e) logf_("[DXR] %s: %s\n", ep, (char*)e->GetBufferPointer()); return b; };
    ID3DBlob* b = comp("so", "vs_5_0"); if (!b) return x_fail("shader", 0);
    static const D3D11_SO_DECLARATION_ENTRY de[2] = {{0, "SV_Position", 0, 0, 2, 0}, {0, "SV_Position", 0, 3, 1, 0}}; UINT st = 12;
    if (FAILED(hr = dev->CreateGeometryShaderWithStreamOutput(b->GetBufferPointer(), b->GetBufferSize(), de, 2, &st, 1, 0, NULL, &X.so))) return x_fail("stream output", hr); b->Release();
    if (!(b = comp("pin", "ps_5_0"))) return x_fail("shader", 0); dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &X.pin); b->Release();
    if (!(b = comp("app", "ps_5_0"))) return x_fail("shader", 0); dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &X.app); b->Release();
    if (FAILED(hr = X.dev->CreateRootSignature(0, DXIL[0].p, DXIL[0].n, __uuidof(ID3D12RootSignature), (void**)&X.rs))) return x_fail("root signature", hr);
    for (size_t i = 0; i < sizeof DXIL / sizeof *DXIL; i++) { D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {}; pd.pRootSignature = X.rs; pd.CS.pShaderBytecode = DXIL[i].p; pd.CS.BytecodeLength = DXIL[i].n;
        if (FAILED(hr = X.dev->CreateComputePipelineState(&pd, __uuidof(ID3D12PipelineState), (void**)&X.pso[i]))) return x_fail(DXIL[i].name, hr); }
    D3D12_DESCRIPTOR_HEAP_DESC hd = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, X_NTEX, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0}; if (FAILED(hr = X.dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&X.heap))) return x_fail("heap", hr);
    X.inc = X.dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    X.up_buf = x_buf(X_RING * 131072, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ); if (!X.up_buf) return x_fail("upload buffer", 0); X.up_buf->Map(0, NULL, (void**)&X.upp); memset(X.upp, 0, X_RING * 131072);
    X.stats = x_buf((X_MAXD + 2) * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    X.zero = x_buf((X_MAXD + 2) * 16, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ); { void* p; X.zero->Map(0, NULL, &p); memset(p, 0, (X_MAXD + 2) * 16); X.zero->Unmap(0, NULL); }
    X.rb = x_buf(16 * 8 * X_RING, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST); D3D12_QUERY_HEAP_DESC qh = {D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 16 * X_RING, 0}; X.dev->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), (void**)&X.qh); X.q->GetTimestampFrequency(&X.freq);
    { D3D11_BUFFER_DESC cd; memset(&cd, 0, sizeof cd); cd.ByteWidth = 64; cd.Usage = D3D11_USAGE_DEFAULT; cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; if (FAILED(hr = dev->CreateBuffer(&cd, NULL, &X.cb))) return x_fail("constants", hr); }
    X.timing = getenv("GT5P_RTTIME") != NULL; if (!X.stats || !X.zero || !X.rb || !X.qh) return x_fail("buffers", 0);
    { HMODULE e = GetModuleHandleA(NULL); for (const char* n : {"nvwgf2umx.dll", "d3d11.dll", "d3d12core.dll", "gt5p_gpu.dll"}) if (HMODULE d = GetModuleHandleA(n)) logf_("[DXR] %s = %llX in crash addresses\n", n, (unsigned long long)((uint64_t)d - (uint64_t)e + 0x140000000ull)); }
    logf_("[DXR] hardware ray tracing on (tier %d)\n", o5.RaytracingTier); return X.ok = true;
}
// development: GT5P_RTDEV=<folder> watches tune.txt there (view, gnd x4, rep x3, skyw, sunk, shade exponent) and reloads the shaders dxilc.py wrote with DXILDIR=<folder>
enum { X_NTUNE = 11 }; static float X_TUNE[X_NTUNE]; static bool X_TUNED;
static void x_dev() {
    static const char* dir = getenv("GT5P_RTDEV"); if (!dir) return; static FILETIME last; char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\tune.txt", dir); WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(p, GetFileExInfoStandard, &a) || !CompareFileTime(&a.ftLastWriteTime, &last)) return; last = a.ftLastWriteTime;
    FILE* f = fopen(p, "r"); if (!f) return; int n = 0; while (n < X_NTUNE && fscanf(f, "%f", &X_TUNE[n]) == 1) n++; fclose(f); X_TUNED = n == X_NTUNE;
    if (!x_wait(X.fv)) return; int ok = 0;
    for (size_t i = 0; i < sizeof DXIL / sizeof *DXIL; i++) { snprintf(p, sizeof p, "%s\\%s.dxil", dir, DXIL[i].name); if (!(f = fopen(p, "rb"))) continue; std::vector<uint8_t> b(1 << 17); size_t k = fread(b.data(), 1, b.size(), f); fclose(f);
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {}; pd.pRootSignature = X.rs; pd.CS.pShaderBytecode = b.data(); pd.CS.BytecodeLength = k; ID3D12PipelineState* s = NULL; if (SUCCEEDED(X.dev->CreateComputePipelineState(&pd, __uuidof(ID3D12PipelineState), (void**)&s))) { X.pso[i]->Release(); X.pso[i] = s; ok++; } }
    logf_("[DXR] reloaded: %d values, %d shaders\n", n, ok);
}
static int x_quality() { if (X.qual < 0) { const char* p = strstr(opts(), "--dxr"); X.qual = !p ? 0 : p[5] == '=' ? atoi(p + 6) : p[5] <= ' ' ? 1 : 0; if (X.qual < 0 || X.qual > 3) X.qual = 0; } return X.qual; }   // 0 = off (screen-space version), 1..3
static bool x_on() { rt_parse(); return RT.str > 0 && x_quality() > 0 && x_init(); }
// before a draw of r_draw that uses the main camera: solid = its triangles go into the ray-traced world
static bool dxr_begin(Surf* rt, Surf* ds, uint32_t ntris, bool solid, uint32_t flags) {
    if (!x_on() || (X.dead && X.frame == g_frame)) return false;
    if (X.frame != g_frame) { X.frame = g_frame; X.dead = false; X.nv = X.nd = 0; X.bound = false; X.rt = rt; X.ds = ds; memset(X.up, 0, sizeof X.up); }
    if (g_cam.at < 508) { const float* K = (const float*)g_vconst + g_cam.at * 4; float u[3] = {K[1] * g_cam.tx, K[5] * g_cam.ty, K[13]}; for (int i = 0; i < 3; i++) X.up[i] += u[i] * ntris; }   // which way is up: the y axis of the models drawn (track, cars)
    if (!solid) return false;
    if (X.rt != rt) { if (!g_cam.frame || g_cam.frame != g_frame) return false; X.rt = rt; X.ds = ds; X.nv = X.nd = 0; }
    if (X.nv + ntris * 3 > X_MAXV) return false;
    if (!X.nd || X.d[X.nd - 1].flags != flags || X.nd < 1024) { if (X.nd == X_MAXD) return false; X.d[X.nd++] = {X.nv / 3, flags}; }   // past 1024 draws neighbours of the same kind share an entry
    UINT o = X.nv ? (UINT)-1 : 0; if (!X.bound || !X.nv) { ctx->SOSetTargets(1, &X.vb, &o); X.bound = true; }
    ctx->GSSetShader(X.so, NULL, 0); X.nv += ntris * 3; return true;
}
static void dxr_end() { ctx->GSSetShader(NULL, NULL, 0); }
static bool x_textures(uint32_t w, uint32_t h) {
    if (X.w == w && X.h == h && X.t[0]) return true;
    if (X.t[0] && !x_wait(X.fv)) return false;
    static const DXGI_FORMAT F[X_NTEX] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16_UINT, DXGI_FORMAT_R16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT};
    D3D12_CPU_DESCRIPTOR_HANDLE base = X.heap->GetCPUDescriptorHandleForHeapStart();
    for (int i = 0; i < X_NTEX; i++) {
        if (X.t[i]) X.t[i]->Release(); X.t[i] = NULL;
        if (i < 5) { if (X.s11[i]) X.s11[i]->Release(); if (X.r11[i]) X.r11[i]->Release(); if (X.t11[i]) X.t11[i]->Release(); X.s11[i] = NULL; X.r11[i] = NULL; X.t11[i] = NULL;
            D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = F[i]; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (i < 2 ? D3D11_BIND_RENDER_TARGET : D3D11_BIND_UNORDERED_ACCESS); d.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
            HRESULT hr = dev->CreateTexture2D(&d, NULL, &X.t11[i]); if (FAILED(hr)) return x_fail("shared texture", hr); dev->CreateShaderResourceView(X.t11[i], NULL, &X.s11[i]); if (i < 2) dev->CreateRenderTargetView(X.t11[i], NULL, &X.r11[i]);
            IDXGIResource1* r = NULL; HANDLE sh = NULL; X.t11[i]->QueryInterface(__uuidof(IDXGIResource1), (void**)&r); if (!r || FAILED(hr = r->CreateSharedHandle(NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, &sh)) || FAILED(hr = X.dev->OpenSharedHandle(sh, __uuidof(ID3D12Resource), (void**)&X.t[i]))) return x_fail("open shared texture", hr);
            CloseHandle(sh); r->Release(); }
        else { D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_DEFAULT}; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = d.MipLevels = 1; d.Format = F[i]; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            HRESULT hr = X.dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, NULL, __uuidof(ID3D12Resource), (void**)&X.t[i]); if (FAILED(hr)) return x_fail("texture", hr); }
        D3D12_CPU_DESCRIPTOR_HANDLE hh = base; hh.ptr += (SIZE_T)i * X.inc;
        if (i < 2) X.dev->CreateShaderResourceView(X.t[i], NULL, hh); else X.dev->CreateUnorderedAccessView(X.t[i], NULL, NULL, hh);
    }
    X.w = w; X.h = h; return true;
}
static void x_bar(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) { D3D12_RESOURCE_BARRIER x = {}; x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; x.Transition.pResource = r; x.Transition.Subresource = 0xFFFFFFFF; x.Transition.StateBefore = a; x.Transition.StateAfter = b; X.cl->ResourceBarrier(1, &x); }
static void x_uav() { D3D12_RESOURCE_BARRIER x = {}; x.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; X.cl->ResourceBarrier(1, &x); }
// build + trace on the D3D12 side; false = nothing was drawn, keep the picture as it is
static bool x_trace() {
    const uint32_t tris = X.nv / 3; int k = (X.idx + 1) % X_RING; { static const char* e = getenv("GT5P_DXRRACE"); if (e) k = 0; }
    if (!x_wait(X.alv[k])) return false; X.idx = k;
    if (X.alv[k] && X.freq) { UINT64* p = NULL; D3D12_RANGE rr = {(SIZE_T)k * 128, (SIZE_T)k * 128 + 128}; if (SUCCEEDED(X.rb->Map(0, &rr, (void**)&p)) && p) { p += k * 16; X.blasms = (float)((p[1] - p[0]) * 1000.0 / X.freq); X.ms = (float)((p[9] - p[0]) * 1000.0 / X.freq);
        if (X.timing) { static int n; if (n++ < 40 || !(n % 300)) { double u = 1000.0 / X.freq; logf_("[DXR] %.2f ms: build %.2f surface %.2f normals %.2f ambient %.2f reflect %.2f blur %.2f\n", X.ms, X.blasms, (p[2] - p[1]) * u, (p[3] - p[2]) * u, (p[4] - p[3]) * u, (p[5] - p[4]) * u, (p[9] - p[5]) * u); } } D3D12_RANGE wr = {0, 0}; X.rb->Unmap(0, &wr); } }
    uint8_t* u = X.upp + k * 131072; D3D12_GPU_VIRTUAL_ADDRESS ua = X.up_buf->GetGPUVirtualAddress() + k * 131072;   // 0 constants, 256 transform, 512 instance, 1024 draws
    XCB* cb = (XCB*)u; cb->tan[0] = g_cam.tx; cb->tan[1] = g_cam.ty; cb->dim[0] = (float)X.w; cb->dim[1] = (float)X.h; cb->inv[0] = 1.f / X.w; cb->inv[1] = 1.f / X.h; cb->str = RT.str; cb->ndraw = X.nd; memcpy(cb->mir, X.mir, 16);
    static const float LOOK[2][X_NTUNE] = {{0, 0, 0, 0.012f, 0.05f, 0.6f, 1, 2.5f, 0.45f, 0.6f, 1.1f}, {0, 0, 0, 0.02f, 0.04f, 0.6f, 1, 2.5f, 0, 0.6f, 0.7f}};   // race, menu. Ground does not mirror: dry asphalt and stone are rough, any mirror image on them looks wet
    const float* tn = X_TUNED ? X_TUNE : LOOK[X.menu]; memcpy(cb->gnd, tn + 1, 16); memcpy(cb->rep, tn + 5, 12); cb->skyw = tn[8]; cb->sunk = tn[9]; X.shade = tn[10];
    static int nrays = -1; if (nrays < 0) { const char* e = getenv("GT5P_DXRRAYS"); nrays = e ? atoi(e) : 0; } cb->nrays = nrays ? nrays : 2 << x_quality(); cb->nref = 1 << (x_quality() - 1);   // 4 8 16 rays for light
    float ul = sqrtf(X.up[0] * X.up[0] + X.up[1] * X.up[1] + X.up[2] * X.up[2]); for (int i = 0; i < 3; i++) cb->up[i] = ul > 1e-3f ? X.up[i] / ul : i == 1 ? 1.f : 0.f; memcpy(X.upn, cb->up, 12);
    float tr[12] = {g_cam.tx, 0, 0, 0, 0, g_cam.ty, 0, 0, 0, 0, 1, 0}; memcpy(u + 256, tr, 48); memcpy(u + 1024, X.d, X.nd * sizeof(XDraw));
    D3D12_RAYTRACING_GEOMETRY_DESC g = {}; g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES; g.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE; g.Triangles.Transform3x4 = ua + 256; g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT; g.Triangles.VertexCount = tris * 3; g.Triangles.VertexBuffer = {X.v12->GetGPUVirtualAddress(), 12};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bb = {}, tb = {}; bb.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL; bb.Inputs.Flags = getenv("GT5P_DXRFASTTRACE") ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD; bb.Inputs.NumDescs = 1; bb.Inputs.pGeometryDescs = &g;
    tb.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL; tb.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD; tb.Inputs.NumDescs = 1; tb.Inputs.InstanceDescs = ua + 512;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO pi = {}; X.dev->GetRaytracingAccelerationStructurePrebuildInfo(&bb.Inputs, &pi);
    if (pi.ResultDataMaxSizeInBytes > X.as_sz || pi.ScratchDataSizeInBytes > X.scr_sz) {
        if (!x_wait(X.fv)) return false;
        if (X.blas) X.blas->Release(); if (X.scr) X.scr->Release(); X.as_sz = pi.ResultDataMaxSizeInBytes * 3 / 2 + (4 << 20); X.scr_sz = pi.ScratchDataSizeInBytes * 3 / 2 + (1 << 20);
        X.blas = x_buf(X.as_sz, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE); X.scr = x_buf(X.scr_sz, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
        if (!X.tlas) X.tlas = x_buf(65536, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        if (!X.blas || !X.scr || !X.tlas) return x_fail("acceleration structure memory", 0);
        logf_("[DXR] acceleration structure %u MB for %u triangles, %u draws\n", (unsigned)(X.as_sz >> 20), tris, X.nd);
    }
    D3D12_RAYTRACING_INSTANCE_DESC* in = (D3D12_RAYTRACING_INSTANCE_DESC*)(u + 512); memset(in, 0, sizeof *in); in->Transform[0][0] = in->Transform[1][1] = in->Transform[2][2] = 1; in->InstanceMask = 255; in->AccelerationStructure = X.blas->GetGPUVirtualAddress();
    bb.DestAccelerationStructureData = X.blas->GetGPUVirtualAddress(); bb.ScratchAccelerationStructureData = X.scr->GetGPUVirtualAddress(); tb.DestAccelerationStructureData = X.tlas->GetGPUVirtualAddress(); tb.ScratchAccelerationStructureData = X.scr->GetGPUVirtualAddress();
    auto cl = X.cl; X.al[k]->Reset(); cl->Reset(X.al[k], NULL); int nq = 0; auto ts = [&] { cl->EndQuery(X.qh, D3D12_QUERY_TYPE_TIMESTAMP, k * 16 + nq++); };
    const auto UA = D3D12_RESOURCE_STATE_UNORDERED_ACCESS, CO = D3D12_RESOURCE_STATE_COMMON;
    ts(); cl->BuildRaytracingAccelerationStructure(&bb, 0, NULL); x_uav(); cl->BuildRaytracingAccelerationStructure(&tb, 0, NULL); x_uav(); ts();
    cl->CopyBufferRegion(X.stats, 0, X.zero, 0, (X_MAXD + 2) * 16); x_bar(X.stats, D3D12_RESOURCE_STATE_COPY_DEST, UA);
    for (int i = X_GOUT; i <= X_REF; i++) x_bar(X.t[i], CO, UA);
    cl->SetDescriptorHeaps(1, &X.heap); cl->SetComputeRootSignature(X.rs); cl->SetComputeRootConstantBufferView(0, ua); cl->SetComputeRootShaderResourceView(2, X.tlas->GetGPUVirtualAddress()); cl->SetComputeRootShaderResourceView(3, X.v12->GetGPUVirtualAddress());
    cl->SetComputeRootShaderResourceView(4, ua + 1024); cl->SetComputeRootUnorderedAccessView(5, X.stats->GetGPUVirtualAddress());
    auto run = [&](int ps, uint32_t i0, uint32_t i1, uint32_t i2, uint32_t o0, uint32_t o1, uint32_t step) { uint32_t p[8] = {i0, i1, i2, o0, o1, step, 0, 0}; cl->SetPipelineState(X.pso[ps]); cl->SetComputeRoot32BitConstants(1, 8, p, 0); cl->Dispatch((X.w + 7) / 8, (X.h + 7) / 8, 1); };
    run(0, X_CIN, X_ZIN, 0, X_G0, X_MAT, 0); x_uav(); ts();
    run(1, 0, X_G0, X_MAT, X_G1, 0, 1); x_uav(); run(1, 0, X_G1, X_MAT, X_GOUT, 0, 3); x_uav(); ts();
    run(2, X_CIN, X_GOUT, X_MAT, X_A1, 0, 0); x_uav(); ts(); run(3, X_CIN, X_GOUT, X_MAT, X_R1, X_HR, 0); x_uav(); ts();
    run(4, X_A1, X_GOUT, 0, X_AO, 0, 1); run(5, X_R1, X_GOUT, X_HR, X_REF, 0, 1); x_uav();
    run(4, X_AO, X_GOUT, 0, X_A1, 0, 3); run(5, X_REF, X_GOUT, X_HR, X_R1, 0, 2); x_uav();
    run(4, X_A1, X_GOUT, 0, X_AO, 0, 5); run(5, X_R1, X_GOUT, X_HR, X_REF, 0, 3); x_uav(); while (nq < 10) ts();
    for (int i = X_GOUT; i <= X_REF; i++) x_bar(X.t[i], UA, CO); x_bar(X.stats, UA, CO);
    cl->ResolveQueryData(X.qh, D3D12_QUERY_TYPE_TIMESTAMP, k * 16, 16 > nq ? nq : 16, X.rb, k * 128);
    HRESULT hr = cl->Close(); if (FAILED(hr)) return x_fail("command list", hr);
    X.c4->Signal(X.f11, ++X.fv); ctx->Flush(); X.q->Wait(X.f, X.fv); ID3D12CommandList* l = cl; X.q->ExecuteCommandLists(1, &l); X.q->Signal(X.f, ++X.fv); X.c4->Wait(X.f11, X.fv); X.alv[k] = X.fv;
    if (FAILED(hr = X.dev->GetDeviceRemovedReason())) return x_fail("device lost", hr);
    return true;
}
// Called when the game copies its finished scene. Returns false when the screen-space version should run instead.
static bool dxr_apply(Surf& scene) {
    if (!x_on()) return false;
    if (X.dead || X.frame != g_frame || X.rt != &scene || !X.ds || !X.ds->used || !X.ds->zsrv || g_cam.frame != g_frame || X.nv < 300) return true;
    ID3D11ShaderResourceView* const zs = gz_view(*X.ds); X.dead = true; RT.frame = g_frame;   // one time per frame
    uint32_t w = rnd(g_dispw * g_res) / 2, h = rnd(g_disph * g_res) / 2; if (h < 720) { w = g_dispw * 3 / 4; h = g_disph * 3 / 4; } else if (x_quality() == 1) { w = w * 3 / 4; h = h * 3 / 4; }
    { static int sc = -1; if (sc < 0) { const char* e = getenv("GT5P_DXRH"); sc = e ? atoi(e) : 0; } if (sc) { w = g_dispw * sc / g_disph; h = sc; } }
    X.menu = ((scene.sfmt >> 12) & 0xF) == 0; if (X.menu) memset(X.mir, 0, 16); else memcpy(X.mir, g_mirror, 16);   // menus have no mirror (their half-size first pass looks like one)
    if (!rt_init() || !x_textures(w, h)) return false;
    static uint32_t tn; const bool tq = X.timing && RT.qd && tn++ % 100 == 90; if (tq) { ctx->Begin(RT.qd); ctx->End(RT.q[0]); }
    ctx->ClearState();
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader(RT.vs, NULL, 0); ctx->PSSetConstantBuffers(0, 1, &X.cb); ID3D11SamplerState* sm[2] = {RT.pt, RT.ln}; ctx->PSSetSamplers(0, 2, sm);
    static float view = -1; if (view < 0) { const char* e = getenv("GT5P_RTVIEW"); view = e ? (float)atof(e) : 0.f; }   // debug: 1 = light factor, 2 = reflections, 3 = normals, 4 = bounce
    x_dev(); if (X_TUNED) view = X_TUNE[0];
    float c[16] = {g_cam.tx, g_cam.ty, g_cam.zo + g_cam.zs * g_cam.A, g_cam.zs * g_cam.B, 1.f / w, 1.f / h, RT.str, view, X.mir[0], X.mir[1], X.mir[2], X.mir[3]}; c[12] = X.menu ? X.shade * 0.45f : X.shade;   // indoor menu scenes (pit garage, showroom) are dark already: soft contact shadows only
    memcpy(c + 13, X.upn, 12); ctx->UpdateSubresource(X.cb, 0, NULL, c, 0, 0);
    ID3D11ShaderResourceView* in[2] = {zs, scene.srv}; ctx->PSSetShaderResources(0, 2, in); D3D11_VIEWPORT v = {0, 0, (float)w, (float)h, 0, 1}; ctx->RSSetViewports(1, &v); ctx->OMSetRenderTargets(2, X.r11, NULL); ctx->PSSetShader(X.pin, NULL, 0); ctx->Draw(3, 0);
    ctx->OMSetRenderTargets(0, NULL, NULL); if (tq) ctx->End(RT.q[1]);
    bool ok = x_trace(); if (ok && X.timing && !g_dbg) for (int i = 0; i < 7; i++) ok = x_trace();   // replay with GT5P_RTTIME: repeat, so that the timing log has something to show
    if (tq) ctx->End(RT.q[2]);
    if (!ok) { if (tq) ctx->End(RT.qd); return false; }
    ID3D11ShaderResourceView* s[5] = {zs, X.s11[X_CIN], X.s11[X_GOUT], X.s11[X_AO], X.s11[X_REF]}; float bf[4] = {1, 1, 1, 1}; if (view) { float black[4] = {}; ctx->ClearRenderTargetView(scene.rtv, black); }
    v.Width = (float)scene.w; v.Height = (float)scene.h; ctx->RSSetViewports(1, &v); ctx->OMSetBlendState(RT.bs, bf, 0xFFFFFFFF); ctx->PSSetShaderResources(0, 5, s); ctx->OMSetRenderTargets(1, &scene.rtv, NULL); ctx->PSSetShader(X.app, NULL, 0); ctx->Draw(3, 0); ctx->ClearState();
    if (tq) { ctx->End(RT.q[3]); ctx->End(RT.qd); D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj; UINT64 t[4] = {}; while (ctx->GetData(RT.qd, &dj, sizeof dj, 0) == S_FALSE) {} for (int i = 0; i < 4; i++) ctx->GetData(RT.q[i], &t[i], sizeof t[i], 0); double u = 1000.0 / dj.Frequency;
        logf_("[DXR] whole effect %.2f ms: copy in %.2f, ray tracing with waits %.2f, blend %.2f (scene %ux%u, traced %ux%u, quality %d)\n", (t[3] - t[0]) * u, (t[1] - t[0]) * u, (t[2] - t[1]) * u, (t[3] - t[2]) * u, scene.w, scene.h, w, h, X.qual); }
    return true;
}
