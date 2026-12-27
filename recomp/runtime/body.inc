// A real rigid body for cars that are hit, slide sideways, lose a wheel or a tyre (crash.inc). It runs beside the game's own car, which stays on the ground:
// what walls, other cars and tyres do to the game's car goes into the body, and the body's wheel loads and scraping go back. Whether a car rocks, tips or rolls over comes out of this alone.
// Everything per kilogram. World: x, y ground, z up. Car: x right, y front, z up; columns of R = right, front, up.
struct Body {
    bool on; float R[3][3], x[3], v[3], w[3], pv[2], pw, t, calm, still, tilt, turned, climb, hz, hcg, roof, hw, hl, r0[3], load[4], ext[4], roll, yaw, hurt[8], scrape, soil, sag, bump[4]; int rolls;   // sag = how far the springs give under the car's own weight: soft in road cars, hard in racing cars
};
static float c_atan2(float y, float x) { float ax = __builtin_fabsf(x), ay = __builtin_fabsf(y), hi = ax > ay ? ax : ay; if (hi < 1e-9f) return 0; float a = (ax > ay ? ay : ax) / hi, s = a * a, r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a; if (ay > ax) r = 1.57079637f - r; if (x < 0) r = 3.14159274f - r; return y < 0 ? -r : r; }
static void b_cross(const float* a, const float* b, float* o) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }
static inline float b_dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static void b_out(const Body& b, const float* p, float* o) { for (int i = 0; i < 3; i++) o[i] = b.R[i][0] * p[0] + b.R[i][1] * p[1] + b.R[i][2] * p[2]; }
static void b_in(const Body& b, const float* p, float* o) { for (int i = 0; i < 3; i++) o[i] = b.R[0][i] * p[0] + b.R[1][i] * p[1] + b.R[2][i] * p[2]; }
static void b_axes(Body& b, float P, float Y, float Q) {   // as the game's 00625AC0
    const float sp = c_sin(P), cp = c_cos(P), sy = c_sin(Y), cy = c_cos(Y), sq = c_sin(Q), cq = c_cos(Q);
    b.R[0][0] = cq * cy - sq * sp * sy; b.R[1][0] = cq * sy + sq * sp * cy; b.R[2][0] = -sq * cp; b.R[0][1] = -cp * sy; b.R[1][1] = cp * cy; b.R[2][1] = sp;
    b.R[0][2] = sq * cy + cq * sp * sy; b.R[1][2] = sq * sy - cq * sp * cy; b.R[2][2] = cq * cp;
}
static void b_tidy(Body& b) {   // right angles and length 1 again
    float r[3], f[3], u[3]; for (int i = 0; i < 3; i++) { f[i] = b.R[i][1]; u[i] = b.R[i][2]; } float l = 1 / __builtin_sqrtf(b_dot(f, f)); for (float& a : f) a *= l;
    b_cross(f, u, r); l = 1 / __builtin_sqrtf(b_dot(r, r)); for (float& a : r) a *= l; b_cross(r, f, u); for (int i = 0; i < 3; i++) { b.R[i][0] = r[i]; b.R[i][1] = f[i]; b.R[i][2] = u[i]; }
}
static void b_kick(Body& b, const float* r, const float* J, bool yaw) {   // impulse J at r (from the centre of mass)
    float T[3], q[3]; b_cross(r, J, T); if (!yaw) T[2] = 0; b_in(b, T, q); const float I[3] = {b.hl * b.hl * 0.40f, b.hw * b.hw * 0.46f, b.hl * b.hl * 0.42f}; for (int i = 0; i < 3; i++) q[i] /= I[i]; b_out(b, q, T); for (int i = 0; i < 3; i++) { b.w[i] += T[i]; b.v[i] += J[i]; }
}
struct Ground { float p[3], n[3]; bool soft; };
static void b_start(Body& b, const float* v, float wz, float P, float Y, float Q, const Ground& g) {
    b.on = true; b_axes(b, P, Y, Q); for (int i = 0; i < 3; i++) { b.v[i] = v[i]; b.x[i] = g.p[i] + b.R[i][2] * b.hcg; } b.v[2] = -(g.n[0] * v[0] + g.n[1] * v[1]) / g.n[2]; b.w[0] = b.w[1] = 0; b.w[2] = wz; b.pv[0] = v[0]; b.pv[1] = v[1]; b.pw = wz;
    b.t = b.calm = b.still = b.tilt = b.turned = 0; b.roll = Q; b.yaw = Y; b.rolls = 0; for (int i = 0; i < 4; i++) { b.load[i] = 1; b.ext[i] = 0; }
}
// one step: wheel[w] = place of the hub in the car (origin on the ground, middle of the car), rad = its height at rest; gone = bits of missing wheels, flat = bits of flat tyres
static void b_step(Body& b, float dt, const Ground& g, const float wheel[4][3], uint32_t gone, uint32_t flat) {
    const int N = dt > 0.012f ? 6 : 4; const float h = dt / N, x0 = b.sag, ks = 9.81f * 0.25f / x0, cs = 0.55f * __builtin_sqrtf(ks), kb = 380, cb = 13; float ld[4] = {0, 0, 0, 0}; const float hw = b.hw, hl = b.hl, H = b.roof;
    const float pt[14][3] = {{-hw, hl * 0.86f, 0.24f}, {hw, hl * 0.86f, 0.24f}, {-hw, -hl * 0.88f, 0.26f}, {hw, -hl * 0.88f, 0.26f}, {-hw, 0, 0.17f}, {hw, 0, 0.17f}, {-hw * 0.93f, hl * 0.8f, H * 0.55f}, {hw * 0.93f, hl * 0.8f, H * 0.55f},
        {-hw * 0.93f, -hl * 0.86f, H * 0.68f}, {hw * 0.93f, -hl * 0.86f, H * 0.68f}, {-hw * 0.66f, hl * 0.14f, H}, {hw * 0.66f, hl * 0.14f, H}, {-hw * 0.66f, -hl * 0.40f, H * 0.98f}, {hw * 0.66f, -hl * 0.40f, H * 0.98f}};
    b.scrape = 0;
    for (int s = 0; s < N; s++) {
        float F[3] = {0, 0, -9.81f}, T[3] = {0, 0, 0}; float u[3] = {b.R[0][2], b.R[1][2], b.R[2][2]}; const float up = b_dot(u, g.n);
        auto height = [&](const float* r) { float d = 0; for (int i = 0; i < 3; i++) d += (b.x[i] + r[i] - g.p[i]) * g.n[i]; return d; };
        auto speed = [&](const float* r, float* o) { b_cross(b.w, r, o); for (int i = 0; i < 3; i++) o[i] += b.v[i]; };
        auto push = [&](const float* r, const float* f) { float q[3]; b_cross(r, f, q); for (int i = 0; i < 3; i++) { F[i] += f[i]; T[i] += q[i]; } };
        for (int i = 0; i < 4; i++) {
            if (gone >> i & 1) { b.ext[i] = 0; continue; } const float rad = wheel[i][2] - (flat >> i & 1 ? 0.07f : 0) + b.bump[i]; float p[3] = {wheel[i][0], wheel[i][1], wheel[i][2] - b.hcg}, r[3], q[3]; b_out(b, p, r);
            if (up > 0.25f) { const float c = rad - height(r) / up + x0; b.ext[i] = c < 0 ? -x0 : c > x0 + 0.06f ? 0.06f : c - x0;
                if (c > 0) { speed(r, q); const float sv = b_dot(q, g.n); float f = ks * c - cs * sv * (sv < 0 ? 0.65f : 1.35f); if (c > x0 + 0.07f) f += 9 * ks * (c - x0 - 0.07f); if (f > 0) { ld[i] += f / (9.81f * 0.25f * N); const float a[3] = {g.n[0] * f, g.n[1] * f, g.n[2] * f}; push(r, a); } } }
            else b.ext[i] = -x0;
            if (up < 0.6f) for (int e = 0; e < 2; e++) { float p2[3] = {wheel[i][0] + (wheel[i][0] > 0 ? 0.1f : -0.1f), wheel[i][1], (e ? wheel[i][2] * 1.9f : 0.05f) - b.hcg}; b_out(b, p2, r); const float d = height(r); if (d >= 0) continue;   // the side of a tyre on the ground
                speed(r, q); const float vn = b_dot(q, g.n); float f = -kb * d * 0.6f - cb * vn; if (f <= 0) continue; float a[3], l = 0; for (int j = 0; j < 3; j++) { q[j] -= vn * g.n[j]; l += q[j] * q[j]; } l = __builtin_sqrtf(l); for (int j = 0; j < 3; j++) a[j] = g.n[j] * f - q[j] * f * 0.85f / (l + 0.25f); push(r, a); }
        }
        for (int i = 0; i < 14; i++) { float p[3] = {pt[i][0], pt[i][1], pt[i][2] - b.hcg}, r[3], q[3]; b_out(b, p, r); const float d = height(r); if (d >= 0) continue; speed(r, q); const float vn = b_dot(q, g.n); float f = -kb * d - cb * vn; if (f <= 0) continue;
            float a[3], l = 0; for (int j = 0; j < 3; j++) { q[j] -= vn * g.n[j]; l += q[j] * q[j]; } l = __builtin_sqrtf(l); const float mu = g.soft ? 0.65f : 0.38f; for (int j = 0; j < 3; j++) a[j] = g.n[j] * f - q[j] * f * mu / (l + 0.25f); push(r, a); b.scrape += l * h;
            if (vn < -1.2f) { int z = (int)(c_atan2(pt[i][0] / hw, pt[i][1] / hl) * 1.2732395f + 8.5f) & 7; b.hurt[z] += -vn * h * 1.5f; } }
        const float I[3] = {hl * hl * 0.40f, hw * hw * 0.46f, hl * hl * 0.42f}; float wb[3], tb[3], o[3]; b_in(b, b.w, wb); b_in(b, T, tb);
        o[0] = (tb[0] - (I[2] - I[1]) * wb[1] * wb[2]) / I[0]; o[1] = (tb[1] - (I[0] - I[2]) * wb[2] * wb[0]) / I[1]; o[2] = (tb[2] - (I[1] - I[0]) * wb[0] * wb[1]) / I[2]; for (int i = 0; i < 3; i++) { wb[i] += o[i] * h; } { const float l = __builtin_sqrtf(b_dot(wb, wb)); if (l > 5.5f) { const float q = 1 - h * 1.6f * (l - 5.5f); for (float& a : wb) a *= q > 0.6f ? q : 0.6f; } } b_out(b, wb, b.w);
        for (int i = 0; i < 3; i++) b.v[i] += F[i] * h; b.x[2] += b.v[2] * h; b.x[0] += b.v[0] * h; b.x[1] += b.v[1] * h; b.turned += wb[1] * h;
        for (int k = 0; k < 3; k++) { float a[3] = {b.R[0][k], b.R[1][k], b.R[2][k]}, q[3], q2[3]; b_cross(b.w, a, q); b_cross(b.w, q, q2); for (int i = 0; i < 3; i++) b.R[i][k] += q[i] * h + q2[i] * h * h * 0.5f; } b_tidy(b);
    }
    for (int i = 0; i < 4; i++) b.load[i] = ld[i]; const float up = b.R[0][2] * g.n[0] + b.R[1][2] * g.n[1] + b.R[2][2] * g.n[2]; if (1 - up > b.tilt) b.tilt = 1 - up; b.t += dt;
}
