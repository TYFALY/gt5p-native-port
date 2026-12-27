// Crashes and smoke of races. --chaos (ini chaos=1), one switch for all of it: dents, scratches, roll-overs, lost wheels, and now and then a car (also the player's) that blows a tyre, spins or
// breaks down with smoke. Off = as on the console; switched off during a race it makes every car whole again. --smoke=1: the game's tyre smoke and dust as volumes (the renderer draws them, gpu/smoke.hlsl).
// Hooks (build.sh): rt_crash_step before each step of the race world (0060B210), rt_crash_input after a car's driver was asked (006162E0), rt_crash_grip before the tyre forces (0060F530),
// rt_crash_look after the game copied a car's place for drawing (0053C100), rt_smoke_draw before the smoke of one view is drawn (00630928), rt_smoke_puff around one puff (0062F040).
// Physics axes: x, y on the ground, z up. Drawing axes: x, z up, -y; the front of a car is -z there.
PPU_DECL(0060A358); PPU_DECL(0060A438); PPU_DECL(0062EA40); PPU_DECL(0062F040); PPU_DECL(0053C100); PPU_DECL(00566188); PPU_DECL(009C0110); PPU_DECL(009BE728);
static float c_sin(float x) { x = x * 0.15915494f; x -= __builtin_floorf(x + 0.5f); float y = 8 * x * (1 - 2 * __builtin_fabsf(x)); return y * (0.775f + 0.225f * __builtin_fabsf(y)); }
static float c_cos(float x) { return c_sin(x + 1.5707963f); }
#include "body.inc"
struct CrashCar {
    uint32_t car, seen; float v[3], p[3], imp, id[2], cool, age, run;   // seen: step it was last alive; imp: speed lost in this hit, id: direction it came from (car axes: right, front)
    float spin, spins, dead, smoke, blow; int blown; uint32_t lost;     // spin: seconds left and its sign; dead: engine gone since; blown: wheel 1..4 flat; lost: bits of wheels that came off
    float nobrake, burst; bool out; Body b; float wp[4][3], oz; bool dim, hp, gone; float slide, scr, last, tell, seat, aside, mix, off[6], last_look[6]; bool fresh; int soft, turns; float yield, dodge, help; bool retired;   // hp: the player's; nobrake: brakes failed since; burst: seconds of the bang left; out: lies on its roof or side; wp: wheels in the car, oz: height of the car's origin over the road
    struct { float p[3], v[3], a, w; bool on; } fly[4]; float hdg;
};
static CrashCar g_cc[32]; static uint32_t g_cstep, g_crng = 2463534242u; static float g_cdt = 0.0166f;
struct PuffReq { float p[3], v[3], s0, s1, life, a; uint32_t rgb; }; static PuffReq g_pq[64]; static volatile uint32_t g_pq_w, g_pq_r;
static inline float c_rnd() { g_crng ^= g_crng << 13; g_crng ^= g_crng >> 17; g_crng ^= g_crng << 5; return (float)(g_crng >> 8) / 16777216.0f; }
static float c_len(const float* v) { return __builtin_sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
static uint32_t g_clog;   // lines in this race
static void c_log(const char* what, int i, float x) { if (g_clog++ > 400) return; rt_print("[CRASH2] car "); rt_print_dec((uint64_t)i); rt_print(" "); rt_print(what); rt_print(" "); rt_print_dec((uint64_t)(x < 0 ? -x : x)); rt_print("\n"); }
static void c_puff(const float* p, const float* v, float s0, float s1, float life, float a, uint32_t rgb) {   // place in physics axes
    uint32_t w = g_pq_w; if (w - g_pq_r >= 64) return; PuffReq& q = g_pq[w & 63]; for (int i = 0; i < 3; i++) { q.p[i] = p[i]; q.v[i] = v[i]; } q.s0 = s0; q.s1 = s1; q.life = life; q.a = a; q.rgb = rgb; __atomic_store_n(&g_pq_w, w + 1, __ATOMIC_RELEASE); }
static void c_wheels(const CrashCar& k, float w[4][3]) { for (int i = 0; i < 4; i++) for (int j = 0; j < 3; j++) w[i][j] = k.dim ? k.wp[i][j] + (j == 2 ? k.oz : 0) : j == 0 ? (i & 1 ? 0.75f : -0.75f) : j == 1 ? (i < 2 ? 1.3f : -1.3f) : 0.31f; }
#define PSIGN 1
#define YSIGN 1
#define QSIGN -1
static void c_wheel_off(CrashCar& k, uint8_t* m, uint32_t st, int w, float side) {
    if (k.lost & 1 << w) return; k.lost |= 1 << w; auto& f = k.fly[w]; float c = c_cos(k.hdg), s = c_sin(k.hdg);   // front of the car = (-s, c), right = (c, s)
    float x = w & 1 ? 0.75f : -0.75f, y = w < 2 ? 1.3f : -1.3f; f.p[0] = k.p[0] + c * x - s * y; f.p[1] = k.p[1] + s * x + c * y; f.p[2] = k.p[2] + 0.32f;
    float o = (w & 1 ? 1.f : -1.f) * (2 + 4 * c_rnd()) + side; for (int i = 0; i < 2; i++) f.v[i] = k.v[i] * (0.8f + 0.35f * c_rnd()) + (i ? s : c) * o; f.v[2] = 3.5f + 4 * c_rnd(); f.a = 0; f.w = 8 + 16 * c_rnd(); f.on = true;
}
static void c_repair(CrashCar& k, int i) { uint8_t* z = (uint8_t*)&k; const uint32_t car = k.car; for (uint32_t b = 0; b < sizeof k; b++) z[b] = 0; k.car = car; k.seen = g_cstep; auto& d = g_dbg.cars[i]; for (float& x : d.dent) x = 0; d.scratch = 0; d.seq++; }
static float c_low(float a, float b) { return a < b ? a : b; }
static void c_dent(int i, int z, float a) { auto& d = g_dbg.cars[i]; float& x = d.dent[z & 7]; x += a; if (x > 1) x = 1; }
static float g_dir_t = 12; static uint32_t g_dir_n;   // the next failure of a computer car: seconds of racing left
static void drive_step(PPUContext&, uint8_t*, uint32_t); static void drive_input(uint8_t*, uint32_t); static void drive_grip(uint8_t*, uint32_t); static void drive_new(uint32_t);   // drive.inc
void rt_crash_step(PPUContext& c0, uint8_t* m, uint32_t world) {
    drive_step(c0, m, world);
    static bool was; if (!g_dbg.crash) { if (was) { was = false; for (int i = 0; i < 32; i++) if (g_cc[i].car) { c_repair(g_cc[i], i); g_cc[i].car = 0; } g_dir_t = 12; g_dbg.knob[12] = 0; rt_print("[CRASH2] chaos off\n"); } return; } was = true;
    g_cstep++; const float dt = g_cdt = 1.0f / (float)g_race_hz; PPUContext c = c0; const int n = (int)ld32(m, world + 8); uint32_t t = g_dbg.knob[12]; if (t) g_dbg.knob[12] = 0;
    { static bool sd; if (!sd) { sd = true; int64_t q; QueryPerformanceCounter(&q); g_crng ^= (uint32_t)q * 2654435761u; if (!g_crng) g_crng = 1; } }
    int me = -1, near_[8], nn = 0, any[32], na = 0; float mp[3] = {0, 0, 0}, mh = 0;
    for (int i = 0; i < n && i < 32; i++) { CrashCar& k = g_cc[i]; if (k.car && g_cstep - k.seen <= 2 && k.hp && !k.gone) { me = i; for (int a = 0; a < 3; a++) mp[a] = k.p[a]; mh = k.hdg; break; } }
    for (int i = 0; i < n && i < 32; i++) {
        c.r[3] = world; c.r[4] = i; f_0060A358(c, m); if (!ld32(m, (uint32_t)c.r[3] + 8)) continue; c.r[3] = world; c.r[4] = i; f_0060A438(c, m); const uint32_t car = (uint32_t)c.r[3], st = ld32(m, car + 0xC); CrashCar& k = g_cc[i];
        float v[3], p[3], ip[3]; for (int a = 0; a < 3; a++) { v[a] = (float)ldf32(m, st + 0x6A0 + a * 4); p[a] = (float)ldf32(m, st + 0x14 + a * 4); ip[a] = p[a] - k.p[a]; }
        const bool ai = (uint8_t)(ld8(m, st + 3) - 1) < 2, player = !ai;
        if (k.car != car || g_cstep - k.seen > 2 || c_len(ip) > c_len(v) * dt * 3 + 3) { bool keep = k.car == car && g_cstep - k.seen <= 2; if (!keep) { k.car = car; c_repair(k, i); } k.b.on = false; k.age = keep ? 1.f : 0.f; k.imp = 0; for (int a = 0; a < 3; a++) k.v[a] = v[a]; }
        k.seen = g_cstep; k.age += dt; k.hp = player; if (k.cool > 0) k.cool -= dt; k.hdg = (float)ldf32(m, st + 0x6D8); float wz = (float)ldf32(m, st + 0x6CC); const float sp = c_len(v), s = c_sin(k.hdg), co = c_cos(k.hdg), slide = v[0] * co + v[1] * s; if (sp > 12) k.run += dt;
        Ground g; for (int a = 0; a < 3; a++) { g.p[a] = (float)ldf32(m, st + 0x44 + a * 4); g.n[a] = (float)ldf32(m, st + 0x68 + a * 4); } if (!(g.n[2] > 0.5f)) { g.n[0] = g.n[1] = 0; g.n[2] = 1; } int soft = 0; for (int w = 0; w < 4; w++) soft += ld8(m, st + 0x74 + w * 0x114 + 0xE9) != 0; g.soft = soft >= 2;
        Body& b = k.b; k.slide = slide; k.soft = soft;
        // what happened to the game's car since the last step: tyres, walls, other cars
        const float* was = b.on ? b.pv : k.v; const float dv[3] = {v[0] - was[0], v[1] - was[1], 0}, hit = c_len(dv); const bool bang = k.age > 2 && hit > 0.6f && hit < 90;
        if (bang) { k.imp += hit; k.id[0] += dv[0] * co + dv[1] * s; k.id[1] += -dv[0] * s + dv[1] * co; }
        const bool broken = k.lost || k.blown; const uint32_t gone = k.lost, flat = k.blown ? 1u << (k.blown - 1) : 0;
        if (!b.on && k.age > 2 && (bang || broken || __builtin_fabsf(slide) > 7 || (soft >= 2 && sp > 7))) {
            const uint32_t set = ld32(m, car + 0x10); const float kg = (float)ldf32(m, set + 0x48); const bool low = kg > 300 && kg < 980; float wh[4][3]; c_wheels(k, wh); b.hw = __builtin_fabsf(wh[0][0]) + 0.12f; b.hl = (wh[0][1] - wh[2][1]) * 0.5f + 0.85f; b.hcg = low ? 0.33f : 0.52f; b.roof = low ? 1.0f : 1.38f; b.sag = low ? 0.032f : kg > 1500 || kg < 300 ? 0.070f : 0.062f; for (float& x : b.hurt) x = 0;
            b_start(b, k.v[0] == 0 ? v : (bang ? k.v : v), wz, (float)ldf32(m, st + 0x6D0), k.hdg, (float)ldf32(m, st + 0x6D4), g); if (bang) b.pw = wz; b.climb = -1; k.turns = 0; k.last = -9; k.tell = 0; }
        if (b.on) {
            b.x[0] = p[0]; b.x[1] = p[1]; const float d2[2] = {v[0] - b.pv[0], v[1] - b.pv[1]}; const bool held = b.load[0] + b.load[1] + b.load[2] + b.load[3] > 0.2f && b.R[2][2] > 0.3f; if (held) b.w[2] += wz - b.pw;
            if (bang) {   // at the edge of the body that was struck. Bumpers and barriers are never upright walls: part of the blow goes up, more of it the harder and lower the blow
                if (b.climb < 0) { const bool first = b.t - k.last > 1.5f || b.t < 0.02f; k.last = b.t; b.climb = first && b.R[2][2] > 0.7f ? 0.04f + 0.30f * c_rnd() * c_rnd() + (hit > 6 ? 0.08f : 0.f) : 0.02f; b.hz = 0.32f + 0.30f * c_rnd(); } float q[3] = {-dv[0], -dv[1], 0}, e[3], r[3]; b_in(b, q, e); e[2] = 0; const float l = __builtin_sqrtf(e[0] * e[0] + e[1] * e[1]) + 1e-4f, ex = __builtin_fabsf(e[0]) / l / b.hw, ey = __builtin_fabsf(e[1]) / l / b.hl, z = 1 / (ex > ey ? ex : ey);
                e[0] *= z / l; e[1] *= z / l; e[2] = b.hz - b.hcg; b_out(b, e, r); const float J[3] = {dv[0], dv[1], c_low(hit * b.climb * (sp + hit > 14 ? 1.f : (sp + hit) / 14), 3.2f)}; const float vz = b.v[2], top = 0.5f + 0.17f * c_low(sp + hit, 18); b_kick(b, r, J, false); if (b.v[2] > top) b.v[2] = vz > top ? vz : top;   // a car pressed into a wall is struck again at every step: the blows must not add up to a jump
            } else { b.climb = -1; float r[3] = {0, 0, 0}, z = 0; for (int a = 0; a < 3; a++) z += (b.x[a] - g.p[a]) * g.n[a]; for (int a = 0; a < 3; a++) r[a] = held ? -g.n[a] * z : 0; const float J[3] = {d2[0], d2[1], 0}; b_kick(b, r, J, false); }
            for (int w = 0; w < 4; w++) { b.bump[w] = 0; if (ld8(m, st + 0x74 + w * 0x114 + 0xE9)) { const float lx = w & 1 ? 0.75f : -0.75f, ly = w < 2 ? 1.3f : -1.3f, gx = p[0] + co * lx - s * ly, gy = p[1] + s * lx + co * ly; b.bump[w] = (sp > 10 ? 1 : sp * 0.1f) * (0.017f * c_sin(gx * 1.13f + gy * 0.71f) + 0.011f * c_sin(gx * 2.3f - gy * 1.9f + 1)); } }   // grass and sand are uneven
            float wh[4][3]; c_wheels(k, wh); const float yaw0 = b.w[2]; b_step(b, dt, g, wh, gone, flat); (void)yaw0;
            const float up = b.R[0][2] * g.n[0] + b.R[1][2] * g.n[1] + b.R[2][2] * g.n[2], fl = b.R[0][1] * b.R[0][1] + b.R[1][1] * b.R[1][1]; float w2 = b.w[2]; if (w2 > 6) w2 = 6; if (w2 < -6) w2 = -6;
            v[0] = b.v[0]; v[1] = b.v[1]; stf32(m, st + 0x6A0, v[0]); stf32(m, st + 0x6A4, v[1]); stf32(m, st + 0x6CC, w2); if (fl > 0.2f) { float y = c_atan2(-b.R[0][1], b.R[1][1]); while (y - k.hdg > 3.1415927f) y -= 6.2831853f; while (y - k.hdg < -3.1415927f) y += 6.2831853f; stf32(m, st + 0x6D8, y - w2 * dt); k.hdg = y; } b.pv[0] = v[0]; b.pv[1] = v[1]; b.pw = w2;
            const int turns = (int)(__builtin_fabsf(b.turned) / 5.2f); if (turns > k.turns) { k.turns = turns; c_log("has rolled over, times", i, (float)turns); }
            { auto& d = g_dbg.cars[i]; bool ch = false; for (int z = 0; z < 8; z++) if (b.hurt[z] > 0.02f) { c_dent(i, z, c_low(b.hurt[z] * 1.6f, 0.5f)); b.hurt[z] = 0; ch = true; } if (b.scrape > 0) { const float o = d.scratch; d.scratch += b.scrape * 0.05f; if (d.scratch > 1) d.scratch = 1; k.scr += d.scratch - o; if (k.scr > 0.05f) { k.scr = 0; ch = true; } } if (ch) d.seq++;
              if (b.scrape > 0.02f && g.soft && sp > 4 && c_rnd() < dt * 26) { float q[3] = {p[0] + c_rnd() - 0.5f, p[1] + c_rnd() - 0.5f, g.p[2] + 0.2f}, u[3] = {v[0] * 0.3f, v[1] * 0.3f, 1.2f + c_rnd()}; c_puff(q, u, 0.5f, 2.4f, 1.6f, 0.45f, 0x8A7658); } }
            if (player && (k.tell += dt) > 0.25f) { k.tell = 0; static uint32_t nt; if (nt++ < 60) { rt_print("[BODY] up% "); const int q[6] = {(int)(up * 100), (int)(b.turned * 57.3f), (int)(c_len(b.v) * 10), (int)((b.x[2] - g.p[2]) * 100), (int)((b.load[0] + b.load[1] + b.load[2] + b.load[3]) * 25), (int)(c_len(b.w) * 100)}; for (int x : q) { if (x < 0) rt_print("-"); rt_print_dec((uint64_t)(x < 0 ? -x : x)); rt_print(" "); } rt_print("\n"); } }
            if (up < 0.5f && c_len(b.v) < 1.2f && c_len(b.w) < 0.6f) b.still += dt; else if (up > 0.9f) b.still = 0; k.out = up < 0.5f && b.still > 0.4f;
            if (player && b.still > 2.5f) { c_log("is put back on its wheels", i, 0); const float y = k.hdg; const float z[3] = {0, 0, 0}; b_start(b, z, 0, 0, y, 0, g); b.x[2] += 0.25f; stf32(m, st + 0x6A0, 0); stf32(m, st + 0x6A4, 0); stf32(m, st + 0x6CC, 0); v[0] = v[1] = 0; k.out = false; }
            int on = 0; for (float x : b.load) on += x > 0.35f; if (up > 0.985f && on == 4 && __builtin_fabsf(b.w[0]) + __builtin_fabsf(b.w[1]) < 0.35f && __builtin_fabsf(slide) < 4 && !broken && (soft < 2 || sp < 5)) b.calm += dt; else b.calm = 0;
            if (b.calm > 0.25f) { b.on = false; k.mix = 1; k.fresh = true; if (b.tilt > 0.06f) { c_log("drives on after leaning by degrees", i, 57.3f * __builtin_sqrtf(2 * (b.tilt > 2 ? 2 : b.tilt))); if (ai && k.turns) k.dead = 0.001f; } }
        }
        if (!bang && k.imp > 0) {   // the hit is over: what did it break?
            const float e = k.imp, x = -k.id[0], y = -k.id[1], l = __builtin_sqrtf(x * x + y * y) + 1e-4f; k.imp = 0; k.id[0] = k.id[1] = 0;
            if (e > 1.1f && k.cool <= 0) { k.cool = 0.25f; auto& d = g_dbg.cars[i]; const float a = (e - 0.6f) / 13; c_log("hit m/s", i, e);
                for (int z = 0; z < 8; z++) { float g = z * 0.78539816f, f = (x * c_sin(g) + y * c_cos(g)) / l; f = f < 0.5f ? 0 : (f - 0.5f) * 2; c_dent(i, z, (a > 0.8f ? 0.8f : a) * f); } d.scratch += a * 0.6f + 0.06f; if (d.scratch > 1) d.scratch = 1; d.seq++;
                const int w = (y > 0 ? 0 : 2) + (x > 0 ? 1 : 0); if (__builtin_fabsf(x) > 0.25f * l && (e > 11 || (e > 7 && c_rnd() < 0.35f))) { c_wheel_off(k, m, st, w, x > 0 ? 2 : -2); c_log("loses a wheel", i, e); } else if (e > 5 && !k.blown && c_rnd() < 0.4f) { k.blown = 1 + w; k.burst = 0.5f; c_log("has a flat tyre", i, e); }
                if (y > 0.6f * l && e > 13 && !k.dead) { k.dead = 0.001f; c_log("has a broken radiator", i, e); } }
        }
        const bool fine = !k.dead && !k.blown && !k.lost && k.spin <= 0 && !k.nobrake && !b.on;
        if (ai && fine && k.run > 5 && sp > 16) { any[na++] = i; if (me >= 0 && nn < 8) { const float dx = p[0] - mp[0], dy = p[1] - mp[1], f = -dx * c_sin(mh) + dy * c_cos(mh); if (f > 12 && f < 190 && dx * dx + dy * dy < 200 * 200) near_[nn++] = i; } }
        if (player && fine && k.run > 20 && sp > 18 && c_rnd() < dt / 700.f) t = (c_rnd() < 0.6f ? 200 : 300) + i;
        if (t && (int)(t % 100) == i) { uint32_t kd = t / 100; c_log(kd == 1 ? "spins" : kd == 2 ? "blows a tyre" : kd == 3 ? "breaks down" : kd == 4 ? "is struck in the side" : kd == 5 ? "loses a wheel" : kd == 8 ? "has no brakes" : "is hit", i, sp);
            if (kd == 1) { k.spin = 1.3f; k.spins = c_rnd() < 0.5f ? -1.f : 1.f; } if (kd == 2) { k.blown = 1 + (int)(c_rnd() * 3.99f); k.burst = 1.2f; } if (kd == 3) k.dead = 0.001f; if (kd == 8) k.nobrake = 0.001f;
            if (kd == 4) { const float q = c_rnd() < 0.5f ? 9.f : -9.f; stf32(m, st + 0x6A0, v[0] + co * q); stf32(m, st + 0x6A4, v[1] + s * q); if (b.on) b.climb = 0.26f; }   // 9 m/s sideways, as from another car; the rest is up to the body
            if (kd == 5) c_wheel_off(k, m, st, (int)(c_rnd() * 3.99f), 0); if (kd == 6) { auto& d = g_dbg.cars[i]; for (float& x : d.dent) x = 0.7f; d.scratch = 1; d.seq++; } if (kd == 7) { b.on = false; c_repair(k, i); } t = 0; }
        if (ai && !k.retired && (k.dead > 0 || k.blown || k.lost || k.out)) {   // out of your sight a damaged rival is mended and races on, or the field would empty lap by lap; two at most stay out for good
            k.help += dt; const float dx = p[0] - mp[0], dy = p[1] - mp[1]; const float away = dx * dx + dy * dy; if ((k.help > 14 && (me < 0 || away > 140 * 140)) || (k.help > 7 && away > 300 * 300)) { int o = 0; for (const CrashCar& q : g_cc) o += q.car && g_cstep - q.seen <= 2 && q.retired; if (k.dead > 0 && o < 2) { k.retired = true; c_log("is out of the race", i, 0); } else { b.on = false; c_repair(k, i); c_log("is mended and races on", i, 0); } } }
        k.yield = 0; if (ai && k.age > 2 && sp > 0.5f && !k.dead && !k.lost && !(b.on && b.R[2][2] < 0.8f)) {   // the game's drivers do not see a car that stands on the road: brake for it and pass it on the free side
            float worst = 0, at = 0, nat = 0; bool near = false; const float bend = sp > 5 ? wz / sp : 0;   // the road ahead, as far as the car is turning now (left = positive)
            for (int j = 0; j < n && j < 32; j++) { const CrashCar& o = g_cc[j]; if (j == i || !o.car || g_cstep - o.seen > 2) continue; const float dx = o.p[0] - p[0], dy = o.p[1] - p[1], f = -dx * s + dy * co; if (f < 2 || f > 110 || __builtin_fabsf(o.p[2] - p[2]) > 6) continue;
                const float x = dx * co + dy * s + 0.5f * bend * f * f, vo = -o.v[0] * s + o.v[1] * co, dv = sp - vo; if (vo < 3 && f < 14 && __builtin_fabsf(x) < 2.5f) { near = true; nat = x; }   // at walking pace behind a wreck: go round it, or the whole field queues up
                if (vo > 11 || dv < 3 || __builtin_fabsf(x) > 2.6f + f * 0.015f) continue; const float need = dv * dv / (2 * (f > 7.5f ? f - 6.5f : 1)); if (need > worst) { worst = need; at = x; } }
            if (worst > 1.2f || (near && sp < 9)) { if (at == 0) at = nat; if (k.dodge == 0) k.dodge = at > 0 ? -1.f : 1.f; if (worst > 3.0f && sp > 8) k.yield = c_low(worst / 9, 1); if (soft < 2) { const float q = k.dodge * (sp < 9 ? 1.8f : c_low(sp * 0.2f, 2.4f)) * dt; stf32(m, st + 0x14, p[0] += co * q); stf32(m, st + 0x18, p[1] += s * q); } } else k.dodge = 0; }
        if (ai && (k.dead > 1.5f || k.blown || k.lost) && !b.still && sp > 2.5f && soft < 4 && !(b.on && b.R[2][2] < 0.8f)) {   // a driver in trouble leaves the road, on the side away from you
            if (k.aside == 0) k.aside = me >= 0 && (p[0] - mp[0]) * co + (p[1] - mp[1]) * s < 0 ? -1.f : 1.f; const float q = k.aside * c_low(sp * 0.12f, 2.0f) * dt; stf32(m, st + 0x14, p[0] += co * q); stf32(m, st + 0x18, p[1] += s * q); }
        if (k.burst > 0) { k.burst -= dt; if (k.blown && c_rnd() < dt * 40) { const int w = k.blown - 1; float x = w & 1 ? 0.75f : -0.75f, y = w < 2 ? 1.3f : -1.3f, q[3] = {p[0] + co * x - s * y, p[1] + s * x + co * y, g.p[2] + 0.2f}, u[3] = {v[0] * 0.4f, v[1] * 0.4f, 1}; c_puff(q, u, 0.4f, 1.8f, 1.1f, 0.6f, 0x606060); } }
        if (k.mix > 0) k.mix -= dt * 2.5f;
        {   // bent suspension pulls to its side, a flat tyre and a bare hub drag
            const auto& d = g_dbg.cars[i]; float pull = (d.dent[7] + 0.5f * d.dent[5] - d.dent[1] - 0.5f * d.dent[3]) * 0.55f, drag = 0; if (pull > -0.12f && pull < 0.12f) pull = 0;
            if (k.blown) { pull += (k.blown - 1) & 1 ? -0.7f : 0.7f; drag += 0.6f; } for (int w = 0; w < 4; w++) if (k.lost >> w & 1) { pull += w & 1 ? -1.5f : 1.5f; drag += 2.4f; }
            const bool rolling = !b.on || b.R[2][2] > 0.8f; if (rolling && sp > 4 && pull != 0) { const float a = pull * (sp > 20 ? 1 : sp / 20) * dt; stf32(m, st + 0x6CC, ldf32(m, st + 0x6CC) + a); if (b.on) { b.w[2] += a; b.pw += a; } }
            if (rolling && sp > 1 && drag > 0) { const float f = 1 - drag * dt / sp; for (int a = 0; a < 2; a++) { v[a] *= f; stf32(m, st + 0x6A0 + a * 4, v[a]); if (b.on) { b.v[a] *= f; b.pv[a] = v[a]; } } }
        }
        if (k.nobrake > 0 && (k.nobrake += dt) > 14) k.nobrake = 0;
        if (k.spin > 0) { k.spin -= dt; float r = (float)ldf32(m, st + 0x6CC); if (k.spin > 0.95f && r * k.spins < 1.7f) { r += k.spins * dt * 7; stf32(m, st + 0x6CC, r); if (b.on) { b.w[2] += k.spins * dt * 7; b.pw = r; } } }   // the tail steps out, then the tyres decide
        if (k.dead > 0) { k.dead += dt; k.smoke += dt * (k.dead < 25 ? 16 : 5); while (k.smoke > 1) { k.smoke -= 1; float q[3] = {p[0] - s * 1.5f + co * (c_rnd() - 0.5f) * 0.7f, p[1] + co * 1.5f + s * (c_rnd() - 0.5f) * 0.7f, p[2] + 0.75f}, u[3] = {v[0] * 0.35f + c_rnd() - 0.5f, v[1] * 0.35f + c_rnd() - 0.5f, 1.3f + c_rnd()}; float g = 0.16f + 0.3f * c_rnd(); uint32_t b = (uint32_t)(g * 255); c_puff(q, u, 0.35f, 2.2f + c_rnd(), 2.4f + c_rnd(), 0.75f, b * 0x010101u); } }
        for (int w = 0; w < 4; w++) if (k.fly[w].on) { auto& f = k.fly[w]; f.v[2] -= 9.81f * dt; for (int a = 0; a < 3; a++) f.p[a] += f.v[a] * dt; f.a += f.w * dt; float gz = g.p[2] + 0.3f; if (f.p[2] < gz) { f.p[2] = gz; f.v[2] = f.v[2] < -1 ? -f.v[2] * 0.52f : 0; f.v[0] *= f.v[2] > 0 ? 0.86f : 1 - 0.35f * dt; f.v[1] *= f.v[2] > 0 ? 0.86f : 1 - 0.35f * dt; f.w *= f.v[2] > 0 ? 0.8f : 1 - 0.3f * dt; } }
        for (int a = 0; a < 3; a++) { k.v[a] = v[a]; k.p[a] = p[a]; }
    }
    if (na && me >= 0 && c_len(g_cc[me].v) > 8 && (g_dir_t -= dt) <= 0) { const int i = nn ? near_[(int)(c_rnd() * (nn - 0.01f))] : any[(int)(c_rnd() * (na - 0.01f))]; const float q = c_rnd(); g_dbg.knob[12] = (q < 0.36f ? 200 : q < 0.60f ? 800 : q < 0.82f ? 100 : 300) + i; g_dir_t = 18 + 27 * c_rnd(); g_dir_n++; }
}
static CrashCar* c_find(uint32_t car, int* n = nullptr) { if (g_dbg.crash) for (int i = 0; i < 32; i++) if (g_cc[i].car == car) { if (g_cstep - g_cc[i].seen > 400) return nullptr; if (n) *n = i; return &g_cc[i]; } return nullptr; }
void rt_crash_input(uint8_t* m, uint32_t car) {   // +0x524, +0x528 gas, +0x52C brake; the brakes themselves use +0x84 of each wheel
    drive_input(m, car);
    int i = 0; CrashCar* k = c_find(car, &i); if (!k) return; const uint32_t st = ld32(m, car + 0xC); float g = 1, b = 0; const auto& d = g_dbg.cars[i]; const float nose = (d.dent[7] + d.dent[0] * 2 + d.dent[1]) * 0.25f; if (nose > 0.25f) g = 1 - 0.6f * (nose - 0.25f);   // a crushed nose costs power
    if (k->dead > 0 || k->spin > 0) g = 0; if (k->dead > 4 && (k->soft >= 4 || k->dead > 16 || k->hp)) b = 0.25f; const bool ai = !k->hp; if (ai && k->blown) { g = g < 0.35f ? g : 0.35f; } if (ai && k->lost) { g = 0; b = 0.5f; } if (k->out) { g = 0; b = 1; } if (k->yield > 0) { g = 0; if (b < k->yield) b = k->yield; }
    if (g < 1) for (uint32_t o = 0x524; o <= 0x528; o += 4) if (ldf32(m, st + o) > g) stf32(m, st + o, g); if (b > 0 && ldf32(m, st + 0x52C) < b) stf32(m, st + 0x52C, b); if (k->nobrake > 0) stf32(m, st + 0x52C, b = 0);
    if (b > 0 || k->nobrake > 0) for (int w = 0; w < 4; w++) { const uint32_t a = st + 0x74 + w * 0x114 + 0x84; if (k->nobrake > 0 || ldf32(m, a) < b) stf32(m, a, b); }
}
void rt_crash_grip(uint8_t* m, uint32_t car) {   // +0x58 of a wheel = the grip it has at this step, in N (+0xA8 is already in it)
    drive_grip(m, car);
    int i = 0; CrashCar* k = c_find(car, &i); if (!k) return; const uint32_t st = ld32(m, car + 0xC); const auto& d = g_dbg.cars[i]; static const uint8_t zone[4] = {7, 1, 5, 3}; const float dig = __builtin_fabsf(k->slide) - 3;
    for (int w = 0; w < 4; w++) { float f = 1 - 0.22f * d.dent[zone[w]]; if (k->blown == w + 1) f *= k->burst > 0 ? 0.2f : 0.45f; if (k->lost >> w & 1) f = 0; if (k->spin > 0 && w >= 2) f *= 0.35f;   // bent suspension, flat tyre, no wheel, tail loose
        if (k->b.on) { float l = k->b.load[w]; f *= l > 2.4f ? 2.4f : l; if (dig > 0 && ld8(m, st + 0x74 + w * 0x114 + 0xE9)) { float x = 1 + 0.30f * dig; f *= x > 3 ? 3 : x; } }   // the load the body puts on this wheel; sideways on grass and sand the wheels dig in
        if (f != 1) { uint32_t a = st + 0x74 + w * 0x114 + 0x58; stf32(m, a, ldf32(m, a) * f); } }
}
// the driver figure takes its seat from the game's own car (place at r3 + 0x10, turn in radians at + 0x20): put it into the body
bool rt_crash_driver(PPUContext& c, uint8_t* m) {
    static volatile uint32_t in; const uint32_t me = GetCurrentThreadId(); if (in == me || !g_dbg.crash) return false; const uint32_t o = (uint32_t)c.r[3]; CrashCar* k = c_find((uint32_t)c.r[4]); if (!k) return false; in = me; f_00566188(c, m); in = 0;
    const uint32_t st = ld32(m, k->car + 0xC); const float y = (float)ldf32(m, st + 0x18), a1 = (float)ldf32(m, o + 0x14); const bool flat = __builtin_fabsf(a1 - y) > __builtin_fabsf(a1 - (float)ldf32(m, st + 0x1C)) + 0.5f; const uint32_t up = flat ? 0x14 : 0x18, fr = flat ? 0x18 : 0x14;   // flat: x, height, -y
    if (!k->b.on) { k->seat = (float)ldf32(m, o + up) - (float)ldf32(m, st + 0x4C); static uint32_t nl; if (nl < 4 && (nl++, true)) { rt_print("[CRASH2] seat"); for (int j = 4; j < 11; j++) { rt_print(" "); rt_print_hex(ld32(m, o + j * 4), 8); } rt_print(" car"); for (int j = 5; j < 8; j++) { rt_print(" "); rt_print_hex(ld32(m, st + j * 4), 8); } rt_print("\n"); } return true; }
    const Body b = k->b; float q[3]; const float r[3] = {0, 0, k->seat - b.hcg}; b_out(b, r, q); const float sp = b.R[2][1] > 1 ? 1 : b.R[2][1] < -1 ? -1 : b.R[2][1];
    stf32(m, o + 0x10, b.x[0] + q[0]); stf32(m, o + up, b.x[2] + q[2]); stf32(m, o + fr, flat ? -(b.x[1] + q[1]) : b.x[1] + q[1]); stf32(m, o + 0x20, c_atan2(sp, __builtin_sqrtf(1 - sp * sp))); stf32(m, o + 0x24, c_atan2(-b.R[0][1], b.R[1][1])); stf32(m, o + 0x28, -c_atan2(-b.R[2][0], b.R[2][2])); return true;
}
void rt_crash_new(uint32_t car) { drive_new(car); for (int i = 0; i < 32; i++) if (g_cc[i].car == car) { c_repair(g_cc[i], i); g_cc[i].car = 0; } g_dir_t = 12; g_clog = 0; }   // a race starts or starts again: whole cars
// knob 15 1: every drawn place of the player's car goes to the log (millimetres, 1/100 degree), to look for jumps picture by picture
static void c_trace(uint8_t* m, uint32_t o, const CrashCar& k) { if (!g_dbg.knob[15] || !k.hp) return; static uint32_t n; if (n++ > 6000) return; char s[160]; int e = 0; auto num = [&](int v) { char t[12]; int c = 0; uint32_t u = v < 0 ? (s[e++] = '-', (uint32_t)-v) : (uint32_t)v; do t[c++] = '0' + u % 10; while (u /= 10); while (c) s[e++] = t[--c]; s[e++] = ' '; };
    for (char c : "[LOOK] ") if (c) s[e++] = c; num(g_cstep); num(k.b.on); for (int j = 0; j < 3; j++) num((int)(ldf32(m, o + j * 4) * 100)); for (int j = 3; j < 6; j++) num((int)(ldf32(m, o + j * 4) * 1000)); for (int w = 0; w < 4; w++) num((int)(ldf32(m, o + 0x3C + w * 0x30 + 0x10) * 1000)); s[e++] = '\n'; s[e] = 0; rt_print(s); }
bool rt_crash_look(PPUContext& c, uint8_t* m) {   // snapshot at r3: turn (pitch, yaw, roll in degrees), place, ..., from +0x3C 4 wheels of 0x30: turn, place in the car, ...
    static volatile uint32_t in; const uint32_t me = GetCurrentThreadId(); if (in == me || !g_dbg.crash) return false; const uint32_t o = (uint32_t)c.r[3], it = (uint32_t)c.r[4]; CrashCar* k = c_find(ld32(m, it + 4)); if (!k) return false; in = me; f_0053C100(c, m); in = 0;
    const uint32_t st = ld32(m, k->car + 0xC); if (!k->b.on) { for (int w = 0; w < 4; w++) { const uint32_t a = o + 0x3C + w * 0x30; k->wp[w][0] = (float)ldf32(m, a + 0xC); k->wp[w][1] = -(float)ldf32(m, a + 0x14); k->wp[w][2] = (float)ldf32(m, a + 0x10); } k->oz = (float)ldf32(m, o + 0x10) - (float)ldf32(m, st + 0x4C); k->dim = true;
        if (k->mix > 0) { for (int j = 0; j < 6; j++) { const float x = (float)ldf32(m, o + j * 4); if (k->fresh) { float q = k->last_look[j] - x; if (j < 3) { while (q > 180) q -= 360; while (q < -180) q += 360; } k->off[j] = j == 3 || j == 5 || q > 15 || q < -15 ? 0 : q; } const float e = k->mix * k->mix * (3 - 2 * k->mix); stf32(m, o + j * 4, x + k->off[j] * e); } k->fresh = false; }
        c_trace(m, o, *k);
        static uint32_t nl; if (nl < 3) { nl++; rt_print("[CRASH2] look: turn"); for (int j = 0; j < 6; j++) { rt_print(" "); rt_print_hex(ld32(m, o + j * 4), 8); } rt_print(" car"); static const uint32_t lk[7] = {0x6D0, 0x6D8, 0x6D4, 0x14, 0x1C, 0x18, 0x4C}; for (uint32_t j : lk) { rt_print(" "); rt_print_hex(ld32(m, st + j), 8); } rt_print(" wheel"); for (int w = 0; w < 4; w++) for (int j = 3; j < 6; j++) { rt_print(" "); rt_print_hex(ld32(m, o + 0x3C + w * 0x30 + j * 4), 8); } rt_print("\n"); } return true; }
    Body b = k->b; const float DEG = 57.29578f, sp = b.R[2][1] > 1 ? 1 : b.R[2][1] < -1 ? -1 : b.R[2][1], P = c_atan2(sp, __builtin_sqrtf(1 - sp * sp)); float Y = c_atan2(-b.R[0][1], b.R[1][1]), Q = c_atan2(-b.R[2][0], b.R[2][2]);
    const float y0 = (float)ldf32(m, o + 4) / DEG * YSIGN; while (Y - y0 > 3.1415927f) Y -= 6.2831853f; while (Y - y0 < -3.1415927f) Y += 6.2831853f; while (Q - k->b.roll > 3.1415927f) Q -= 6.2831853f; while (Q - k->b.roll < -3.1415927f) Q += 6.2831853f; k->b.roll = Q;
    const float r[3] = {0, 0, k->oz - b.hcg}; float q[3]; b_out(b, r, q); stf32(m, o, P * DEG * PSIGN); stf32(m, o + 4, Y * DEG * YSIGN); stf32(m, o + 8, Q * DEG * QSIGN);
    const float px = b.x[0] + q[0], py = b.x[1] + q[1], pz = b.x[2] + q[2]; stf32(m, o + 0xC, px); stf32(m, o + 0x10, pz); stf32(m, o + 0x14, -py);
    for (int w = 0; w < 4; w++) { const uint32_t a = o + 0x3C + w * 0x30; if (!k->fly[w].on) { stf32(m, a + 0x10, k->wp[w][2] + b.ext[w]); if (k->blown == w + 1) stf32(m, a + 0x10, k->wp[w][2] + b.ext[w] - 0.05f); continue; }
        auto& f = k->fly[w]; const float d[3] = {f.p[0] - px, f.p[1] - py, f.p[2] - pz}; float e[3]; b_in(b, d, e); stf32(m, a, f.a * 57.29578f); stf32(m, a + 4, f.w * 20); stf32(m, a + 8, f.a * 23); stf32(m, a + 0xC, e[0]); stf32(m, a + 0x10, e[2]); stf32(m, a + 0x14, -e[1]); }
    for (int j = 0; j < 6; j++) k->last_look[j] = (float)ldf32(m, o + j * 4); c_trace(m, o, *k);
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
        stf32(m, f + 0x20, q.life); { uint32_t ab; __builtin_memcpy(&ab, &q.a, 4); st32(m, f + 0x24, (ab & ~255u) | 0x5A); } st32(m, f + 0x28, q.rgb); { float r = c_rnd() * 6.2831853f; st32(m, f + 0x2C, (uint32_t)(uint16_t)(int16_t)(32000 * c_sin(r)) << 16 | (uint16_t)(int16_t)(32000 * c_cos(r))); }   /* turn of the picture: sine, cosine; 0 = no size at all */ stf32(m, f + 0x30, 0.6f); stf32(m, f + 0x34, 0); st32(m, f + 0x38, 0); stf32(m, f + 0x64, 0); st32(m, f + 0x68, 0); st32(m, f + 0x78, ld32(m, f + 0x78) & 0x7FFFFFFF); }
}
bool rt_smoke_puff(PPUContext& c, uint8_t* m) {   // the corners' picture coordinates carry which puff it is and its age: 8 * number + corner (-1 or 1), see gpu/smoke.hlsl
    static volatile uint32_t in; const uint32_t me = GetCurrentThreadId(); if (in == me || !g_dbg.smoke) return false; const uint32_t f = (uint32_t)c.r[3], t = (uint32_t)c.r[4]; uint32_t old[8]; float u[8], lo[2] = {9, 9}, hi[2] = {-9, -9};
    for (int i = 0; i < 8; i++) { old[i] = ld32(m, t + i * 4); __builtin_memcpy(&u[i], &old[i], 4); if (u[i] < lo[i & 1]) lo[i & 1] = u[i]; if (u[i] > hi[i & 1]) hi[i & 1] = u[i]; }
    float life = (float)ldf32(m, f + 0x20), age = life > 0 ? (float)ldf32(m, f + 0x64) / life : 0; age = age < 0 ? 0 : age > 1 ? 1 : age;
    if (g_dbg.crash && age < 0.25f && (ld32(m, f + 0x24) & 255) != 0x5A) { const float q[3] = {(float)ldf32(m, f), -(float)ldf32(m, f + 8), (float)ldf32(m, f + 4)};   // tyres in the air make no smoke: the game's own car still skids on the ground below
        for (auto& k : g_cc) if (k.car && k.b.on && g_cstep - k.seen < 400 && (k.b.R[2][2] < 0.6f || k.b.load[0] + k.b.load[1] + k.b.load[2] + k.b.load[3] < 0.3f)) { const float d[2] = {q[0] - k.p[0], q[1] - k.p[1]}; if (d[0] * d[0] + d[1] * d[1] < 12) { st32(m, f + 0x24, 0); return true; } } }
    float R = (float)ldf32(m, f + 0x5C) * 8; R = R < 1 ? 1 : R > 63 ? 63 : R; const float id[2] = {(float)(((f >> 4) * 2654435761u >> 27) + 32 * (uint32_t)R), (float)(1 + (uint32_t)(age * 63))};
    for (int i = 0; i < 8; i++) stf32(m, t + i * 4, 8 * id[i & 1] + (u[i] > (lo[i & 1] + hi[i & 1]) * 0.5f ? 1.f : -1.f)); in = me; f_0062F040(c, m); in = 0; for (int i = 0; i < 8; i++) st32(m, t + i * 4, old[i]); return true;
}
