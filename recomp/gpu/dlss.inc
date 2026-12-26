// NVIDIA DLSS / DLAA for the race scene (--dlss=0..4, ini dlss) and Reflex (--reflex=0..2), through NVIDIA's Streamline. Included by gpu.cpp after grade.inc.
//   dlss: 0 off, 1 DLAA (scene at the picture's size), 2 quality (2/3), 3 balanced (0.58), 4 performance (1/2)
// The signed DLLs come from NVIDIA's Streamline kit and are not part of this repository: they belong into a folder "dlss" next to the exe (see release/README.md).
// Without them, or without the kit's headers at build time (-I thirdparty/streamline/include), the options do nothing.
//
// DLSS needs to know where every pixel was in the picture before. The game keeps object -> clip in vertex constants 0-3 of nearly every program of the scene, so each different matrix is
// one object (track, car body, wheel ...). Its number goes into the stencil buffer, which the game does not test in this pass. At the end of the scene every object is paired with itself in the
// picture before (same program and size of its draws, nearest to where it was heading) and gets the 3x4 matrix "position on the screen now -> position on the screen then".
#if __has_include("sl.h")
#include "sl.h"
#include "sl_dlss.h"
#include "sl_reflex.h"
#include "sl_pcl.h"
#define HAVE_SL 1
#endif
struct DObj { float m[12]; uint64_t key[4], wk[4]; int nkey, draws; bool mir; double vel[3]; int link; };   // m: rows u*w, v*w, w (u, v = place in the picture, 0..1)
static struct { int opt = -1, rfx = -1; volatile long state; int view; float jx, jy; uint64_t frame, began, last; uint32_t outw, outh, iw, ih, seq; Surf* scene; ID3D11DepthStencilView* clr;
    DObj obj[2][256]; int n[2], cur, lastid; float lastk[16]; uint16_t hash[1024]; double cam[2][12]; bool camok[2]; int matched, fresh, over;
    ID3D11Texture2D *out, *mv, *z; ID3D11ShaderResourceView *osrv, *msrv; ID3D11RenderTargetView *ortv, *mrtv, *zrtv; ID3D11VertexShader* vs; ID3D11PixelShader *ps, *psv; ID3D11Buffer* cb; bool tried, bad; } DL;
