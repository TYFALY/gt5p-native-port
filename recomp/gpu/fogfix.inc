// The fragment program's FOGC input is not a plain vertex output: x is the fog coordinate the vertex program wrote (o5.x), y the fog factor the
// hardware derives from it with the fog mode and parameters (registers 0x8CC..0x8D4). o5.yzw are clip distances and never reach the program.
// GT5 Prologue leaves hardware fog off (mode EXP, parameters 1.5 / 0: factor 1 everywhere), but its programs still lerp with that factor. Passing
// o5.y (0 when not written) put the whole crowd into the fog colour: the people drawn into the grandstand impostor textures were flat silhouettes.
// --fogfix=0 (ini fogfix=0) restores the old picture. Included by gpu.cpp.
static int g_fogfix = -1;
static bool fogfix_on() { int& v = g_fogfix; if (v < 0) v = strstr(opts(), "--fogfix=0") ? 0 : 1; return v == 1; }
static bool reads_fog(const FPIns* prog, int np) {
    for (int pc = 0; pc < np; pc++) { const FPIns& I = prog[pc]; for (int k = 0; k < 3; k++) if ((I.w[1 + k] & 3) == 1 && ((I.w[0] >> 13) & 0xF) == 3) return true; if (I.w[0] & 1) break; }
    return false;
}
// pad3.x bit 31: fogfix on (bits 0-15 are the shadow-map units)
static const char* FOG_SRC = " if (pad3.x >> 31) f[3] = float4(f[3].x, 1, 0, 0);\n";
// Sharper crowds (--crowdres=1..4, ini crowdres=): the grandstand people are 3D models drawn every frame into a 512x128 picture and then into a
// 512x255 atlas with its own smaller levels, and the stands show cards cut from that atlas. At 3840x2160 a person 100 pixels tall came from about
// 30 texels. Both targets are drawn crowdres times larger (4 = 2048x1020, 8 MB); the game's level choice per card stays as it is.
static int g_crowdres = -1;
static int crowdres() { int& v = g_crowdres; if (v < 0) { const char* p = strstr(opts(), "--crowdres"); v = !p ? 4 : p[10] == '=' ? atoi(p + 11) : 1;   // the ini hands "crowdres=1" over as "--crowdres"
    if (v < 1) v = 1; if (v > 4) v = 4; } return v; }
static uint32_t crowd_scale(uint32_t cw, uint32_t ch) { return cw == 512 && (ch == 128 || ch == 255) ? (uint32_t)crowdres() : 1; }
