// Prologue Launcher: first-run setup, main screen and picture settings for the port. Everything is drawn here with GDI+.
#include "core.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <cstdio>

using namespace Gdiplus;

static const int W = 960, H = 640;
static const UINT WM_WORK_DONE = WM_APP + 1, WM_GAME_EXIT = WM_APP + 2;

enum Page { P_DISC, P_ELF, P_PC, P_HOME, P_SETTINGS, P_VERIFY, P_BUSY, P_FILES };
enum Section { S_PICTURE, S_EFFECTS, S_CONTROLS };
enum Id { ID_NONE, ID_ISO, ID_FOLDER, ID_ELF, ID_NEXT, ID_BACK, ID_FINISH, ID_PLAY, ID_SETTINGS, ID_VERIFY, ID_CHANGE, ID_OPEN, ID_SAVE, ID_CANCEL, ID_LOG,
          ID_TILE = 50, ID_PRESET = 100, ID_LEFT = 200, ID_RIGHT = 300, ID_ROW = 400 };

struct App {
    HWND wnd = nullptr; float scale = 1; Page page = P_DISC;
    wstring dir;                     // folder of gt5p.exe
    Ini ini, edit;
    Disc disc; bool have_disc = false;
    wstring elf; Findings elf_f;
    Pc pc; Findings pc_f;
    wstring message; Level message_level = INFO;
    int hover = ID_NONE, focus = ID_NONE; bool keys = false;
    bool changing = false;           // wizard opened from the main screen
    Disc old_disc; wstring old_elf; Findings old_elf_f;   // what to go back to if it is cancelled
    // background work
    std::thread worker; std::atomic<uint64_t> done{0}, total{0}; std::atomic<bool> cancel{false}; bool busy = false;
    std::mutex lock; string current; Findings verify; wstring work_error; bool work_ok = false;
    bool playing = false;
    // looks
    int section = S_PICTURE;
    int shown = -1; ULONGLONG since = 0; float mark_x = 0, mark_from = 0;   // page transition and tile highlight
};
static App A;

struct Hit { RectF r; int id; bool enabled; };
static std::vector<Hit> hits;

