// Hardware ray tracing passes of --rtgi (see dxr.inc). Compile with: python tools/dxilc.py
// All positions are view space in metres: x right, y up, z forward. The triangles are the ones the game drew this frame.
// ENTRY gbuf
// ENTRY nrm
// ENTRY ao
// ENTRY refl
// ENTRY blura
// ENTRY blurr
#define RS "RootFlags(CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED), CBV(b0), RootConstants(num32BitConstants=8, b1), SRV(t0), SRV(t1), SRV(t2), UAV(u0), StaticSampler(s0, filter=FILTER_MIN_MAG_LINEAR_MIP_POINT, addressU=TEXTURE_ADDRESS_CLAMP, addressV=TEXTURE_ADDRESS_CLAMP)"
struct CB { float2 tan; float2 dim; float2 inv; float str; uint ndraw; float3 up; uint nrays; float4 mir; float4 gnd; float4 rep; uint nref; float skyw, sunk, x1; };
ConstantBuffer<CB> c : register(b0);
cbuffer P : register(b1) { uint i0, i1, i2, o0, o1, step, p6, p7; };
RaytracingAccelerationStructure AS : register(t0);
ByteAddressBuffer V : register(t1);          // stream output: x, y, w of every vertex in clip space
StructuredBuffer<uint2> D : register(t2);    // per draw: first triangle, flags (1 = has an environment map: paint, glass, chrome)
RWStructuredBuffer<uint> ST : register(u0);  // per draw: sum of the visible screen colour (r, g, b, count); the last entry is the whole picture
SamplerState ln : register(s0);
float lum(float3 x) { return dot(x, float3(0.3, 0.6, 0.1)); }
float3 at(float2 uv, float z) { return float3((uv.x * 2 - 1) * c.tan.x * z, (1 - uv.y * 2) * c.tan.y * z, z); }
float2 proj(float3 q) { return float2(q.x / (c.tan.x * q.z) * 0.5 + 0.5, 0.5 - q.y / (c.tan.y * q.z) * 0.5); }
bool inmir(float2 uv) { return uv.x > c.mir.x && uv.y > c.mir.y && uv.x < c.mir.z && uv.y < c.mir.w; }
bool skip(float z, float2 uv) { return z > 250 || z < 0.25 || inmir(uv); }
uint draw_of(uint tri) { uint lo = 0, hi = c.ndraw; while (hi - lo > 1) { uint m = (lo + hi) >> 1; if (D[m].x <= tri) lo = m; else hi = m; } return lo; }
float3 vtx(uint i) { float3 v = asfloat(V.Load3(i * 12)); return float3(v.xy * c.tan, v.z); }
float3 tri_n(uint t) { float3 a = vtx(t * 3); return cross(vtx(t * 3 + 1) - a, vtx(t * 3 + 2) - a); }
// average colour of the sky in this picture (entry ndraw + 1); x < 0: none in view
float3 sky_of() { uint k = (c.ndraw + 1) * 4, n = ST[k + 3]; return n > 60 ? float3(ST[k], ST[k + 1], ST[k + 2]) / (n * 255.0) : -1; }
float3 avg_of(uint d) { uint n = ST[d * 4 + 3]; float3 s = float3(ST[d * 4], ST[d * 4 + 1], ST[d * 4 + 2]); return n > 3 ? s / (n * 255.0) : -1; }
uint hash(uint2 p) { uint h = p.x * 0x9E3779B1u ^ p.y * 0x85EBCA77u; h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; return h ^ h >> 15; }
static const float BAYER[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
// colour of a point found by a ray: what the screen shows there, else the average visible colour of the same object
float3 radiance(float3 h, uint tri, float3 from) {
  Texture2D<float4> S = ResourceDescriptorHeap[i0]; RWTexture2D<float4> G = ResourceDescriptorHeap[i1];
  if (h.z > 0.1) { float2 uv = proj(h); if (all(uv > 0) && all(uv < 1) && !inmir(uv)) { float z = G[uint2(uv * c.dim)].w; if (abs(z - h.z) < 0.02 * h.z + 0.03) return S.SampleLevel(ln, uv, 0).rgb; } }
  float3 n = normalize(tri_n(tri) + 1e-12); if (dot(n, h - from) > 0) n = -n;   // not on screen: a guess from the object's visible part, darker where the surface faces down
  float k = lerp(0.2, 0.8, saturate(dot(n, c.up) * 0.5 + 0.6)); float3 a = avg_of(draw_of(tri)); if (a.x >= 0) return a * k;
  a = avg_of(c.ndraw); return a.x >= 0 ? a * 0.5 * k : 0.1; }

// visible surface: exact normal and object from a camera ray, depth-buffer normal where the ray tracer has no such surface (trees, fences, glass)
[RootSignature(RS)] [numthreads(8, 8, 1)] void gbuf(uint2 px : SV_DispatchThreadID) {
  if (any(px >= uint2(c.dim))) return;
  Texture2D<float> Z = ResourceDescriptorHeap[i1]; Texture2D<float4> S = ResourceDescriptorHeap[i0]; RWTexture2D<float4> G = ResourceDescriptorHeap[o0]; RWTexture2D<uint> M = ResourceDescriptorHeap[o1];
  float2 uv = (px + 0.5) * c.inv; float z = Z[px];
  if (z > 250 && !inmir(uv) && dot(normalize(at(uv, 1)), c.up) > 0.12 && ((px.x | px.y) & 3) == 0) { uint3 s = uint3(S[px].rgb * 255); uint k = (c.ndraw + 1) * 4; InterlockedAdd(ST[k], s.x); InterlockedAdd(ST[k + 1], s.y); InterlockedAdd(ST[k + 2], s.z); InterlockedAdd(ST[k + 3], 1); }
  if (skip(z, uv)) { G[px] = float4(0, 0, -1, z); M[px] = 0; return; }
  float3 d = at(uv, 1), N; uint m = 0;
  RayQuery<RAY_FLAG_FORCE_OPAQUE> q; RayDesc r; r.Origin = 0; r.Direction = d; r.TMin = z * 0.97 - 0.02; r.TMax = z * 1.03 + 0.02; q.TraceRayInline(AS, 0, 255, r); q.Proceed();
  if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) { uint t = q.CommittedPrimitiveIndex(), dr = draw_of(t); N = tri_n(t); m = 1 + dr;
    if (((px.x | px.y) & 1) == 0) { uint3 s = uint3(S[px].rgb * 255); uint k = dr * 4, g = c.ndraw * 4;
      InterlockedAdd(ST[k], s.x); InterlockedAdd(ST[k + 1], s.y); InterlockedAdd(ST[k + 2], s.z); InterlockedAdd(ST[k + 3], 1);
      if (((px.x | px.y) & 7) == 0) { InterlockedAdd(ST[g], s.x); InterlockedAdd(ST[g + 1], s.y); InterlockedAdd(ST[g + 2], s.z); InterlockedAdd(ST[g + 3], 1); } } }
  else { float3 P = at(uv, z); int2 e = int2(1, 0), hi = int2(c.dim) - 1; int2 p = px;
    float3 a = at(uv + c.inv * e.xy, Z[min(p + e.xy, hi)]) - P, b = P - at(uv - c.inv * e.xy, Z[max(p - e.xy, 0)]); if (abs(a.z) > abs(b.z)) a = b;
    float3 f = at(uv + c.inv * e.yx, Z[min(p + e.yx, hi)]) - P, g = P - at(uv - c.inv * e.yx, Z[max(p - e.yx, 0)]); if (abs(f.z) > abs(g.z)) f = g;
    N = cross(a, f); }
  N = normalize(N + float3(0, 0, -1e-12)); if (dot(N, d) > 0) N = -N;
  G[px] = float4(N, z); M[px] = m; }

