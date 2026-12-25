R"HLSL(
// Clear-coat car paint. KIND: 2 = paint (colour from a table read by viewing angle), 1 = painted picture (race cars), 0 = glass, lamps, chrome. SUN = direction to the light.
#define COAT (((pad3.x >> 24) & 127) / 63.0)   // strength: --carpaint=0..2, 0 = the game's own paint
static float P_sh = 0, P_nv = 1, P_fl = 0; static float3 P_R = 0, P_P = 0, P_V = 0, P_N = 0; static bool P_ok = false;
float3 p_hash(float3 p) { p = frac(p * float3(0.1031, 0.1030, 0.0973)); p += dot(p, p.yxz + 33.33); return frac((p.xxy + p.yxx) * p.zyx); }
void p_init(inout float4 f[16]) {
    P_P = float3(f[7].w, f[8].w, f[9].w); P_ok = KIND && COAT > 0 && any(abs(P_P - 1) > 1e-3); f[7].w = f[8].w = f[9].w = 1;
    P_N = normalize(f[9].xyz + 1e-9); P_V = normalize(f[7].xyz + 1e-9); P_nv = saturate(dot(P_N, P_V));
}
float4 p_cube(float3 R, float4 c) {   // the game's own mirror strength is 3 % straight on and its surroundings stop at white: lacquer has more, and lamps and sky are brighter than white
    if (!P_ok) return c;
    float q = pow(1 - P_nv, 5), l = max(c.r, max(c.g, c.b)); c.rgb *= lerp(1, (0.065 + 0.935 * q) / (0.03 + 0.97 * q), COAT) * (1 + 2.5 * COAT * smoothstep(0.6, 1, l)); return c;
}
float4 p_albedo(float4 c) {   // metal flakes, only in paints whose table changes with the angle (metallic paint); as large as a pixel at least, fading with the distance
    if (!P_ok) return c;
    float w, h; T[0].GetDimensions(w, h); float3 a = T[0].SampleLevel(SM[0], float2(0.55, 0.5), 0).rgb, b = T[0].SampleLevel(SM[0], float2(0.98, 0.5), 0).rgb; float la = dot(a, 0.333), lb = dot(b, 0.333), m = saturate(abs(la - lb) / max(max(la, lb), 0.02) * 2.5 - 0.25);
    float px = max(length(ddx(P_P)), length(ddy(P_P))), e = max(log2(px / 0.0005), 0), s = 0.0005 * exp2(ceil(e)); float3 r = p_hash(floor(P_P / s) + 71); float k = COAT * m * saturate(1.15 - e * 0.35);
    float3 n = normalize(P_N + (r - 0.5) * 0.9); float t = saturate(dot(reflect(-P_V, n), SUN)), g = pow(t, 24) * P_sh;
    c.rgb *= 1 + k * ((r.x - 0.5) * 0.4 + 2 * g); P_fl = m; return c;
}
float3 carpaint(float3 c, float4 f[16], float2 px) {   // the lamp or sun itself in the lacquer
    if (!P_ok) return c;
    float t = saturate(dot(normalize(P_R + 1e-9), SUN)); return c + COAT * P_sh * (0.7 * pow(t, 2500) + 0.05 * pow(t, 250));
}
)HLSL"
