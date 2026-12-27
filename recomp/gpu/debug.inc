// Debug channel: in-game menu (F1) and a local named pipe \\.\pipe\gt5p-<pid> that tools/gt5.py and the MCP server talk to. One text command per
// connection, text answer. On with --debug (ini debug=1). Commands that touch the picture run on the RSX thread at the next flip (dbg_tick); memory,
// input, pause and thread commands answer directly, so they also work when the game hangs. "help" lists everything. Included by gpu.cpp after present.inc.
#include <string>
#include <vector>
#include <functional>
#include <memory>
struct DLock { uint32_t ea; std::vector<uint8_t> v; };
struct DJob { std::function<void(std::string&)> fn; std::string out; HANDLE done; ~DJob() { CloseHandle(done); } };
static struct { CRITICAL_SECTION cs; std::vector<std::shared_ptr<DJob>> jobs; std::vector<DLock> locks; std::string shot; Surf* disp; uint32_t dispoff; int sel; bool open, tried; uint64_t tex_t;
    std::vector<uint32_t> cand, prev; char ctype; HDC dc; HBITMAP bm; uint32_t* px; ID3D11Texture2D* mt; ID3D11ShaderResourceView* ms; ID3D11BlendState* bs; ID3D11PixelShader* ps; float fps; uint32_t* hits; uint64_t saved; } D;
static void dadd(std::string& o, const char* f, ...) { char b[2048]; va_list a; va_start(a, f); int n = vsnprintf(b, sizeof b, f, a); va_end(a); if (n > 0) o.append(b, n < (int)sizeof b ? n : sizeof b - 1); }
static bool d_rd(uint32_t ea, void* p, size_t n) { SIZE_T g = 0; return ReadProcessMemory(GetCurrentProcess(), g_mem + ea, p, n, &g) && g == n; }
static bool d_wr(uint32_t ea, const void* p, size_t n) { SIZE_T g = 0; bool ok = WriteProcessMemory(GetCurrentProcess(), g_mem + ea, p, n, &g) && g == n; if (ok) mark_written(ea, (uint32_t)n); return ok; }