static int dl_opt() { if (DL.opt < 0) { const char* c = strstr(opts(), "--dlss"); DL.opt = !c ? 0 : c[6] == '=' ? atoi(c + 7) : 1; if (DL.opt < 0 || DL.opt > 4) DL.opt = 0; } return DL.opt; }
static int dl_reflex() { if (DL.rfx < 0) { const char* c = strstr(opts(), "--reflex"); DL.rfx = !c ? 0 : c[8] == '=' ? atoi(c + 9) : 1; if (DL.rfx < 0 || DL.rfx > 2) DL.rfx = 0; } return DL.rfx; }
static void dl_start();
static bool dl_on() { if (dl_opt() <= 0 || DL.bad) return false; if (!DL.state) dl_start(); return DL.state == 2; }
static bool dl_scale(float* hs, float* vs) {   // the size of the race scene, relative to the game's 2560x1080 (two samples per column)
    if (!dl_on()) return false; static const float Q[5] = {1, 1, 2 / 3.f, 0.58f, 0.5f}; float q = Q[dl_opt()]; uint32_t w = rnd(1920 * g_res * q), h = rnd(1080 * g_res * q); *hs = w / 2560.f; *vs = h / 1080.f; return true;
}
#ifdef HAVE_SL
#define DLF(n) static PFun_##n* n##_;
DLF(slInit) DLF(slSetD3DDevice) DLF(slIsFeatureSupported) DLF(slGetNewFrameToken) DLF(slSetConstants) DLF(slSetTagForFrame) DLF(slEvaluateFeature) DLF(slGetFeatureFunction) DLF(slUpgradeInterface) DLF(slDLSSSetOptions) DLF(slReflexSetOptions) DLF(slReflexSleep) DLF(slReflexGetState) DLF(slPCLSetMarker)
static bool DL_sr, DL_rf; static SRWLOCK DL_lock = SRWLOCK_INIT;   // evaluation against Present on the presenter thread
static void dl_log(sl::LogType t, const char* m) { static volatile long n; if ((int)t > 0 && !strstr(m, "Ignoring plugin") && InterlockedIncrement(&n) < 30) logf_("[DLSS] %s%s", m, strchr(m, '\n') ? "" : "\n"); }
static DWORD WINAPI dl_thread(void*) {
    static wchar_t dir[MAX_PATH + 8], f[MAX_PATH + 40]; if (!GetEnvironmentVariableW(L"GT5P_DLSSDIR", dir, MAX_PATH)) { GetModuleFileNameW(NULL, dir, MAX_PATH - 8); wchar_t* q = wcsrchr(dir, L'\\'); wcscpy(q ? q + 1 : dir, L"dlss"); }
    swprintf(f, MAX_PATH + 40, L"%ls\\sl.interposer.dll", dir); HMODULE m = LoadLibraryExW(f, NULL, LOAD_WITH_ALTERED_SEARCH_PATH); if (!m) { logf_("[DLSS] no NVIDIA files in the folder \"dlss\" next to the game: off\n"); DL.state = -1; return 0; }
#define G(n) if (!(n##_ = (PFun_##n*)(void*)GetProcAddress(m, #n))) { logf_("[DLSS] " #n " is missing\n"); DL.state = -1; return 0; }
    G(slInit) G(slSetD3DDevice) G(slIsFeatureSupported) G(slGetNewFrameToken) G(slSetConstants) G(slSetTagForFrame) G(slEvaluateFeature) G(slGetFeatureFunction) G(slUpgradeInterface)
#undef G
    sl::Preferences p; const wchar_t* paths[] = {dir}; p.pathsToPlugins = paths; p.numPathsToPlugins = 1; p.logMessageCallback = dl_log; p.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking | sl::PreferenceFlags::eUseFrameBasedResourceTagging;   // no over-the-air updates: nothing is downloaded
    static const sl::Feature fe[] = {sl::kFeatureDLSS, sl::kFeatureReflex, sl::kFeaturePCL}; p.featuresToLoad = fe; p.numFeaturesToLoad = 3; p.engine = sl::EngineType::eCustom; p.engineVersion = "1.0"; p.projectId = "5b2f8f0e-6a0b-4d53-9b57-3c1d7a7e4f21"; p.renderAPI = sl::RenderAPI::eD3D11;
    sl::Result r = slInit_(p, sl::kSDKVersion); if (r != sl::Result::eOk || (r = slSetD3DDevice_(dev)) != sl::Result::eOk) { logf_("[DLSS] start failed (%d)\n", (int)r); DL.state = -1; return 0; }
    IDXGIDevice* gd = NULL; IDXGIAdapter* a = NULL; DXGI_ADAPTER_DESC ad; memset(&ad, 0, sizeof ad); if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&gd))) { if (SUCCEEDED(gd->GetAdapter(&a))) { a->GetDesc(&ad); a->Release(); } gd->Release(); }
    sl::AdapterInfo ai; ai.deviceLUID = (uint8_t*)&ad.AdapterLuid; ai.deviceLUIDSizeInBytes = sizeof(LUID); auto fn = [](sl::Feature q, const char* n) { void* v = NULL; slGetFeatureFunction_(q, n, v); return v; };
    int e0 = (int)slIsFeatureSupported_(sl::kFeatureDLSS, ai), e1 = (int)slIsFeatureSupported_(sl::kFeatureReflex, ai);
    if (!e0) slDLSSSetOptions_ = (PFun_slDLSSSetOptions*)fn(sl::kFeatureDLSS, "slDLSSSetOptions");
    if (!e1) { slReflexSetOptions_ = (PFun_slReflexSetOptions*)fn(sl::kFeatureReflex, "slReflexSetOptions"); slReflexSleep_ = (PFun_slReflexSleep*)fn(sl::kFeatureReflex, "slReflexSleep"); slReflexGetState_ = (PFun_slReflexGetState*)fn(sl::kFeatureReflex, "slReflexGetState"); slPCLSetMarker_ = (PFun_slPCLSetMarker*)fn(sl::kFeaturePCL, "slPCLSetMarker"); }
    DL_sr = slDLSSSetOptions_ != NULL; DL_rf = slReflexSetOptions_ && slReflexSleep_; if (!DL_sr) DL.bad = true; logf_("[DLSS] ready: DLSS %s (%d), Reflex %s (%d)\n", DL_sr ? "yes" : "no", e0, DL_rf ? "yes" : "no", e1);
    MemoryBarrier(); DL.state = DL_sr || DL_rf ? 2 : -1; return 0;
}
static void dl_start() { if (InterlockedCompareExchange(&DL.state, 1, 0) == 0) { HANDLE h = CreateThread(NULL, 0, dl_thread, NULL, 0, NULL); if (h) CloseHandle(h); else DL.state = -1; } }
#else
static void dl_start() { DL.state = -1; }
#endif
static const char* DL_SRC = R"HLSL(
cbuffer C : register(b0) { float4 z; float4 s; float4 R[768]; float4 mir; float4 fr[64]; };   // z: w = z.y / (depth - z.x), zw = shift of this picture in uv
Texture2D<float> Z : register(t0); Texture2D<uint2> S : register(t1); Texture2D<float> Z0 : register(t2); Texture2D<float> W0 : register(t3);   // W0 = 1 where the picture before showed something that moves on its own (a car)   // Z0 = depth of the picture before, s.zw = its numbers
float4 vs(uint id : SV_VertexID, out float2 uv : TEXCOORD0) : SV_Position { uv = float2((id << 1) & 2, id & 2); return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); }
struct O { float4 mv : SV_Target0; float d : SV_Target1; float b : SV_Target2; float2 md : SV_Target3; float own : SV_Target4; };   // md = motion for DLSS: its newer models ignore b, so an uncovered place points out of the picture, where there is no past   // b: 1 = take this pixel from the new picture, not from the past
float2 move(int2 p, float2 uv, float d, uint id, out float w0) { float w = z.y / (abs(d - z.x) < 1e-9 ? 1e-9 : d - z.x); if (w <= 0 || w > 1e5) w = 1e5; uv -= z.zw; float4 q = float4(uv * w, w, 1);
  float3 o = float3(dot(R[id * 3], q), dot(R[id * 3 + 1], q), dot(R[id * 3 + 2], q)); w0 = o.z; return o.z > 1e-3 ? o.xy / o.z - uv : 0; }
// Was something nearer in front of this point in the picture before? Then the past shows that thing, not this point: DLSS left a second bumper on the dark road behind the car.
float dist(float d, float2 k) { d -= k.x; float w = k.y / (abs(d) < 1e-9 ? 1e-9 : d); return w <= 0 || w > 1e5 ? 1e5 : w; }
// The distance alone cannot tell the road right behind or under a car from the car (less than 4% apart): the answer changed from row to row and left short dark and light dashes there. So also: was a moving thing on this spot of the still world?
bool passed(float2 u, float w0) { if (s.w == 0 || w0 < 1e-3 || any(u != saturate(u))) return false; int2 p = int2(u * s.xy), m = int2(s.xy) - 1; bool h = false;
  [unroll] for (int k = 0; k < 5; k++) { int2 q = clamp(p + (k == 4 ? 0 : int2(k & 1 ? 2 : -2, k & 2 ? 2 : -2)), 0, m); h = h || (W0.Load(int3(q, 0)) > 0.5 && dist(Z0.Load(int3(q, 0)), s.zw) < 1.02 * w0); } return h; }