// smooth the facets of car bodies, so that they reflect like a curved surface
[RootSignature(RS)] [numthreads(8, 8, 1)] void nrm(uint2 px : SV_DispatchThreadID) {
  if (any(px >= uint2(c.dim))) return;
  RWTexture2D<float4> G = ResourceDescriptorHeap[i1], O = ResourceDescriptorHeap[o0]; RWTexture2D<uint> M = ResourceDescriptorHeap[i2];
  float4 g = G[px]; uint m = M[px]; if (!m || !(D[m - 1].y & 1)) { O[px] = g; return; }
  float3 n = g.xyz; int s = step;
  for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) { int2 p = int2(px) + int2(x, y) * s; if (any(p < 0) || any(p >= int2(c.dim))) continue; float4 q = G[p];
    float k = saturate(1 - abs(q.w - g.w) / (0.02 * g.w + 0.02)) * smoothstep(0.80, 0.97, dot(q.xyz, g.xyz)) * exp(-(x * x + y * y) / 5.0); n += q.xyz * k; }
  O[px] = float4(normalize(n), g.w); }

// ambient light: rgb = bounced light, a = how much of the surroundings is open
[RootSignature(RS)] [numthreads(8, 8, 1)] void ao(uint2 px : SV_DispatchThreadID) {
  if (any(px >= uint2(c.dim))) return;
  Texture2D<float4> S = ResourceDescriptorHeap[i0]; RWTexture2D<float4> G = ResourceDescriptorHeap[i1], O = ResourceDescriptorHeap[o0];
  float2 uv = (px + 0.5) * c.inv; float4 g = G[px]; if (skip(g.w, uv)) { O[px] = float4(0, 0, 0, 1); return; }
  float3 P = at(uv, g.w), N = g.xyz, T = normalize(abs(N.y) < 0.9 ? cross(N, float3(0, 1, 0)) : cross(N, float3(1, 0, 0))), B = cross(N, T);
  float R = clamp(g.w * 0.25, 2.5, 6.0), occ = 0; float3 gi = 0; uint cell = (px.y & 3) * 4 + (px.x & 3), n = c.nrays;
  float r0 = (hash(px >> 2) & 0xFFFF) / 65536.0; P += N * (0.003 * g.w + 0.006) - normalize(P) * 0.001 * g.w;
  for (uint i = 0; i < n; i++) { float k = BAYER[cell] + i * 16; float u = frac((k + 0.5) / (16 * n)), ph = 6.2831853 * frac(k * 0.61803399 + r0 * 0.0 + 0.37 * i), sr = sqrt(u);
    float3 L = T * (cos(ph) * sr) + B * (sin(ph) * sr) + N * sqrt(1 - u);
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q; RayDesc r; r.Origin = P; r.Direction = L; r.TMin = 0; r.TMax = R; q.TraceRayInline(AS, 0, 255, r); q.Proceed();
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) { float t = q.CommittedRayT(), w = 1 - t / R; w = w * (2 - w); occ += w; gi += radiance(P + L * t, q.CommittedPrimitiveIndex(), P) * w; } }
  float fade = saturate((250 - g.w) / 120) * smoothstep(0.9, 2.2, g.w); float3 own = S[px].rgb; gi /= n;   // not in the own cockpit: lit displays went dark
  gi = lerp(lum(gi).xxx, gi, 0.2);   // mostly brightness: added to a display-encoded picture, a full tint painted red cars onto the road
  occ *= 1 - c.sunk * smoothstep(0.3, 0.9, lum(own));   // bright = lit by the sun, which this shade does not touch
  O[px] = float4(gi * (own * c.rep.z + 0.01) * fade, 1 - occ / n * fade); }