// ---- live settings
static void d_drop_surfaces() { for (auto& s : g_surf) if (s.used) { if (!s.depth && s.dirty) surf_readback(s); surf_free(s); } g_scene_ds = NULL; D.disp = NULL; }
static void d_drop_textures() { for (auto& e : g_tc) { if (e.srv) tex_drop(&e); e.decoded = 0; } }
struct DOpt { const char *name, *label; double lo, hi, step; double (*get)(); void (*set)(double); };
static double phys_opt() { static float v = -1; return g_dbg->knob[11] ? (double)(g_dbg->knob[11] - 1) : (double)air_opt(v, "--physics"); }   // the runtime reads it (runtime/physics.inc)
static const DOpt D_OPT[] = {
    {"res", "Picture lines (2160 = 4K)", 1, 2160, 360, [] { return (double)rnd(g_res * 1080); }, [](double v) { g_res = res_opt(v); d_drop_surfaces(); }},
    {"ssx", "3D scene width x", 1, 2, 1, [] { return (double)g_ssx; }, [](double v) { g_ssx = (uint32_t)v; d_drop_surfaces(); }},
    {"ssy", "3D scene height x", 2, 4, 2, [] { return (double)g_ssy; }, [](double v) { g_ssy = v >= 3 ? 4 : 2; d_drop_surfaces(); }},
    {"texup", "Sharper textures", 0, 1, 1, [] { return (double)(TU.on > 0); }, [](double v) { TU.on = v > 0; d_drop_textures(); }},
    {"rtgi", "Ray-traced ambient light", 0, 3, 0.25, [] { return (double)RT.str; }, [](double v) { RT.str = (float)v; }},
    {"dxr", "  with ray tracing hardware (1-3 = quality)", 0, 3, 1, [] { return (double)x_quality(); }, [](double v) { X.qual = (int)v; }},
    {"rtview", "  show the light alone", 0, 1, 1, [] { return (double)g_rtview; }, [](double v) { g_rtview = v > 0; }},
    {"ssao", "Contact shade (ambient occlusion)", 0, 2, 0.25, [] { return (double)SSAO.str; }, [](double v) { SSAO.str = (float)v; }},
    {"shadows", "Sun shadows", 0, 1, 1, [] { return (double)g_shadowcmp; }, [](double v) { g_shadowcmp = v > 0; }},
    {"shadowsoft", "  soft edges", 0, 2, 0.25, [] { return (double)softsh(); }, [](double v) { g_softsh = (float)v; }},
    {"shadowres", "  shadow sharpness (1 = PS3)", 1, 4, 1, [] { return (double)shadowres(); }, [](double v) { g_shres = (int)v; d_drop_surfaces(); }},
    {"cuberes", "Car reflection sharpness (1 = PS3)", 1, 4, 1, [] { return (double)cuberes(); }, [](double v) { g_cuberes = (int)v; d_drop_surfaces(); }},
    {"carpaint", "Clear-coat car paint", 0, 2, 0.25, [] { return (double)paint_str(); }, [](double v) { g_paint = (float)v; }},
    {"grade", "Colour and glow", 0, 2, 0.25, [] { return (double)grade_str(); }, [](double v) { GR.parsed = true; GR.str = (float)v; }},
    {"physics", "Realistic driving (2 no aids, 3 no ABS; next race)", 0, 3, 1, [] { return phys_opt(); }, [](double v) { g_dbg->knob[11] = (uint32_t)v + 1; }},
    {"chaos", "Chaos mode (crashes, blowouts, flips, damage)", 0, 1, 1, [] { return (double)(g_dbg->crash != 0); }, [](double v) { g_dbg->crash = v > 0; }},
    {"smoke", "Volumetric smoke and dust", 0, 1, 1, [] { return (double)g_dbg->smoke; }, [](double v) { g_dbg->smoke = v > 0; }},
    {"flare", "Lens flare", 0, 2, 0.25, [] { return (double)flare_str(); }, [](double v) { AIR.flare = (float)v; }},
    {"fogfix", "Crowd colours (fog factor)", 0, 1, 1, [] { return (double)fogfix_on(); }, [](double v) { g_fogfix = v > 0; }},
    {"crowdres", "Crowd sharpness (1-4)", 1, 4, 1, [] { return (double)crowdres(); }, [](double v) { g_crowdres = (int)v; d_drop_surfaces(); }},
    {"dlss", "NVIDIA DLSS (1 DLAA, 2 quality - 4 fast)", 0, 4, 1, [] { return (double)dl_opt(); }, [](double v) { DL.opt = (int)v; d_drop_later = true; }},
    {"aimodel", "  model (0 auto, 12 = L, 13 = M)", 0, 13, 1, [] { return (double)dl_model(); }, [](double v) { DL_model = v >= 10 ? (int)v : v > 0 && dl_model() == 0 ? 10 : 0; }},
    {"sharpen", "Sharpening after DLSS", 0, 1, 0.1, [] { return (double)sharp_str(); }, [](double v) { PO.sharp = (float)v; }},
    {"dof", "Background blur in replays", 0, 2, 0.25, [] { return (double)dof_str(); }, [](double v) { PO.dof = (float)v; }},
    {"fgflow", "  guess the motion (test)", 0, 1, 1, [] { return (double)g_nofx; }, [](double v) { g_nofx = v > 0; }},
    {"dlssview", "  show the motion", 0, 2, 1, [] { return (double)DL.view; }, [](double v) { DL.view = (int)v; }},
    {"reflex", "NVIDIA Reflex (2 = boost)", 0, 2, 1, [] { return (double)dl_reflex(); }, [](double v) { DL.rfx = (int)v; }},
    {"fxaa", "Edge smoothing (FXAA)", 0, 1, 1, [] { return (double)P.aa; }, [](double v) { P.aa = v > 0; }},
    {"texpack", "Replacement textures", 0, 1, 1, [] { return (double)(tp_on() > 0); }, [](double v) { tp_on(); TP.on = v > 0; d_drop_textures(); }},
    {"upscale", "Sharpened window scaling", 0, 1, 1, [] { return (double)P.up; }, [](double v) { P.up = v > 0; }},
    {"motionblur", "Motion blur", 0, 2, 0.25, [] { return (double)mblur_str(); }, [](double v) { P.mb = (float)v; }},
    {"fps", "FPS counter", 0, 1, 1, [] { return (double)!g_nofps; }, [](double v) { g_nofps = v <= 0; }},
    {"drawlimit", "Draw only the first N x100", 0, 100, 1, [] { return g_dbgr.limit / 100.0; }, [](double v) { g_dbgr.limit = (uint32_t)(v * 100); }},
    {"speed", "Game speed %", 10, 400, 10, [] { return (double)g_dbg->speed; }, [](double v) { g_dbg->speed = (uint32_t)v; }},
    {"pause", "Pause (F2; F3 = one frame)", 0, 1, 1, [] { return (double)g_dbg->paused; }, [](double v) { g_dbg->step = 0; g_dbg->paused = v > 0; }},
};
static const int D_NOPT = sizeof D_OPT / sizeof D_OPT[0];
// F8 / "save": write the picture settings into gt5p.ini next to the exe (changes the lines that are there, adds missing ones, keeps comments)
static double vr_want(const char* n, double v);   // vram.inc
static std::string d_save() {
    char p[MAX_PATH]; GetModuleFileNameA(NULL, p, MAX_PATH - 32); char* q = strrchr(p, '\\'); strcpy(q ? q + 1 : p, "gt5p.ini");
    std::string t; if (FILE* f = fopen(p, "rb")) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) t.append(b, n); fclose(f); }
    static const char* const K[][2] = {{"res", "res"}, {"ssx", "ssx"}, {"ssy", "ssy"}, {"texup", "texup"}, {"texpack", "texpack"}, {"rtgi", "rtgi"}, {"motionblur", "motionblur"}, {"dxr", "dxr"}, {"ssao", "ssao"}, {"chaos", "chaos"}, {"smoke", "smoke"}, {"dlss", "dlss"}, {"aimodel", "aimodel"}, {"sharpen", "sharpen"}, {"dof", "dof"}, {"shadowsoft", "shadowsoft"}, {"reflex", "reflex"}, {"shadows", "shadowcmp"}, {"shadowres", "shadowres"}, {"cuberes", "cuberes"}, {"carpaint", "carpaint"}, {"grade", "grade"}, {"flare", "flare"}, {"physics", "physics"}, {"fogfix", "fogfix"}, {"crowdres", "crowdres"}, {"fxaa", "fxaa"}, {"upscale", "upscale"}, {"fps", "fps"}};
    { std::string u = "\n" + t; size_t c = u.find("\ncrashes="); if (c != std::string::npos && u.find("\nchaos=") == std::string::npos) t.replace(c, 7, "chaos"); }   // the old name of the switch
    for (auto& k : K) for (auto& o : D_OPT) if (!strcmp(o.name, k[0])) {
        char v[64]; double w = vr_want(o.name, o.get()); if (!strcmp(o.name, "res")) w = w == 1080 ? 1 : w == 2160 ? 2 : w; snprintf(v, sizeof v, "%s=%g", k[1], w); size_t n = strlen(k[1]), i = 0; bool done = false;
        while (i < t.size()) { size_t e = t.find('\n', i); if (e == std::string::npos) e = t.size(); if (t.compare(i, n, k[1]) == 0 && t[i + n] == '=') { size_t x = e; if (x > i && t[x - 1] == '\r') x--; t.replace(i, x - i, v); done = true; break; } i = e + 1; }
        if (!done) { if (!t.empty() && t.back() != '\n') t += "\r\n"; t += v; t += "\r\n"; } }
    FILE* f = fopen(p, "wb"); if (!f) return "error: cannot write gt5p.ini\n"; fwrite(t.data(), 1, t.size(), f); fclose(f); return std::string("saved to ") + p + "\n";
}
static const DOpt& d_opt(const char* n) { for (auto& q : D_OPT) if (!strcmp(q.name, n)) return q; return D_OPT[0]; }   // by name: positions move when an option is added
static void d_set(const DOpt& o, double v) { if (v < o.lo) v = o.lo; if (v > o.hi) v = o.hi; o.set(v); }