// ---- settings table ------------------------------------------------------------------------
struct Opt { const char* key; const wchar_t* label; const wchar_t* help; std::vector<std::pair<const char*, const wchar_t*>> values; const char* def; };
#define ONOFF {{"0", L"Off"}, {"1", L"On"}}
static const Opt OPTS[] = {
    {"res", L"Resolution", L"Size the game is drawn at", {{"1", L"1080p"}, {"1440", L"1440p"}, {"2", L"4K"}}, "1"},
    {"ssx", L"Scene width", L"Double: smoother poles and signs", {{"1", L"Normal"}, {"2", L"Double"}}, "1"},
    {"ssy", L"Scene height", L"Quadruple needs a fast card", {{"2", L"Double"}, {"4", L"Quadruple"}}, "2"},
    {"texup", L"Sharper textures", L"Roads and walls, up to 1.8 GB", ONOFF, "0"},
    {"rtgi", L"Ambient light", L"Ray-traced contact shade", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}, {"3", L"Maximum"}}, "0"},
    {"fxaa", L"Edge smoothing", L"Softens jagged edges", ONOFF, "0"},
    {"upscale", L"Sharp scaling", L"Sharper fit to your window", ONOFF, "0"},
    {"shadowcmp", L"Sun shadows", L"Sunlit road and real shadows", ONOFF, "1"},
    {"framegen", L"Frame generation", L"Extra pictures, a little delay", {{"0", L"Off"}, {"1", L"2x"}, {"2", L"3x"}, {"3", L"4x"}}, "0"},
    {"fullscreen", L"Fullscreen", L"Alt+Enter switches in game", ONOFF, "0"},
    {"vsync", L"V-sync", L"No tearing", ONOFF, "1"},
    {"scale", L"Window size", L"When not fullscreen", {{"", L"Fit screen"}, {"1.0", L"720p"}, {"1.5", L"1080p"}, {"2", L"1440p"}}, ""},
    {"fps", L"Frame rate counter", L"Top right corner", ONOFF, "1"},
    {"speedguard", L"Auto lower", L"Eases settings if the card is slow", ONOFF, "1"},
    {"dxr", L"Hardware ray tracing", L"Reflections; needs an RTX-class card", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"High"}, {"3", L"Maximum"}}, "0"},
    {"texpack", L"Upscaled textures", L"Needs texpack.pak, see README", ONOFF, "1"},
    {"shadowres", L"Shadow detail", L"Sharpness of sun shadows", {{"1", L"PS3"}, {"2", L"2x"}, {"4", L"4x"}}, "4"},
    {"cuberes", L"Reflection detail", L"Paint, glass and chrome", {{"1", L"PS3"}, {"2", L"2x"}, {"4", L"4x"}}, "4"},
    {"carpaint", L"Clear-coat paint", L"Glossy lacquer, metal flakes", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"grade", L"Colour and glow", L"Richer colours and a soft glow", {{"0", L"Original"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"flare", L"Lens flare", L"While you look at the sun", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"dust", L"Dust", L"Behind cars off the asphalt; needs DLSS", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"motionblur", L"Motion blur", L"Speed streaks, sharp gauges", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"dlss", L"NVIDIA DLSS", L"RTX cards; needs files, see README", {{"0", L"Off"}, {"1", L"DLAA (best)"}, {"2", L"Quality"}, {"3", L"Balanced"}, {"4", L"Performance"}}, "0"},
    {"reflex", L"NVIDIA Reflex", L"Quicker controls, same files", {{"0", L"Off"}, {"1", L"On"}, {"2", L"Boost"}}, "0"},
    {"padicons", L"Button symbols", L"On-screen confirm prompt", {{"auto", L"Automatic"}, {"ps", L"PlayStation"}, {"xbox", L"Xbox"}, {"switch", L"Switch"}, {"keyboard", L"Keyboard"}}, "auto"},
};
static const int NOPT = sizeof OPTS / sizeof *OPTS, NPRESET_KEYS = 8;   // presets cover the first eight
static const wchar_t* PRESET_NAME[] = {L"Low", L"Medium", L"High", L"Ultra"};
// which settings each section of the menu lists, top to bottom
static const std::vector<const char*> SECTION_KEYS[3] = {
    {"res", "ssx", "ssy", "fullscreen", "scale", "vsync", "upscale", "fxaa", "dlss", "framegen", "speedguard"},
    {"rtgi", "dxr", "shadowcmp", "shadowres", "cuberes", "carpaint", "texup", "texpack", "grade", "flare", "dust", "motionblur"},
    {"padicons", "reflex", "fps"}};
static int opt_index(const char* key) { for (int i = 0; i < NOPT; i++) if (!strcmp(OPTS[i].key, key)) return i; return -1; }
static const char* PRESET[4][NPRESET_KEYS] = {
    {"1", "1", "2", "0", "0", "1", "0", "1"},
    {"1", "2", "2", "1", "0", "1", "0", "1"},
    {"2", "2", "2", "1", "1", "1", "0", "1"},
    {"2", "2", "4", "1", "2", "1", "0", "1"}};

static string opt_value(const Ini& ini, const Opt& o) {
    string v = ini.get(o.key, o.def), l = v; for (auto& c : l) c = (char)tolower((unsigned char)c);
    if (l == "true" || l == "on" || l == "yes") return "1";
    if (l == "false" || l == "off" || l == "no") return "0";
    if (string(o.key) == "scale" && v == "1") return "";   // the game reads "scale=1" as a plain switch: fit the screen
    return v;
}
static int current_preset(const Ini& ini) {
    for (int p = 0; p < 4; p++) { int k = 0; while (k < NPRESET_KEYS && opt_value(ini, OPTS[k]) == PRESET[p][k]) k++; if (k == NPRESET_KEYS) return p; }
    return -1;
}
static int suggested_preset(const Pc& p) { return p.vram < (3ull << 30) ? 0 : p.vram < (6ull << 30) || p.threads < 8 ? 1 : 2; }

// ---- state ------------------------------------------------------------------------------------
static wstring ini_path() { return A.dir + L"\\gt5p.ini"; }
static wstring game_exe() { return A.dir + L"\\gt5p.exe"; }
static void load_ini() { if (!A.ini.load(ini_path())) A.ini.parse(default_ini()); }
static void say(Level l, const wstring& m) { A.message = m; A.message_level = l; }
static bool disc_ok() { return A.have_disc && A.disc.usable(); }
static bool elf_ok() { return !A.elf_f.empty() && worst(A.elf_f) < FAIL; }
static void repaint() { if (A.wnd) InvalidateRect(A.wnd, nullptr, FALSE); }
static void begin_change() {   // leaving the main screen (or a page under it) for the wizard
    if (A.changing || A.page < P_HOME) return;
    A.changing = true; A.old_disc = A.disc; A.old_elf = A.elf; A.old_elf_f = A.elf_f;
}

static void set_elf(const wstring& p) { A.elf = full_path(p); A.elf_f = inspect_elf(A.elf, A.disc); }
static void set_disc(const wstring& p) {
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    A.disc = inspect_disc(p); A.have_disc = true; say(INFO, L"");
    if (!A.elf.empty()) A.elf_f = inspect_elf(A.elf, A.disc);
    if (disc_ok() && !elf_ok()) {   // look where the file usually is
        wstring base = A.disc.folder ? A.disc.path : A.disc.path.substr(0, A.disc.path.find_last_of(L"\\/"));
        for (const wstring& c : {base + L"\\EMAIN.elf", base + L"\\elf\\EMAIN.elf", A.dir + L"\\EMAIN.elf", A.dir + L"\\..\\elf\\EMAIN.elf"})
            if (file_exists(c)) { set_elf(c); if (elf_ok()) break; }
    }
    SetCursor(old);
}
static void probe() {
    A.pc = probe_pc(A.dir); A.pc_f = check_pc(A.pc);
    if (!file_exists(game_exe()) || !file_exists(A.dir + L"\\gt5p_gpu.dll"))
        A.pc_f.push_back({FAIL, "program", L"gt5p.exe is not next to the launcher", L"Put the launcher in the folder that holds gt5p.exe and gt5p_gpu.dll."});
    else A.pc_f.push_back({OK, "program", L"Game program found", L""});
}

static bool save_paths(const wstring& iso, wstring& error) {
    string i, e;
    if (!game_path(iso, A.dir, i)) { error = L"The game cannot open this path. Move the disc image to a folder with a short, plain name: " + iso; return false; }
    if (!game_path(A.elf, A.dir, e)) { error = L"The game cannot open this path. Move EMAIN.elf to a folder with a short, plain name: " + A.elf; return false; }
    Ini n; if (!n.load(ini_path())) n.parse(default_ini());
    n.set("iso", i); n.set("elf", e);
    if (!n.save(ini_path())) { error = L"Cannot write gt5p.ini in " + A.dir + L". Move the port out of a protected folder."; return false; }
    A.ini = n; return true;
}

// ---- background work -----------------------------------------------------------------------------
static void join() { if (A.worker.joinable()) A.worker.join(); }
static Progress progress_fn() {
    return [](uint64_t d, uint64_t t, const string& f) { A.done = d; A.total = t; { std::lock_guard<std::mutex> g(A.lock); A.current = f; } return !A.cancel; };
}
static void start_work(std::function<void()> job) {
    join(); A.cancel = false; A.busy = true; A.done = 0; A.total = 0; A.current.clear(); A.work_error.clear();
    A.worker = std::thread([job] { job(); PostMessageW(A.wnd, WM_WORK_DONE, 0, 0); });
}
static wstring image_path() { return A.dir + L"\\disc\\disc.iso"; }
static void finish_setup() {
    wstring err;
    if (!A.disc.folder) {
        if (save_paths(A.disc.path, err)) { A.page = P_HOME; A.changing = false; say(OK, L"Setup finished. Enjoy the drive."); }
        else say(FAIL, err);
        return;
    }
    CreateDirectoryW((A.dir + L"\\disc").c_str(), nullptr);
    ULARGE_INTEGER fr{}; GetDiskFreeSpaceExW(A.dir.c_str(), &fr, nullptr, nullptr);
    if (fr.QuadPart < A.disc.total + (256ull << 20)) { say(FAIL, L"Not enough room for the disc image: " + human(A.disc.total) + L" needed, " + human(fr.QuadPart) + L" free."); return; }
    A.page = P_BUSY; say(INFO, L"");
    Disc d = A.disc;
    start_work([d] { wstring e; bool ok = build_image(d, image_path(), progress_fn(), e); std::lock_guard<std::mutex> g(A.lock); A.work_ok = ok; A.work_error = e; });
}
static void work_done() {
    join(); A.busy = false;
    if (A.page == P_BUSY) {
        wstring err;
        if (A.work_ok) { A.disc = inspect_disc(image_path()); if (disc_ok() && save_paths(image_path(), err)) { A.page = P_HOME; A.changing = false; say(OK, L"Disc image made and setup finished."); } else { A.page = P_PC; say(FAIL, err.empty() ? L"The new disc image did not pass the checks." : err); } }
        else { A.page = P_PC; say(FAIL, A.work_error); }
    } else if (A.page == P_VERIFY) {
        Level w = worst(A.verify);
        say(w, w >= FAIL ? L"Some files are damaged or missing. Dump the disc again." : w == WARN ? L"Finished with notes." : L"All files are correct.");
    }
    repaint();
}

// ---- the game -------------------------------------------------------------------------------------
static HANDLE start_game(const wstring& extra, wstring& error) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE log = CreateFileW((A.dir + L"\\game.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    wstring cmd = L"\"" + game_exe() + L"\" --play" + (extra.empty() ? L"" : L" " + extra);
    STARTUPINFOW si{}; si.cb = sizeof si;
    if (log != INVALID_HANDLE_VALUE) { si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = si.hStdError = log; }
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(game_exe().c_str(), &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, A.dir.c_str(), &si, &pi);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (!ok) { error = L"gt5p.exe could not be started (Windows error " + std::to_wstring(GetLastError()) + L")."; return nullptr; }
    CloseHandle(pi.hThread); return pi.hProcess;
}
static void play() {
    load_ini();
    if (!disc_ok() || !elf_ok() || !file_exists(A.disc.path) || !file_exists(A.elf)) { say(FAIL, L"The game files have moved or changed. Use Change disc."); return; }
    probe();
    for (auto& f : A.pc_f) if (f.level == FAIL) { say(FAIL, f.title + L". " + f.detail); return; }
    wstring err; HANDLE p = start_game(L"", err);
    if (!p) { say(FAIL, err); return; }
    A.playing = true; say(INFO, L"The game is running.");
    ShowWindow(A.wnd, SW_MINIMIZE);
    std::thread([p] { WaitForSingleObject(p, INFINITE); DWORD c = 1; GetExitCodeProcess(p, &c); CloseHandle(p); PostMessageW(A.wnd, WM_GAME_EXIT, c, 0); }).detach();
}

// ---- drawing ------------------------------------------------------------------------------------------
// Dark glass and silver hairlines; blue marks what is selected, red is kept for Play and for trouble.
static const Color INK(255, 236, 239, 244), DIM(255, 148, 158, 174), FAINT(255, 116, 126, 144), LINE(46, 205, 218, 240), ACCENT(255, 38, 138, 232),
    ACCENT2(255, 110, 190, 255), GOOD(255, 84, 200, 140), WARNC(255, 236, 188, 80), BAD(255, 236, 84, 84);
static const DWORD ANIM_MS = 180;
#define THIN L"Segoe UI Light"
#define SEMI L"Segoe UI Semilight"
#define BOLD L"Segoe UI Semibold"

static void round_rect(GraphicsPath& p, const RectF& r, float rad) {
    float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90); p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90); p.CloseFigure();
}
static void shade(Graphics& g, const RectF& r, Color top, Color bottom, float rad) {   // rounded box with a vertical gradient
    GraphicsPath p; round_rect(p, r, rad);
    LinearGradientBrush b(RectF(r.X, r.Y - 1, r.Width, r.Height + 2), top, bottom, LinearGradientModeVertical); g.FillPath(&b, &p);
}
static void edge(Graphics& g, const RectF& r, Color c, float rad, float w = 1) { GraphicsPath p; round_rect(p, r, rad); Pen pen(c, w); g.DrawPath(&pen, &p); }
static void rule(Graphics& g, float x, float y, float w, int alpha = 90) {   // silver hairline that fades out at both ends
    LinearGradientBrush b(RectF(x - 1, y, w + 2, 1), Color(0, 0, 0, 0), Color(0, 0, 0, 0), LinearGradientModeHorizontal);
    Color c[] = {Color(0, 190, 205, 230), Color((BYTE)alpha, 205, 218, 240), Color((BYTE)alpha, 205, 218, 240), Color(0, 190, 205, 230)};
    REAL at[] = {0, 0.18f, 0.82f, 1}; b.SetInterpolationColors(c, at, 4); g.FillRectangle(&b, x, y, w, 1.f);
}
static void panel(Graphics& g, const RectF& r, float rad = 6) {   // glossy glass plate
    shade(g, r, Color(236, 38, 45, 58), Color(236, 17, 20, 28), rad);
    shade(g, RectF(r.X + 1, r.Y + 1, r.Width - 2, std::min(r.Height * 0.4f, 70.f)), Color(20, 255, 255, 255), Color(2, 255, 255, 255), rad - 1);
    edge(g, r, LINE, rad);
    rule(g, r.X + rad, r.Y + 1, r.Width - 2 * rad, 100);
}
enum { LEFT = 0, CENTER = 1, RIGHT = 2, WRAP = 4, PATH = 8 };
static float text(Graphics& g, const wstring& s, const RectF& r, float size, Color c, int flags = 0, const wchar_t* face = SEMI, int style = FontStyleRegular) {
    FontFamily fam(face); Font f(fam.IsAvailable() ? &fam : FontFamily::GenericSansSerif(), size, style, UnitPixel);
    StringFormat sf(StringFormat::GenericTypographic()); SolidBrush b(c);
    sf.SetFormatFlags(flags & WRAP ? 0 : StringFormatFlagsNoWrap);
    sf.SetAlignment(flags & CENTER ? StringAlignmentCenter : flags & RIGHT ? StringAlignmentFar : StringAlignmentNear);
    sf.SetTrimming(flags & PATH ? StringTrimmingEllipsisPath : StringTrimmingEllipsisWord);
    g.DrawString(s.c_str(), -1, &f, r, &sf, &b);
    RectF out; g.MeasureString(s.c_str(), -1, &f, RectF(0, 0, r.Width, 2000), &sf, &out); return out.Height;
}
// wide-spaced small capitals, one letter at a time
static void caps(Graphics& g, wstring s, float x, float y, float size, Color c, float gap = 2.6f, float centre_w = 0) {
    for (auto& ch : s) ch = (wchar_t)towupper(ch);
    FontFamily fam(BOLD); Font f(fam.IsAvailable() ? &fam : FontFamily::GenericSansSerif(), size, FontStyleRegular, UnitPixel);
    StringFormat sf(StringFormat::GenericTypographic()); sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces);
    std::vector<float> w; float all = -gap;
    for (wchar_t ch : s) { RectF o; g.MeasureString(&ch, 1, &f, PointF(0, 0), &sf, &o); w.push_back(o.Width); all += o.Width + gap; }
    if (centre_w > 0) x += (centre_w - all) / 2;
    SolidBrush b(c);
    for (size_t i = 0; i < s.size(); i++) { g.DrawString(&s[i], 1, &f, PointF(x, y), &sf, &b); x += w[i] + gap; }
}
static bool hot(int id) { return A.hover == id || (A.keys && A.focus == id); }
static void hit(const RectF& r, int id, bool enabled = true) { hits.push_back({r, id, enabled}); }
static void focus_ring(Graphics& g, const RectF& r, int id, float rad) {
    if (!(A.keys && A.focus == id)) return;
    edge(g, RectF(r.X - 3, r.Y - 3, r.Width + 6, r.Height + 6), ACCENT2, rad + 3, 1.5f);
}
static void button(Graphics& g, const RectF& r, const wstring& label, int id, bool primary = false, bool enabled = true, float size = 15) {
    bool h = enabled && hot(id);
    if (!enabled) shade(g, r, Color(150, 30, 34, 44), Color(150, 20, 23, 30), 5);
    else if (primary) shade(g, r, h ? Color(255, 66, 164, 250) : Color(255, 44, 136, 226), h ? Color(255, 24, 102, 190) : Color(255, 16, 76, 150), 5);
    else shade(g, r, h ? Color(255, 68, 78, 98) : Color(255, 47, 54, 68), h ? Color(255, 38, 45, 60) : Color(255, 24, 28, 37), 5);
    if (enabled) shade(g, RectF(r.X + 1, r.Y + 1, r.Width - 2, r.Height * 0.45f), Color(primary ? 62 : 30, 255, 255, 255), Color(8, 255, 255, 255), 4);
    edge(g, r, !enabled ? Color(24, 205, 218, 240) : h ? Color(190, 190, 220, 255) : Color(70, 205, 218, 240), 5);
    text(g, label, RectF(r.X, r.Y + (r.Height - size * 1.33f) / 2, r.Width, size * 1.5f), size, enabled ? INK : FAINT, CENTER, SEMI);
    hit(r, id, enabled); focus_ring(g, r, id, 5);
}
static Color level_color(Level l) { return l == OK ? GOOD : l == INFO ? DIM : l == WARN ? WARNC : BAD; }
static void mark(Graphics& g, float x, float y, Level l) {
    SolidBrush b(level_color(l)); g.FillEllipse(&b, x, y, 16.f, 16.f);
    Pen p(Color(255, 14, 17, 23), 2.2f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
    if (l == OK) { PointF v[] = {{x + 4.2f, y + 8.3f}, {x + 7, y + 11}, {x + 11.8f, y + 5.4f}}; g.DrawLines(&p, v, 3); }
    else if (l == FAIL) { g.DrawLine(&p, x + 5.2f, y + 5.2f, x + 10.8f, y + 10.8f); g.DrawLine(&p, x + 10.8f, y + 5.2f, x + 5.2f, y + 10.8f); }
    else { g.DrawLine(&p, x + 8, y + 4.2f, x + 8, y + 8.8f); g.DrawLine(&p, x + 8, y + 11.8f, x + 8, y + 11.9f); }
}
static float finding_list(Graphics& g, const Findings& f, float x, float y, float w, float bottom) {
    for (auto& i : f) {
        if (y > bottom - 20) break;
        mark(g, x, y + 2, i.level);
        y += text(g, i.title, RectF(x + 28, y, w - 28, 44), 15, INK, WRAP, BOLD) + 1;
        if (!i.detail.empty()) y += text(g, i.detail, RectF(x + 28, y, w - 28, std::max(18.f, bottom - y)), 13, DIM, WRAP);
        y += 11;
    }
    return y;
}

// ---- icons, all drawn from lines and shapes -----------------------------------------------------------
static void icon(Graphics& g, int which, float cx, float cy, float s, Color c) {
    GraphicsState st = g.Save(); g.TranslateTransform(cx, cy); g.ScaleTransform(s, s);
    Pen p(c, 2.4f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); p.SetLineJoin(LineJoinRound); SolidBrush b(c);
    if (which == 0) { PointF v[] = {{-10, -16}, {17, 0}, {-10, 16}}; g.FillPolygon(&b, v, 3); }
    else if (which == 1) {   // disc
        g.DrawEllipse(&p, -18.f, -18.f, 36.f, 36.f); g.DrawEllipse(&p, -5.f, -5.f, 10.f, 10.f);
        Pen q(c, 1.4f); g.DrawArc(&q, -12.f, -12.f, 24.f, 24.f, 195.f, 70.f); g.DrawArc(&q, -12.f, -12.f, 24.f, 24.f, 15.f, 70.f);
    } else if (which == 2) {   // screen
        GraphicsPath r; round_rect(r, RectF(-21, -15, 42, 27), 3); g.DrawPath(&p, &r);
        g.DrawLine(&p, 0.f, 12.f, 0.f, 17.f); g.DrawLine(&p, -9.f, 18.f, 9.f, 18.f);
        PointF v[] = {{-15, 6}, {-6, -5}, {0, 2}, {6, -8}, {15, 6}}; Pen q(c, 1.6f); q.SetLineJoin(LineJoinRound); g.DrawLines(&q, v, 5);
    } else if (which == 3) {   // light flare
        PointF v[] = {{-3, -20}, {0, -7}, {13, -4}, {0, -1}, {-3, 12}, {-6, -1}, {-19, -4}, {-6, -7}}; g.FillPolygon(&b, v, 8);
        PointF w[] = {{12, 4}, {13.8f, 10.2f}, {20, 12}, {13.8f, 13.8f}, {12, 20}, {10.2f, 13.8f}, {4, 12}, {10.2f, 10.2f}}; g.FillPolygon(&b, w, 8);
    } else {   // steering wheel
        Pen rim(c, 3.6f); g.DrawEllipse(&rim, -18.f, -18.f, 36.f, 36.f); g.FillEllipse(&b, -5.f, -5.f, 10.f, 10.f);
        g.DrawLine(&p, -17.f, -1.f, -4.f, 0.f); g.DrawLine(&p, 17.f, -1.f, 4.f, 0.f); g.DrawLine(&p, 0.f, 4.f, 0.f, 17.f);
    }
    g.Restore(st);
}

static void background(Graphics& g) {
    LinearGradientBrush base(RectF(0, -1, W, H + 2), Color(255, 30, 37, 50), Color(255, 6, 7, 10), LinearGradientModeVertical);
    g.FillRectangle(&base, 0, 0, W, H);
    {   // soft pool of light behind the menu
        GraphicsPath e; e.AddEllipse(-160.f, -250.f, 1100.f, 600.f); PathGradientBrush b(&e);
        Color edge_c(0, 70, 110, 170); int n = 1; b.SetCenterColor(Color(70, 84, 126, 188)); b.SetSurroundColors(&edge_c, &n); g.FillPath(&b, &e);
    }
    for (int i = 0; i < 2; i++) {   // light sweep
        GraphicsPath p; float o = i * 34.f;
        p.AddBezier(-20.f, 520.f - o, 260.f, 500.f - o * 2, 520.f, 250.f - o, 980.f, 190.f + o);
        p.AddBezier(980.f, 232.f + o, 560.f, 300.f, 300.f, 560.f - o, -20.f, 588.f - o);
        p.CloseFigure();
        LinearGradientBrush b(RectF(-30, 0, W + 60, H), Color(0, 0, 0, 0), Color(0, 0, 0, 0), LinearGradientModeHorizontal);
        Color c[] = {Color(0, 130, 170, 230), Color(i ? 14 : 20, 150, 190, 245), Color(0, 130, 170, 230)}; REAL at[] = {0, 0.6f, 1};
        b.SetInterpolationColors(c, at, 3); g.FillPath(&b, &p);
    }
}

// the tile of the section on screen: 0 Play, 1 Game files, 2 Picture, 3 Effects, 4 Controls
static int tile_now() { return A.page == P_SETTINGS ? 2 + A.section : A.page == P_HOME ? 0 : 1; }
static float tile_left(float i) { return 198.f + i * 116; }
static void tiles(Graphics& g) {
    static const wchar_t* NAME[] = {L"Play", L"Game files", L"Picture", L"Effects", L"Controls"};
    int now = tile_now();
    for (int i = 0; i < 5; i++) {
        RectF r(tile_left((float)i), 74, 100, 70); bool en = !A.busy, h = en && hot(ID_TILE + i);
        shade(g, r, h ? Color(255, 66, 76, 96) : Color(240, 44, 51, 65), Color(240, 15, 18, 25), 7);
        shade(g, RectF(r.X + 1, r.Y + 1, r.Width - 2, 30), Color(34, 255, 255, 255), Color(6, 255, 255, 255), 6);
        edge(g, r, h ? Color(150, 200, 225, 255) : LINE, 7);
        if (i != now) { icon(g, i, r.X + 50, r.Y + 35, 0.95f, h ? INK : DIM); caps(g, NAME[i], r.X, 151, 10.5f, h ? INK : DIM, 2, r.Width); }
        hit(r, ID_TILE + i, en); focus_ring(g, r, ID_TILE + i, 7);
    }
    RectF s(A.mark_x, 74, 100, 70);   // the highlight slides from tile to tile
    { GraphicsPath e; e.AddEllipse(s.X - 30, s.Y - 24, s.Width + 60, s.Height + 48); PathGradientBrush b(&e);
      Color none(0, 40, 130, 230); int n = 1; b.SetCenterColor(Color(120, 50, 150, 245)); b.SetSurroundColors(&none, &n); g.FillPath(&b, &e); }
    shade(g, s, Color(255, 52, 140, 228), Color(255, 12, 50, 104), 7);
    shade(g, RectF(s.X + 1, s.Y + 1, s.Width - 2, 31), Color(92, 255, 255, 255), Color(14, 255, 255, 255), 6);
    edge(g, s, Color(225, 190, 225, 255), 7, 1.2f);
    icon(g, now, s.X + 50, s.Y + 35, 1.05f, Color(255, 255, 255, 255));
    focus_ring(g, s, ID_TILE + now, 7);
    caps(g, NAME[now], tile_left((float)now), 151, 10.5f, INK, 2, 100);
    rule(g, 40, 172, 880, 80);
}
static void header(Graphics& g) {
    for (int i = 0; i < 3; i++) {
        SolidBrush s(Color((BYTE)(255 - i * 80), 46, 146, 240)); float x = 40.f + i * 8;
        PointF v[] = {{x + 11, 20}, {x + 16, 20}, {x + 5, 44}, {x, 44}}; g.FillPolygon(&s, v, 4);
    }
    caps(g, L"Prologue Launcher", 78, 18, 17, INK, 4.5f);
    text(g, L"Unofficial launcher for the PC port. You bring your own disc.", RectF(79, 42, 440, 18), 11.5f, DIM);
    if (A.page <= P_PC || A.page == P_BUSY) {
        const wchar_t* steps[] = {L"Disc", L"Program", L"This PC"};
        int now = A.page == P_BUSY ? 2 : A.page;
        for (int i = 0; i < 3; i++) {
            float x = 596.f + i * 112;
            SolidBrush b(i <= now ? ACCENT : Color(60, 205, 218, 240)); g.FillRectangle(&b, x, 48.f, 100.f, 2.f);
            caps(g, std::to_wstring(i + 1) + L"  " + steps[i], x, 28, 11, i == now ? INK : DIM, 1.8f);
        }
        rule(g, 40, 90, 880, 80);
    } else {
        text(g, L"Page Up / Page Down changes section", RectF(620, 26, 300, 18), 11.5f, FAINT, RIGHT);
    }
}
static void footer_message(Graphics& g, float x, float w) {
    if (!A.message.empty()) text(g, A.message, RectF(x, 588, w, 40), 13, level_color(A.message_level), WRAP);
}
static void title(Graphics& g, const wchar_t* s) { text(g, s, RectF(40, 104, 700, 36), 27, INK, 0, THIN); }
// one line of a settings style list: name left, value right
static void list_row(Graphics& g, const RectF& r, const wstring& name, const wstring& value, int index, Color vc = INK) {
    if (index & 1) { SolidBrush b(Color(10, 205, 218, 240)); g.FillRectangle(&b, r); }
    text(g, name, RectF(r.X + 10, r.Y + (r.Height - 17) / 2, r.Width * 0.6f, 20), 13, DIM);
    text(g, value, RectF(r.X + r.Width * 0.42f, r.Y + (r.Height - 17) / 2, r.Width * 0.58f - 10, 20), 13, vc, RIGHT);
}
static wstring value_label(const Ini& ini, const Opt& o) {
    string v = opt_value(ini, o);
    for (auto& c : o.values) if (v == c.first) return c.second;
    return widen(v);
}

static void page_disc(Graphics& g) {
    title(g, L"Choose your disc");
    text(g, L"An ISO image of your own Gran Turismo 5 Prologue disc (BCES00104), or the folder it was extracted to.", RectF(40, 148, 880, 22), 14, DIM);
    RectF drop(40, 184, 400, 370);
    panel(g, drop);
    { Pen dash(Color(80, 150, 195, 255), 1.4f); dash.SetDashStyle(DashStyleDash); GraphicsPath p; round_rect(p, RectF(52, 196, 376, 346), 5); g.DrawPath(&dash, &p); }
    icon(g, 1, 240, 262, 2.4f, ACCENT2);
    text(g, L"Drop the ISO or folder here", RectF(40, 322, 400, 26), 19, INK, CENTER, THIN);
    button(g, RectF(130, 368, 220, 46), L"Choose ISO file", ID_ISO, !A.have_disc);
    button(g, RectF(130, 426, 220, 40), L"Choose disc folder", ID_FOLDER);
    text(g, L"The files are only read, never changed.", RectF(40, 512, 400, 20), 13, DIM, CENTER);
    RectF card(460, 184, 460, 370); panel(g, card);
    if (!A.have_disc) text(g, L"What the launcher finds on the disc appears here: title, version, region and whether every file is complete.", RectF(490, 214, 400, 100), 14, DIM, WRAP);
    else {
        const Disc& d = A.disc;
        text(g, d.title.empty() ? L"Not recognised" : widen(d.title), RectF(484, 200, 412, 28), 20, INK, 0, THIN);
        wstring facts = d.title_id.empty() ? L"" : widen(d.title_id + "  |  version " + d.version + "  |  " + d.region + "  |  ") + human(d.total);
        text(g, facts, RectF(484, 230, 412, 20), 13, ACCENT2);
        text(g, d.path, RectF(484, 250, 412, 20), 12, DIM, PATH);
        rule(g, 484, 278, 412);
        finding_list(g, d.findings, 484, 292, 416, 548);
    }
    if (A.changing) button(g, RectF(40, 580, 130, 40), L"Cancel", ID_CANCEL);
    footer_message(g, A.changing ? 190.f : 40.f, 540);
    button(g, RectF(770, 580, 150, 40), L"Continue", ID_NEXT, disc_ok(), disc_ok());
}
static void page_elf(Graphics& g) {
    title(g, L"Add the game program");
    panel(g, RectF(40, 160, 400, 394));
    float y = 182;
    y += text(g, L"The disc stores its program in a locked form. The port needs the unlocked copy, a file called EMAIN.elf.", RectF(64, y, 356, 100), 14, INK, WRAP) + 16;
    y += text(g, L"You make it yourself from your own disc: it is PS3_GAME/USRDIR/EMAIN.SELF, decrypted with a SELF decrypter and your own console's keys.", RectF(64, y, 356, 120), 14, DIM, WRAP) + 16;
    text(g, L"The launcher does not decrypt anything and does not include or download any game file or key. It only checks that your file belongs to your disc.", RectF(64, y, 356, 130), 14, DIM, WRAP);
    panel(g, RectF(460, 160, 460, 394));
    button(g, RectF(484, 184, 220, 46), L"Choose EMAIN.elf", ID_ELF, !elf_ok());
    text(g, L"or drop it on this window", RectF(716, 198, 190, 20), 13, DIM);
    if (A.elf.empty()) text(g, L"No file chosen yet.", RectF(484, 260, 400, 20), 14, DIM);
    else {
        text(g, A.elf, RectF(484, 248, 412, 20), 12, DIM, PATH);
        finding_list(g, A.elf_f, 484, 282, 416, 548);
    }
    button(g, RectF(40, 580, 130, 40), L"Back", ID_BACK);
    footer_message(g, 190, 560);
    button(g, RectF(770, 580, 150, 40), L"Continue", ID_NEXT, elf_ok(), elf_ok());
}
static void page_pc(Graphics& g) {
    title(g, L"Check this PC");
    panel(g, RectF(40, 160, 560, 394));
    finding_list(g, A.pc_f, 64, 180, 516, 550);
    panel(g, RectF(620, 160, 300, 394));
    caps(g, L"Ready to set up", 644, 182, 12, ACCENT2);
    float y = 214;
    y += text(g, L"Only the two file locations are written to gt5p.ini. Your other settings and your saves stay as they are.", RectF(644, y, 252, 120), 13, DIM, WRAP) + 14;
    if (disc_ok() && A.disc.folder) y += text(g, L"The game reads disc images, so one is made from your folder in disc\\disc.iso (" + human(A.disc.total) + L"). The folder is not changed.", RectF(644, y, 252, 130), 13, WARNC, WRAP) + 14;
    text(g, L"Suggested picture preset for this PC: " + wstring(PRESET_NAME[suggested_preset(A.pc)]) + L". You can change it under Picture.", RectF(644, y, 252, 100), 13, DIM, WRAP);
    button(g, RectF(40, 580, 130, 40), L"Back", ID_BACK);
    footer_message(g, 190, 560);
    bool can = disc_ok() && elf_ok();
    button(g, RectF(770, 580, 150, 40), L"Finish setup", ID_FINISH, can, can);
}
static void page_home(Graphics& g) {
    bool ready = disc_ok() && elf_ok() && !A.playing, good = disc_ok() && elf_ok();
    panel(g, RectF(40, 188, 560, 380));
    text(g, L"Gran Turismo 5 Prologue", RectF(72, 208, 510, 48), 36, INK, 0, THIN);
    caps(g, L"Europe   BCES00104   Version 01.00", 74, 262, 11, DIM, 2.2f);
    rule(g, 56, 294, 528);
    RectF play(72, 322, 320, 80); bool h = ready && hot(ID_PLAY);
    if (ready) shade(g, play, h ? Color(255, 232, 62, 62) : Color(255, 206, 40, 44), h ? Color(255, 150, 16, 24) : Color(255, 118, 10, 20), 7);
    else shade(g, play, Color(200, 42, 47, 60), Color(200, 22, 25, 33), 7);
    shade(g, RectF(73, 323, 318, 36), Color(ready ? 66 : 18, 255, 255, 255), Color(6, 255, 255, 255), 6);
    edge(g, play, h ? Color(230, 255, 200, 200) : Color(90, 235, 225, 235), 7);
    icon(g, 0, 118, 362, 0.9f, ready ? Color(255, 255, 255, 255) : DIM);
    caps(g, A.playing ? L"Running" : L"Play", 154, 340, 30, ready ? Color(255, 255, 255, 255) : DIM, 8);
    hit(play, ID_PLAY, ready); focus_ring(g, play, ID_PLAY, 7);
    text(g, L"F1 in game opens the live settings menu.", RectF(74, 420, 500, 20), 13, DIM);
    rule(g, 56, 462, 528);
    mark(g, 74, 484, good ? OK : FAIL);
    text(g, good ? L"Game files are in place" : L"Game files need attention", RectF(102, 481, 470, 22), 15, INK);
    text(g, L"Saves are kept in the data folder next to the game.", RectF(102, 506, 470, 20), 12.5f, DIM);

    panel(g, RectF(616, 188, 304, 380));
    caps(g, L"Current setup", 636, 204, 11, ACCENT2);
    rule(g, 626, 228, 284);
    int pr = current_preset(A.ini);
    list_row(g, RectF(624, 236, 288, 28), L"Picture preset", pr < 0 ? L"Custom" : PRESET_NAME[pr], 1);
    const char* show[] = {"res", "fullscreen", "framegen", "dlss"}; int row = 0;
    for (const char* k : show) { const Opt& o = OPTS[opt_index(k)]; list_row(g, RectF(624, 264.f + row * 28, 288, 28), o.label, value_label(A.ini, o), row); row++; }
    caps(g, L"This PC", 636, 400, 11, ACCENT2);
    rule(g, 626, 424, 284);
    float y = 434;
    y += text(g, A.pc.gpu, RectF(634, y, 270, 36), 13, INK, WRAP) + 8;
    y += text(g, A.pc.cpu, RectF(634, y, 270, 36), 13, DIM, WRAP) + 8;
    text(g, human(A.pc.ram) + L" memory", RectF(634, y, 270, 18), 13, DIM);
    footer_message(g, 40, 700);
    if (A.message_level == FAIL && file_exists(A.dir + L"\\game.log")) button(g, RectF(770, 580, 150, 40), L"Open log", ID_LOG);
}
static void page_files(Graphics& g) {
    panel(g, RectF(40, 188, 560, 380));
    caps(g, L"Your disc", 64, 208, 11, ACCENT2);
    const Disc& d = A.disc;
    text(g, !A.have_disc ? L"No disc chosen" : d.title.empty() ? L"Not recognised" : widen(d.title), RectF(64, 230, 512, 34), 23, INK, 0, THIN);
    if (A.have_disc && !d.title_id.empty()) text(g, widen(d.title_id + "  |  version " + d.version + "  |  " + d.region + "  |  ") + human(d.total), RectF(64, 270, 512, 20), 13, DIM);
    rule(g, 56, 304, 528);
    mark(g, 64, 324, disc_ok() ? OK : FAIL);
    text(g, L"Disc image", RectF(92, 321, 480, 22), 15, INK);
    text(g, d.path, RectF(92, 344, 484, 18), 12, DIM, PATH);
    mark(g, 64, 378, elf_ok() ? OK : FAIL);
    text(g, L"Game program (EMAIN.elf)", RectF(92, 375, 480, 22), 15, INK);
    text(g, A.elf, RectF(92, 398, 484, 18), 12, DIM, PATH);
    rule(g, 56, 438, 528);
    text(g, L"You can also drop a disc image, a disc folder or EMAIN.elf on this window.", RectF(64, 456, 512, 40), 13, DIM, WRAP);
    text(g, L"Saves are kept in the data folder next to the game.", RectF(64, 484, 512, 20), 13, DIM);

    panel(g, RectF(616, 188, 304, 380));
    button(g, RectF(636, 208, 264, 52), L"Verify files", ID_VERIFY, false, A.have_disc && !A.playing);
    button(g, RectF(636, 272, 264, 52), L"Change disc", ID_CHANGE, false, !A.playing);
    button(g, RectF(636, 336, 264, 52), L"Open folder", ID_OPEN);
    rule(g, 626, 412, 284);
    const wchar_t* what = hot(ID_VERIFY) ? L"Reads every file on the disc and compares it with its checksum. Takes a few minutes."
        : hot(ID_CHANGE) ? L"Runs the setup again with another disc image or folder."
        : hot(ID_OPEN) ? L"Opens the folder that holds the game, gt5p.ini and your saves." : L"Check your files, pick another disc or look in the game folder.";
    text(g, what, RectF(636, 428, 264, 100), 13, DIM, WRAP);
    footer_message(g, 40, 700);
}
static void page_settings(Graphics& g) {
    static const wchar_t* HEADING[] = {L"Picture", L"Effects", L"Controls"};
    static const wchar_t* ABOUT[] = {L"How large and how smooth the game is drawn.", L"Light, paint, textures and the air around the car.", L"Button symbols, response and the frame counter."};
    panel(g, RectF(40, 188, 250, 380));
    text(g, HEADING[A.section], RectF(60, 200, 220, 36), 27, INK, 0, THIN);
    text(g, ABOUT[A.section], RectF(60, 240, 214, 44), 12.5f, DIM, WRAP);
    rule(g, 50, 294, 230);
    if (A.section != S_CONTROLS) {
        int pr = current_preset(A.edit);
        caps(g, L"Preset", 60, 310, 11, ACCENT2);
        if (pr < 0) text(g, L"Custom", RectF(170, 309, 100, 18), 12.5f, ACCENT2, RIGHT);
        for (int i = 0; i < 4; i++) button(g, RectF(60.f + (i % 2) * 108, 338.f + (i / 2) * 46, 102, 38), PRESET_NAME[i], ID_PRESET + i, pr == i, true, 14);
        text(g, L"Suggested here: " + wstring(PRESET_NAME[suggested_preset(A.pc)]), RectF(60, 438, 214, 20), 12.5f, DIM);
        text(g, L"A preset sets resolution, smoothing, ambient light, sun shadows and textures.", RectF(60, 470, 214, 80), 12, FAINT, WRAP);
    } else {
        caps(g, L"In the game", 60, 310, 11, ACCENT2);
        const wchar_t* keys[][2] = {{L"Settings menu", L"F1"}, {L"Fullscreen", L"Alt+Enter"}, {L"Accelerate", L"RT"}, {L"Brake", L"LT"}};
        for (int i = 0; i < 4; i++) list_row(g, RectF(50, 336.f + i * 28, 230, 28), keys[i][0], keys[i][1], i);
        text(g, L"The keyboard works, and so does an XInput gamepad.", RectF(60, 470, 214, 60), 12, FAINT, WRAP);
    }

    panel(g, RectF(306, 188, 614, 380));
    const Opt* about = nullptr; int n = 0;
    for (const char* k : SECTION_KEYS[A.section]) {
        int i = opt_index(k); if (i < 0) continue;
        const Opt& o = OPTS[i]; RectF r(314, 196.f + n * 28, 598, 28);
        int id = A.keys ? A.focus : A.hover;
        bool sel = id == ID_ROW + i || (!A.keys && (id == ID_LEFT + i || id == ID_RIGHT + i));
        if (sel) {
            about = &o;
            shade(g, r, Color(225, 36, 118, 208), Color(225, 16, 66, 132), 4);
            shade(g, RectF(r.X + 1, r.Y + 1, r.Width - 2, 12), Color(52, 255, 255, 255), Color(8, 255, 255, 255), 3);
            edge(g, r, Color(150, 180, 218, 255), 4);
        } else if (n & 1) { SolidBrush b(Color(11, 205, 218, 240)); g.FillRectangle(&b, r); }
        text(g, o.label, RectF(r.X + 14, r.Y + 4, 300, 20), 14, sel ? Color(255, 255, 255, 255) : INK);
        string v = opt_value(A.edit, o);
        for (int side = 0; side < 2; side++) {   // small arrows either side of the value
            float cx = side ? r.X + r.Width - 20 : r.X + r.Width - 194, cy = r.Y + 14, d = side ? 3.5f : -3.5f; int aid = (side ? ID_RIGHT : ID_LEFT) + i;
            Pen p(A.hover == aid ? Color(255, 255, 255, 255) : sel ? INK : FAINT, A.hover == aid ? 2.4f : 1.6f);
            PointF pts[] = {{cx - d, cy - 5.5f}, {cx + d, cy}, {cx - d, cy + 5.5f}}; g.DrawLines(&p, pts, 3);
            hit(RectF(cx - 16, r.Y, 32, r.Height), aid);
        }
        text(g, value_label(A.edit, o), RectF(r.X + r.Width - 178, r.Y + 4, 144, 20), 14, sel ? Color(255, 255, 255, 255) : v == "0" ? DIM : ACCENT2, CENTER);
        hit(r, ID_ROW + i);
        n++;
    }
    // description line
    rule(g, 326, 538, 574);
    text(g, about ? about->help : L"Pick a setting to see what it does. Left and right arrows change it.", RectF(328, 544, 580, 20), 12.5f, about ? INK : DIM);
    button(g, RectF(40, 580, 130, 40), L"Cancel", ID_CANCEL);
    footer_message(g, 190, 560);
    button(g, RectF(770, 580, 150, 40), L"Save", ID_SAVE, true);
}
static void progress_bar(Graphics& g, float x, float y, float w) {
    float part = A.total ? (float)((double)A.done / (double)A.total) : 0;
    shade(g, RectF(x, y, w, 10), Color(255, 8, 10, 14), Color(255, 30, 35, 46), 5); edge(g, RectF(x, y, w, 10), LINE, 5);
    if (part > 0.015f) shade(g, RectF(x, y, w * std::min(part, 1.f), 10), ACCENT2, Color(255, 18, 90, 180), 5);
    text(g, std::to_wstring((int)(part * 100)) + L"%", RectF(x, y + 18, w, 20), 13, DIM, RIGHT);
}
static void page_verify(Graphics& g) {
    panel(g, RectF(40, 188, 880, 380));
    caps(g, L"Verify files", 66, 200, 11, ACCENT2);
    std::lock_guard<std::mutex> lk(A.lock);
    if (A.busy) {
        text(g, L"Reading every game file and comparing it with its checksum...", RectF(72, 290, 800, 26), 18, INK, 0, THIN);
        text(g, widen(A.current), RectF(72, 322, 800, 22), 13, DIM);
        progress_bar(g, 72, 362, 816);
    } else {
        float y = 228;
        for (size_t i = 0; i < A.verify.size() && y < 545; i++) {
            auto& f = A.verify[i];
            if (i & 1) { SolidBrush b(Color(10, 205, 218, 240)); g.FillRectangle(&b, 52.f, y - 4, 856.f, 27.f); }
            mark(g, 66, y + 1, f.level);
            text(g, f.title, RectF(94, y, 500, 22), 13.5f, INK);
            text(g, f.detail, RectF(600, y, 294, 22), 13.5f, level_color(f.level), RIGHT);
            y += 27;
        }
    }
    button(g, RectF(40, 580, 130, 40), A.busy ? L"Stop" : L"Back", ID_CANCEL);
    if (!A.busy) footer_message(g, 190, 700);
}
static void page_busy(Graphics& g) {
    title(g, L"Making the disc image");
    panel(g, RectF(40, 160, 880, 394));
    std::lock_guard<std::mutex> lk(A.lock);
    text(g, L"Copying your disc folder into disc\\disc.iso. This takes a few minutes.", RectF(72, 250, 800, 24), 16, INK);
    text(g, widen(A.current), RectF(72, 280, 800, 22), 13, DIM);
    progress_bar(g, 72, 320, 816);
    button(g, RectF(40, 580, 130, 40), L"Stop", ID_CANCEL);
}
static void draw(Graphics& g, float scale) {
    // the background is painted once for each size and then only copied
    static Bitmap* back = nullptr;
    int bw = (int)(W * scale + 0.5f), bh = (int)(H * scale + 0.5f);
    if (!back || (int)back->GetWidth() != bw || (int)back->GetHeight() != bh) {
        delete back; back = new Bitmap(bw, bh, PixelFormat32bppPARGB);
        Graphics b(back); b.ScaleTransform(scale, scale); b.SetSmoothingMode(SmoothingModeAntiAlias); background(b);
    }
    g.DrawImage(back, 0, 0, bw, bh);
    g.ScaleTransform(scale, scale);
    g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    hits.clear();

    bool menu = A.page >= P_HOME && A.page != P_BUSY;
    int now = A.page * 8 + (A.page == P_SETTINGS ? A.section : 0);
    if (now != A.shown) {   // something new on screen: start the transition
        bool first = A.shown < 0 || !A.wnd;
        A.shown = now; A.since = first ? 0 : GetTickCount64(); A.mark_from = first || A.mark_x == 0 ? tile_left((float)tile_now()) : A.mark_x;
        if (!first) SetTimer(A.wnd, 2, 15, nullptr);
    }
    float t = A.wnd && A.since ? std::min(1.f, (GetTickCount64() - A.since) / (float)ANIM_MS) : 1.f;
    float ease = 1 - (1 - t) * (1 - t) * (1 - t);
    header(g);
    if (menu) { A.mark_x = A.mark_from + (tile_left((float)tile_now()) - A.mark_from) * ease; tiles(g); }
    float top = menu ? 176.f : 94.f;
    GraphicsState s = g.Save();
    g.TranslateTransform((1 - ease) * 18, 0);
    switch (A.page) {
    case P_DISC: page_disc(g); break; case P_ELF: page_elf(g); break; case P_PC: page_pc(g); break; case P_HOME: page_home(g); break;
    case P_SETTINGS: page_settings(g); break; case P_VERIFY: page_verify(g); break; case P_BUSY: page_busy(g); break; case P_FILES: page_files(g); break;
    }
    g.Restore(s);
    if (ease < 1) {   // fade in by laying the background over the new page, less each frame
        ColorMatrix m = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, 1 - ease, 0}, {0, 0, 0, 0, 1}}};
        ImageAttributes ia; ia.SetColorMatrix(&m);
        GraphicsState s2 = g.Save(); g.ResetTransform(); int y = (int)(top * scale);
        g.DrawImage(back, Rect(0, y, bw, bh - y), 0, y, bw, bh - y, UnitPixel, &ia); g.Restore(s2);
    }
}