// mirror and glossy reflections: rgb = light to add, a = how much of the game's own colour it replaces (paint: its fixed environment picture); second output = blur radius in pixels
[RootSignature(RS)] [numthreads(8, 8, 1)] void refl(uint2 px : SV_DispatchThreadID) {
  if (any(px >= uint2(c.dim))) return;
  RWTexture2D<float4> G = ResourceDescriptorHeap[i1], O = ResourceDescriptorHeap[o0]; RWTexture2D<uint> M = ResourceDescriptorHeap[i2]; RWTexture2D<float> H = ResourceDescriptorHeap[o1];
  float2 uv = (px + 0.5) * c.inv; float4 g = G[px]; O[px] = 0; H[px] = 0; uint m = M[px]; if (!m || skip(g.w, uv) || g.w > 150) return;
  bool paint = D[m - 1].y & 1; float3 P = at(uv, g.w), N = g.xyz, E = normalize(P); float cosv = saturate(-dot(E, N)), f5 = pow(1 - cosv, 5), w, rough;
  if (paint) { w = min(c.gnd.w + 0.4 * f5, 0.12); rough = 0.004; }   // clear coat: 4 % straight on. Limit: decals must stay readable, and shop windows share the flag, at a flat angle the mirror image wiped out what is behind the glass
   else { Texture2D<float4> S = ResourceDescriptorHeap[i0]; float3 own = S[px].rgb; float up = smoothstep(0.90, 0.99, dot(N, c.up)) * (1 - smoothstep(0.25, 0.5, (own.g - own.b) / (lum(own) + 0.03)));   // not on grass and sand
    w = up * (c.gnd.x + c.gnd.y * f5); rough = c.gnd.z; }
  if (!paint && dot(N, c.up) > 0.9 && w > 0.004) H[px] = 2.5;   // ground: blur everywhere, also where this ray finds nothing
  if (w < (paint ? 0.02 : 0.004)) return;
  float3 R0 = reflect(E, N), T = normalize(cross(R0, abs(R0.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0))), B = cross(R0, T), sky = sky_of(), sum = 0; float hits = 0, far = 0; uint cell = (px.y & 3) * 4 + (px.x & 3), n = paint ? 1 : c.nref;
  for (uint i = 0; i < n; i++) {   // the 4x4 pattern and the rays of one pixel together fill the cone of the rough surface evenly
    float k = BAYER[cell] + i * 16, a = 6.2831853 * frac(k * 0.61803399), s = rough * sqrt((k + 0.5) / (16 * n)); float3 R = normalize(R0 + T * cos(a) * s + B * sin(a) * s); if (dot(R, N) < 0.01) R = normalize(R + N * (0.02 - dot(R, N)));
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q; RayDesc r; r.Origin = P + N * (0.003 * g.w + 0.01); r.Direction = R; r.TMin = 0; r.TMax = 300; q.TraceRayInline(AS, 0, 255, r); q.Proceed();
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) { float t = q.CommittedRayT(); sum += radiance(r.Origin + R * t, q.CommittedPrimitiveIndex(), r.Origin); hits += 1; far += t; }
    else if (!paint && sky.x >= 0) { sum += sky * c.skyw; hits += c.skyw; far += 60; } }   // open sky on the road; paint keeps the game's own sky picture
  if (hits <= 0) return;
  far /= n; w *= saturate((150 - g.w) / 60) / n; O[px] = float4(sum * w, hits * w * c.rep[paint ? 0 : 1]); H[px] = clamp(rough * far / (far + g.w) * c.dim.x / (2 * c.tan.x), paint ? 0.5 : 1.5, 12); }