// ---- value scan (find where the game keeps something): scan new <u8|u16|u32|f32> <lo> [hi] | scan next <=|!=|+|-|value> [value]
static double d_val(char t, const uint8_t* p) { if (t == '8') return p[0]; if (t == '6') return p[0] << 8 | p[1]; uint32_t v = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; if (t == 'f') { float f; memcpy(&f, &v, 4); return f == f ? f : 1e300; } return v; }
static double d_bits(char t, uint32_t v) { uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; return d_val(t == '8' || t == '6' ? 'u' : t, b); }
static uint32_t d_raw(char t, const uint8_t* p) { return t == '8' ? p[0] : t == '6' ? (uint32_t)(p[0] << 8 | p[1]) : (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void d_scan_out(std::string& o) { dadd(o, "%zu candidates\n", D.cand.size()); for (size_t i = 0; i < D.cand.size() && i < 400; i++) dadd(o, "%08X = %g\n", D.cand[i], d_bits(D.ctype, D.prev[i])); }
static void d_scan(const std::vector<std::string>& a, std::string& o) {
    if (a.size() >= 4 && a[1] == "new") {
        const std::string& ty = a[2]; D.ctype = ty == "u8" ? '8' : ty == "u16" ? '6' : ty == "f32" ? 'f' : 'u'; uint32_t st = D.ctype == '8' ? 1 : D.ctype == '6' ? 2 : 4; D.cand.clear(); D.prev.clear();
        double lo = strtod(a[3].c_str(), NULL), hi = a.size() > 4 ? strtod(a[4].c_str(), NULL) : lo; if (D.ctype == 'f' && hi == lo) { double e = fabs(lo) * 1e-4 + 1e-6; lo -= e; hi += e; }
        static uint8_t buf[1 << 20]; MEMORY_BASIC_INFORMATION m;
        for (uint64_t ea = 0x10000; ea < 0xC0000000ull;) { if (!VirtualQuery(g_mem + ea, &m, sizeof m)) break; uint64_t e = (uint8_t*)m.BaseAddress + m.RegionSize - g_mem; if (e > 0xC0000000ull) e = 0xC0000000ull;
            if (m.State == MEM_COMMIT) for (uint64_t q = ea; q < e; q += sizeof buf) { size_t n = (size_t)(e - q < sizeof buf ? e - q : sizeof buf); if (!d_rd((uint32_t)q, buf, n)) continue;
                for (size_t i = 0; i + st <= n; i += st) { double v = d_val(D.ctype, buf + i); if (v >= lo && v <= hi) { D.cand.push_back((uint32_t)(q + i)); D.prev.push_back(d_raw(D.ctype, buf + i)); if (D.cand.size() >= 30000000) { dadd(o, "too many matches, stopped at %08X\n", (uint32_t)(q + i)); goto done; } } } }
            ea = e; }
    done: d_scan_out(o);
    } else if (a.size() >= 3 && a[1] == "next") {
        char op = a[2][0]; double v = strtod(a[a.size() > 3 ? 3 : 2].c_str(), NULL), tol = D.ctype == 'f' ? fabs(v) * 1e-3 + 1e-5 : 0; size_t k = 0; bool rel = op == '=' || op == '!' || ((op == '+' || op == '-') && a[2].size() == 1);
        for (size_t i = 0; i < D.cand.size(); i++) { uint8_t b[4] = {}; if (!d_rd(D.cand[i], b, D.ctype == '8' ? 1 : D.ctype == '6' ? 2 : 4)) continue; uint32_t r = d_raw(D.ctype, b); double n = d_bits(D.ctype, r), p = d_bits(D.ctype, D.prev[i]);
            bool ok = !rel ? fabs(n - v) <= tol : op == '=' ? r == D.prev[i] : op == '!' ? r != D.prev[i] : op == '+' ? n > p : n < p; if (ok) { D.cand[k] = D.cand[i]; D.prev[k++] = r; } }
        D.cand.resize(k); D.prev.resize(k); d_scan_out(o);
    } else o += "scan new <u8|u16|u32|f32> <value> [max] | scan next <value | = (same) | != (changed) | + (grew) | - (shrank)>\n";
}

// ---- commands
static const char* D_HELP =
"status                       frame rate, flips, pause/speed, draw count, camera\n"
"pause | resume | step [n]    stop the game at the next frame / go on / advance n frames\n"
"speed <percent>              slow motion or fast forward (10-400)\n"
"pad <keys> [flips] [lx ly]   press buttons: C cross O circle T triangle Q square U D L R d-pad S start E select A L1 B R1 G L2 H R2 N none; sticks 0-255\n"
"texexport <folder>          write every texture in use as RGBA (tools/texpack.py); without a folder: stop\n"
"get | set <name> <value>     live settings (res ssx texup rtgi ssao shadows fxaa upscale ...)\n"
"menu [on|off]                in-game menu (F1)\n"
"save                         write the picture settings to gt5p.ini (F8)\n"
"shot <file.bmp> [window]     picture at full resolution; window = as shown, with menu and FPS counter\n"
"capture                      write the next frame as frameNNNN.cap (replayable offline)\n"
"read <ea> <n> | write <ea> <hex>          guest memory\n"
"lock <ea> <hex> | unlock [ea] | locks     keep a value fixed (rewritten every frame)\n"
"scan new <type> <v> [max] | scan next ..  find a value in memory\n"
"script on | off | dump        record every call the menu scripts make into the engine (tools/gt5.py script)\n"
"threads                      what every guest thread is waiting for, with its call chain\n"
"draws [first] [count]        draw calls of the next frame: target, size, shader, triangles, textures\n"
"skip draw <a> [b] | skip fp <key> | skip clear       leave draws out to see what they paint\n"
"textures [min size]          textures in video memory; tex <index> <file.bmp> saves one\n"
"trace <file> [ms]             timeline of every thread (tools/timeline.py)\n"
"targets                      render targets; target <offset> <file.bmp> saves one\n"
"hits on | off | clear | hits dump <file>   count calls of every game function (tools/gt5.py funcs)\n"
"quit                         close the game\n";
static bool d_job(std::string& out, std::function<void(std::string&)> fn, DWORD ms = 4000) {   // run on the RSX thread
    auto j = std::make_shared<DJob>(); j->fn = fn; j->done = CreateEventA(NULL, TRUE, FALSE, NULL);
    EnterCriticalSection(&D.cs); D.jobs.push_back(j); LeaveCriticalSection(&D.cs);
    if (WaitForSingleObject(j->done, ms) != WAIT_OBJECT_0) { out += "error: no frame was drawn in time (loading or hung); try again or use 'threads'\n"; return false; }
    out += j->out; return true;
}
static void d_exec(const std::string& line, std::string& o) {
    std::vector<std::string> a; { size_t i = 0; while (i < line.size()) { while (i < line.size() && line[i] <= ' ') i++; if (i >= line.size()) break; size_t e; if (line[i] == '"') { e = line.find('"', ++i); } else { e = i; while (e < line.size() && line[e] > ' ') e++; } if (e == std::string::npos) e = line.size(); a.push_back(line.substr(i, e - i)); i = e + 1; } }
    if (a.empty()) return; const std::string& c = a[0]; auto hx = [&](size_t i) { return (uint32_t)(i < a.size() ? strtoull(a[i].c_str(), NULL, 16) : 0); }; auto num = [&](size_t i, int d) { return i < a.size() ? atoi(a[i].c_str()) : d; };
    if (c == "help") o += D_HELP;
    else if (c == "status") {
        dadd(o, "pid %u\nflips %u\nfps %.1f\npaused %u\nspeed %u\ndraws %u\nwindow %ux%u\npicture %ux%u\nmenu %d\nlocks %zu\ntexup_mb %u\ntexpack %u replaced, latest %u ms, %u more than two pictures late, on average %u ms, %u read ahead and %u of them used\nshaders %d pixel, %d vertex\n", (unsigned)GetCurrentProcessId(), g_dbg->flips, D.fps, g_dbg->frozen, g_dbg->speed, g_dbgr.last, P.scw, P.sch, rnd(g_dispw * g_res), rnd(g_disph * g_res), D.open, D.locks.size(), (unsigned)(TU.bytes >> 20), (unsigned)TP.n, TP.late, TP.nlate, TP.n ? (unsigned)(TP.sum / TP.n) : 0u, TA.nready, TA.nused, g_nps, g_nvse);
        if (g_cam.frame + 2 >= g_frame && g_frame > 2) dadd(o, "camera fov %.1f deg vertical\n", 2 * atan(g_cam.ty) * 57.29578); else o += "camera none (2D screen)\n"; }
    else if (c == "pause") { g_dbg->step = 0; g_dbg->paused = 1; for (int i = 0; i < 100 && !g_dbg->frozen; i++) Sleep(5); dadd(o, g_dbg->frozen ? "paused at flip %u\n" : "will pause at the next frame (now flip %u)\n", g_dbg->flips); }
    else if (c == "resume") { g_dbg->paused = 0; o += "running\n"; }
    else if (c == "step") { uint32_t n = (uint32_t)num(1, 1), t = g_dbg->flips + n; g_dbg->paused = 1; g_dbg->step = n; for (int i = 0; i < 1000 && (g_dbg->flips < t || !g_dbg->frozen); i++) Sleep(5); dadd(o, "flip %u\n", g_dbg->flips); }
    else if (c == "knob") { uint32_t k = (uint32_t)num(1, 0) & 15; if (a.size() > 2) g_dbg->knob[k] = (uint32_t)num(2, 0); dadd(o, "knob %u = %u\n", k, g_dbg->knob[k]); }
    else if (c == "speed") { d_set(d_opt("speed"), num(1, 100)); dadd(o, "speed %u%%\n", g_dbg->speed); }
    else if (c == "pad" && a.size() > 1) {
        uint32_t d1 = 0, d2 = 0; g_dbg->pad_until = 0;
        for (char k : a[1]) switch (k) { case 'C': d2 |= 0x40; break; case 'O': d2 |= 0x20; break; case 'T': d2 |= 0x10; break; case 'Q': d2 |= 0x80; break; case 'R': d1 |= 0x20; break; case 'L': d1 |= 0x80; break; case 'U': d1 |= 0x10; break; case 'D': d1 |= 0x40; break;
            case 'S': d1 |= 8; break; case 'E': d1 |= 1; break; case 'A': d2 |= 4; break; case 'B': d2 |= 8; break; case 'G': d2 |= 1; break; case 'H': d2 |= 2; break; }
        g_dbg->pad_d1 = d1; g_dbg->pad_d2 = d2; g_dbg->pad_sticks_on = a.size() > 3; if (a.size() > 3) { g_dbg->pad_stick[0] = g_dbg->pad_stick[1] = 128; g_dbg->pad_stick[2] = (uint8_t)num(3, 128); g_dbg->pad_stick[3] = (uint8_t)num(4, 128); }
        g_dbg->pad_until = g_dbg->flips + (uint32_t)num(2, 5); o += "ok\n"; }
    else if (c == "get" || c == "set") {
        if (c == "set") { bool f = false; for (auto& q : D_OPT) if (a.size() > 2 && a[1] == q.name) { f = true; double v = strtod(a[2].c_str(), NULL); if (!strcmp(q.name, "speed") || !strcmp(q.name, "pause")) d_set(q, v); else if (!d_job(o, [&q, v](std::string&) { d_set(q, v); })) return; } if (!f) { o += "error: unknown setting; 'get' lists them\n"; return; } }
        for (auto& q : D_OPT) if (c == "get" || a[1] == q.name) dadd(o, "%s %g   (%g..%g) %s\n", q.name, q.get(), q.lo, q.hi, q.label); }
    else if (c == "menu") { D.open = a.size() > 1 ? a[1] == "on" : !D.open; g_dbg->menu = D.open; dadd(o, "menu %s\n", D.open ? "on" : "off"); }
    else if (c == "shot" && a.size() > 1) { std::string f = a[1]; bool win = a.size() > 2; d_job(o, [f, win](std::string& q) {
        if (win) { if (!P.sc) { q += "error: no swapchain\n"; return; } pres_dump(P.slot[P.lastslot].tC, f.c_str()); } else { if (!D.disp || !D.disp->t) { q += "error: no picture yet\n"; return; } pres_dump(D.disp->t, f.c_str()); } dadd(q, "saved %s\n", f.c_str()); }); }
    else if (c == "picshot") { if (g_dbg->paused) { P.dumpNow = true; g_dbg->step = 1; } else d_job(o, [](std::string&) { P.dumpNow = true; }); for (int i = 0; i < 400 && P.dumpNow; i++) Sleep(5); o += P.dumpNow ? "error: no picture\n" : "shot_r.bmp in the game's folder\n"; }
    else if (c == "postload") { const std::string f = a.size() > 1 ? line.substr(line.find(a[1])) : ""; d_job(o, [f](std::string& q) { std::string t; if (FILE* h = fopen(f.c_str(), "rb")) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, h)) > 0) t.append(b, n); fclose(h); } if (ID3D11PixelShader* p = po_compile(t.data(), t.size(), &q)) { PO.ps = p; q += "loaded\n"; } }); }
    else if (c == "presload") { const std::string f = a.size() > 1 ? line.substr(line.find(a[1])) : ""; d_job(o, [f](std::string& q) { pres_reload(f.c_str(), q); }); }
    else if (c == "film") {   // film N [folder]: raw BGRA/RGBA files, tools/film.py makes the contact sheet
        int n = num(1, 60); if (n > 240) n = 240; std::string dir = a.size() > 2 ? line.substr(line.find(a[2])) : "."; FM.n = 0; FM.want = n; for (int i = 0; i < 4000 && FM.n < FM.want; i++) Sleep(5); n = FM.n; FM.want = 0; Sleep(30);
        std::string idx; for (int i = 0; i < n; i++) { char nm[32]; snprintf(nm, sizeof nm, "/film%03d.raw", i); const std::string fn = dir + nm; ID3D11Texture2D* t = FM.t[i]; const double at = FM.at[i] - FM.at[0];
            { D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); D3D11_MAPPED_SUBRESOURCE m; if (SUCCEEDED(ctx->Map(t, 0, D3D11_MAP_READ, 0, &m))) { std::vector<uint8_t> b((size_t)d.Width * d.Height * 4); for (uint32_t y = 0; y < d.Height; y++) memcpy(&b[(size_t)y * d.Width * 4], (uint8_t*)m.pData + (size_t)y * m.RowPitch, d.Width * 4); ctx->Unmap(t, 0);
                FILE* f = fopen(fn.c_str(), "wb"); if (f) { fwrite(b.data(), 1, b.size(), f); fclose(f); } dadd(idx, "%d 0 %.4f %u %u\n", i, at, d.Width, d.Height); } }
            t->Release(); FM.t[i] = NULL; }
        FILE* f = fopen((dir + "/film.txt").c_str(), "wb"); if (f) { fwrite(idx.data(), 1, idx.size(), f); fclose(f); } dadd(o, "%d pictures\n", n); }
    else if (c == "save") o += d_save();
    else if (c == "capture") { g_dbg->capture = 1; o += "the next frame is written to the game's folder as frameNNNN.cap (~500 MB)\n"; }
    else if (c == "read" && a.size() > 2) { uint32_t ea = hx(1), n = (uint32_t)strtoul(a[2].c_str(), NULL, 0); if (n > 1u << 20) n = 1u << 20; std::vector<uint8_t> b(n); if (!d_rd(ea, b.data(), n)) { o += "error: not mapped\n"; return; }
        static const char* H = "0123456789ABCDEF"; o.reserve(2 * n + 1); for (uint8_t x : b) { o += H[x >> 4]; o += H[x & 15]; } o += "\n"; }
    else if ((c == "write" || c == "lock") && a.size() > 2) { std::vector<uint8_t> b; for (size_t i = 0; i + 1 < a[2].size(); i += 2) b.push_back((uint8_t)strtoul(a[2].substr(i, 2).c_str(), NULL, 16)); uint32_t ea = hx(1);
        if (b.empty() || !d_wr(ea, b.data(), b.size())) { o += "error: not mapped\n"; return; } if (c == "lock") { EnterCriticalSection(&D.cs); for (size_t i = 0; i < D.locks.size(); i++) if (D.locks[i].ea == ea) D.locks.erase(D.locks.begin() + i--); D.locks.push_back({ea, b}); LeaveCriticalSection(&D.cs); } dadd(o, "%s %zu bytes at %08X\n", c.c_str(), b.size(), ea); }
    else if (c == "unlock") { EnterCriticalSection(&D.cs); if (a.size() < 2) D.locks.clear(); else for (size_t i = 0; i < D.locks.size(); i++) if (D.locks[i].ea == hx(1)) D.locks.erase(D.locks.begin() + i--); LeaveCriticalSection(&D.cs); dadd(o, "%zu locks left\n", D.locks.size()); }
    else if (c == "locks") { for (auto& l : D.locks) { dadd(o, "%08X", l.ea); for (uint8_t x : l.v) dadd(o, " %02X", x); o += "\n"; } if (D.locks.empty()) o += "none\n"; }
    else if (c == "scan") d_scan(a, o);
    else if (c == "threads") { std::vector<char> b(1 << 16); int n = g_dbg->threads(b.data(), (int)b.size()); o.append(b.data(), n); }
    else if (c == "script") { std::vector<char> b(1 << 22); std::string q; for (size_t i = 1; i < a.size(); i++) q += (i > 1 ? " " : "") + a[i]; int n = g_dbg->script(q.c_str(), b.data(), (int)b.size()); o.append(b.data(), n); }
    else if (c == "draws") { int f = num(1, 0), n = num(2, 100); if (!d_job(o, [](std::string&) { g_dbgr.log.clear(); g_dbgr.rec = 2; })) return; for (int i = 0; i < 400 && g_dbgr.rec; i++) Sleep(5); if (g_dbgr.rec) { o += g_dbg->frozen ? "error: paused; step once while recording or resume\n" : "error: no full frame in time\n"; return; }
        d_job(o, [f, n](std::string& q) { dadd(q, "%zu draws\n", g_dbgr.log.size()); for (int i = f; i < (int)g_dbgr.log.size() && i < f + n; i++) { auto& r = g_dbgr.log[i]; dadd(q, "%4d rt %08X %ux%u z %08X fp %08X tris %u%s vb %08X", i, r.rt, r.w, r.h, r.z, r.fp, r.tris, r.blend ? " blend" : "", r.vb); for (int u = 0; u < 16; u++) if (r.mask >> u & 1) dadd(q, " t%d:%08X", u, r.tex[u]); if (r.zs[0]) dadd(q, " | z w%u f%u range %g %g", r.zs[1] & 1, r.zs[2] & 7, r.vz[0], r.vz[1]); if (r.cam[0]) dadd(q, " cam s%.4g x%.4g y%.4g A%.6f B%.5g d%.4g", r.cam[0], r.cam[1], r.cam[2], r.cam[3], r.cam[4], r.cam[5]); if (r.zs[3] & 1) dadd(q, " st f%u ref%u m%X op%X", r.zs[5 - 1] & 7, r.zs[5], r.zs[6], r.zs[7]); q += "\n"; } }); }
    else if (c == "skip") { if (a.size() > 2 && a[1] == "draw") { g_dbgr.lo = num(2, 0); g_dbgr.hi = num(3, num(2, 0)); } else if (a.size() > 2 && a[1] == "fp") g_dbgr.fp = hx(2); else { g_dbgr.lo = 1; g_dbgr.hi = 0; g_dbgr.fp = 0; } dadd(o, "skipping draws %d..%d, fp %08X\n", g_dbgr.lo, g_dbgr.hi, g_dbgr.fp); }
    else if (c == "textures") { uint32_t mn = (uint32_t)num(1, 256); d_job(o, [mn](std::string& q) { int i = 0; for (auto& e : g_tc) { if (e.srv && e.w >= mn && e.h >= mn) { D3D11_TEXTURE2D_DESC d; e.t->GetDesc(&d); dadd(q, "%d ea %08X %ux%u fmt %02X%s key %016llx used %u\n", i, e.ea, e.w, e.h, e.fmt & 255, d.Format == DXGI_FORMAT_BC7_UNORM ? " replaced" : e.up ? " enlarged" : "", (unsigned long long)tp_key(e.hash, e.w, e.h, e.fmt), g_frame - e.checked); } i++; } }); }
    else if (c == "texexport") { std::string f = a.size() > 1 ? line.substr(line.find(a[1])) : std::string(); d_job(o, [f](std::string& q) { strncpy(TP.exp, f.c_str(), MAX_PATH - 1); if (TP.exp[0]) CreateDirectoryA(TP.exp, NULL); d_drop_textures(); for (auto& e : g_tc) e.hash = 0; q += TP.exp[0] ? "exporting\n" : "export off\n"; }); }
    else if (c == "trace" && a.size() > 1) {   // timeline of the next <ms> milliseconds, see debug.h; tools/timeline.py draws it
        if (!g_dbg->trace) g_dbg->trace = (GtDbg::Tr*)VirtualAlloc(NULL, sizeof(GtDbg::Tr) * TR_N, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        g_dbg->trace_n = 0; g_dbg->trace_on = 1; Sleep(a.size() > 2 ? atoi(a[2].c_str()) : 200); g_dbg->trace_on = 0; Sleep(20); uint32_t n = g_dbg->trace_n < TR_N ? g_dbg->trace_n : TR_N;
        FILE* f = fopen(a[1].c_str(), "wb"); if (!f) o = "error: cannot write\n"; else { fwrite(g_dbg->trace, sizeof(GtDbg::Tr), n, f); fclose(f); dadd(o, "%u events in %s\n", n, a[1].c_str()); } }
    else if (c == "targets") d_job(o, [](std::string& q) { for (auto& s : g_surf) if (s.used) dadd(q, "%08X %s %ux%u scale %gx%g fmt %04X%s\n", s.off, s.depth ? "depth " : "colour", s.w, s.h, surf_hs(s), surf_vs(s), s.sfmt & 0xFFFF, s.dirty ? " live" : ""); });
    else if (c == "target" && a.size() > 2) { uint32_t off = hx(1); std::string f = a[2]; d_job(o, [off, f](std::string& q) { for (auto& s : g_surf) if (s.used && !s.depth && s.off == off && s.t) { pres_dump(s.t, f.c_str()); dadd(q, "saved %s\n", f.c_str()); return; } q += "error: no such colour target\n"; }); }
    else if (c == "tex" && a.size() > 2) { int k = num(1, -1); std::string f = a[2]; d_job(o, [k, f](std::string& q) { int i = 0; for (auto& e : g_tc) if (i++ == k && e.srv) { pres_dump(e.t, f.c_str()); dadd(q, "saved %s\n", f.c_str()); return; } q += "error: no such texture\n"; }); }
    else if (c == "hits") { uint32_t N = (0x00F40000u - 0x10000u) >> 2; if (a.size() > 1 && a[1] == "dump" && a.size() > 2) { uint32_t* h = *g_dbg->hits; FILE* f = h ? fopen(a[2].c_str(), "wb") : NULL; if (!f) { o += "error: 'hits on' first\n"; return; } fwrite(h, 4, N, f); fclose(f); o += "saved\n"; }
        else if (a.size() > 1 && a[1] == "off") { if (*g_dbg->hits) D.hits = *g_dbg->hits; *g_dbg->hits = NULL; o += "off\n"; }
        else { if (!*g_dbg->hits && D.hits) *g_dbg->hits = D.hits; g_dbg->hits_start(); if (uint32_t* h = *g_dbg->hits) memset(h, 0, N * 4); o += "counting\n"; } }
    else if (c == "quit") { o += "closing\n"; logf_("[EXIT] quit by the debug channel\n"); CreateThread(NULL, 0, [](void*) -> DWORD { Sleep(200); ExitProcess(0); return 0; }, NULL, 0, NULL); }
    else o += "error: unknown command or missing argument; 'help' lists them\n";
}
static DWORD WINAPI d_pipe(void*) {
    char nm[64]; snprintf(nm, sizeof nm, "\\\\.\\pipe\\gt5p-%u", (unsigned)GetCurrentProcessId());
    HANDLE h = CreateNamedPipeA(nm, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, NULL); if (h == INVALID_HANDLE_VALUE) { logf_("[DEBUG] no pipe\n"); return 0; }
    logf_("[DEBUG] listening on %s\n", nm);
    for (;;) {
        if (!ConnectNamedPipe(h, NULL) && GetLastError() != ERROR_PIPE_CONNECTED) { Sleep(50); DisconnectNamedPipe(h); continue; }
        std::string l, o; char ch; DWORD g; while (l.size() < (1u << 21) && ReadFile(h, &ch, 1, &g, NULL) && g && ch != '\n') l += ch;
        d_exec(l, o); for (size_t p = 0; p < o.size();) { if (!WriteFile(h, o.data() + p, (DWORD)(o.size() - p), &g, NULL) || !g) break; p += g; }
        FlushFileBuffers(h); DisconnectNamedPipe(h);
    }
}