// ---- input -------------------------------------------------------------------------------------------
static wstring pick(bool folder, const wchar_t* title, const wchar_t* filter_name, const wchar_t* filter) {
    IFileOpenDialog* d = nullptr; wstring out;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void**)&d))) return out;
    DWORD o = 0; d->GetOptions(&o); d->SetOptions(o | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : 0));
    d->SetTitle(title);
    if (!folder) { COMDLG_FILTERSPEC s[] = {{filter_name, filter}, {L"All files", L"*.*"}}; d->SetFileTypes(2, s); }
    if (SUCCEEDED(d->Show(A.wnd))) {
        IShellItem* it = nullptr;
        if (SUCCEEDED(d->GetResult(&it))) { PWSTR p = nullptr; if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = p; CoTaskMemFree(p); } it->Release(); }
    }
    d->Release(); return out;
}
static void cycle(int i, int step) {
    const Opt& o = OPTS[i]; string v = opt_value(A.edit, o); int n = (int)o.values.size(), at = 0;
    for (int k = 0; k < n; k++) if (v == o.values[k].first) at = k;
    const char* nv = o.values[(at + step + n) % n].first;
    A.edit.set(o.key, nv);
    if (string(o.key) == "speedguard") A.edit.set("vramguard", nv);
}
static bool unsaved() {
    for (auto& o : OPTS) if (opt_value(A.edit, o) != opt_value(A.ini, o)) return true;
    return false;
}
static void open_tile(int t) {
    if (t >= 2) {
        if (A.page != P_SETTINGS) { load_ini(); A.edit = A.ini; say(INFO, L""); A.page = P_SETTINGS; }
        A.section = t - 2; return;
    }
    if (A.page == P_SETTINGS && unsaved()) { say(WARN, L"Save or cancel your changes first."); return; }
    say(INFO, L""); A.page = t == 0 ? P_HOME : P_FILES;
}
static void act(int id) {
    if (A.busy && id != ID_CANCEL) return;
    if (id >= ID_ROW) cycle(id - ID_ROW, 1);
    else if (id >= ID_RIGHT) cycle(id - ID_RIGHT, 1);
    else if (id >= ID_LEFT) cycle(id - ID_LEFT, -1);
    else if (id >= ID_PRESET) { for (int k = 0; k < NPRESET_KEYS; k++) A.edit.set(OPTS[k].key, PRESET[id - ID_PRESET][k]); }
    else if (id >= ID_TILE) open_tile(id - ID_TILE);
    else switch (id) {
    case ID_ISO: { wstring p = pick(false, L"Choose your disc image", L"Disc images", L"*.iso"); if (!p.empty()) set_disc(p); } break;
    case ID_FOLDER: { wstring p = pick(true, L"Choose the extracted disc folder", L"", L""); if (!p.empty()) set_disc(p); } break;
    case ID_ELF: { wstring p = pick(false, L"Choose EMAIN.elf", L"Decrypted program", L"*.elf"); if (!p.empty()) set_elf(p); } break;
    case ID_NEXT: say(INFO, L""); if (A.page == P_DISC && disc_ok()) { A.page = P_ELF; if (!A.elf.empty()) set_elf(A.elf); } else if (A.page == P_ELF && elf_ok()) { probe(); A.page = P_PC; } break;
    case ID_BACK: say(INFO, L""); A.page = A.page == P_PC ? P_ELF : P_DISC; break;
    case ID_FINISH: finish_setup(); break;
    case ID_PLAY: play(); break;
    case ID_SETTINGS: open_tile(2); break;
    case ID_SAVE: if (A.edit.save(ini_path())) { A.ini = A.edit; A.page = P_HOME; say(OK, L"Settings saved. They apply the next time the game starts."); } else say(FAIL, L"Cannot write gt5p.ini."); break;
    case ID_VERIFY: { A.page = P_VERIFY; say(INFO, L""); { std::lock_guard<std::mutex> g(A.lock); A.verify.clear(); } Disc d = A.disc; wstring elf = A.elf;
        start_work([d, elf] { Findings f = verify_files(d, progress_fn()); if (!A.cancel) { Findings e = inspect_elf(elf, d); if (!e.empty()) f.push_back({e[0].level, "elf", L"EMAIN.elf", e[0].level == OK ? L"correct" : L"wrong or damaged"}); }
                              std::lock_guard<std::mutex> g(A.lock); A.verify = f; }); } break;
    case ID_CHANGE: begin_change(); say(INFO, L""); A.page = P_DISC; break;
    case ID_OPEN: ShellExecuteW(A.wnd, L"open", A.dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
    case ID_LOG: ShellExecuteW(A.wnd, L"open", L"notepad.exe", (L"\"" + A.dir + L"\\game.log\"").c_str(), nullptr, SW_SHOWNORMAL); break;
    case ID_CANCEL:
        if (A.busy) A.cancel = true;
        else { say(INFO, L""); A.focus = ID_NONE; Page back = A.changing || A.page == P_VERIFY ? P_FILES : P_HOME; if (A.changing) { A.disc = A.old_disc; A.elf = A.old_elf; A.elf_f = A.old_elf_f; A.changing = false; } A.page = back; }
        break;
    }
    repaint();
}
static int hit_at(int px, int py) {
    float x = px / A.scale, y = py / A.scale;
    for (auto& h : hits) if (h.enabled && h.r.Contains(x, y)) return h.id;
    return ID_NONE;
}
static void move_focus(int step) {
    std::vector<int> ids; for (auto& h : hits) if (h.enabled && !(h.id >= ID_LEFT && h.id < ID_ROW)) ids.push_back(h.id);
    if (ids.empty()) return;
    int n = (int)ids.size(), at = step > 0 ? -1 : 0;
    for (int i = 0; i < n; i++) if (ids[i] == A.focus) at = i;
    A.focus = ids[(at + step + n) % n]; A.keys = true; repaint();
}
static void paint(HWND w) {
    PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps); RECT r; GetClientRect(w, &r);
    if (r.right > 0 && r.bottom > 0) {
        Bitmap buf(r.right, r.bottom, PixelFormat32bppPARGB);
        { Graphics g(&buf); draw(g, A.scale); }
        Graphics out(dc); out.DrawImage(&buf, 0, 0, r.right, r.bottom);
    }
    EndPaint(w, &ps);
}
static void fit_window(HWND w, UINT dpi, const RECT* suggested) {
    MONITORINFO mi{sizeof mi}; GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi);
    RECT extra{0, 0, 0, 0}; DWORD style = (DWORD)GetWindowLongPtrW(w, GWL_STYLE); AdjustWindowRectExForDpi(&extra, style, FALSE, 0, dpi);
    int aw = mi.rcWork.right - mi.rcWork.left - (extra.right - extra.left), ah = mi.rcWork.bottom - mi.rcWork.top - (extra.bottom - extra.top);
    A.scale = std::min({dpi / 96.f, (float)aw / W, (float)ah / H});
    int ww = (int)(W * A.scale + 0.5f) + extra.right - extra.left, wh = (int)(H * A.scale + 0.5f) + extra.bottom - extra.top;
    int x = suggested ? suggested->left : (mi.rcWork.left + mi.rcWork.right - ww) / 2, y = suggested ? suggested->top : (mi.rcWork.top + mi.rcWork.bottom - wh) / 2;
    SetWindowPos(w, nullptr, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: paint(w); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE: {
        int id = hit_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (id != A.hover) { A.hover = id; A.keys = false; repaint(); }
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0}; TrackMouseEvent(&t); return 0;
    }
    case WM_MOUSELEAVE: A.hover = ID_NONE; repaint(); return 0;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursorW(nullptr, A.hover ? IDC_HAND : IDC_ARROW)); return TRUE; } break;
    case WM_LBUTTONUP: { int id = hit_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); if (id >= ID_ROW) { A.focus = id; repaint(); } else if (id) act(id); return 0; }
    case WM_KEYDOWN:
        if (wp == VK_TAB) move_focus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
        else if ((wp == VK_LEFT || wp == VK_RIGHT) && A.keys && A.page == P_SETTINGS && A.focus >= ID_ROW) { cycle(A.focus - ID_ROW, wp == VK_LEFT ? -1 : 1); repaint(); }
        else if ((wp == VK_PRIOR || wp == VK_NEXT) && A.page >= P_HOME && A.page != P_BUSY && !A.busy) {
            int now = A.page == P_SETTINGS ? 2 + A.section : A.page == P_HOME ? 0 : 1;
            open_tile((now + (wp == VK_NEXT ? 1 : 4)) % 5); if (A.keys) A.focus = ID_TILE + (A.page == P_SETTINGS ? 2 + A.section : A.page == P_HOME ? 0 : 1); repaint();
        }
        else if (wp == VK_DOWN || wp == VK_RIGHT) move_focus(1);
        else if (wp == VK_UP || wp == VK_LEFT) move_focus(-1);
        else if ((wp == VK_RETURN || wp == VK_SPACE) && A.keys) { for (auto& h : hits) if (h.id == A.focus && h.enabled) { act(A.focus); break; } }
        else if (wp == VK_RETURN && A.page == P_HOME && disc_ok() && elf_ok() && !A.playing) act(ID_PLAY);
        else if (wp == VK_ESCAPE && (A.page == P_SETTINGS || A.page == P_VERIFY || A.page == P_BUSY)) act(ID_CANCEL);
        else if (wp == VK_ESCAPE && A.page == P_FILES) act(ID_TILE);
        return 0;
    case WM_DROPFILES: {
        HDROP d = (HDROP)wp; wchar_t p[1024];
        if (!A.busy && !A.playing && DragQueryFileW(d, 0, p, 1024)) {
            wstring s = p; bool is_elf = s.size() > 4 && !_wcsicmp(s.c_str() + s.size() - 4, L".elf");
            begin_change();
            if (is_elf) { set_elf(s); if (disc_ok()) A.page = P_ELF; else { A.page = P_DISC; say(INFO, L"Program file noted. Now choose the disc."); } }
            else { A.page = P_DISC; set_disc(s); }
        }
        DragFinish(d); SetForegroundWindow(w); repaint(); return 0;
    }
    case WM_TIMER:
        if (wp == 2) { if (GetTickCount64() - A.since >= ANIM_MS) KillTimer(w, 2); repaint(); }
        else if (A.busy) repaint();
        return 0;
    case WM_WORK_DONE: work_done(); return 0;
    case WM_GAME_EXIT:
        A.playing = false; ShowWindow(w, SW_RESTORE); SetForegroundWindow(w);
        if (wp) say(FAIL, L"The game stopped with an error (code " + std::to_wstring((unsigned)wp) + L"). game.log in the game folder has the details."); else say(INFO, L"");
        repaint(); return 0;
    case WM_DPICHANGED: fit_window(w, HIWORD(wp), (RECT*)lp); repaint(); return 0;
    case WM_DESTROY: A.cancel = true; join(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

// ---- icon drawn here ----------------------------------------------------------------------------------------
static HICON make_icon(int n) {
    Bitmap b(n, n, PixelFormat32bppARGB); Graphics g(&b); g.SetSmoothingMode(SmoothingModeAntiAlias); g.ScaleTransform(n / 64.f, n / 64.f);
    panel(g, RectF(1, 1, 62, 62), 12);
    for (int i = 0; i < 3; i++) { SolidBrush s(Color((BYTE)(255 - i * 70), 40, 150, 240)); float x = 10.f + i * 13; PointF v[] = {{x + 17, 14}, {x + 27, 14}, {x + 10, 50}, {x, 50}}; g.FillPolygon(&s, v, 4); }
    HICON h = nullptr; b.GetHICON(&h); return h;
}

// ---- command line -------------------------------------------------------------------------------------------
static void print(const string& s) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE); DWORD n;
    if (!h || h == INVALID_HANDLE_VALUE) { if (AttachConsole(ATTACH_PARENT_PROCESS)) h = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr); }
    if (h && h != INVALID_HANDLE_VALUE) WriteFile(h, s.data(), (DWORD)s.size(), &n, nullptr);
}
static bool save_png(Bitmap& b, const wstring& file) {
    CLSID png; CLSIDFromString(L"{557CF406-1A04-11D3-9A73-0000F81EF32E}", &png);
    return b.Save(file.c_str(), &png, nullptr) == Ok;
}
static void shot(const wstring& dir, const wchar_t* name, float scale) {
    Bitmap b((int)(W * scale), (int)(H * scale), PixelFormat32bppPARGB);
    { Graphics g(&b); draw(g, scale); }
    save_png(b, dir + L"\\launcher_" + name + (scale > 1.01f ? L"_150" : L"") + L".png");
}
static void shots(const wstring& out, float scale, const wstring& disc, const wstring& elf, const wstring& bad) {
    load_ini(); probe();
    A.page = P_DISC; shot(out, L"1_disc", scale);
    if (!bad.empty()) { set_disc(bad); shot(out, L"2_disc_wrong", scale); }
    set_disc(disc); shot(out, L"3_disc_ok", scale);
    A.page = P_ELF; A.elf.clear(); A.elf_f.clear(); if (!elf.empty()) set_elf(elf); shot(out, L"4_program", scale);
    A.page = P_PC; shot(out, L"5_pc", scale);
    A.page = P_HOME; say(OK, L"Setup finished. Enjoy the drive."); shot(out, L"6_home", scale);
    A.page = P_FILES; say(INFO, L""); shot(out, L"6b_files", scale);
    A.page = P_SETTINGS; A.edit = A.ini; A.section = S_PICTURE; shot(out, L"7_settings", scale);
    A.section = S_EFFECTS; A.keys = true; A.focus = ID_ROW + opt_index("carpaint"); shot(out, L"7b_effects", scale);
    A.section = S_CONTROLS; A.keys = false; shot(out, L"7c_controls", scale);
    A.page = P_VERIFY; A.busy = true; A.done = 41; A.total = 100; A.current = "PS3_GAME/USRDIR/TV.DAT"; shot(out, L"8_verifying", scale);
    A.busy = false; A.verify = verify_files(A.disc, nullptr); say(worst(A.verify) >= FAIL ? FAIL : OK, worst(A.verify) >= FAIL ? L"Some files are damaged or missing. Dump the disc again." : L"All files are correct.");
    shot(out, L"9_verified", scale);
}

