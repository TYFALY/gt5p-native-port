// Smoke of races, --smoke=1: the game's tyre smoke and dust as volumes (the renderer draws them, gpu/smoke.hlsl). Small maths shared with drive.inc.
// Hooks (build.sh): rt_smoke_draw before the smoke of one view is drawn (00630928), rt_smoke_puff around one puff (0062F040).
PPU_DECL(0062F040);
static float c_sin(float x) { x = x * 0.15915494f; x -= __builtin_floorf(x + 0.5f); float y = 8 * x * (1 - 2 * __builtin_fabsf(x)); return y * (0.775f + 0.225f * __builtin_fabsf(y)); }
static float c_cos(float x) { return c_sin(x + 1.5707963f); }
static uint32_t g_crng = 2463534242u;
static inline float c_rnd() { g_crng ^= g_crng << 13; g_crng ^= g_crng >> 17; g_crng ^= g_crng << 5; return (float)(g_crng >> 8) / 16777216.0f; }
void rt_smoke_draw(PPUContext& c0, uint8_t* m) { if (g_dbg.smoke) stf32(m, (uint32_t)c0.r[3] + 0x8424 * 4, 1e12f); }   // r3 = the pool of puffs: never the small extra picture, it has blocky edges
bool rt_smoke_puff(PPUContext& c, uint8_t* m) {   // the corners' picture coordinates carry which puff it is and its age: 8 * number + corner (-1 or 1), see gpu/smoke.hlsl
    static volatile uint32_t in; const uint32_t me = GetCurrentThreadId(); if (in == me || !g_dbg.smoke) return false; const uint32_t f = (uint32_t)c.r[3], t = (uint32_t)c.r[4]; uint32_t old[8]; float u[8], lo[2] = {9, 9}, hi[2] = {-9, -9};
    for (int i = 0; i < 8; i++) { old[i] = ld32(m, t + i * 4); __builtin_memcpy(&u[i], &old[i], 4); if (u[i] < lo[i & 1]) lo[i & 1] = u[i]; if (u[i] > hi[i & 1]) hi[i & 1] = u[i]; }
    float life = (float)ldf32(m, f + 0x20), age = life > 0 ? (float)ldf32(m, f + 0x64) / life : 0; age = age < 0 ? 0 : age > 1 ? 1 : age;
    float R = (float)ldf32(m, f + 0x5C) * 8; R = R < 1 ? 1 : R > 63 ? 63 : R; const float id[2] = {(float)(((f >> 4) * 2654435761u >> 27) + 32 * (uint32_t)R), (float)(1 + (uint32_t)(age * 63))};
    for (int i = 0; i < 8; i++) stf32(m, t + i * 4, 8 * id[i & 1] + (u[i] > (lo[i & 1] + hi[i & 1]) * 0.5f ? 1.f : -1.f)); in = me; f_0062F040(c, m); in = 0; for (int i = 0; i < 8; i++) st32(m, t + i * 4, old[i]); return true;
}
