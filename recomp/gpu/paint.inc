// Car paint (--carpaint): programs that reflect the car's surroundings (cube map on unit 14) get an extra step on their final colour. Included by gpu.cpp before build_ps.
// GT5P_PAINT=file.hlsl replaces the built-in text without a rebuild (tools/paintlab.py: one picture in ~4 s).
static const char* PAINT_SRC =
#include "paint.hlsl"
;
static float g_paint = -1;   // strength
static float paint_str() { if (g_paint < 0) { const char* c = strstr(opts(), "--carpaint"); g_paint = !c ? 0.f : c[10] == '=' ? (float)atof(c + 11) : 1.f; if (!(g_paint >= 0 && g_paint <= 2)) g_paint = 1; } return g_paint; }
static bool paint_on() { return paint_str() > 0 && !(g_reg[0x310 / 4] & 1); }   // not on see-through draws: stickers on windows would turn into bright rectangles
static bool paint_prog(const FPIns* prog, int np) {
    for (int pc = 0; pc < np; pc++) { uint32_t op = (prog[pc].w[0] >> 24) & 0x3F; if ((op == 23 || op == 25 || op == 47 || op == 49) && ((prog[pc].w[0] >> 17) & 15) == 14) return true; if (prog[pc].w[0] & 1) break; }
    return false;
}
static const char* paint_src() {
    static char* own; const char* f = getenv("GT5P_PAINT"); if (!f || own) return own ? own : PAINT_SRC;
    FILE* h = fopen(f, "rb"); if (!h) return PAINT_SRC; own = (char*)calloc(1, 65536); fread(own, 1, 65535, h); fclose(h); if (own[0] == 'R') { char* e = strrchr(own, ')'); if (e) *e = 0; own = strchr(own, 10); } return own;
}
static int paint_sun(const FPIns* prog, int np) {   // number of the constant that is the direction to the light: first dot product with a constant
    for (int pc = 0; pc < np; pc++) { if (((prog[pc].w[0] >> 24) & 0x3F) == 5 && prog[pc].has_k) return pc; if (prog[pc].w[0] & 1) break; } return -1; }
static int paint_kind(const FPIns* prog, int np) {   // 2 = paint: its colour comes from a table read by viewing angle; 1 = painted picture (race cars); 0 = glass, lamps, chrome
    for (int pc = 0; pc < np; pc++) { uint32_t op = (prog[pc].w[0] >> 24) & 0x3F; if ((op == 23 || op == 25 || op == 47 || op == 49) && ((prog[pc].w[0] >> 17) & 15) == 0) return (prog[pc].w[1] & 3) == 0 ? 2 : 1; if (prog[pc].w[0] & 1) break; } return 0; }
static bool paint_vs(const char* src) {   // a car body's vertex program: normal and eye vector go out with their w unused, which has room for the place on the car (paint flakes)
    return strstr(src, " o12.x = ") && strstr(src, " o10.x = ") && !strstr(src, " o10.w = ") && !strstr(src, " o11.w = ") && !strstr(src, " o12.w = ") && strstr(src, "IN.i0.");
}
