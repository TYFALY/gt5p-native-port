R"HLSL(
cbuffer DMG : register(b3) { float4 dm_a, dm_b, dm_c; };   // dents: front, front right, right ... clockwise; dm_c: scratches, number of the car, largest dent, near distance of the camera (negative)
float dm_h(float3 p) { p = frac(p * float3(0.1031, 0.1030, 0.0973)); p += dot(p, p.yxz + 33.33); return frac((p.x + p.y) * p.z); }
float dm_n(float3 p) { float3 i = floor(p), f = p - i; f *= f * (3 - 2 * f); return lerp(lerp(lerp(dm_h(i), dm_h(i + float3(1, 0, 0)), f.x), lerp(dm_h(i + float3(0, 1, 0)), dm_h(i + float3(1, 1, 0)), f.x), f.y), lerp(lerp(dm_h(i + float3(0, 0, 1)), dm_h(i + float3(1, 0, 1)), f.x), lerp(dm_h(i + float3(0, 1, 1)), dm_h(i + 1), f.x), f.y), f.z); }
float dm_at(float3 p, out float2 dir) {   // how much of a dent there is at p, and where it came from
    float2 q = float2(p.x / 0.88, -p.z / 2.15); float r = length(q) + 1e-4; q /= r; const float h = 0.70710678; float4 u = float4(q.y, (q.x + q.y) * h, q.x, (q.x - q.y) * h);
    float4 a = dm_a * saturate(u * 2 - 1), b = dm_b * saturate(-u * 2 - 1); float s = dot(a + b, 1); dir = float2(q.x, -q.y);
    return min(s, 1) * smoothstep(0.45, 1.0, r) * smoothstep(1.35, 0.75, p.y); }
float dm_crease(float3 p) { return dm_n(p * 3.1 + dm_c.y * 7) * 0.65 + dm_n(p * 7.7 + dm_c.y * 3) * 0.35; }
float3 dm_bend(float3 p) { if (dm_c.z <= 0) return p; float2 d; float s = dm_at(p, d); if (s <= 0) return p; float c = dm_crease(p); float k = smoothstep(0.35, 0.6, dm_n(p * 1.7 + dm_c.y * 11)); p.xz -= d * s * ((c - 0.36) * 0.17 * (0.35 + 0.65 * k) + 0.012); p.y -= s * 0.06 * (c - 0.5); return p; }
float dm_front(float3 p, float w) { if (dm_c.z <= 0 || w < 0.3) return 0; float2 d; float s = dm_at(p, d), e = min(0.09 * saturate(s * 3), w * 0.2); return dm_c.w * e / (w - e); }   // bent metal wins against the panels behind it, which stay where they are
)HLSL"