// ---- menu
static const int DM_W = 620, DM_LH = 26; static int dm_h() { return DM_LH * (D_NOPT + 5) + 12; }
static bool d_menu_init() {
    if (D.tried) return D.ps != NULL; D.tried = true; int H = dm_h();
    BITMAPINFO bi; memset(&bi, 0, sizeof bi); bi.bmiHeader.biSize = 40; bi.bmiHeader.biWidth = DM_W; bi.bmiHeader.biHeight = -H; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    D.dc = CreateCompatibleDC(NULL); D.bm = CreateDIBSection(D.dc, &bi, DIB_RGB_COLORS, (void**)&D.px, NULL, 0); if (!D.bm) return false; SelectObject(D.dc, D.bm);
    SelectObject(D.dc, CreateFontA(-19, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, FIXED_PITCH, "Consolas")); SetBkMode(D.dc, TRANSPARENT);
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = DM_W; d.Height = H; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&d, NULL, &D.mt))) return false; dev->CreateShaderResourceView(D.mt, NULL, &D.ms);
    D3D11_BLEND_DESC b; memset(&b, 0, sizeof b); auto& t = b.RenderTarget[0]; t.BlendEnable = TRUE; t.SrcBlend = D3D11_BLEND_SRC_ALPHA; t.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; t.BlendOp = D3D11_BLEND_OP_ADD; t.SrcBlendAlpha = D3D11_BLEND_ZERO; t.DestBlendAlpha = D3D11_BLEND_ONE; t.BlendOpAlpha = D3D11_BLEND_OP_ADD; t.RenderTargetWriteMask = 7; dev->CreateBlendState(&b, &D.bs);
    static const char* src = "Texture2D T : register(t0); SamplerState s : register(s0); struct VO { float4 p : SV_Position; float2 uv : TEXCOORD0; }; float4 main(VO i) : SV_Target { float4 c = T.Sample(s, i.uv); return float4(c.rgb, max(0.80, max(c.r, max(c.g, c.b)))); }";
    ID3DBlob *c = NULL, *e = NULL; if (SUCCEEDED(D3DCompile(src, strlen(src), NULL, NULL, NULL, "main", "ps_5_0", 0, 0, &c, &e))) { dev->CreatePixelShader(c->GetBufferPointer(), c->GetBufferSize(), NULL, &D.ps); c->Release(); } else logf_("[DEBUG] menu: %s\n", e ? (char*)e->GetBufferPointer() : "?");
    return D.ps != NULL;
}
static void d_text(int x, int y, COLORREF c, const char* f, ...) { char b[200]; va_list a; va_start(a, f); int n = vsnprintf(b, sizeof b, f, a); va_end(a); SetTextColor(D.dc, c); TextOutA(D.dc, x, y, b, n < 200 ? n : 199); }
// called by pres_flip with the deferred context, after the picture was drawn into rt0
static void dbg_draw_menu(ID3D11DeviceContext* c, ID3D11RenderTargetView* rt0, float vx, float vy, float vh) {
    if (!g_dbg || !D.open || !d_menu_init()) return;
    RECT r = {0, 0, DM_W, dm_h()}; FillRect(D.dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
    d_text(14, 8, RGB(255, 210, 80), "GT5P DEBUG   %.0f fps   flip %u   %u draws%s", D.fps, g_dbg->flips, g_dbgr.last, g_dbg->frozen ? "   PAUSED" : "");
    for (int i = 0; i < D_NOPT; i++) { int y = 8 + DM_LH * (i + 1) + 6; bool s = i == D.sel; double v = D_OPT[i].get(); if (s) { RECT q = {6, y - 2, DM_W - 6, y + DM_LH - 3}; HBRUSH b = CreateSolidBrush(RGB(30, 60, 90)); FillRect(D.dc, &q, b); DeleteObject(b); }
        d_text(18, y, s ? RGB(255, 255, 255) : RGB(190, 200, 210), "%-32s", D_OPT[i].label); bool tog = D_OPT[i].hi == 1 && D_OPT[i].lo == 0; if (tog) d_text(470, y, v > 0 ? RGB(90, 240, 120) : RGB(130, 130, 130), v > 0 ? "on" : "off"); else d_text(470, y, RGB(255, 230, 150), v == 0 ? "off" : "%g", v); }
    int y = 8 + DM_LH * (D_NOPT + 1) + 14; d_text(14, y, RGB(140, 160, 180), "Up/Down choose   Left/Right change   F1 close"); d_text(14, y + DM_LH, RGB(140, 160, 180), "F2 pause   F3 one frame   F5 screenshot   F6 capture frame"); if (D.saved && g_frame - D.saved < 180) d_text(14, y + 2 * DM_LH, RGB(90, 240, 120), "Saved to gt5p.ini"); else d_text(14, y + 2 * DM_LH, RGB(140, 160, 180), "F8 save these settings");
    GdiFlush(); c->UpdateSubresource(D.mt, 0, NULL, D.px, DM_W * 4, 0);
    float k = vh / 1080.f; if (k < 0.75f) k = 0.75f; D3D11_VIEWPORT vp = {vx + 40 * k, vy + 40 * k, DM_W * k, dm_h() * k, 0, 1}; c->RSSetViewports(1, &vp);
    c->OMSetBlendState(D.bs, NULL, 0xFFFFFFFF); c->PSSetShader(D.ps, NULL, 0); c->PSSetShaderResources(0, 1, &D.ms);
    c->OMSetRenderTargets(1, &rt0, NULL); c->Draw(3, 0);
    c->OMSetBlendState(NULL, NULL, 0xFFFFFFFF);
}
static bool d_key(int vk) { static uint8_t was[256]; bool d = (GetAsyncKeyState(vk) & 0x8000) != 0, e = d && !was[vk]; was[vk] = d; return e; }
static void dbg_keys() {
    if (!P.hwnd || GetForegroundWindow() != P.hwnd) return;
    if (d_key(VK_F1)) { D.open = !D.open; g_dbg->menu = D.open; }
    if (d_key(VK_F2)) { g_dbg->step = 0; g_dbg->paused = !g_dbg->paused; } if (d_key(VK_F3)) { g_dbg->paused = 1; g_dbg->step = 1; }
    if (d_key(VK_F5)) { CreateDirectoryA("shots", NULL); char n[64]; SYSTEMTIME t; GetLocalTime(&t); snprintf(n, sizeof n, "shots\\%04d%02d%02d_%02d%02d%02d.bmp", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond); if (D.disp && D.disp->t) pres_dump(D.disp->t, n); }
    if (d_key(VK_F6)) g_dbg->capture = 1; if (d_key(VK_F8)) { logf_("[DEBUG] %s", d_save().c_str()); D.saved = g_frame; }
    bool u = d_key(VK_UP), d = d_key(VK_DOWN), l = d_key(VK_LEFT), r = d_key(VK_RIGHT), e = d_key(VK_RETURN); if (!D.open) return;
    if (u) D.sel = (D.sel + D_NOPT - 1) % D_NOPT; if (d) D.sel = (D.sel + 1) % D_NOPT;
    const DOpt& o = D_OPT[D.sel]; double v = o.get(); if (e) d_set(o, v > o.lo ? o.lo : o.hi); else if (l) d_set(o, v - o.step); else if (r) d_set(o, v + o.step);
}
// RSX thread, once per flip and ~60 times a second while paused
static void dbg_tick(bool flip) {
    if (!g_dbg) return;
    static bool first; if (!first) { first = true; rt_parse(); ssao_parse(); texup_parse(); tp_on(); shadowcmp_on(); fogfix_on(); crowdres(); shadowres(); cuberes(); paint_str(); grade_str(); air_parse(); dl_opt(); dl_model(); sharp_str(); dof_str(); softsh(); dl_reflex(); if (g_nofps < 0) g_nofps = strstr(opts(), "--nofps") != NULL; }   // options that are otherwise read at first use: the menu shows and saves them
    if (flip) { static uint64_t t0; static uint32_t n; uint64_t t = qpc(); LARGE_INTEGER f; QueryPerformanceFrequency(&f); n++; if (t - t0 > (uint64_t)f.QuadPart / 2) { if (t0) D.fps = (float)(n * (double)f.QuadPart / (t - t0)); t0 = t; n = 0; }
        if (g_dbgr.n) { g_dbgr.last = g_dbgr.n; g_dbgr.n = 0; if (g_dbgr.rec) g_dbgr.rec--; } }   // some screens flip twice per drawn frame
    dbg_keys(); std::vector<std::shared_ptr<DJob>> j; EnterCriticalSection(&D.cs); j.swap(D.jobs); for (auto& l : D.locks) d_wr(l.ea, l.v.data(), l.v.size()); LeaveCriticalSection(&D.cs);
    for (auto& q : j) { q->fn(q->out); SetEvent(q->done); }
}
static void wheel_start();   // wheel.inc
extern "C" __declspec(dllexport) void gpu_debug(GtDbg* d) { g_fx = d; wheel_start(); if (!d->on || g_dbg) return; InitializeCriticalSection(&D.cs); g_dbg = d; HANDLE t = CreateThread(NULL, 0, d_pipe, NULL, 0, NULL); if (t) CloseHandle(t); }
static void r_idle() {   // paused: keep menu, commands and the picture alive
    dbg_tick(false); if (D.disp && D.disp->used && D.disp->t && D.disp->off == D.dispoff) { P.prevValid = false; P_idle = true; pres_flip(*D.disp, g_dispw, g_disph, surf_vs(*D.disp), surf_hs(*D.disp)); P_idle = false; }
}
