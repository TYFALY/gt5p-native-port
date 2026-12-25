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

enum Page { P_DISC, P_ELF, P_PC, P_HOME, P_SETTINGS, P_VERIFY, P_BUSY };
enum Id { ID_NONE, ID_ISO, ID_FOLDER, ID_ELF, ID_NEXT, ID_BACK, ID_FINISH, ID_PLAY, ID_SETTINGS, ID_VERIFY, ID_CHANGE, ID_OPEN, ID_SAVE, ID_CANCEL, ID_LOG,
          ID_PRESET = 100, ID_LEFT = 200, ID_RIGHT = 300 };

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
    {"grade", L"Colour and glow", L"Richer look with light haze", {{"0", L"Original"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"fog", L"Fog and sun rays", L"Haze over the ground, lit by the sun", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"flare", L"Lens flare", L"While you look at the sun", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"dust", L"Dust", L"Behind cars off the asphalt; needs DLSS", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"motionblur", L"Motion blur", L"Speed streaks, sharp gauges", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"dlss", L"NVIDIA DLSS", L"RTX cards; needs files, see README", {{"0", L"Off"}, {"1", L"DLAA (best)"}, {"2", L"Quality"}, {"3", L"Balanced"}, {"4", L"Performance"}}, "0"},
    {"reflex", L"NVIDIA Reflex", L"Quicker controls, same files", {{"0", L"Off"}, {"1", L"On"}, {"2", L"Boost"}}, "0"},
    {"padicons", L"Button symbols", L"On-screen confirm prompt", {{"auto", L"Automatic"}, {"ps", L"PlayStation"}, {"xbox", L"Xbox"}, {"switch", L"Switch"}, {"keyboard", L"Keyboard"}}, "auto"},
};
static const int NOPT = sizeof OPTS / sizeof *OPTS, NPRESET_KEYS = 8;   // presets cover the first eight
static const wchar_t* PRESET_NAME[] = {L"Low", L"Medium", L"High", L"Ultra"};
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
static const Color BG(255, 17, 19, 24), PANEL(255, 27, 30, 38), PANEL2(255, 37, 41, 51), LINE(255, 52, 57, 70), INK(255, 238, 240, 244),
    DIM(255, 150, 156, 170), ACCENT(255, 255, 122, 41), ACCENT2(255, 255, 156, 92), GOOD(255, 76, 201, 130), WARNC(255, 240, 190, 70), BAD(255, 240, 92, 92);

static void round_rect(GraphicsPath& p, const RectF& r, float rad) {
    float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90); p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90); p.CloseFigure();
}
static void box(Graphics& g, const RectF& r, Color fill, float rad = 10, const Color* border = nullptr, float bw = 1) {
    GraphicsPath p; round_rect(p, r, rad); SolidBrush b(fill); g.FillPath(&b, &p);
    if (border) { Pen pen(*border, bw); g.DrawPath(&pen, &p); }
}
enum { LEFT = 0, CENTER = 1, RIGHT = 2, WRAP = 4, PATH = 8 };
static float text(Graphics& g, const wstring& s, const RectF& r, float size, Color c, int flags = 0, const wchar_t* face = L"Segoe UI", int style = FontStyleRegular) {
    FontFamily fam(face); Font f(fam.IsAvailable() ? &fam : FontFamily::GenericSansSerif(), size, style, UnitPixel);
    StringFormat sf(StringFormat::GenericTypographic()); SolidBrush b(c);
    sf.SetFormatFlags(flags & WRAP ? 0 : StringFormatFlagsNoWrap);
    sf.SetAlignment(flags & CENTER ? StringAlignmentCenter : flags & RIGHT ? StringAlignmentFar : StringAlignmentNear);
    sf.SetTrimming(flags & PATH ? StringTrimmingEllipsisPath : StringTrimmingEllipsisWord);
    g.DrawString(s.c_str(), -1, &f, r, &sf, &b);
    RectF out; g.MeasureString(s.c_str(), -1, &f, RectF(0, 0, r.Width, 2000), &sf, &out); return out.Height;
}
#define HEAD L"Bahnschrift"
#define BOLD L"Segoe UI Semibold"
static bool hot(int id) { return A.hover == id || (A.keys && A.focus == id); }
static void hit(const RectF& r, int id, bool enabled = true) { hits.push_back({r, id, enabled}); }
static void focus_ring(Graphics& g, const RectF& r, int id, float rad) {
    if (!(A.keys && A.focus == id)) return;
    GraphicsPath p; round_rect(p, RectF(r.X - 3, r.Y - 3, r.Width + 6, r.Height + 6), rad + 3); Pen pen(INK, 1.5f); g.DrawPath(&pen, &p);
}
static void button(Graphics& g, const RectF& r, const wstring& label, int id, bool primary = false, bool enabled = true, float size = 15) {
    Color fill = primary ? (hot(id) ? ACCENT2 : ACCENT) : (hot(id) ? LINE : PANEL2);
    Color ink = primary ? Color(255, 24, 14, 6) : INK;
    if (!enabled) { fill = PANEL; ink = Color(255, 90, 96, 108); }
    box(g, r, fill, 8, primary && enabled ? nullptr : &LINE);
    text(g, label, RectF(r.X, r.Y + (r.Height - size * 1.33f) / 2, r.Width, size * 1.5f), size, ink, CENTER, BOLD);
    hit(r, id, enabled); focus_ring(g, r, id, 8);
}
static Color level_color(Level l) { return l == OK ? GOOD : l == INFO ? DIM : l == WARN ? WARNC : BAD; }
static void mark(Graphics& g, float x, float y, Level l) {
    SolidBrush b(level_color(l)); g.FillEllipse(&b, x, y, 16.f, 16.f);
    Pen p(BG, 2.2f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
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
static void header(Graphics& g) {
    LinearGradientBrush grad(RectF(0, 0, W, 92), Color(255, 34, 38, 50), Color(255, 22, 24, 31), LinearGradientModeVertical);
    g.FillRectangle(&grad, 0, 0, W, 92);
    for (int i = 0; i < 3; i++) {
        SolidBrush s(Color((BYTE)(255 - i * 85), 255, 122, 41)); float x = 32.f + i * 13;
        PointF v[] = {{x + 14, 27}, {x + 22, 27}, {x + 8, 65}, {x, 65}}; g.FillPolygon(&s, v, 4);
    }
    text(g, L"PROLOGUE LAUNCHER", RectF(94, 22, 420, 36), 27, INK, 0, HEAD, FontStyleBold);
    text(g, L"Unofficial launcher for the PC port. You bring your own disc.", RectF(95, 56, 440, 20), 13, DIM);
    if (A.page <= P_PC || A.page == P_BUSY) {
        const wchar_t* steps[] = {L"Disc", L"Program", L"This PC"};
        int now = A.page == P_BUSY ? 2 : A.page;
        for (int i = 0; i < 3; i++) {
            float x = 600.f + i * 112;
            SolidBrush b(i <= now ? ACCENT : LINE); g.FillRectangle(&b, x, 62.f, 100.f, 4.f);
            text(g, std::to_wstring(i + 1) + L"  " + steps[i], RectF(x, 38, 110, 20), 14, i == now ? INK : DIM, 0, BOLD);
        }
    }
    SolidBrush line(LINE); g.FillRectangle(&line, 0, 92, W, 1);
}
static void footer_message(Graphics& g, float x, float w) {
    if (!A.message.empty()) text(g, A.message, RectF(x, 586, w, 40), 13, level_color(A.message_level), WRAP);
}

static void page_disc(Graphics& g) {
    text(g, L"Choose your disc", RectF(40, 114, 500, 30), 22, INK, 0, HEAD);
    text(g, L"An ISO image of your own Gran Turismo 5 Prologue disc (BCES00104), or the folder it was extracted to.", RectF(40, 148, 880, 22), 14, DIM);
    RectF drop(40, 184, 400, 370);
    GraphicsPath p; round_rect(p, drop, 14); SolidBrush b(PANEL); g.FillPath(&b, &p);
    Pen dash(Color(255, 82, 89, 108), 1.6f); dash.SetDashStyle(DashStyleDash); g.DrawPath(&dash, &p);
    { Pen pen(ACCENT, 3); g.DrawEllipse(&pen, 200.f, 222.f, 80.f, 80.f); g.DrawEllipse(&pen, 229.f, 251.f, 22.f, 22.f); Pen thin(LINE, 2); g.DrawArc(&thin, 212.f, 234.f, 56.f, 56.f, 200.f, 80.f); }
    text(g, L"Drop the ISO or folder here", RectF(40, 322, 400, 24), 17, INK, CENTER, BOLD);
    button(g, RectF(130, 368, 220, 46), L"Choose ISO file", ID_ISO, !A.have_disc);
    button(g, RectF(130, 426, 220, 40), L"Choose disc folder", ID_FOLDER);
    text(g, L"The files are only read, never changed.", RectF(40, 516, 400, 20), 13, DIM, CENTER);
    RectF card(460, 184, 460, 370); box(g, card, PANEL, 14);
    if (!A.have_disc) text(g, L"What the launcher finds on the disc appears here: title, version, region and whether every file is complete.", RectF(490, 214, 400, 100), 14, DIM, WRAP);
    else {
        const Disc& d = A.disc;
        text(g, d.title.empty() ? L"Not recognised" : widen(d.title), RectF(484, 202, 412, 26), 19, INK, 0, HEAD);
        wstring facts = d.title_id.empty() ? L"" : widen(d.title_id + "  |  version " + d.version + "  |  " + d.region + "  |  ") + human(d.total);
        text(g, facts, RectF(484, 230, 412, 20), 13, ACCENT2);
        text(g, d.path, RectF(484, 250, 412, 20), 12, DIM, PATH);
        SolidBrush line(LINE); g.FillRectangle(&line, 484, 278, 412, 1);
        finding_list(g, d.findings, 484, 292, 416, 548);
    }
    if (A.changing) button(g, RectF(40, 580, 130, 40), L"Cancel", ID_CANCEL);
    footer_message(g, A.changing ? 190.f : 40.f, 540);
    button(g, RectF(770, 580, 150, 40), L"Continue", ID_NEXT, disc_ok(), disc_ok());
}
static void page_elf(Graphics& g) {
    text(g, L"Add the game program", RectF(40, 114, 500, 30), 22, INK, 0, HEAD);
    box(g, RectF(40, 160, 400, 394), PANEL, 14);
    float y = 182;
    y += text(g, L"The disc stores its program in a locked form. The port needs the unlocked copy, a file called EMAIN.elf.", RectF(64, y, 356, 100), 14, INK, WRAP) + 16;
    y += text(g, L"You make it yourself from your own disc: it is PS3_GAME/USRDIR/EMAIN.SELF, decrypted with a SELF decrypter and your own console's keys.", RectF(64, y, 356, 120), 14, DIM, WRAP) + 16;
    text(g, L"The launcher does not decrypt anything and does not include or download any game file or key. It only checks that your file belongs to your disc.", RectF(64, y, 356, 130), 14, DIM, WRAP);
    box(g, RectF(460, 160, 460, 394), PANEL, 14);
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
    text(g, L"Check this PC", RectF(40, 114, 500, 30), 22, INK, 0, HEAD);
    box(g, RectF(40, 160, 560, 394), PANEL, 14);
    finding_list(g, A.pc_f, 64, 180, 516, 550);
    box(g, RectF(620, 160, 300, 394), PANEL, 14);
    text(g, L"Ready to set up", RectF(644, 180, 260, 24), 17, INK, 0, BOLD);
    float y = 214;
    y += text(g, L"Only the two file locations are written to gt5p.ini. Your other settings and your saves stay as they are.", RectF(644, y, 252, 120), 13, DIM, WRAP) + 14;
    if (disc_ok() && A.disc.folder) y += text(g, L"The game reads disc images, so one is made from your folder in disc\\disc.iso (" + human(A.disc.total) + L"). The folder is not changed.", RectF(644, y, 252, 130), 13, WARNC, WRAP) + 14;
    text(g, L"Suggested picture preset for this PC: " + wstring(PRESET_NAME[suggested_preset(A.pc)]) + L". You can change it under Graphics settings.", RectF(644, y, 252, 100), 13, DIM, WRAP);
    button(g, RectF(40, 580, 130, 40), L"Back", ID_BACK);
    footer_message(g, 190, 560);
    bool can = disc_ok() && elf_ok();
    button(g, RectF(770, 580, 150, 40), L"Finish setup", ID_FINISH, can, can);
}
static void page_home(Graphics& g) {
    bool ready = disc_ok() && elf_ok() && !A.playing;
    RectF hero(40, 118, 600, 436); box(g, hero, PANEL, 16);
    { GraphicsState s = g.Save(); GraphicsPath p; round_rect(p, hero, 16); g.SetClip(&p);
      for (int i = 0; i < 9; i++) { SolidBrush b(Color((BYTE)(10 + i * 4), 255, 122, 41)); float x = 250.f + i * 52; PointF v[] = {{x + 170, 118}, {x + 196, 118}, {x + 26, 420}, {x, 420}}; g.FillPolygon(&b, v, 4); }
      g.Restore(s); }
    text(g, L"Gran Turismo 5 Prologue", RectF(76, 180, 530, 40), 31, INK, 0, HEAD, FontStyleBold);
    text(g, L"Europe  |  BCES00104  |  version 01.00", RectF(78, 224, 500, 22), 14, DIM);
    RectF play(76, 290, 300, 86);
    box(g, play, !ready ? PANEL2 : hot(ID_PLAY) ? ACCENT2 : ACCENT, 14);
    { SolidBrush ink(ready ? Color(255, 24, 14, 6) : DIM); PointF v[] = {{112, 317}, {112, 349}, {140, 333}}; g.FillPolygon(&ink, v, 3); }
    text(g, A.playing ? L"RUNNING" : L"PLAY", RectF(162, 312, 210, 46), 32, ready ? Color(255, 24, 14, 6) : DIM, 0, HEAD, FontStyleBold);
    hit(play, ID_PLAY, ready); focus_ring(g, play, ID_PLAY, 14);
    int pr = current_preset(A.ini);
    text(g, wstring(L"Picture: ") + (pr < 0 ? L"Custom" : PRESET_NAME[pr]) + L"   F1 in game opens the live settings menu.", RectF(78, 396, 540, 20), 13, DIM);
    SolidBrush line(LINE); g.FillRectangle(&line, 76, 436, 528, 1);
    mark(g, 76, 456, disc_ok() && elf_ok() ? OK : FAIL);
    text(g, disc_ok() && elf_ok() ? L"Game files are in place" : L"Game files need attention", RectF(102, 453, 500, 22), 15, INK, 0, BOLD);
    text(g, A.disc.path, RectF(102, 478, 500, 18), 12, DIM, PATH);
    text(g, A.elf, RectF(102, 496, 500, 18), 12, DIM, PATH);
    text(g, L"Saves are kept in the data folder next to the game.", RectF(102, 520, 500, 18), 12, DIM);
    button(g, RectF(660, 118, 260, 58), L"Graphics settings", ID_SETTINGS);
    button(g, RectF(660, 188, 260, 58), L"Verify files", ID_VERIFY, false, A.have_disc && !A.playing);
    button(g, RectF(660, 258, 260, 58), L"Change disc", ID_CHANGE, false, !A.playing);
    button(g, RectF(660, 328, 260, 58), L"Open folder", ID_OPEN);
    box(g, RectF(660, 400, 260, 154), PANEL, 14);
    text(g, L"THIS PC", RectF(680, 414, 220, 18), 12, ACCENT2, 0, BOLD);
    text(g, A.pc.gpu, RectF(680, 438, 224, 40), 13, INK, WRAP);
    text(g, A.pc.cpu, RectF(680, 480, 224, 40), 13, DIM, WRAP);
    text(g, human(A.pc.ram) + L" memory", RectF(680, 524, 224, 18), 13, DIM);
    footer_message(g, 40, 700);
    if (A.message_level == FAIL && file_exists(A.dir + L"\\game.log")) button(g, RectF(770, 580, 150, 40), L"Open log", ID_LOG);
}
static void page_settings(Graphics& g) {
    int pr = current_preset(A.edit);
    text(g, L"Preset", RectF(40, 114, 100, 24), 17, INK, 0, BOLD);
    for (int i = 0; i < 4; i++) button(g, RectF(120.f + i * 112, 108, 104, 36), PRESET_NAME[i], ID_PRESET + i, pr == i, true, 14);
    text(g, pr < 0 ? L"Custom" : L"", RectF(580, 116, 100, 20), 13, ACCENT2);
    text(g, L"Suggested here: " + wstring(PRESET_NAME[suggested_preset(A.pc)]), RectF(620, 116, 300, 20), 13, DIM, RIGHT);
    for (int i = 0; i < NOPT; i++) {
        const int per = (NOPT + 1) / 2; float x = i < per ? 40.f : 488.f, y = 154.f + (i % per) * 38;
        box(g, RectF(x, y, 432, 35), PANEL, 8);
        text(g, OPTS[i].label, RectF(x + 14, y, 210, 20), 14, INK, 0, BOLD);
        text(g, OPTS[i].help, RectF(x + 14, y + 17, 240, 17), 12, DIM);
        string v = opt_value(A.edit, OPTS[i]); wstring label = widen(v);
        for (auto& c : OPTS[i].values) if (v == c.first) label = c.second;
        button(g, RectF(x + 258, y + 3, 28, 28), L"\x2039", ID_LEFT + i, false, true, 18);
        text(g, label, RectF(x + 290, y + 7, 100, 20), 14, v == "0" ? DIM : INK, CENTER, BOLD);
        button(g, RectF(x + 394, y + 3, 28, 28), L"\x203a", ID_RIGHT + i, false, true, 18);
    }
    button(g, RectF(40, 580, 130, 40), L"Cancel", ID_CANCEL);
    footer_message(g, 190, 560);
    button(g, RectF(770, 580, 150, 40), L"Save", ID_SAVE, true);
}
static void progress_bar(Graphics& g, float x, float y, float w) {
    float part = A.total ? (float)((double)A.done / (double)A.total) : 0;
    box(g, RectF(x, y, w, 12), PANEL2, 6);
    if (part > 0.015f) box(g, RectF(x, y, w * std::min(part, 1.f), 12), ACCENT, 6);
    text(g, std::to_wstring((int)(part * 100)) + L"%", RectF(x, y + 20, w, 20), 13, DIM, RIGHT);
}
static void page_verify(Graphics& g) {
    text(g, L"Verify files", RectF(40, 114, 500, 30), 22, INK, 0, HEAD);
    box(g, RectF(40, 160, 880, 394), PANEL, 14);
    std::lock_guard<std::mutex> lk(A.lock);
    if (A.busy) {
        text(g, L"Reading every game file and comparing it with its checksum...", RectF(72, 250, 800, 24), 16, INK);
        text(g, widen(A.current), RectF(72, 280, 800, 22), 13, DIM);
        progress_bar(g, 72, 320, 816);
    } else {
        float y = 178;
        for (size_t i = 0; i < A.verify.size(); i++) {
            auto& f = A.verify[i];
            mark(g, 66, y + 2, f.level);
            text(g, f.title, RectF(94, y, 500, 22), 14, INK);
            text(g, f.detail, RectF(600, y, 290, 22), 14, level_color(f.level), RIGHT);
            y += 31;
        }
    }
    button(g, RectF(40, 580, 130, 40), A.busy ? L"Stop" : L"Back", ID_CANCEL);
    if (!A.busy) footer_message(g, 190, 700);
}
static void page_busy(Graphics& g) {
    text(g, L"Making the disc image", RectF(40, 114, 500, 30), 22, INK, 0, HEAD);
    box(g, RectF(40, 160, 880, 394), PANEL, 14);
    std::lock_guard<std::mutex> lk(A.lock);
    text(g, L"Copying your disc folder into disc\\disc.iso. This takes a few minutes.", RectF(72, 250, 800, 24), 16, INK);
    text(g, widen(A.current), RectF(72, 280, 800, 22), 13, DIM);
    progress_bar(g, 72, 320, 816);
    button(g, RectF(40, 580, 130, 40), L"Stop", ID_CANCEL);
}
static void draw(Graphics& g, float scale) {
    g.ScaleTransform(scale, scale);
    g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    hits.clear();
    SolidBrush bg(BG); g.FillRectangle(&bg, 0, 0, W, H);
    header(g);
    switch (A.page) {
    case P_DISC: page_disc(g); break; case P_ELF: page_elf(g); break; case P_PC: page_pc(g); break; case P_HOME: page_home(g); break;
    case P_SETTINGS: page_settings(g); break; case P_VERIFY: page_verify(g); break; case P_BUSY: page_busy(g); break;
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
static void act(int id) {
    if (A.busy && id != ID_CANCEL) return;
    if (id >= ID_RIGHT) cycle(id - ID_RIGHT, 1);
    else if (id >= ID_LEFT) cycle(id - ID_LEFT, -1);
    else if (id >= ID_PRESET) { for (int k = 0; k < NPRESET_KEYS; k++) A.edit.set(OPTS[k].key, PRESET[id - ID_PRESET][k]); }
    else switch (id) {
    case ID_ISO: { wstring p = pick(false, L"Choose your disc image", L"Disc images", L"*.iso"); if (!p.empty()) set_disc(p); } break;
    case ID_FOLDER: { wstring p = pick(true, L"Choose the extracted disc folder", L"", L""); if (!p.empty()) set_disc(p); } break;
    case ID_ELF: { wstring p = pick(false, L"Choose EMAIN.elf", L"Decrypted program", L"*.elf"); if (!p.empty()) set_elf(p); } break;
    case ID_NEXT: say(INFO, L""); if (A.page == P_DISC && disc_ok()) { A.page = P_ELF; if (!A.elf.empty()) set_elf(A.elf); } else if (A.page == P_ELF && elf_ok()) { probe(); A.page = P_PC; } break;
    case ID_BACK: say(INFO, L""); A.page = A.page == P_PC ? P_ELF : P_DISC; break;
    case ID_FINISH: finish_setup(); break;
    case ID_PLAY: play(); break;
    case ID_SETTINGS: load_ini(); A.edit = A.ini; say(INFO, L""); A.page = P_SETTINGS; break;
    case ID_SAVE: if (A.edit.save(ini_path())) { A.ini = A.edit; A.page = P_HOME; say(OK, L"Settings saved. They apply the next time the game starts."); } else say(FAIL, L"Cannot write gt5p.ini."); break;
    case ID_VERIFY: { A.page = P_VERIFY; say(INFO, L""); { std::lock_guard<std::mutex> g(A.lock); A.verify.clear(); } Disc d = A.disc; wstring elf = A.elf;
        start_work([d, elf] { Findings f = verify_files(d, progress_fn()); if (!A.cancel) { Findings e = inspect_elf(elf, d); if (!e.empty()) f.push_back({e[0].level, "elf", L"EMAIN.elf", e[0].level == OK ? L"correct" : L"wrong or damaged"}); }
                              std::lock_guard<std::mutex> g(A.lock); A.verify = f; }); } break;
    case ID_CHANGE: begin_change(); say(INFO, L""); A.page = P_DISC; break;
    case ID_OPEN: ShellExecuteW(A.wnd, L"open", A.dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
    case ID_LOG: ShellExecuteW(A.wnd, L"open", L"notepad.exe", (L"\"" + A.dir + L"\\game.log\"").c_str(), nullptr, SW_SHOWNORMAL); break;
    case ID_CANCEL:
        if (A.busy) A.cancel = true;
        else { say(INFO, L""); if (A.changing) { A.disc = A.old_disc; A.elf = A.old_elf; A.elf_f = A.old_elf_f; A.changing = false; } A.page = P_HOME; }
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
    std::vector<int> ids; for (auto& h : hits) if (h.enabled) ids.push_back(h.id);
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
    case WM_LBUTTONUP: { int id = hit_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); if (id) act(id); return 0; }
    case WM_KEYDOWN:
        if (wp == VK_TAB) move_focus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
        else if (wp == VK_DOWN || wp == VK_RIGHT) move_focus(1);
        else if (wp == VK_UP || wp == VK_LEFT) move_focus(-1);
        else if ((wp == VK_RETURN || wp == VK_SPACE) && A.keys) { for (auto& h : hits) if (h.id == A.focus && h.enabled) { act(A.focus); break; } }
        else if (wp == VK_RETURN && A.page == P_HOME && disc_ok() && elf_ok() && !A.playing) act(ID_PLAY);
        else if (wp == VK_ESCAPE && (A.page == P_SETTINGS || A.page == P_VERIFY || A.page == P_BUSY)) act(ID_CANCEL);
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
    case WM_TIMER: if (A.busy) repaint(); return 0;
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
    box(g, RectF(1, 1, 62, 62), Color(255, 30, 34, 44), 14);
    for (int i = 0; i < 3; i++) { SolidBrush s(Color((BYTE)(255 - i * 80), 255, 122, 41)); float x = 10.f + i * 13; PointF v[] = {{x + 17, 14}, {x + 27, 14}, {x + 10, 50}, {x, 50}}; g.FillPolygon(&s, v, 4); }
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
    A.page = P_SETTINGS; A.edit = A.ini; say(INFO, L""); shot(out, L"7_settings", scale);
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
