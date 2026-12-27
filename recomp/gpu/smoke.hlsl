R"HLSL(
// Tyre smoke and dust as small volumes (--smoke). The game draws a puff as a flat picture that faces the camera; here every pixel of it looks through a ball of drifting noise, lit by the sun.
// f[4].xy = 8 * number +- 1 (runtime/crash.inc rt_smoke_puff): x: puff 0..31 + 32 * radius in 1/8 m, y: 1 + age 0..63. tscale[12]: direction to the sun seen by the camera (right, up, forward), w = known.
Texture3D<float> SMN : register(t70);
float smn(float3 p) { return SMN.SampleLevel(SM[1], (frac(p) * 32 + 1) / 34, 0); }   // the sampler clamps: the picture has a border of one cell
float smd(float3 q, float3 o, float t, float fr) { float l = length(q); float n = smn(q * fr + o) * 0.55 + smn(q * fr * 2.3 + o.yzx) * 0.3 + smn(q * fr * 5.1 + o.zxy) * 0.15; return saturate((1 - l) * (1.9 - 0.7 * t) + (n - 0.62) * (3.4 + 1.8 * t)) * smoothstep(1, 0.55, l); }
bool smoke(float4 pos, float4 f[16], float scn, inout float4 col, float ga) {
  float2 c = f[4].xy, n = round(c / 8); if (n.x < 1 && n.y < 1) return false;   // a picture of the game itself
  float2 l = c - n * 8; float R = floor(n.x / 32) * 0.125 + 0.06, id = fmod(n.x, 32), t = (n.y - 1) / 63; float2 dx = ddx(c), dy = ddy(c); float2 rt = normalize(dx + float2(1e-9, 0)), up = -normalize(dy + float2(0, 1e-9));
  float r2 = dot(l, l); if (r2 >= 1) { col.a = 0; return true; }
  float w = pos.w, sw = (1 - pos.z) * w / max(1 - scn, 1e-7), h = sqrt(1 - r2), z0 = max(-h, (0.25 - w) / R), z1 = min(h, (sw - w) / R); if (z1 <= z0) { col.a = 0; return true; }
  float3 o = float3(id * 0.37, id * 0.61 - t * 0.5, id * 0.23 + t * 0.35); float fr = 0.24 + 0.05 * min(R, 3); float3 L = float3(rt * tscale[12].x + up * tscale[12].y, tscale[12].z);
  float j = frac(52.9829189 * frac(dot(pos.xy, float2(0.06711056, 0.00583715)))), st = 2 * h / 5, T = 1, s = 0, near = smoothstep(0.8, 11, w);
  [loop] for (int i = 0; i < 5; i++) { float z = -h + (i + j) * st; if (z < z0 || z > z1) continue; float3 q = float3(l, z); float d = smd(q, o, t, fr); if (d <= 0.004) continue;
    float3 ql = q + L * 0.4; float dl = saturate((1 - length(ql)) * 1.6 + (smn(ql * fr + o) - 0.5) * 2.2), a = 1 - exp(-d * st * 2.6); s += T * a * lerp(0.55, 0.36 + 0.5 * exp(-dl * 2.2), tscale[12].w); T *= 1 - a; }
  float a = 1 - T; if (a < 0.002) { col.a = 0; return true; } float body = saturate(1.25 * pow(max(ga, 1e-4), 0.55)); a = 1 - pow(1 - a, 0.35 + 1.9 * body); col.a = a * saturate(body * 1.6) * near; col.rgb *= s / (1 - T);
  float gr = dot(col.rgb, float3(0.3, 0.55, 0.15)); if (col.b > col.r) col.rgb = lerp(col.rgb, gr * float3(0.99, 1, 1.03), 0.85); return true; }   // smoke is grey: light from the sky alone made it bright blue
)HLSL"