bool hidden(int2 c, float2 u, float w, float w0) { if (s.w == 0 || w0 < 1e-3 || any(u != saturate(u))) return false; int2 p = int2(u * s.xy), m = int2(s.xy) - 1; float a = 1e9, b = 1e9;   // smoothed edges reach a pixel further, so the nearest within 2 pixels counts; b = what the slope of this surface itself makes of that
  [unroll] for (int k = 0; k < 5; k++) { int2 q = k == 4 ? 0 : int2(k & 1 ? 2 : -2, k & 2 ? 2 : -2); a = min(a, dist(Z0.Load(int3(clamp(p + q, 0, m), 0)), s.zw)); b = min(b, dist(Z.Load(int3(clamp(c + q, 0, m), 0)), z.xy)); } return a < 0.96 * w0 * min(b / w, 1); }
O ps(float4 sp : SV_Position, float2 uv : TEXCOORD0) { O o; o.d = Z.Load(int3(sp.xy, 0)); uint id = S.Load(int3(sp.xy, 0)).g; float w0; o.mv.xy = move(int2(sp.xy), uv, o.d, id, w0); o.mv.zw = float2(clamp(w0, 0, 6e4), 1); float w1; o.own = id && length((o.mv.xy - move(int2(sp.xy), uv, o.d, 0, w1)) * s.xy) > 0.5 ? 1 : 0; bool hd = hidden(int2(sp.xy), uv + o.mv.xy, dist(o.d, z.xy), w0) || (o.own < 0.5 && passed(uv + o.mv.xy, w0)); o.md = hd ? 4 : o.mv.xy; o.b = hd ? 1 : fr[id >> 2][id & 3]; if (all(uv > mir.xy) && all(uv < mir.zw)) { o.mv.xy = 0; o.md = 0; o.b = 0.8; } return o; }
float4 psv(float4 sp : SV_Position, float2 uv : TEXCOORD0) : SV_Target { int2 p = int2(uv * s.xy); float d = Z.Load(int3(p, 0)); uint id = S.Load(int3(p, 0)).g; float w0; float2 m = move(p, uv, d, id, w0) * 8; float w1; if (hidden(p, uv + m / 8, dist(d, z.xy), w0)) return float4(1, 1, 0, 1); if (!(id && length((m / 8 - move(p, uv, d, 0, w1)) * s.xy) > 0.5) && passed(uv + m / 8, w0)) return float4(1, 0.4, 0, 1);
  return float4(0.5 + m.x, 0.5 + m.y, id ? 0.35 + 0.65 * frac(id * 0.618) : 0, 1); }
)HLSL";
static float dl_halton(uint32_t i, uint32_t b) { float f = 1, r = 0; while (i) { f /= b; r += f * (i % b); i /= b; } return r; }
static void dl_begin(Surf* ds, uint32_t w, uint32_t h) {   // first draw of a scene
    if (DL.began != g_frame) { DL.began = g_frame; DL.clr = NULL; DL.cur ^= 1; DL.n[DL.cur] = 0; DL.lastid = -2; memset(DL.hash, 0, sizeof DL.hash); DL.over = 0; DL.iw = w; DL.ih = h; DL.seq++;
        float q = 1920 * g_res / w; uint32_t n = (uint32_t)ceilf(8 * q * q); if (n < 8) n = 8; uint32_t i = DL.seq % n + 1; DL.jx = dl_halton(i, 2) - 0.5f; DL.jy = dl_halton(i, 3) - 0.5f; if (DL.view == 2) DL.jx = DL.jy = 0; }
    if (ds && DL.clr != ds->dsv) { DL.clr = ds->dsv; rctx->ClearDepthStencilView(ds->dsv, D3D11_CLEAR_STENCIL, 1.f, 0); }
}
// The object of this draw: 0 = none (moves with the camera), 1-255; -1 = no 3D transform (a picture over the scene: not shifted either)
static int dl_object(Surf* rt, float ax, float ay, uint32_t ntris, uint32_t nv, uint64_t vk, uint64_t pk) {
    const float* K = (const float*)g_vconst; float v[4]; v[0] = *(float*)&g_reg[0xA20 / 4]; v[1] = *(float*)&g_reg[0xA24 / 4]; v[2] = *(float*)&g_reg[0xA30 / 4]; v[3] = *(float*)&g_reg[0xA34 / 4];
    const uint64_t weak = vk * 0x9E3779B97F4A7C15ull ^ pk; uint64_t key = (vk * 0x9E3779B97F4A7C15ull ^ pk) * 1099511628211ull ^ ((uint64_t)ntris << 32 | nv); DObj* L = DL.obj[DL.cur];
    if (DL.lastid >= -1 && !memcmp(K, DL.lastk, 64) ) { if (DL.lastid > 0) { DObj& o = L[DL.lastid]; o.draws++; if (o.nkey < 4) { o.wk[o.nkey] = weak; o.key[o.nkey++] = key; } } if (DL.lastid <= 0 || L[DL.lastid].mir == (fabsf(v[2]) * 2 * ax < 0.9f * rt->w)) return DL.lastid; }
    memcpy(DL.lastk, K, 64); const float* w = K + 12; float ww = w[0] * w[0] + w[1] * w[1] + w[2] * w[2]; if (!(ww > 1e-4f && ww < 1e4f)) return DL.lastid = -1;
    float m[12], su = ax / rt->w, sv = ay / rt->h; for (int i = 0; i < 4; i++) { m[i] = su * (v[2] * K[i] + v[0] * w[i]); m[4 + i] = sv * (v[3] * K[4 + i] + v[1] * w[i]); m[8 + i] = w[i]; }
    uint32_t h = 2166136261u; for (int i = 0; i < 12; i++) { uint32_t b; memcpy(&b, m + i, 4); h = (h ^ b) * 16777619u; h ^= h >> 15; }
    for (h &= 1023; DL.hash[h]; h = (h + 1) & 1023) if (!memcmp(L[DL.hash[h]].m, m, 48)) { DObj& o = L[DL.hash[h]]; o.draws++; if (o.nkey < 4) { o.wk[o.nkey] = weak; o.key[o.nkey++] = key; } return DL.lastid = DL.hash[h]; }
    if (DL.n[DL.cur] >= 255) { DL.over++; return DL.lastid = 0; }
    int id = ++DL.n[DL.cur]; DL.hash[h] = (uint16_t)id; DObj& o = L[id]; memset(&o, 0, sizeof o); memcpy(o.m, m, 48); o.key[0] = key; o.wk[0] = weak; o.nkey = o.draws = 1; o.link = -1; o.mir = fabsf(v[2]) * 2 * ax < 0.9f * rt->w; return DL.lastid = id;
}
static bool dl_rel(const float* c, const float* p, double* R) {   // R = p * inverse(c), both 3x4
    double a = c[0], b = c[1], d = c[2], e = c[4], f = c[5], g = c[6], h = c[8], i = c[9], j = c[10], A = f * j - g * i, B = g * h - e * j, C = e * i - f * h, det = a * A + b * B + d * C; if (fabs(det) < 1e-12) return false;
    double I[9] = {A / det, (d * i - b * j) / det, (b * g - d * f) / det, B / det, (a * j - d * h) / det, (d * e - a * g) / det, C / det, (b * h - a * i) / det, (a * f - b * e) / det};
    for (int r = 0; r < 3; r++) { const float* q = p + r * 4; double t = q[3]; for (int k = 0; k < 3; k++) { double s = q[0] * I[k] + q[1] * I[3 + k] + q[2] * I[6 + k]; R[r * 4 + k] = s; t -= s * c[k * 4 + 3]; } R[r * 4 + 3] = t; } return true;
}
static double dl_diff(const double* a, const double* b) {   // largest distance on the screen between two motions, over a few places near and far
    static const double P[6][3] = {{0.5, 0.5, 8}, {0.2, 0.3, 8}, {0.8, 0.7, 30}, {0.2, 0.7, 200}, {0.8, 0.3, 200}, {0.5, 0.5, 40}}; double m = 0;
    for (auto& p : P) { double q[4] = {p[0] * p[2], p[1] * p[2], p[2], 1}, u[2][3]; for (int k = 0; k < 2; k++) { const double* R = k ? b : a; for (int r = 0; r < 3; r++) u[k][r] = R[r * 4] * q[0] + R[r * 4 + 1] * q[1] + R[r * 4 + 2] * q[2] + R[r * 4 + 3]; if (u[k][2] < 1e-3) return 9; }
        double e = fmax(fabs(u[0][0] / u[0][2] - u[1][0] / u[1][2]), fabs(u[0][1] / u[0][2] - u[1][1] / u[1][2])); if (e > m) m = e; } return m;
}
static double dl_turn(const double* R, const double* cam) { double m = 0; for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) m = fmax(m, fabs(R[r * 4 + k] - cam[r * 4 + k])); return m; }
// A wheel at speed is a blurred disc: its spokes have no motion that anyone could follow. It moves as a whole, without the turning.
static void dl_nospin(double* R, const double* cam, const DObj& c, const DObj& p) { if (dl_turn(R, cam) <= 0.3) return; for (int r = 0; r < 3; r++) { double t = p.m[r * 4 + 3]; for (int k = 0; k < 3; k++) { R[r * 4 + k] = cam[r * 4 + k]; t -= cam[r * 4 + k] * c.m[k * 4 + 3]; } R[r * 4 + 3] = t; } }
static void DL_fresh(int id);
static void dl_match(float (*R)[4]) {
    DObj *C = DL.obj[DL.cur], *Q = DL.obj[DL.cur ^ 1]; int nc = DL.n[DL.cur], np = DL.seq > 1 && DL.last + 1 == g_frame ? DL.n[DL.cur ^ 1] : 0; DL.matched = DL.fresh = 0;
    static struct { uint64_t key; int obj, next; } E[1100]; static int head[1024]; memset(head, -1, sizeof head); int ne = 0; for (int i = 1; i <= np; i++) for (int k = 0; k < Q[i].nkey; k++) { bool dup = false; for (int j = 0; j < k; j++) dup |= Q[i].key[j] == Q[i].key[k]; if (dup) continue; int h = (int)(Q[i].key[k] >> 20 & 1023); E[ne] = {Q[i].key[k], i, head[h]}; head[h] = ne++; }
    static double cr[4096][12]; static struct { short c, p; } cp[4096]; int nr = 0;
    for (int i = 1; i <= nc; i++) { short seen[24]; int ns = 0; for (int k = 0; k < C[i].nkey; k++) for (int e = head[C[i].key[k] >> 20 & 1023]; e >= 0; e = E[e].next) { if (E[e].key != C[i].key[k] || Q[E[e].obj].mir != C[i].mir || ns >= 24 || nr >= 4096) continue; bool dup = false; for (int j = 0; j < ns; j++) dup |= seen[j] == E[e].obj; if (dup) continue; seen[ns++] = (short)E[e].obj; if (dl_rel(C[i].m, Q[E[e].obj].m, cr[nr])) { cp[nr].c = (short)i; cp[nr++].p = (short)E[e].obj; } } }
    for (int v = 0; v < 2; v++) {   // the camera's own motion (0 main view, 1 mirror) is the one most objects share
        struct { int r, votes; } G[48]; int ng = 0; DL.camok[v] = false; for (int i = 0; i < nr; i++) if (C[cp[i].c].mir == (v == 1)) { int g = 0; while (g < ng && dl_diff(cr[G[g].r], cr[i]) > 4e-4) g++; if (g == ng) { if (ng == 48) continue; G[ng].r = i; G[ng++].votes = 0; } int d = C[cp[i].c].draws; G[g].votes += d < 60 ? d : 60; }
        int b = -1; for (int g = 0; g < ng; g++) if (b < 0 || G[g].votes > G[b].votes) b = g; if (b >= 0) { memcpy(DL.cam[v], cr[G[b].r], 96); DL.camok[v] = true; } }
    static const double ID[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}; const double tx = 2 * g_cam.tx, ty = 2 * g_cam.ty; for (int v = 0; v < 2; v++) if (!DL.camok[v]) memcpy(DL.cam[v], v ? DL.cam[0] : ID, 96);
    auto store = [&](int id, const double* s) { for (int k = 0; k < 12; k++) R[id * 3 + k / 4][k & 3] = (float)s[k]; }; for (int i = 0; i < 256; i++) store(i, DL.cam[0]);
    static bool used[256]; memset(used, 0, sizeof used); static short lost[256]; int nl = 0;
    for (int i = 1, r = 0; i <= nc; i++) { const double* cam = DL.cam[C[i].mir]; double best = 1e9, bv[3] = {}; int br = -1; double t[4] = {C[i].m[3], C[i].m[7], C[i].m[11], 1}, w[3]; for (int k = 0; k < 3; k++) w[k] = cam[k * 4] * t[0] + cam[k * 4 + 1] * t[1] + cam[k * 4 + 2] * t[2] + cam[k * 4 + 3];
        for (; r < nr && cp[r].c == i; r++) { const DObj& q = Q[cp[r].p]; double dw = w[2] - q.m[11], d[3] = {(w[0] - q.m[3] - 0.5 * dw) * tx, (w[1] - q.m[7] - 0.5 * dw) * ty, dw}, e = 0; for (int k = 0; k < 3; k++) e += (d[k] - q.vel[k]) * (d[k] - q.vel[k]); if (dl_diff(cr[r], cam) < 4e-4) e = -1; if (e < best) { best = e; br = r; memcpy(bv, d, 24); } }   // how far the object went on its own since the picture before, in the game's metres
        if (br >= 0 && best < 64) { dl_nospin(cr[br], cam, C[i], Q[cp[br].p]); store(i, cr[br]); memcpy(C[i].vel, bv, 24); C[i].link = cp[br].p; used[cp[br].p] = true; DL.matched++; } else lost[nl++] = (short)i; }
    // The game drops hidden triangles of a car before it draws it, so a body has other counts in every picture and no key fits. Same programs, about as many draws, no turn, nearest place: that is it.
    // Without this most cars moved like the road for DLSS and the generated pictures: a trail behind each of them.
    for (int n = 0; n < nl; n++) { const int i = lost[n]; const double* cam = DL.cam[C[i].mir]; double w[3], best = 9, bR[12], bv[3]; int bp = -1; for (int k = 0; k < 3; k++) w[k] = cam[k * 4] * C[i].m[3] + cam[k * 4 + 1] * C[i].m[7] + cam[k * 4 + 2] * C[i].m[11] + cam[k * 4 + 3];
        for (int j = 1; j <= np; j++) { const DObj& q = Q[j]; if (used[j] || q.mir != C[i].mir || q.draws * 2 < C[i].draws || C[i].draws * 2 < q.draws) continue; bool same = false; for (int a = 0; a < C[i].nkey; a++) for (int b = 0; b < q.nkey; b++) same |= C[i].wk[a] == q.wk[b]; if (!same) continue;
            double dw = w[2] - q.m[11], d[3] = {(w[0] - q.m[3] - 0.5 * dw) * tx, (w[1] - q.m[7] - 0.5 * dw) * ty, dw}, e = 0, R1[12]; for (int k = 0; k < 3; k++) e += (d[k] - q.vel[k]) * (d[k] - q.vel[k]); if (e >= best || !dl_rel(C[i].m, q.m, R1) || dl_turn(R1, cam) > 0.3) continue; best = e; bp = j; memcpy(bR, R1, 96); memcpy(bv, d, 24); }
        if (bp >= 0) { store(i, bR); memcpy(C[i].vel, bv, 24); C[i].link = bp; used[bp] = true; DL.matched++; } else { store(i, cam); DL.fresh++; if (np) DL_fresh(i); } }
}
static void dl_dump(ID3D11Texture2D* t, const char* name, uint32_t bpp) { D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ID3D11Texture2D* s = NULL; if (FAILED(dev->CreateTexture2D(&d, NULL, &s))) return; rctx->CopyResource(s, t); D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(rctx->Map(s, 0, D3D11_MAP_READ, 0, &m))) { char b[64]; snprintf(b, sizeof b, "%s_%ux%u.raw", name, d.Width, d.Height); if (FILE* f = fopen(b, "wb")) { for (uint32_t y = 0; y < d.Height; y++) fwrite((uint8_t*)m.pData + (size_t)y * m.RowPitch, bpp, d.Width, f); fclose(f); } rctx->Unmap(s, 0); } s->Release(); }
static ID3D11Texture2D* DL_own[2]; static ID3D11RenderTargetView* DL_ownrtv[2]; static ID3D11ShaderResourceView* DL_ownsrv[2]; static ID3D11Texture2D* DL_bias; static ID3D11RenderTargetView* DL_brtv; static ID3D11ShaderResourceView* DL_zsrv; static ID3D11Texture2D* DL_md; static ID3D11RenderTargetView* DL_mdrtv; static ID3D11Texture2D* DL_z2; static ID3D11RenderTargetView* DL_z2rtv; static ID3D11ShaderResourceView* DL_z2srv; static float DL_pz[2]; static uint64_t DL_mvok;   // DL_mvok: picture whose motion (DL.mv) is complete and follows the one before
static bool dl_make(Surf& scene) {
    uint32_t w = rnd(1920 * g_res), h = rnd(1080 * g_res); if (DL.out && DL.outw == w && DL.outh == h) { D3D11_TEXTURE2D_DESC d; DL.mv->GetDesc(&d); if (d.Width == scene.w && d.Height == scene.h) return true; }
    IUnknown** all[] = {(IUnknown**)&DL.out, (IUnknown**)&DL.mv, (IUnknown**)&DL.z, (IUnknown**)&DL.osrv, (IUnknown**)&DL.msrv, (IUnknown**)&DL.ortv, (IUnknown**)&DL.mrtv, (IUnknown**)&DL.zrtv, (IUnknown**)&DL_bias, (IUnknown**)&DL_brtv, (IUnknown**)&DL_zsrv, (IUnknown**)&DL_md, (IUnknown**)&DL_mdrtv, (IUnknown**)&DL_z2, (IUnknown**)&DL_z2rtv, (IUnknown**)&DL_z2srv, (IUnknown**)&DL_own[0], (IUnknown**)&DL_own[1], (IUnknown**)&DL_ownrtv[0], (IUnknown**)&DL_ownrtv[1], (IUnknown**)&DL_ownsrv[0], (IUnknown**)&DL_ownsrv[1]}; DL_pz[1] = 0; for (auto q : all) if (*q) { (*q)->Release(); *q = NULL; } DL.outw = w; DL.outh = h; DL.last = 0;
    auto mk = [&](uint32_t W, uint32_t H, DXGI_FORMAT f, UINT b, ID3D11Texture2D** t, ID3D11RenderTargetView** r, ID3D11ShaderResourceView** s) { D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = W; d.Height = H; d.MipLevels = d.ArraySize = 1; d.Format = f; d.SampleDesc.Count = 1; d.BindFlags = b | D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; return SUCCEEDED(dev->CreateTexture2D(&d, NULL, t)) && SUCCEEDED(dev->CreateRenderTargetView(*t, NULL, r)) && (!s || SUCCEEDED(dev->CreateShaderResourceView(*t, NULL, s))); };
    if (!mk(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_UNORDERED_ACCESS, &DL.out, &DL.ortv, &DL.osrv) || !mk(scene.w, scene.h, DXGI_FORMAT_R16G16B16A16_FLOAT, 0, &DL.mv, &DL.mrtv, &DL.msrv) || !mk(scene.w, scene.h, DXGI_FORMAT_R32_FLOAT, 0, &DL.z, &DL.zrtv, &DL_zsrv) || !mk(scene.w, scene.h, DXGI_FORMAT_R16G16_FLOAT, 0, &DL_md, &DL_mdrtv, NULL) || !mk(scene.w, scene.h, DXGI_FORMAT_R32_FLOAT, 0, &DL_z2, &DL_z2rtv, &DL_z2srv) || !mk(scene.w, scene.h, DXGI_FORMAT_R8_UNORM, 0, &DL_bias, &DL_brtv, NULL) || !mk(scene.w, scene.h, DXGI_FORMAT_R8_UNORM, 0, &DL_own[0], &DL_ownrtv[0], &DL_ownsrv[0]) || !mk(scene.w, scene.h, DXGI_FORMAT_R8_UNORM, 0, &DL_own[1], &DL_ownrtv[1], &DL_ownsrv[1])) return false;
    if (!DL.tried) { DL.tried = true; for (int i = 0; i < 3; i++) { ID3DBlob *b = NULL, *e = NULL; if (FAILED(D3DCompile(DL_SRC, strlen(DL_SRC), "dlss", NULL, NULL, i > 1 ? "vs" : i ? "psv" : "ps", i > 1 ? "vs_5_0" : "ps_5_0", 0, 0, &b, &e))) { if (e) logf_("[DLSS] %s\n", (char*)e->GetBufferPointer()); return false; } if (i > 1) dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &DL.vs); else dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, i ? &DL.psv : &DL.ps); b->Release(); }
        D3D11_BUFFER_DESC cd = {835 * 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}; dev->CreateBuffer(&cd, NULL, &DL.cb); }
    logf_("[DLSS] %s: scene %ux%u -> picture %ux%u\n", DL.opt == 1 ? "DLAA" : DL.opt == 2 ? "quality" : DL.opt == 3 ? "balanced" : "performance", scene.w, scene.h, w, h); return DL.ps && DL.psv && DL.cb && DL.vs;
}
static float DL_cb[835][4]; static uint64_t DL_prep;
static void dl_prepare() {   // pairs the objects once per picture
    if (DL_prep == g_frame || !dl_on() || DL.began != g_frame || g_cam.frame != g_frame) return; DL_prep = g_frame; memset(DL_cb[771], 0, 64 * 16); dl_match(DL_cb + 2);
}
static void dl_who() {   // log: how the objects of this picture were paired (knob 9 with fgshot)
    logf_("[DLWHO] frame %u objects %d paired %d new %d\n", (unsigned)g_frame, DL.n[DL.cur], DL.matched, DL.fresh);
    for (int i = 1; i <= DL.n[DL.cur]; i++) { const DObj& o = DL.obj[DL.cur][i]; const float (*R)[4] = (const float (*)[4])DL_cb + 2 + i * 3; if (o.draws < 3) continue; float w = o.m[11]; logf_("[DLWHO] %d draws %d mir %d link %d at %.2f %.2f %.2f | %.4f %.4f %.4f %.4f / %.4f %.4f %.4f %.4f\n", i, o.draws, (int)o.mir, o.link, o.m[3], o.m[7], w, R[0][0], R[0][1], R[0][2], R[0][3], R[1][0], R[1][1], R[1][2], R[1][3]); }
}
#include "post.inc"
static int DL_model = -1;   // --aimodel: 0 = NVIDIA's choice, 10-13 = model J, K, L, M (L and M: sharper, less ghosting; L is the slower one)
static bool DL_fast;   // set by the speed guard: model K, 1.3 ms a picture cheaper than M, but leaves small specks along the back of moving cars
static int dl_model() { if (DL_model < 0) { DL_model = (int)opt_real("--aimodel", 0, 0, 13); if (DL_model && DL_model < 10) DL_model = 0; } return DL_model; }
static int dl_preset() { return dl_model() ? dl_model() : DL.outh > 1440 ? 0 : DL_fast ? 11 : 13; }
static void DL_fresh(int id) { DL_cb[771 + (id >> 2)][id & 3] = 0.6f; }
// The finished scene, before the game copies it into its picture. Returns what to copy instead, NULL = the scene itself.
static ID3D11ShaderResourceView* dl_apply(Surf& scene) {
#ifdef HAVE_SL
    if (DL.frame == g_frame) return DL.scene == &scene ? DL.osrv : NULL; if (!dl_on() || DL.began != g_frame) return NULL;
    Surf* z = g_scene_ds; if (!z || !z->used || !z->zsrv || !z->ssrv || z->w != scene.w || z->h != scene.h || g_cam.frame != g_frame) return NULL;
    if (!dl_make(scene)) { DL.bad = true; logf_("[DLSS] cannot make its pictures: off\n"); d_drop_later = true; return NULL; }
    dl_prepare(); float (*cb)[4] = DL_cb; memcpy(cb[770], g_mirror, 16); const bool reset = DL.last + 1 != g_frame || !DL.camok[0]; DL.last = DL.frame = g_frame; DL.scene = &scene;
    cb[0][0] = g_cam.zo + g_cam.zs * g_cam.A; cb[0][1] = g_cam.zs * g_cam.B; cb[0][2] = DL.jx / scene.w; cb[0][3] = DL.jy / scene.h; cb[1][0] = (float)scene.w; cb[1][1] = (float)scene.h; cb[1][2] = DL_pz[0]; cb[1][3] = reset || (g_dbg && g_dbg->knob[9] == 4) ? 0 : DL_pz[1]; DL_pz[0] = cb[0][0]; DL_pz[1] = cb[0][1];
    { ID3D11Texture2D* a = DL.z; DL.z = DL_z2; DL_z2 = a; ID3D11RenderTargetView* b = DL.zrtv; DL.zrtv = DL_z2rtv; DL_z2rtv = b; ID3D11ShaderResourceView* e = DL_zsrv; DL_zsrv = DL_z2srv; DL_z2srv = e; }
    ctx->ClearState(); rctx->UpdateSubresource(DL.cb, 0, NULL, cb, 0, 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader(DL.vs, NULL, 0); ctx->PSSetConstantBuffers(0, 1, &DL.cb);
    ID3D11ShaderResourceView* in[3] = {z->zsrv, z->ssrv, DL_z2srv}; ctx->PSSetShaderResources(0, 3, in); D3D11_VIEWPORT vp = {0, 0, (float)scene.w, (float)scene.h, 0, 1};
    static int ow; ow ^= 1; ID3D11RenderTargetView* rt[5] = {DL.mrtv, DL.zrtv, DL_brtv, DL_mdrtv, DL_ownrtv[ow]}; ctx->PSSetShaderResources(3, 1, &DL_ownsrv[ow ^ 1]); ctx->OMSetRenderTargets(5, rt, NULL); ctx->RSSetViewports(1, &vp); ctx->PSSetShader(DL.ps, NULL, 0); ctx->Draw(3, 0); if (!reset) DL_mvok = g_frame;
    if (DL.view == 1) { vp.Width = (float)DL.outw; vp.Height = (float)DL.outh; ctx->OMSetRenderTargets(1, &DL.ortv, NULL); ctx->RSSetViewports(1, &vp); ctx->PSSetShader(DL.psv, NULL, 0); ctx->Draw(3, 0); ctx->ClearState(); return DL.osrv; }
    ctx->ClearState();
    { static int nl; if (nl < 40 && (nl < 6 || g_frame % 300 == 0)) { nl++; logf_("[DLSS] objects %d, paired %d, new %d, too many %d, camera %d mirror %d%s\n", DL.n[DL.cur], DL.matched, DL.fresh, DL.over, DL.camok[0], DL.camok[1], reset ? ", start" : ""); } }
    using namespace sl; ViewportHandle vh(0); static int so = -1, sm = -1; static uint32_t sw, sh; if (so != DL.opt || sm != dl_preset() || sw != DL.outw || sh != DL.outh) { DLSSOptions o; static const DLSSMode M[5] = {DLSSMode::eOff, DLSSMode::eDLAA, DLSSMode::eMaxQuality, DLSSMode::eBalanced, DLSSMode::eMaxPerformance}; o.mode = M[DL.opt]; o.outputWidth = DL.outw; o.outputHeight = DL.outh; o.colorBuffersHDR = Boolean::eFalse; o.dlaaPreset = o.qualityPreset = o.balancedPreset = o.performancePreset = (DLSSPreset)dl_preset();   // auto: model M leaves less behind moving cars; 0.3 ms more than NVIDIA's choice at 1440p, but 4 ms at 4K
         slDLSSSetOptions_(vh, o); sm = dl_preset(); so = DL.opt; sw = DL.outw; sh = DL.outh; }
    uint32_t fi = (uint32_t)g_frame; FrameToken* tk = NULL; if (slGetNewFrameToken_(tk, &fi) != Result::eOk || !tk) return NULL;
    Constants c; const float A = g_cam.A, B = g_cam.B; auto set = [](float4x4& m, float a, float b, float d, float e, float f, float g) { m[0] = {a, 0, 0, 0}; m[1] = {0, b, 0, 0}; m[2] = {0, 0, d, e}; m[3] = {0, 0, f, g}; };
    set(c.cameraViewToClip, 1 / g_cam.tx, 1 / g_cam.ty, A, 1, B, 0); set(c.clipToCameraView, g_cam.tx, g_cam.ty, 0, 1 / B, 1, -A / B); set(c.clipToLensClip, 1, 1, 1, 0, 0, 1); set(c.clipToPrevClip, 1, 1, 1, 0, 0, 1); set(c.prevClipToClip, 1, 1, 1, 0, 0, 1);
    c.jitterOffset = {DL.jx, DL.jy}; c.mvecScale = {1, 1}; c.cameraPinholeOffset = {0, 0}; c.cameraPos = {0, 0, 0}; c.cameraUp = {0, 1, 0}; c.cameraRight = {1, 0, 0}; c.cameraFwd = {0, 0, 1}; c.cameraNear = 0.1f; c.cameraFar = 10000; c.cameraFOV = 2 * atanf(g_cam.ty); c.cameraAspectRatio = 16 / 9.f;
    c.depthInverted = cb[0][1] > 0 ? Boolean::eTrue : Boolean::eFalse; c.cameraMotionIncluded = Boolean::eTrue; c.motionVectors3D = Boolean::eFalse; c.reset = reset ? Boolean::eTrue : Boolean::eFalse;
    Resource r0(ResourceType::eTex2d, scene.t, 0), r1(ResourceType::eTex2d, DL.z, 0), r2(ResourceType::eTex2d, DL_md, 0), r3(ResourceType::eTex2d, DL.out, 0), r4(ResourceType::eTex2d, DL_bias, 0); Extent ei = {0, 0, scene.w, scene.h}, eo = {0, 0, DL.outw, DL.outh}; const auto life = ResourceLifecycle::eValidUntilPresent;
    ResourceTag tg[5] = {{&r0, kBufferTypeScalingInputColor, life, &ei}, {&r1, kBufferTypeDepth, life, &ei}, {&r2, kBufferTypeMotionVectors, life, &ei}, {&r3, kBufferTypeScalingOutputColor, life, &eo}, {&r4, kBufferTypeBiasCurrentColorHint, life, &ei}}; const BaseStructure* ip[] = {&vh};
    AcquireSRWLockExclusive(&DL_lock); if (g_ctxmt) g_ctxmt->Enter(); Result e = slSetConstants_(c, *tk, vh); if (e == Result::eOk) e = slSetTagForFrame_(*tk, vh, tg, 5, rctx); if (e == Result::eOk) e = slEvaluateFeature_(kFeatureDLSS, *tk, ip, 1, rctx); if (g_ctxmt) g_ctxmt->Leave(); ReleaseSRWLockExclusive(&DL_lock); ctx->ClearState();
    if (e != Result::eOk) { static int bad; if (++bad > 5) { DL.bad = true; d_drop_later = true; logf_("[DLSS] failed (%d): off\n", (int)e); } DL.frame = 0; return NULL; }
    { static int left = 0; static uint32_t at; if (!(g_frame & 15) && GetFileAttributesA("dldump.txt") != INVALID_FILE_ATTRIBUTES) { DeleteFileA("dldump.txt"); left = 3; at = 0; } if (left > 0) { left--; char b[24]; snprintf(b, sizeof b, "dl_col%u", at); dl_dump(scene.t, b, 4); snprintf(b, sizeof b, "dl_out%u", at); dl_dump(DL.out, b, 4); snprintf(b, sizeof b, "dl_mv%u", at++); dl_dump(DL.mv, b, 4); logf_("[DLSS] saved picture %u: shift %g %g\n", at - 1, DL.jx, DL.jy); } }
    po_run(DL.osrv, DL_zsrv, cb[0], scene.w, scene.h, DL.outw, DL.outh, reset); return DL.osrv;
#else
    return NULL;
#endif
}
static ID3D11ShaderResourceView* dl_picture(Surf& s) {   // what a draw that reads the scene gets; in the pause menu the game shows the last scene again without drawing it
    return DL.frame && DL.frame == DL.began && DL.scene == &s && ((s.sfmt >> 12) & 0xF) == 3 && DL.osrv && dl_on() ? (PO.frame == DL.frame && PO.srv && DL.view != 1 ? PO.srv : DL.osrv) : s.srv;
}
static IDXGISwapChain1* dl_swapchain(IDXGISwapChain1* sc) {   // Streamline tidies up inside Present: hand over pictures through its wrapper as soon as it runs
#ifdef HAVE_SL
    static IDXGISwapChain1 *of, *w;  if (DL.state == 2 && of != sc) { of = sc; w = sc; sl::Result e = slUpgradeInterface_((void**)&w); logf_("[DLSS] present wrapper (%d)\n", (int)e); if (e != sl::Result::eOk || !w) w = sc; } if (w && of == sc) return w;
#endif
    return sc;
}
static void dl_present_lock(bool on) {
#ifdef HAVE_SL
    if (on) AcquireSRWLockExclusive(&DL_lock); else ReleaseSRWLockExclusive(&DL_lock);
#endif
}
static bool dl_active() { return DL.frame + 2 > g_frame && DL.frame; }   // the last picture went through DLSS: no other edge smoothing needed
// Reflex: the renderer waits here, after handing over a picture, for as long as the driver says the next one would only queue up. The game waits for the renderer, so it reads the controller later.
static double g_pace;   // seconds per picture of the game
static void dl_reflex_tick() {
#ifdef HAVE_SL
    if (dl_reflex() <= 0 && DL.state != 2) return; if (!DL.state) dl_start(); if (DL.state != 2 || !DL_rf) return; static int on; if (on != DL.rfx) { sl::ReflexOptions o; o.mode = DL.rfx == 2 ? sl::eLowLatencyWithBoost : DL.rfx ? sl::eLowLatency : sl::eOff; int e = (int)slReflexSetOptions_(o); on = DL.rfx; logf_("[REFLEX] mode %d (%d)\n", on, e); }
    if (!on || g_pace > 1 / 57.0) return;   // only shortens a queue: when the game cannot keep up anyway, waiting costs speed (London 56 to 52 fps)
    uint32_t fi = (uint32_t)g_frame; sl::FrameToken* tk = NULL; if (slGetNewFrameToken_(tk, &fi) == sl::Result::eOk && tk) slReflexSleep_(*tk);
#endif
}