struct Args {
    std::vector<wstring> v;
    bool has(const wchar_t* k) const { for (auto& a : v) if (a == k) return true; return false; }
    wstring get(const wchar_t* k, int n = 1) const { for (size_t i = 0; i + n < v.size(); i++) if (v[i] == k) return v[i + n]; return L""; }
};
static int command_line(const Args& a) {
    if (a.has(L"--check")) {
        wstring src = a.get(L"--check"), elf = a.get(L"--elf");
        if (src.empty()) return 3;
        Disc d = inspect_disc(src); Findings e, pc;
        if (!elf.empty()) e = inspect_elf(elf, d);
        if (a.has(L"--full") && d.usable()) for (auto& f : verify_files(d, nullptr)) d.findings.push_back(f);
        if (a.has(L"--pc")) pc = check_pc(probe_pc(A.dir));
        print(json_report(d, elf.empty() ? nullptr : &e, a.has(L"--pc") ? &pc : nullptr));
        return !d.usable() ? 1 : !elf.empty() && worst(e) >= FAIL ? 2 : 0;
    }
    if (a.has(L"--make-image")) {
        Disc d = inspect_disc(a.get(L"--make-image")); wstring out = a.get(L"--make-image", 2), err;
        if (!d.folder || d.files.empty() || out.empty()) return 3;
        wstring lim = a.get(L"--extent-limit");
        bool ok = build_image(d, full_path(out), nullptr, err, lim.empty() ? 0xFFFFF800u : (uint32_t)_wtoi(lim.c_str()));
        if (!ok) print(narrow(err) + "\n");
        return ok ? 0 : 1;
    }
    if (a.has(L"--setup")) {   // the wizard without the window
        A.disc = inspect_disc(a.get(L"--setup")); A.have_disc = true; A.elf = full_path(a.get(L"--elf")); A.elf_f = inspect_elf(A.elf, A.disc);
        if (!disc_ok() || !elf_ok()) { print(json_report(A.disc, &A.elf_f, nullptr)); return disc_ok() ? 2 : 1; }
        wstring iso = A.disc.path, err;
        if (A.disc.folder) { CreateDirectoryW((A.dir + L"\\disc").c_str(), nullptr); iso = image_path(); if (!build_image(A.disc, iso, nullptr, err)) { print(narrow(err) + "\n"); return 4; } }
        if (!save_paths(iso, err)) { print(narrow(err) + "\n"); return 4; }
        print("iso=" + narrow(from_game_path(A.ini.get("iso"), A.dir)) + "\nelf=" + narrow(from_game_path(A.ini.get("elf"), A.dir)) + "\n");
        return 0;
    }
    if (a.has(L"--start")) {   // start the game as the Play button does, and wait
        wstring err; HANDLE p = start_game(a.get(L"--game-args"), err);
        if (!p) { print(narrow(err) + "\n"); return 4; }
        WaitForSingleObject(p, INFINITE); DWORD c = 1; GetExitCodeProcess(p, &c); CloseHandle(p);
        print("game exit code " + std::to_string(c) + "\n"); return (int)c;
    }
    return 3;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    int argc = 0; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    Args a; for (int i = 1; i < argc; i++) a.v.push_back(argv[i]);
    LocalFree(argv);
    wchar_t exe[2048]; GetModuleFileNameW(nullptr, exe, 2048); A.dir = exe; A.dir = A.dir.substr(0, A.dir.find_last_of(L"\\/"));
    if (a.has(L"--dir")) A.dir = full_path(a.get(L"--dir"));
    if (a.has(L"--check") || a.has(L"--make-image") || a.has(L"--setup") || a.has(L"--start")) return command_line(a);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    GdiplusStartupInput gi; ULONG_PTR token; GdiplusStartup(&token, &gi, nullptr);
    if (a.has(L"--shot")) {
        wstring s = a.get(L"--scale"); CreateDirectoryW(a.get(L"--shot").c_str(), nullptr);
        shots(full_path(a.get(L"--shot")), s.empty() ? 1.f : (float)_wtof(s.c_str()), a.get(L"--disc"), a.get(L"--elf"), a.get(L"--bad"));
        return 0;
    }
    WNDCLASSEXW wc{}; wc.cbSize = sizeof wc; wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"PrologueLauncher";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hIcon = make_icon(64); wc.hIconSm = make_icon(32);
    RegisterClassExW(&wc);
    A.wnd = CreateWindowExW(WS_EX_ACCEPTFILES, wc.lpszClassName, L"Prologue Launcher", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, 0, 0, W, H, nullptr, nullptr, inst, nullptr);
    fit_window(A.wnd, GetDpiForWindow(A.wnd), nullptr);
    // first start: the game's own defaults may already find the files
    load_ini(); probe();
    string iso = A.ini.get("iso"), elf = A.ini.get("elf");
    wstring ip = from_game_path(iso.empty() ? "..\\..\\Gran Turismo 5 - Prologue (Europe) (En,Fr,De,Es,It,Nl,Pt) (v01.00).iso" : iso, A.dir), ep = from_game_path(elf.empty() ? "..\\elf\\EMAIN.elf" : elf, A.dir);
    if (file_exists(ip) && file_exists(ep)) { A.elf = ep; set_disc(ip); set_elf(ep); }
    if (disc_ok() && elf_ok()) A.page = P_HOME;
    else if (!iso.empty()) { set_disc(ip); if (file_exists(ep)) set_elf(ep); say(WARN, disc_ok() && !elf_ok() ? L"EMAIN.elf is missing or has changed. Continue to choose it again." : L"The files set up before cannot be used any more. Choose them again."); }
    SetTimer(A.wnd, 1, 100, nullptr);
    ShowWindow(A.wnd, show); UpdateWindow(A.wnd);
    MSG m; while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    GdiplusShutdown(token); CoUninitialize();
    return 0;
}
