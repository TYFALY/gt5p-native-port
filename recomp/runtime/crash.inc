// Crashes and smoke of races. --crashes=N (ini crashes=N): 0 as on the console, 1 dents, scratches, roll-overs, lost wheels, and now and then a computer car that blows a tyre, spins or
// breaks down with smoke, 2 the player's car can lose wheels too. --smoke=1: the game's tyre smoke and dust as volumes (the renderer draws them, gpu/smoke.hlsl).
// Hooks (build.sh): rt_crash_step before each step of the race world (0060B210), rt_crash_input after a car's driver was asked (006162E0), rt_crash_grip before the tyre forces (0060F530),
// rt_crash_look after the game copied a car's place for drawing (0053C100), rt_smoke_draw before the smoke of one view is drawn (00630928), rt_smoke_puff around one puff (0062F040).
// Physics axes: x, y on the ground, z up. Drawing axes: x, z up, -y; the front of a car is -z there.
PPU_DECL(0060A358); PPU_DECL(0060A438); PPU_DECL(0062EA40); PPU_DECL(0062F040); PPU_DECL(0053C100); PPU_DECL(009C0110); PPU_DECL(009BE728);
struct CrashCar {
    uint32_t car, seen; float v[3], p[3], imp, id[2], cool, age, run;   // seen: step it was last alive; imp: speed lost in this hit, id: direction it came from (car axes: right, front)
    float spin, spins, dead, smoke, blow; int blown; uint32_t lost;     // spin: seconds left and its sign; dead: engine gone since; blown: wheel 1..4 flat; lost: bits of wheels that came off
    float ft, fT, fa, fh; bool roof;                                    // roll-over: time, length, whole angle, height of the hops; roof = it stays on its roof
    struct { float p[3], v[3], a, w; bool on; } fly[4]; float hdg;
};
static CrashCar g_cc[32]; static uint32_t g_cstep, g_crng = 2463534242u; static float g_cdt = 0.0166f;
struct PuffReq { float p[3], v[3], s0, s1, life, a; uint32_t rgb; }; static PuffReq g_pq[64]; static volatile uint32_t g_pq_w, g_pq_r;
static inline float c_rnd() { g_crng ^= g_crng << 13; g_crng ^= g_crng >> 17; g_crng ^= g_crng << 5; return (float)(g_crng >> 8) / 16777216.0f; }
static float c_sin(float x) { x = x * 0.15915494f; x -= __builtin_floorf(x + 0.5f); float y = 8 * x * (1 - 2 * __builtin_fabsf(x)); return y * (0.775f + 0.225f * __builtin_fabsf(y)); }
static float c_cos(float x) { return c_sin(x + 1.5707963f); }
static float c_len(const float* v) { return __builtin_sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
static void c_log(const char* what, int i, float x) { static uint32_t n; if (n++ > 200) return; rt_print("[CRASH2] car "); rt_print_dec((uint64_t)i); rt_print(" "); rt_print(what); rt_print(" "); rt_print_dec((uint64_t)(x < 0 ? -x : x)); rt_print("\n"); }
static void c_puff(const float* p, const float* v, float s0, float s1, float life, float a, uint32_t rgb) {   // place in physics axes
    uint32_t w = g_pq_w; if (w - g_pq_r >= 64) return; PuffReq& q = g_pq[w & 63]; for (int i = 0; i < 3; i++) { q.p[i] = p[i]; q.v[i] = v[i]; } q.s0 = s0; q.s1 = s1; q.life = life; q.a = a; q.rgb = rgb; __atomic_store_n(&g_pq_w, w + 1, __ATOMIC_RELEASE); }
static void c_wheel_off(CrashCar& k, uint8_t* m, uint32_t st, int w, float side) {
    if (k.lost & 1 << w) return; k.lost |= 1 << w; auto& f = k.fly[w]; float c = c_cos(k.hdg), s = c_sin(k.hdg);   // front of the car = (-s, c), right = (c, s)
    float x = w & 1 ? 0.75f : -0.75f, y = w < 2 ? 1.3f : -1.3f; f.p[0] = k.p[0] + c * x - s * y; f.p[1] = k.p[1] + s * x + c * y; f.p[2] = k.p[2] + 0.32f;
    float o = (w & 1 ? 1.f : -1.f) * (2 + 4 * c_rnd()) + side; for (int i = 0; i < 2; i++) f.v[i] = k.v[i] * (0.8f + 0.35f * c_rnd()) + (i ? s : c) * o; f.v[2] = 3.5f + 4 * c_rnd(); f.a = 0; f.w = 8 + 16 * c_rnd(); f.on = true;
}
static void c_flip(CrashCar& k, float sgn, float v, bool player) {
    if (k.fT > 0) return; int half = v > 35 ? 4 : 2; k.roof = !player && c_rnd() < 0.45f; if (k.roof) half += 1; k.fa = sgn * 3.14159265f * half; k.fT = 0.62f * half; k.ft = 0; k.fh = 0.35f + v * 0.022f; }
void rt_crash_step(PPUContext& c0, uint8_t* m, uint32_t world) {
    if (!g_dbg.crash) return; g_cstep++; const float dt = g_cdt = 1.0f / (float)g_race_hz; PPUContext c = c0; const int n = (int)ld32(m, world + 8); uint32_t t = g_dbg.knob[12]; if (t) g_dbg.knob[12] = 0;
    { static bool sd; if (!sd) { sd = true; int64_t q; QueryPerformanceCounter(&q); g_crng ^= (uint32_t)q * 2654435761u; if (!g_crng) g_crng = 1; } }
    for (int i = 0; i < n && i < 32; i++) {
        c.r[3] = world; c.r[4] = i; f_0060A358(c, m); if (!ld32(m, (uint32_t)c.r[3] + 8)) continue; c.r[3] = world; c.r[4] = i; f_0060A438(c, m); const uint32_t car = (uint32_t)c.r[3], st = ld32(m, car + 0xC); CrashCar& k = g_cc[i];
        float v[3], p[3], ip[3]; for (int a = 0; a < 3; a++) { v[a] = (float)ldf32(m, st + 0x6A0 + a * 4); p[a] = (float)ldf32(m, st + 0x14 + a * 4); ip[a] = p[a] - k.p[a]; }
        const bool ai = (uint8_t)(ld8(m, st + 3) - 1) < 2;
        if (k.car != car || g_cstep - k.seen > 2 || c_len(ip) > c_len(v) * dt * 3 + 3) { bool keep = k.car == car && g_cstep - k.seen <= 2; if (!keep) { uint8_t* z = (uint8_t*)&k; for (uint32_t b = 0; b < sizeof k; b++) z[b] = 0; auto& d = g_dbg.cars[i]; for (float& x : d.dent) x = 0; d.scratch = 0; d.seq++; } k.car = car; k.age = keep ? 1.f : 0.f; k.imp = 0; for (int a = 0; a < 3; a++) k.v[a] = v[a]; }
        k.seen = g_cstep; k.age += dt; if (k.cool > 0) k.cool -= dt; k.hdg = (float)ldf32(m, st + 0x6D8); const float sp = c_len(v), s = c_sin(k.hdg), co = c_cos(k.hdg); if (sp > 12) k.run += dt;
        float dv[3] = {v[0] - k.v[0], v[1] - k.v[1], 0}; const float hit = c_len(dv); const bool player = !ai;
        if (k.age > 2 && hit > 0.6f && hit < 90) { k.imp += hit; k.id[0] += dv[0] * co + dv[1] * s; k.id[1] += -dv[0] * s + dv[1] * co; }
        else if (k.imp > 0) {   // the hit is over: what did it do?
            const float e = k.imp, x = -k.id[0], y = -k.id[1], l = __builtin_sqrtf(x * x + y * y) + 1e-4f; k.imp = 0; k.id[0] = k.id[1] = 0;
            if (e > 1.6f && k.cool <= 0) { k.cool = 0.25f; auto& d = g_dbg.cars[i]; const float a = (e - 1.2f) / 14; c_log("hit m/s", i, e);
                for (int z = 0; z < 8; z++) { float g = z * 0.78539816f, f = (x * c_sin(g) + y * c_cos(g)) / l; f = f < 0.5f ? 0 : (f - 0.5f) * 2; d.dent[z] += (a > 0.8f ? 0.8f : a) * f; if (d.dent[z] > 1) d.dent[z] = 1; } d.scratch += a * 0.6f + 0.05f; if (d.scratch > 1) d.scratch = 1; d.seq++;
                const int w = (y > 0 ? 0 : 2) + (x > 0 ? 1 : 0); if (e > 11 && (ai || g_dbg.crash > 1) && __builtin_fabsf(x) > 0.25f * l) c_wheel_off(k, m, st, w, x > 0 ? 2 : -2);
                if (__builtin_fabsf(x) > 0.55f * l ? e > 9 : e > 20) c_flip(k, x > 0 ? -1.f : 1.f, sp + e * 0.5f, player); }
        }
        if ((ai || g_dbg.crash > 1) && k.run > 15 && sp > 18 && k.fT <= 0 && !k.dead && !k.blown && k.spin <= 0 && c_rnd() < dt / 1500.f) { float q = c_rnd(); t = q < 0.4f ? 100 + i : q < 0.72f ? 200 + i : 300 + i; }
        if (t && (int)(t % 100) == i) { uint32_t kd = t / 100; c_log(kd == 1 ? "spins" : kd == 2 ? "blows a tyre" : kd == 3 ? "breaks down" : kd == 4 ? "rolls over" : kd == 5 ? "loses a wheel" : "is hit", i, sp);
            if (kd == 1) { k.spin = 1.3f; k.spins = c_rnd() < 0.5f ? -1.f : 1.f; } if (kd == 2) { k.blown = 1 + (int)(c_rnd() * 3.99f); if (ai && sp > 45 && c_rnd() < 0.4f) c_flip(k, k.blown & 1 ? -1.f : 1.f, sp, player); } if (kd == 3) k.dead = 0.001f;
            if (kd == 4) c_flip(k, c_rnd() < 0.5f ? -1.f : 1.f, sp, player); if (kd == 5) c_wheel_off(k, m, st, (int)(c_rnd() * 3.99f), 0); if (kd == 6) { auto& d = g_dbg.cars[i]; for (float& x : d.dent) x = 0.7f; d.scratch = 1; d.seq++; }
            if (kd == 7) { bool on = k.car == car; uint8_t* z = (uint8_t*)&k; for (uint32_t b = 0; b < sizeof k; b++) z[b] = 0; k.car = car; k.seen = g_cstep; auto& d = g_dbg.cars[i]; for (float& x : d.dent) x = 0; d.scratch = 0; d.seq++; } t = 0; }
        if (k.spin > 0) { k.spin -= dt; float r = (float)ldf32(m, st + 0x6CC); if (k.spin > 0.7f && r * k.spins < 3.2f) stf32(m, st + 0x6CC, r + k.spins * dt * 14); }
        if (k.fT > 0) { k.ft += dt; float f = 1 - 0.55f * dt; stf32(m, st + 0x6A0, v[0] * f); stf32(m, st + 0x6A4, v[1] * f); v[0] *= f; v[1] *= f; if (k.ft >= k.fT && !k.roof) { k.fT = 0; k.fa = 0; auto& d = g_dbg.cars[i]; d.dent[2] += 0.25f; d.dent[6] += 0.25f; d.scratch = 1; d.seq++; } }
        if (k.dead > 0) { k.dead += dt; k.smoke += dt * (k.dead < 25 ? 16 : 5); while (k.smoke > 1) { k.smoke -= 1; float q[3] = {p[0] - s * 1.5f + co * (c_rnd() - 0.5f) * 0.7f, p[1] + co * 1.5f + s * (c_rnd() - 0.5f) * 0.7f, p[2] + 0.75f}, u[3] = {v[0] * 0.35f + c_rnd() - 0.5f, v[1] * 0.35f + c_rnd() - 0.5f, 1.3f + c_rnd()}; float g = 0.16f + 0.3f * c_rnd(); uint32_t b = (uint32_t)(g * 255); c_puff(q, u, 0.35f, 2.2f + c_rnd(), 2.4f + c_rnd(), 0.75f, b * 0x010101u); } }
        for (int w = 0; w < 4; w++) if (k.fly[w].on) { auto& f = k.fly[w]; f.v[2] -= 9.81f * dt; for (int a = 0; a < 3; a++) f.p[a] += f.v[a] * dt; f.a += f.w * dt; float gz = p[2] + 0.3f; if (f.p[2] < gz) { f.p[2] = gz; f.v[2] = f.v[2] < -1 ? -f.v[2] * 0.52f : 0; f.v[0] *= f.v[2] > 0 ? 0.86f : 1 - 0.35f * dt; f.v[1] *= f.v[2] > 0 ? 0.86f : 1 - 0.35f * dt; f.w *= f.v[2] > 0 ? 0.8f : 1 - 0.3f * dt; } }
        for (int a = 0; a < 3; a++) { k.v[a] = v[a]; k.p[a] = p[a]; }
    }
}
static CrashCar* c_find(uint32_t car, int* n = nullptr) { if (g_dbg.crash) for (int i = 0; i < 32; i++) if (g_cc[i].car == car) { if (g_cstep - g_cc[i].seen > 400) return nullptr; if (n) *n = i; return &g_cc[i]; } return nullptr; }
void rt_crash_input(uint8_t* m, uint32_t car) {
    CrashCar* k = c_find(car); if (!k) return; const uint32_t st = ld32(m, car + 0xC); const int lost = __builtin_popcount(k->lost); float g = 1, b = 0;
    if (k->dead > 0 || k->fT > 0 || k->spin > 0) g = 0; if (k->dead > 4) b = 0.12f; if (k->blown) g = g < 0.4f ? g : 0.4f; if (lost) { g = 0; b = 0.35f; } if (k->roof) { g = 0; b = 1; }
    if (g < 1) for (uint32_t o = 0x524; o <= 0x528; o += 4) if (ldf32(m, st + o) > g) stf32(m, st + o, g); if (b > 0 && ldf32(m, st + 0x52C) < b) stf32(m, st + 0x52C, b);
}
void rt_crash_grip(uint8_t* m, uint32_t car) {
    CrashCar* k = c_find(car); if (!k) return; const uint32_t st = ld32(m, car + 0xC);
    for (int w = 0; w < 4; w++) { float f = 1; if (k->blown == w + 1) f = 0.45f; if (k->lost & 1 << w) f = 0.25f; if (k->spin > 0 && w >= 2) f *= 0.35f; if (k->fT > 0) f *= 0.3f; if (f < 1) { uint32_t a = st + 0x74 + w * 0x114 + 0xA8; stf32(m, a, ldf32(m, a) * f); } }
}
bool rt_crash_look(PPUContext& c, uint8_t* m) {   // snapshot at r3: turn (pitch, yaw, roll in degrees), place, ..., from +0x3C 4 wheels of 0x30: turn, place in the car, ...
    static volatile uint32_t in; const uint32_t me = GetCurrentThreadId(); if (in == me || !g_dbg.crash) return false; const uint32_t o = (uint32_t)c.r[3], it = (uint32_t)c.r[4]; CrashCar* k = c_find(ld32(m, it + 4)); if (!k || !(k->fT > 0 || k->lost || k->blown)) return false; in = me; f_0053C100(c, m); in = 0;
    if (k->blown && !(k->lost & 1 << (k->blown - 1))) { int w = k->blown - 1; stf32(m, o + 8, ldf32(m, o + 8) + (w & 1 ? -1.1f : 1.1f)); stf32(m, o, ldf32(m, o) + (w < 2 ? -0.9f : 0.9f)); }
    if (k->lost) { int w = __builtin_ctz(k->lost); stf32(m, o + 8, ldf32(m, o + 8) + (w & 1 ? -3.5f : 3.5f)); stf32(m, o, ldf32(m, o) + (w < 2 ? -2.2f : 2.2f)); stf32(m, o + 0x10, ldf32(m, o + 0x10) - 0.05f); }
    const float px = (float)ldf32(m, o + 0xC), pz = (float)ldf32(m, o + 0x10), py = -(float)ldf32(m, o + 0x14), co = c_cos(k->hdg), s = c_sin(k->hdg);
    for (int w = 0; w < 4; w++) if (k->fly[w].on) { auto& f = k->fly[w]; float dx = f.p[0] - px, dy = f.p[1] - py; const uint32_t a = o + 0x3C + w * 0x30; stf32(m, a, f.a * 57.29578f); stf32(m, a + 4, f.w * 20); stf32(m, a + 8, f.a * 23); stf32(m, a + 0xC, dx * co + dy * s); stf32(m, a + 0x10, f.p[2] - pz); stf32(m, a + 0x14, -(-dx * s + dy * co)); }
    if (k->fT > 0) { float t = k->ft / k->fT; if (t > 1) t = 1; const float a = k->fa * (t * (1.6f - 0.6f * t)), sa = c_sin(a), ca = c_cos(a), hop = k->fh * __builtin_fabsf(c_sin(a)) * (1 - t);   // the box of the car stays above the ground while it turns
        float lo = 9; for (int q = 0; q < 4; q++) { float x = q & 1 ? 0.82f : -0.82f, y = q & 2 ? 1.22f : 0, h = x * sa + y * ca; if (h < lo) lo = h; } const float side = 0.6f * sa;
        stf32(m, o + 8, ldf32(m, o + 8) + a * 57.29578f); stf32(m, o + 0x10, pz - lo + hop); stf32(m, o + 0xC, px + side * co); stf32(m, o + 0x14, -(py + side * s)); }
    return true;
}
void rt_smoke_draw(PPUContext& c0, uint8_t* m) {   // f1 = time, r3 = the pool of puffs
    const uint32_t pool = (uint32_t)c0.r[3]; if (g_dbg.smoke) stf32(m, pool + 0x8424 * 4, 1e12f);   // never the small extra picture: blocky edges
    if (g_dbg.crash) {   // 009C0110 = through the matrix of this view
        PPUContext d = c0; d.r[1] -= 0x200; const uint32_t sp = (uint32_t)d.r[1] & ~15u; d.r[1] = sp; d.r[3] = 0x1700; f_009BE728(d, m); auto& w = g_dbg.view[g_dbg.view_n & 3];
        for (int i = 0; i < 32; i++) { CrashCar& k = g_cc[i]; w.p[i][0] = 1e9f; if (!k.car || g_cstep - k.seen > 400) continue; const float a[4] = {k.p[0], k.p[2], -k.p[1], 1}; for (int j = 0; j < 4; j++) stf32(m, sp + 0x180 + j * 4, a[j]);
            d.r[1] = sp; d.r[3] = sp + 0x190; d.r[4] = sp + 0x180; f_009C0110(d, m); for (int j = 0; j < 3; j++) w.p[i][j] = (float)ldf32(m, sp + 0x190 + j * 4); }
        __atomic_store_n(&g_dbg.view_n, g_dbg.view_n + 1, __ATOMIC_RELEASE); }
    PPUContext c = c0; for (int n = 0; n < 12 && g_pq_r != __atomic_load_n(&g_pq_w, __ATOMIC_ACQUIRE); n++) { PuffReq q = g_pq[g_pq_r & 63]; g_pq_r++; c.r[3] = pool; f_0062EA40(c, m); const uint32_t f = (uint32_t)c.r[3]; if (!f) return;
        const float a[2][3] = {{q.p[0], q.p[2], -q.p[1]}, {q.p[0] + q.v[0] * q.life, q.p[2] + q.v[2] * q.life, -(q.p[1] + q.v[1] * q.life)}};
        for (int e = 0; e < 2; e++) { for (int i = 0; i < 3; i++) stf32(m, f + e * 16 + i * 4, a[e][i]); stf32(m, f + e * 16 + 12, e ? q.s1 : q.s0); }
        stf32(m, f + 0x20, q.life); stf32(m, f + 0x24, q.a); st32(m, f + 0x28, q.rgb); { float r = c_rnd() * 6.2831853f; st32(m, f + 0x2C, (uint32_t)(uint16_t)(int16_t)(32000 * c_sin(r)) << 16 | (uint16_t)(int16_t)(32000 * c_cos(r))); }   /* turn of the picture: sine, cosine; 0 = no size at all */ stf32(m, f + 0x30, 0.6f); stf32(m, f + 0x34, 0); st32(m, f + 0x38, 0); stf32(m, f + 0x64, 0); st32(m, f + 0x68, 0); st32(m, f + 0x78, ld32(m, f + 0x78) & 0x7FFFFFFF); }
}
bool rt_smoke_puff(PPUContext& c, uint8_t* m) {   // the corners' picture coordinates carry which puff it is and its age: 8 * number + corner (-1 or 1), see gpu/smoke.hlsl
    static volatile uint32_t in; const uint32_t me = GetCurrentThreadId(); if (in == me || !g_dbg.smoke) return false; const uint32_t f = (uint32_t)c.r[3], t = (uint32_t)c.r[4]; uint32_t old[8]; float u[8], lo[2] = {9, 9}, hi[2] = {-9, -9};
    for (int i = 0; i < 8; i++) { old[i] = ld32(m, t + i * 4); __builtin_memcpy(&u[i], &old[i], 4); if (u[i] < lo[i & 1]) lo[i & 1] = u[i]; if (u[i] > hi[i & 1]) hi[i & 1] = u[i]; }
    float life = (float)ldf32(m, f + 0x20), age = life > 0 ? (float)ldf32(m, f + 0x64) / life : 0; age = age < 0 ? 0 : age > 1 ? 1 : age; float R = (float)ldf32(m, f + 0x5C) * 8; R = R < 1 ? 1 : R > 63 ? 63 : R; const float id[2] = {(float)(((f >> 4) * 2654435761u >> 27) + 32 * (uint32_t)R), (float)(1 + (uint32_t)(age * 63))};
    for (int i = 0; i < 8; i++) stf32(m, t + i * 4, 8 * id[i & 1] + (u[i] > (lo[i & 1] + hi[i & 1]) * 0.5f ? 1.f : -1.f)); in = me; f_0062F040(c, m); in = 0; for (int i = 0; i < 8; i++) st32(m, t + i * 4, old[i]); return true;
}
