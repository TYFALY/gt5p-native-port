R"HLSL(
float3 dm_paint(float3 c) {   // goes into the car paint program of a damaged car, after the paint and before the sun in the lacquer
    if (!P_ok) return c;
    if (dm_c.x > 0) {   // damage: creases catch the light from above, scratches go through the paint to grey filler and metal
        float2 d; float s = dm_at(P_P, d), l = dot(c, float3(0.3, 0.59, 0.11));
        float e = dm_crease(P_P) - dm_crease(P_P + float3(d.x * 0.03, 0.05, d.y * 0.03)), k = saturate(length(fwidth(P_P)) * 25);
        c *= clamp(1 + 7 * e * min(s * 1.6, 1) * (1 - k), 0.25, 1.9);
        float2 q = float2(P_P.z + P_P.x * 0.7, P_P.y); float w = dm_n(float3(P_P * 2.3 + dm_c.y * 5)), a = 0; float2 r = float2(q.x * 0.97 + q.y * 0.24, q.y * 0.97 - q.x * 0.24);
        a = smoothstep(0.80, 0.92, dm_n(float3(q.x * 1.6, q.y * 85, dm_c.y))) + smoothstep(0.84, 0.93, dm_n(float3(r.x * 2.6, r.y * 120, dm_c.y + 9)));
        a = saturate(a) * smoothstep(0.62 - 0.35 * saturate(dm_c.x * 0.5 + s), 0.75, w + 0.25 * s) * saturate(s * 2.5 + 0.35 * dm_c.x) * smoothstep(1.25, 0.9, P_P.y);
        float b = smoothstep(0.66, 0.78, dm_n(P_P * float3(9, 14, 9) + dm_c.y) * 0.42 + dm_n(P_P * 34) * 0.33 + dm_n(P_P * 95) * 0.25 + 0.08 * s) * saturate(s * 1.6 - 0.65);   // paint gone altogether
        c = lerp(c, (max(l, 0.62 * max(c.r, max(c.g, c.b))) * 0.9 + 0.012).xxx * (0.7 + 0.5 * dm_n(P_P * 60)), max(a * 0.8, b * 0.8)); }
    return c;
}
)HLSL"
