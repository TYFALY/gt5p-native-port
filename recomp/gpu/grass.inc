// The 3D grass beside the track (GTCourse::RenderGrass, NOTES bi): the game's own program, with three changes. Included by gpu.cpp before build_ps.
// 1 every blade card is lit by its own angle to the sun, so half of them were nearly black on a bright lawn: GRASS_TOP keeps only part of that difference;
// 2 the edge of a blade is cut at half a pixel instead of being thinned out, so near blades are solid;
// 3 the distance fade picks scattered pixels: the 2x2 pattern of alpha-to-coverage switched off whole rows and the grass got stripes.
enum { GRASS_KEY = 0x0FD7EC63 };
static const char* GRASS_TOP = " f[5].rgb = lerp(f[5].rgb, 1, 0.6);\n";
static const char* GRASS_END =
    " if (afunc == 8) { float fd = max(f[5].w, 1 / 255.0), ga = r64.w / fd; ga = saturate((ga - 0.45) / max(fwidth(ga), 0.05) + 0.5);\n"
    "  if (ga * saturate(fd * 1.5) <= frac(52.9829189 * frac(dot(floor(IN.pos.xy), float2(0.06711056, 0.00583715))))) discard; r64.w = 1; }\n";
