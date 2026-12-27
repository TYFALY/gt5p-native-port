// Realistic driving on top of the game's own physics, whenever --physics is 1 or more (chaos mode or not): tyres with temperature and wear, brakes that fade, fuel, rivals with a character of their own,
// what contact costs, penalties, and what the player feels (vibration, forces for a steering wheel, squeal, head movement in the car). --physics=0 = nothing of this.
// Hooks (build.sh): 00606678 the inputs of a computer driver, 0062AB28 volume of the squeal of one wheel, 004E2D70 view of the cameras in and on the car; crash.inc calls drive_step, drive_input and drive_grip from its own.
// Wheel (st + 0x74 + w * 0x114): +0x24 slip angle, +0x30 / +0x34 speed of the road / of the tread, +0x3C longitudinal slip, +0x54 load N, +0x58 grip N (made anew at every step before 0060F530), +0x74 side force,
// +0x84 brake pedal of this wheel (what the brakes really use; +0x52C of the car is only the pedal), +0xE9 off the road, +0xFC squeal.
struct DriveCar {
    uint32_t car, seen; bool hp, ai, race; float T[4], wear[4], Tb[4], wg[4], wb[4], mu, fuel, age, v[2], p[3], hdg, sp;   // T tread, Tb brake disc in degrees; wg, wb: the last values written (never scale one twice)
    float pace, nerve, skill; float delay, mult, coast, err, press, side, gap, def, defwait; int errk; bool braking;         // the driver: 0..1 each
    float bend, eng, shoved; int flat; float cool, off, offv, back, pen, squeal[4];
};
static DriveCar g_dc[32]; static uint32_t g_dstep, g_drlog; static int g_dme = -1;
static volatile uint8_t g_feel_s, g_feel_l; static volatile uint32_t g_feel_t; static float g_cam_f, g_cam_r, g_cam_u;
extern "C" __declspec(dllimport) unsigned long long __stdcall GetTickCount64();
static bool drive_on() { return phys_level() != 0; }
static bool drive_pen() { static int v = -1; if (v < 0) { v = 1; for (const char* p = rt_cmdline(); *p; p++) { const char* k = "--nopenalties"; int i = 0; while (k[i] && p[i] == k[i]) i++; if (!k[i]) { v = 0; break; } } } return v; }
static void d_log(const char* what, int i, float x) { if (g_drlog++ > 300) return; rt_print("[DRIVE] car "); rt_print_dec((uint64_t)i); rt_print(" "); rt_print(what); rt_print(" "); rt_print_dec((uint64_t)(x < 0 ? -x : x)); rt_print("\n"); }
static float d_abs(float x) { return x < 0 ? -x : x; }
static float d_lim(float x, float a, float b) { return x < a ? a : x > b ? b : x; }
static void d_say(uint32_t id, float s) { g_dbg.msg = id; g_dbg.msg_until = (uint32_t)GetTickCount64() + (uint32_t)(s * 1000); }
static DriveCar* d_find(uint32_t car, int* n = nullptr) { for (int i = 0; i < 32; i++) if (g_dc[i].car == car && car) { if (g_dstep - g_dc[i].seen > 400) return nullptr; if (n) *n = i; return &g_dc[i]; } return nullptr; }
static void d_fresh(DriveCar& k, uint32_t car, int i) {
    uint8_t* z = (uint8_t*)&k; for (uint32_t b = 0; b < sizeof k; b++) z[b] = 0; k.car = car; k.seen = g_dstep; k.fuel = 1; k.mu = 1.27f; for (int w = 0; w < 4; w++) { k.T[w] = 55; k.Tb[w] = 80; k.wg[w] = k.wb[w] = -1; }
    k.pace = c_rnd(); k.nerve = c_rnd(); k.skill = c_rnd(); k.mult = 1; (void)i;
}
static void drive_new(uint32_t car) { for (auto& k : g_dc) if (k.car == car) k.car = 0; g_drlog = 0; }   // a race starts or starts again
static void drive_step(PPUContext& c0, uint8_t* m, uint32_t world) {
    if (!drive_on()) return; g_dstep++; const float dt = 1.0f / (float)g_race_hz; PPUContext c = c0; const int n = (int)ld32(m, world + 8); g_dme = -1;
    for (int i = 0; i < n && i < 32; i++) {
        c.r[3] = world; c.r[4] = i; f_0060A358(c, m); if (!ld32(m, (uint32_t)c.r[3] + 8)) continue; c.r[3] = world; c.r[4] = i; f_0060A438(c, m); const uint32_t car = (uint32_t)c.r[3], st = ld32(m, car + 0xC), set = ld32(m, car + 0x10); DriveCar& k = g_dc[i];
        if (k.car != car || g_dstep - k.seen > 400) d_fresh(k, car, i); k.seen = g_dstep; k.age += dt; k.ai = (uint8_t)(ld8(m, st + 3) - 1) < 2; k.hp = !k.ai; if (k.hp) g_dme = i;
        float v[2]; for (int a = 0; a < 2; a++) v[a] = (float)ldf32(m, st + 0x6A0 + a * 4); for (int a = 0; a < 3; a++) k.p[a] = (float)ldf32(m, st + 0x14 + a * 4);
        const float sp = __builtin_sqrtf(v[0] * v[0] + v[1] * v[1]); k.hdg = (float)ldf32(m, st + 0x6D8); const float s = c_sin(k.hdg), co = c_cos(k.hdg); const float gas = (float)ldf32(m, st + 0x524); k.race = k.mu > 1.42f;
        k.fuel -= gas * dt / 900; if (k.fuel < 0.1f) k.fuel = 0.1f;   // 15 minutes at full throttle
        int soft = 0; float lock = 0, use = 0, fy = 0, fz = 1, sa2 = 0;
        for (int w = 0; w < 4; w++) {
            const uint32_t a = st + 0x74 + w * 0x114; const float load = d_lim((float)ldf32(m, a + 0x54), 0, 20000), grip = d_lim((float)ldf32(m, a + 0x58), 0, 30000), sl = d_lim(d_abs((float)ldf32(m, a + 0x3C)), 0, 1), sa = d_lim(d_abs((float)ldf32(m, a + 0x24)), 0, 1), roll = (float)ldf32(m, a + 0x34), road = (float)ldf32(m, a + 0x30); const bool grass = ld8(m, a + 0xE9) != 0; soft += grass;
            const float all = sl + sa, slide = grass ? 0 : grip * d_lim(all * 9, 0, 1) * sp * d_lim(all, 0, 1);   // W rubbed off
            k.T[w] = d_lim(k.T[w] + (slide + load * sp * 0.040f - (60 + 3.0f * sp) * (k.T[w] - 25)) * dt / 6500, 15, 190); k.wear[w] = d_lim(k.wear[w] + slide * dt / 7e6f, 0, 1);
            const float ped = d_lim((float)ldf32(m, a + 0x84), 0, 1), most = ped * (float)ldf32(m, set + 0x1358 + (w >> 1) * 4) / 0.3f, bf = most < grip ? most : grip;
            k.Tb[w] = d_lim(k.Tb[w] + (bf * d_lim(d_abs(roll), 0, 110) - (15 + 1.6f * sp) * (k.Tb[w] - 25)) * dt / (k.race ? 5500 : 4200), 20, 950);
            const float u = grass ? 0 : sl * 9 > sa * 7.5f ? sl * 9 : sa * 7.5f; if (u > use) use = u; if (ped > 0.1f && sp > 6 && d_abs(roll) < 0.35f * d_abs(road)) lock = 1;   // 1 = as much slip as the tyre can use (11 %, 7.6 degrees)
            const float q = grass || sp < 3 ? 0 : d_lim((u - 0.75f) * 1.3f, 0, 1.15f) * d_lim(load / 4500, 0.2f, 1.3f); k.squeal[w] += (q - k.squeal[w]) * d_lim(dt * 14, 0, 1);
            if (w < 2) { fy += (float)ldf32(m, a + 0x74); fz += load; sa2 += sa * 0.5f; }
        }
        // blows from walls and cars (in chaos mode crash.inc looks after them)
        const float d0 = v[0] - k.v[0], d1 = v[1] - k.v[1], hit = __builtin_sqrtf(d0 * d0 + d1 * d1), was = __builtin_sqrtf(k.v[0] * k.v[0] + k.v[1] * k.v[1]); if (k.cool > 0) k.cool -= dt;
        if (k.age > 2 && hit > 2.2f && hit < 90 && k.cool <= 0) {
            k.cool = 0.6f; const float x = -(d0 * co + d1 * s) / hit, y = (d0 * s - d1 * co) / hit;   // where it came from: right, front
            if (!g_dbg.crash && hit > 3) { const float e = (hit - 2) / 14; k.bend = d_lim(k.bend + (x > 0 ? -1 : 1) * e * (0.4f + 0.6f * d_abs(x)), -0.8f, 0.8f); if (y > 0.5f) k.eng = d_lim(k.eng + e * 0.6f, 0, 0.6f); if (!k.flat && hit > 6 && d_abs(x) > 0.3f && c_rnd() < 0.35f) { k.flat = 1 + (y > 0 ? 0 : 2) + (x > 0 ? 1 : 0); if (k.hp) d_say(3, 4); } d_log("is damaged by a blow of m/s", i, hit); if (k.hp && !k.flat) d_say(y > 0.5f ? 4 : 5, 3); }
            if (k.hp && drive_pen() && y > 0.4f && k.pen <= 0) for (int j = 0; j < n && j < 32; j++) { const DriveCar& o = g_dc[j]; if (j == i || !o.car || g_dstep - o.seen > 2) continue; const float dx = o.p[0] - k.p[0], dy = o.p[1] - k.p[1], f = -dx * s + dy * co, r = dx * co + dy * s; if (f > 2 && f < 7 && d_abs(r) < 2 && was - o.sp > 3) { k.pen = 4; d_say(2, 4); d_log("rams car", i, (float)j); break; } }
        }
        if (k.hp && drive_pen()) {   // cutting a corner: all four wheels off the road, and hardly any speed lost by it
            if (hit > 1.5f) k.shoved = 5; else if (k.shoved > 0) k.shoved -= dt; const CrashCar* cc = c_find(k.car);   // pushed off or broken is not cutting
            if (soft == 4 && sp > 18) { if (k.off == 0) k.offv = k.shoved > 0 || (cc && (cc->blown || cc->lost || cc->spin > 0 || cc->nobrake > 0)) ? 1e9f : sp; k.off += dt; k.back = 0; } else if (k.off > 0 && soft < 2) { k.back += dt; if (k.back > 0.25f) { if (k.off > 0.6f && k.off < 4 && sp > 20 && sp > k.offv * 0.85f && k.pen <= 0) { k.pen = 3; d_say(1, 3); d_log("cut a corner at m/s", i, sp); } k.off = 0; } } else if (sp < 10) k.off = 0;
        }
        if (k.pen > 0) k.pen -= dt;
        if (!g_dbg.crash && (k.bend != 0 || k.flat) && sp > 4) { float a = d_abs(k.bend) > 0.08f ? k.bend : 0; if (k.flat) a += (k.flat - 1) & 1 ? -0.6f : 0.6f; stf32(m, st + 0x6CC, ldf32(m, st + 0x6CC) + a * d_lim(sp / 20, 0, 1) * dt); }
        if (k.hp) {
            const float ag = 1 / (dt * 9.81f), f = d_lim((-d0 * s + d1 * co) * ag, -2, 2), r = d_lim((d0 * co + d1 * s) * ag, -2, 2), t = d_lim(dt * 7, 0, 1); if (hit < 2) { g_cam_f += (-f * 0.050f - g_cam_f) * t; g_cam_r += (-r * 0.040f - g_cam_r) * t; g_cam_u = -0.25f * (d_abs(g_cam_f) + d_abs(g_cam_r)); }
            static float ph; ph += dt * 13; if (ph > 1) ph -= 1; const float a = sp > 4 ? d_lim((use - 0.7f) * 1.6f, 0, 1) : 0; g_feel_s = (uint8_t)(a * a * 200); g_feel_l = lock > 0 ? (ph < 0.5f ? 190 : 40) : soft >= 2 && sp > 6 ? (uint8_t)(40 + 50 * d_abs(c_sin(k.p[0] * 2.1f + k.p[1] * 1.7f))) : k.flat || (g_dbg.crash && g_cc[i].blown) ? (sp > 3 ? 60 : 0) : 0; g_feel_t = (uint32_t)GetTickCount64();
            const float trail = d_lim(1.15f - sa2 * 6.5f, 0.12f, 1); g_dbg.ffb = d_lim(fy / fz * trail * 0.9f + (lock > 0 ? (ph < 0.5f ? 0.08f : -0.08f) : 0) + (soft ? 0.10f * c_sin(k.p[0] * 3.1f + k.p[1] * 2.3f) * d_lim(sp / 10, 0, 1) : 0) + (k.bend + (g_dbg.crash ? 0 : 0)) * 0.15f, -1, 1); g_dbg.ffb_speed = sp; g_dbg.ffb_t = g_feel_t;
            static uint32_t lt, ln; if (cmdline_opt("--feellog") && g_feel_t - lt > 200 && ln++ < 600) { lt = g_feel_t; const float v[7] = {(float)g_feel_s, (float)g_feel_l, g_dbg.ffb * 100, k.squeal[0] * 100, k.squeal[2] * 100, g_cam_f * 1000, sp}; rt_print("[FEEL]"); for (float x : v) { rt_print(x < 0 ? " -" : " "); rt_print_dec((uint64_t)d_abs(x)); } rt_print("\n"); }
            static float tell; if ((tell += dt) > 5) { tell = 0; d_log("tyre degrees front", i, k.T[0]); d_log("brake degrees front", i, k.Tb[0]); d_log("grip x1000", i, 1000 * k.mu); d_log("wear x1000", i, 1000 * k.wear[2]); }
        }
        k.v[0] = v[0]; k.v[1] = v[1]; k.sp = sp;
    }
    for (int i = 0; i < n && i < 32; i++) {   // who is right behind a rival?
        DriveCar& k = g_dc[i]; if (!k.car || g_dstep - k.seen > 2 || !k.ai) continue; const float s = c_sin(k.hdg), co = c_cos(k.hdg); float best = 16, side = 0;
        for (int j = 0; j < n && j < 32; j++) { const DriveCar& o = g_dc[j]; if (j == i || !o.car || g_dstep - o.seen > 2) continue; const float dx = o.p[0] - k.p[0], dy = o.p[1] - k.p[1], f = dx * s - dy * co, r = dx * co + dy * s; if (f > 3.5f && f < best && d_abs(r) < 5) { best = f; side = r; } }
        k.gap = best; k.side = side; k.press = d_lim(k.press + (best < 15 && k.sp > 12 ? dt : -2 * dt), 0, 5); if (k.err > 0) k.err -= dt; if (k.def > 0) k.def -= dt; if (k.defwait > 0) k.defwait -= dt;
        if (k.err <= 0 && k.age > 8 && k.sp > 14 && c_rnd() < dt * (0.004f + 0.012f * k.press) * (1.35f - k.skill)) { k.errk = (int)(c_rnd() * 2.99f); k.err = k.errk == 0 ? 0.45f + 0.3f * c_rnd() : k.errk == 1 ? 6.f : 0.5f + 0.4f * c_rnd(); d_log(k.errk == 0 ? "misses a gear, pressure s" : k.errk == 1 ? "will brake too late, pressure s" : "runs wide, pressure s", i, k.press); }
    }
}
// asked for its inputs, a computer driver answers with gas, brake, steering (radians, + = left), handbrake, gear at `q`
void rt_drive_ai(uint8_t* m, uint32_t car, uint32_t mode, uint32_t q) {
    if (mode != 1 || !drive_on()) return; int i = 0; DriveCar* k = d_find(car, &i); if (!k || k->age < 4) return; const float dt = 1.0f / (float)g_race_hz; float gas = (float)ldf32(m, q), br = (float)ldf32(m, q + 4), stw = (float)ldf32(m, q + 8);
    if (br > 0.08f) {   // a braking zone begins: the bold wait a moment, the careful lean on it from the start
        if (!k->braking) { k->braking = true; k->delay = 0.10f * k->nerve * c_rnd() + (k->err > 0 && k->errk == 1 ? 0.22f : 0); k->mult = 1.18f - 0.22f * k->nerve + 0.08f * (c_rnd() - 0.5f); if (k->errk == 1) k->err = 0; }
        if (k->delay > 0) { k->delay -= dt; br = 0; gas = 0; } else br = d_lim(br * k->mult, 0, 1); k->coast = 0.16f * (1 - k->nerve);
    } else { k->braking = false; if (k->coast > 0) { k->coast -= dt; if (gas > 0.3f) gas = 0.3f; } }
    if (k->err > 0 && k->errk == 0) gas = 0; if (k->err > 0 && k->errk == 2) stw *= 0.80f;
    if (k->def <= 0 && k->defwait <= 0 && k->nerve > 0.35f && k->press > 1.0f && k->gap > 5 && k->gap < 14 && k->sp > 22 && d_abs(stw) < 0.010f && br < 0.05f && d_abs(k->side) > 0.5f) { k->def = 0.9f; k->defwait = 7; k->mult = 1; d_log("defends its line, gap m", i, k->gap); }   // one move, as the rules allow
    if (k->def > 0 && k->gap > 4.5f && d_abs(stw) < 0.02f) { const float a = 0.0045f * d_lim(35 / (k->sp + 1), 0.3f, 1.2f) * (k->def > 0.45f ? 1.f : -0.8f); stw += k->side > 0 ? -a : a; }
    gas = d_lim(gas, 0, 0.955f + 0.045f * k->pace); stf32(m, q, gas); stf32(m, q + 4, br); stf32(m, q + 8, stw);
}
static void drive_input(uint8_t* m, uint32_t car) {   // after the pedals were set: weight of the fuel (3 % of the car), a hurt engine, a penalty
    if (!drive_on()) return; DriveCar* k = d_find(car); if (!k) return; const uint32_t st = ld32(m, car + 0xC); float f = 1 - 0.03f * k->fuel; if (!g_dbg.crash) f *= 1 - k->eng; float top = k->pen > 0 && k->sp > 14 ? 0.25f : 1;
    for (uint32_t o = 0x524; o <= 0x528; o += 4) { const float g = (float)ldf32(m, st + o); float x = g * f; if (x > top) x = top; if (x != g) stf32(m, st + o, x); }
}
static void drive_grip(uint8_t* m, uint32_t car) {
    if (!drive_on()) return; int i = 0; DriveCar* k = d_find(car, &i); if (!k) return; const uint32_t st = ld32(m, car + 0xC), set = ld32(m, car + 0x10); const bool noabs = k->hp && phys_level() >= 3;   // 00617858 eases the brake of a wheel that slips, whatever the ABS setting: give the pedal back
    for (int w = 0; w < 4; w++) { const uint32_t a = st + 0x74 + w * 0x114; const float load = (float)ldf32(m, a + 0x54), g = (float)ldf32(m, a + 0x58), full = noabs ? (float)ldf32(m, st + 0x52C) * d_lim((float)ldf32(m, set + 0x1374 + (w >> 1) * 4), 0.3f, 1) : 0; float b = (float)ldf32(m, a + 0x84); const bool grass = ld8(m, a + 0xE9) != 0; if (full > b) stf32(m, a + 0x84, b = full);
        if (g != k->wg[w]) { if (load > 800 && !grass) k->mu += (d_lim(g / load, 0.8f, 2.2f) - k->mu) * 0.001f;
            const float T = k->T[w]; float f = grass ? 1 : (k->race ? 0.91f : 0.80f) * (T < 75 ? 1 - 0.0016f * (75 - T) : T > 105 ? 1 - d_lim(0.0035f * (T - 105), 0, 0.25f) : 1) * (1 - 0.30f * k->wear[w]); if (!g_dbg.crash && k->flat == w + 1) f *= 0.45f; stf32(m, a + 0x58, g * f); k->wg[w] = (float)ldf32(m, a + 0x58); }
        if (b != k->wb[w] || b == 0) { const float hot = k->Tb[w] - (k->race ? 620 : 420); if (hot > 0 && b > 0) stf32(m, a + 0x84, b * (1 - d_lim(hot * 0.0022f, 0, 0.55f))); k->wb[w] = (float)ldf32(m, a + 0x84); } }
}
void rt_drive_squeal(uint8_t* m, uint32_t car, uint32_t w) { if (!drive_on() || w > 3) return; DriveCar* k = d_find(car); if (k) stf32(m, ld32(m, car + 0xC) + 0x74 + w * 0x114 + 0xFC, k->squeal[w]); }
// the head moves in the car: forward under braking, outwards in bends. 004E2D70 builds the view of the cameras in and on the car (r3, matrix at +0x10): the place of the finished camera is shifted along its own axes
PPU_DECL(004E2D70);
bool rt_drive_cam(PPUContext& c, uint8_t* m) {
    static volatile bool in; if (in || !drive_on() || (uint32_t)GetTickCount64() - g_feel_t > 200) return false; const uint32_t cam = (uint32_t)c.r[3]; in = true; f_004E2D70(c, m); in = false;
    const float d[3] = {g_cam_r, g_cam_u, -g_cam_f}; for (int a = 0; a < 3; a++) { float x = 0; for (int r = 0; r < 3; r++) x += d[r] * (float)ldf32(m, cam + 0x10 + r * 16 + a * 4); stf32(m, cam + 0x40 + a * 4, ldf32(m, cam + 0x40 + a * 4) + x); }   // rows: right, up, back, place in the world
    return true;
}
uint32_t rt_feel() { return (uint32_t)GetTickCount64() - g_feel_t > 150 ? 0 : g_feel_s | g_feel_l << 8; }