float edge(float4 q, float4 g, float3 P, float2 uv) { return exp(-abs(dot(g.xyz, at(uv, q.w) - P)) / (0.004 * g.w + 0.01)) * pow(saturate(dot(q.xyz, g.xyz)), 8); }
[RootSignature(RS)] [numthreads(8, 8, 1)] void blura(uint2 px : SV_DispatchThreadID) {
  if (any(px >= uint2(c.dim))) return;
  RWTexture2D<float4> I = ResourceDescriptorHeap[i0], G = ResourceDescriptorHeap[i1], O = ResourceDescriptorHeap[o0];
  float2 uv = (px + 0.5) * c.inv; float4 g = G[px]; if (skip(g.w, uv)) { O[px] = I[px]; return; }
  float3 P = at(uv, g.w); float4 s = 0; float w = 0; int st = step;
  // first pass: a plain 4x4 box covers the ray pattern exactly once; later passes widen it (13 taps in a diamond)
  bool box = st == 1; int lo = -2, hi = box ? 1 : 2;
  for (int y = lo; y <= hi; y++) for (int x = lo; x <= hi; x++) { if (!box && abs(x) + abs(y) > 2) continue; int2 p = int2(px) + int2(x, y) * st; if (any(p < 0) || any(p >= int2(c.dim))) continue;
    float k = edge(G[p], g, P, (p + 0.5) * c.inv) * (box ? 1 : exp(-(x * x + y * y) / 4.0)) + 1e-6; s += I[p] * k; w += k; }
  O[px] = s / w; }
[RootSignature(RS)] [numthreads(8, 8, 1)] void blurr(uint2 px : SV_DispatchThreadID) {
  if (any(px >= uint2(c.dim))) return;
  RWTexture2D<float4> I = ResourceDescriptorHeap[i0], G = ResourceDescriptorHeap[i1], O = ResourceDescriptorHeap[o0]; RWTexture2D<float> H = ResourceDescriptorHeap[i2];
  float2 uv = (px + 0.5) * c.inv; float4 g = G[px], own = I[px];
  float rad = H[px]; if (skip(g.w, uv)) { O[px] = 0; return; } if (rad < 0.8) { O[px] = own; return; }
  float3 P = at(uv, g.w); float4 s = 0; float w = 0; bool box = step == 1; int lo = -2, hi = box ? 1 : 2, sp = box ? 1 : max(1, int(rad * (step == 2 ? 0.17 : 0.42) + 0.5));   // box first (one full ray pattern), then wider in two steps, as far as the reflection is blurred
  for (int y = lo; y <= hi; y++) for (int x = lo; x <= hi; x++) { if (!box && abs(x) + abs(y) > 2) continue; int2 p = int2(px) + int2(x, y) * sp; if (any(p < 0) || any(p >= int2(c.dim))) continue;
    float k = edge(G[p], g, P, (p + 0.5) * c.inv) * (box ? 1 : exp(-(x * x + y * y) / 4.0)) + 1e-6; s += I[p] * k; w += k; }
  O[px] = s / w; }
