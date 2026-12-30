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
#include <functional>
#include <cmath>
#include "worldmap.h"
#include "../../recomp/runtime/mypage_weather.h"

using namespace Gdiplus;

#include <map>
#include <cmath>
#include <mmsystem.h>
#include "motion.h"
#include "pad.h"
#include "music.h"
#include "sounds.h"
static const int W = 1600, H = 900;   // the game's picture; the window shows it at 0.8 (1280x720) on a 96 dpi screen
static const float UNIT = 0.8f;
static const UINT WM_WORK_DONE = WM_APP + 1, WM_GAME_EXIT = WM_APP + 2;

enum Page { P_DISC, P_ELF, P_PC, P_HOME, P_SETTINGS, P_VERIFY, P_BUSY, P_FILES };
enum Section { S_PICTURE, S_EFFECTS, S_CONTROLS };
enum Id { ID_NONE, ID_ISO, ID_FOLDER, ID_ELF, ID_NEXT, ID_BACK, ID_FINISH, ID_PLAY, ID_SETTINGS, ID_VERIFY, ID_CHANGE, ID_OPEN, ID_SAVE, ID_CANCEL, ID_LOG, ID_OK, ID_UNLOCK,
          ID_TILE = 50, ID_SECTION = 60, ID_PRESET = 100, ID_LEFT = 200, ID_RIGHT = 300, ID_ROW = 400 };

struct App {
    HWND wnd = nullptr; float scale = 1; Page page = P_DISC;
    wstring dir;                     // folder of gt5p.exe
    Ini ini, edit;
    Disc disc; bool have_disc = false;
    wstring elf, locked; Findings elf_f;   // locked = the EMAIN.SELF that was dropped, if any
    Pc pc; Findings pc_f;
    wstring message; Level message_level = INFO;
    int hover = ID_NONE, focus = ID_NONE; bool keys = false;
    bool changing = false;           // wizard opened from the main screen
    Disc old_disc; wstring old_elf; Findings old_elf_f;   // what to go back to if it is cancelled
    // background work
    std::thread worker; std::atomic<uint64_t> done{0}, total{0}; std::atomic<bool> cancel{false}; bool busy = false;
    std::mutex lock; string current; Findings verify; wstring work_error; bool work_ok = false, made_image = false; std::atomic<bool> building{false};
    bool playing = false;
    // looks
    int section = S_PICTURE;
    int shown = -1; double since = 0;   // page transition
    double launch = 0;               // Play was pressed: the start animation
    int down = ID_NONE; float px = -1, py = -1; double pressed = -9999; float mx = 0, my = 0;   // button held, last click, mouse place (-1..1)
    Page from = P_HOME;              // where Verify was started
    int pad = PAD_NONE;              // controller used last: its buttons are shown
    double splash = 0;               // the emblem alone on black when the launcher opens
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
    {"maxfps", L"Race frame rate", L"Above 60 needs a faster screen", {{"60", L"60"}, {"1", L"Match screen"}, {"100", L"100"}, {"120", L"120"}, {"200", L"200"}}, "1"},
    {"physics", L"Driving physics", L"Tyre heat, brake fade, human rivals", {{"0", L"Console"}, {"1", L"Realistic"}, {"2", L"No aids"}, {"3", L"No ABS"}}, "0"},
    {"launchermusic", L"Launcher music", L"The game's own jazz; M or Y switches it", ONOFF, "1"},
    {"launchersounds", L"Launcher sounds", L"The game's own menu sounds", ONOFF, "1"},
    {"fullscreen", L"Fullscreen", L"Alt+Enter switches in game", ONOFF, "0"},
    {"vsync", L"V-sync", L"No tearing", ONOFF, "1"},
    {"scale", L"Window size", L"When not fullscreen", {{"", L"Fit screen"}, {"1.0", L"720p"}, {"1.5", L"1080p"}, {"2", L"1440p"}}, ""},
    {"fps", L"Frame rate counter", L"Top right corner", ONOFF, "1"},
    {"speedguard", L"Auto lower", L"Eases settings if the card is slow", ONOFF, "1"},
    {"dxr", L"Hardware ray tracing", L"Reflections; needs an RTX-class card", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"High"}, {"3", L"Maximum"}}, "0"},
    {"texpack", L"Upscaled textures", L"Needs texpack.pak, see README", ONOFF, "1"},
    {"shadowres", L"Shadow detail", L"Sharpness of sun shadows", {{"1", L"PS3"}, {"2", L"2x"}, {"4", L"4x"}}, "4"},
    {"shadowsoft", L"Soft shadows", L"Blurrier further from the object", {{"0", L"Off"}, {"1.5", L"Normal"}, {"2", L"Strong"}}, "1.5"},
    {"cuberes", L"Reflection detail", L"Paint, glass and chrome", {{"1", L"PS3"}, {"2", L"2x"}, {"4", L"4x"}}, "4"},
    {"carpaint", L"Clear-coat paint", L"Glossy lacquer, metal flakes", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"ssao", L"Contact shade", L"Soft shade where things meet", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"smoke", L"Smoke and dust", L"Real clouds instead of flat pictures", ONOFF, "1"},
    {"grade", L"Colour and glow", L"Richer colours and a soft glow", {{"0", L"Original"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"flare", L"Lens flare", L"While you look at the sun", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"motionblur", L"Motion blur", L"Speed streaks, sharp gauges", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"sharpen", L"Sharpening", L"Crisper picture after DLSS", {{"0", L"Off"}, {"0.2", L"Normal"}, {"0.6", L"Strong"}}, "0.2"},
    {"dof", L"Background blur", L"In replays, like a TV camera", {{"0", L"Off"}, {"1", L"Normal"}, {"2", L"Strong"}}, "1"},
    {"dlss", L"NVIDIA DLSS", L"RTX cards; needs files, see README", {{"0", L"Off"}, {"1", L"DLAA (best)"}, {"2", L"Quality"}, {"3", L"Balanced"}, {"4", L"Performance"}}, "0"},
    {"reflex", L"NVIDIA Reflex", L"Quicker controls, costs speed", {{"0", L"Off"}, {"1", L"On"}, {"2", L"Boost"}}, "0"},
    {"padicons", L"Button symbols", L"On-screen confirm prompt", {{"auto", L"Automatic"}, {"ps", L"PlayStation"}, {"xbox", L"Xbox"}, {"switch", L"Switch"}, {"keyboard", L"Keyboard"}}, "auto"},
};
static const int NOPT = sizeof OPTS / sizeof *OPTS, NPRESET_KEYS = 16;
static const wchar_t* PRESET_NAME[] = {L"Low", L"Medium", L"High", L"Ultra"};
// which settings each section of the menu lists, top to bottom
static const std::vector<const char*> SECTION_KEYS[3] = {
    {"res", "ssx", "ssy", "fullscreen", "scale", "vsync", "upscale", "fxaa", "dlss", "sharpen", "maxfps", "speedguard", "texup"},
    {"rtgi", "ssao", "dxr", "shadowcmp", "shadowres", "shadowsoft", "cuberes", "carpaint", "texpack", "grade", "flare", "motionblur", "dof"},
    {"physics", "smoke", "padicons", "reflex", "fps", "launchermusic", "launchersounds"}};
static int opt_index(const char* key) { for (int i = 0; i < NOPT; i++) if (!strcmp(OPTS[i].key, key)) return i; return -1; }
// What a preset sets. Low is for a weak PC: the upscaled textures, colour grade and sharp scaling stay (they cost little), the costly effects go, and races run at 60.
static const char* PRESET_KEYS[NPRESET_KEYS] = {"res", "ssx", "ssy", "texup", "rtgi", "fxaa", "upscale", "shadowcmp", "shadowres", "shadowsoft", "cuberes", "ssao", "smoke", "motionblur", "carpaint", "maxfps"};
static const char* PRESET[4][NPRESET_KEYS] = {
    {"1", "1", "2", "0", "0", "1", "1", "1", "2", "0", "2", "0", "0", "0", "1", "60"},
    {"1", "2", "2", "1", "0", "1", "1", "1", "2", "1.5", "2", "1", "1", "1", "1", "60"},
    {"2", "2", "2", "1", "1", "1", "0", "1", "4", "1.5", "4", "1", "1", "1", "1", "1"},
    {"2", "2", "4", "1", "2", "1", "0", "1", "4", "1.5", "4", "1", "1", "1", "1", "1"}};

static string opt_value(const Ini& ini, const Opt& o) {
    string v = ini.get(o.key, o.def), l = v; for (auto& c : l) c = (char)tolower((unsigned char)c);
    if (l == "true" || l == "on" || l == "yes") return "1";
    if (l == "false" || l == "off" || l == "no") return "0";
    if (string(o.key) == "scale" && v == "1") return "";   // the game reads "scale=1" as a plain switch: fit the screen
    return v;
}
static int current_preset(const Ini& ini) {
    for (int p = 0; p < 4; p++) { int k = 0; while (k < NPRESET_KEYS && opt_value(ini, OPTS[opt_index(PRESET_KEYS[k])]) == PRESET[p][k]) k++; if (k == NPRESET_KEYS) return p; }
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
static void repaint() { g_dirty = true; if (A.wnd) InvalidateRect(A.wnd, nullptr, FALSE); }
static void begin_change() {   // leaving the main screen (or a page under it) for the wizard
    if (A.changing || A.page < P_HOME) return;
    A.changing = true; A.old_disc = A.disc; A.old_elf = A.elf; A.old_elf_f = A.elf_f;
}

static void set_elf(const wstring& p) { A.elf = full_path(p); A.elf_f = inspect_elf(A.elf, A.disc); }
static std::vector<wstring> elf_places() {
    std::vector<wstring> v; auto in = [&](const wstring& d) { if (!d.empty()) v.push_back(d + L"\\EMAIN.elf"); }; auto up = [](const wstring& p) { size_t k = p.find_last_of(L"\\/"); return k == wstring::npos ? wstring() : p.substr(0, k); };
    if (A.have_disc) { wstring b = A.disc.folder ? A.disc.path : up(A.disc.path); in(b); in(b + L"\\elf"); in(b + L"\\PS3_GAME\\USRDIR"); if (A.disc.folder) in(up(b)); }
    in(A.dir); in(A.dir + L"\\..\\elf"); in(up(A.locked));
    PWSTR dl = nullptr; if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &dl))) in(dl);
    CoTaskMemFree(dl); return v;
}
static void set_disc(const wstring& p) {
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    A.disc = inspect_disc(p); A.have_disc = true; say(INFO, L"");
    if (!A.elf.empty()) A.elf_f = inspect_elf(A.elf, A.disc);
    if (disc_ok() && !elf_ok()) {   // look where the file usually is
        wstring base = A.disc.folder ? A.disc.path : A.disc.path.substr(0, A.disc.path.find_last_of(L"\\/"));
        for (const wstring& c : elf_places()) if (file_exists(c)) { set_elf(c); if (elf_ok()) break; }
    }
    SetCursor(old);
}
static wstring find_rpcs3() {   // where people unpack it
    std::vector<wstring> v = {A.dir + L"\\rpcs3.exe", A.dir + L"\\rpcs3\\rpcs3.exe"};
    PWSTR dl = nullptr; if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &dl))) v.push_back(wstring(dl) + L"\\rpcs3\\rpcs3.exe");
    CoTaskMemFree(dl); for (const wstring& c : v) if (file_exists(c)) return c;
    return L"";
}
static bool elf_appeared() {   // the page that waits for EMAIN.elf: once a second, has a new or changed one turned up where it usually is?
    static ULONGLONG at = 0; static std::vector<std::pair<wstring, uint64_t>> seen; static wstring grown; static uint64_t grown_n = 0;
    if (GetTickCount64() - at < 1000) return false;
    at = GetTickCount64();
    for (const wstring& c : elf_places()) {
        WIN32_FILE_ATTRIBUTE_DATA f{}; if (!GetFileAttributesExW(c.c_str(), GetFileExInfoStandard, &f) || (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        uint64_t n = ((uint64_t)f.nFileSizeHigh << 32 | f.nFileSizeLow) ^ ((uint64_t)f.ftLastWriteTime.dwHighDateTime << 32 | f.ftLastWriteTime.dwLowDateTime);
        bool known = false; for (auto& x : seen) known |= x.first == c && x.second == n;
        if (known) continue;
        if (grown != c || grown_n != n) { grown = c; grown_n = n; return false; }   // may still be being written: the same twice in a row
        HANDLE h = CreateFileW(c.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); if (h == INVALID_HANDLE_VALUE) return false;
        CloseHandle(h); seen.push_back({c, n}); set_elf(c); return true;
    }
    return false;
}
// gt5p.exe is made on this PC from the player's own copy, by the tools in the folder "build" of the download
static string first_line(const wstring& p) { char b[64] = {}; DWORD n = 0; HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, 7, nullptr, OPEN_EXISTING, 0, nullptr); if (h == INVALID_HANDLE_VALUE) return ""; ReadFile(h, b, 63, &n, nullptr); CloseHandle(h); return b; }
static bool have_kit() { return file_exists(A.dir + L"\\build\\build.py") && file_exists(A.dir + L"\\build\\python\\python.exe") && file_exists(A.dir + L"\\build\\clang\\bin\\clang++.exe"); }
static bool needs_build() {   // no game yet, or one that an older download made; a gt5p.exe from elsewhere is left alone
    if (!have_kit()) return false;
    if (!file_exists(game_exe())) return true;
    string had = first_line(A.dir + L"\\build\\built.txt"); return !had.empty() && had != first_line(A.dir + L"\\build\\version.txt");
}
static bool build_game(const wstring& elf, Progress step, wstring& error) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE}; HANDLE rd = nullptr, wr = nullptr, nul = CreateFileW(L"NUL", GENERIC_READ, 3, &sa, OPEN_EXISTING, 0, nullptr);
    CreatePipe(&rd, &wr, &sa, 0); SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE job = CreateJobObjectW(nullptr, nullptr); JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{}; lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;   // Stop, or closing the launcher, ends the compilers too
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
    wstring py = A.dir + L"\\build\\python\\python.exe", cmd = L"\"" + py + L"\" -I -X utf8 build.py \"" + elf + L"\" ..", cwd = A.dir + L"\\build";
    STARTUPINFOW si{}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = nul; si.hStdOutput = si.hStdError = wr; PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(py.c_str(), &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr, cwd.c_str(), &si, &pi); DWORD why = GetLastError();
    CloseHandle(wr); CloseHandle(nul);
    if (!ok) { CloseHandle(rd); CloseHandle(job); error = L"The builder could not be started (Windows error " + std::to_wstring(why) + L"). Unzip the whole download again."; return false; }
    AssignProcessToJobObject(job, pi.hProcess); ResumeThread(pi.hThread); CloseHandle(pi.hThread);
    string buf, last, now = "Starting"; uint64_t at = 0; bool good = false, stopped = false;
    for (;;) {
        DWORD n = 0; char b[4096]; if (step && !step(at, 1000, now)) { stopped = true; break; }
        if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &n, nullptr)) break;
        if (!n) { Sleep(100); continue; }
        if (!ReadFile(rd, b, sizeof b, &n, nullptr) || !n) break;
        buf.append(b, n);
        for (size_t e; (e = buf.find('\n')) != string::npos; buf.erase(0, e + 1)) {
            string l = buf.substr(0, e); while (!l.empty() && l.back() == '\r') l.pop_back();
            if (l == "OK") good = true; else if (l.rfind("E ", 0) == 0) error = widen(l.substr(2)); else if (l.rfind("P ", 0) == 0) { at = strtoull(l.c_str() + 2, nullptr, 10); size_t sp = l.find(' ', 2); if (sp != string::npos) now = l.substr(sp + 1); } else if (!l.empty()) last = l;
        }
    }
    if (stopped) { TerminateJobObject(job, 1); error = L"Building was stopped. Press Build to go on where it was."; }
    WaitForSingleObject(pi.hProcess, 10000); CloseHandle(pi.hProcess); CloseHandle(rd); CloseHandle(job);
    if (!good && error.empty()) error = L"The game could not be built. " + widen(last);
    return good && file_exists(game_exe());
}
static void probe() {
    A.pc = probe_pc(A.dir); A.pc_f = check_pc(A.pc);
    if (needs_build() && file_exists(A.dir + L"\\gt5p_gpu.dll"))
        A.pc_f.push_back({OK, "program", L"The game is built on this PC, once", A.pc.threads < 8 ? L"This takes about 10 to 20 minutes." : L"This takes a few minutes."});
    else if (!file_exists(game_exe()) || !file_exists(A.dir + L"\\gt5p_gpu.dll"))
        A.pc_f.push_back({FAIL, "program", L"gt5p.exe is not next to the launcher", L"Unzip the whole download into one folder and start the launcher there."});
    else A.pc_f.push_back({OK, "program", L"Game program found", L""});
}

static bool save_paths(const wstring& iso, wstring& error) {
    string i, e;
    if (!game_path(iso, A.dir, i)) { error = L"The game cannot open this path. Move the disc image to a folder with a short, plain name: " + iso; return false; }
    if (!game_path(A.elf, A.dir, e)) { error = L"The game cannot open this path. Move EMAIN.elf to a folder with a short, plain name: " + A.elf; return false; }
    Ini n; if (!n.load(ini_path())) n.parse(default_ini());
    n.set("iso", i); n.set("elf", e);
    if (!file_exists(game_exe()) && n.get("preset_auto", "").empty() && A.pc.vram) {   // the first set-up: settings that suit this PC
        for (int k = 0; k < NPRESET_KEYS; k++) n.set(PRESET_KEYS[k], PRESET[suggested_preset(A.pc)][k]);
        n.set("preset_auto", "1");
    }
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
static void finish_setup() {   // make the disc image if the disc is a folder, then the game if it is not built yet
    wstring err; bool image = A.disc.folder, build = needs_build();
    if (!image && !save_paths(A.disc.path, err)) { say(FAIL, err); return; }
    if (!image && !build) { A.page = P_HOME; A.changing = false; say(OK, L"Setup finished"); return; }
    ULARGE_INTEGER fr{}; GetDiskFreeSpaceExW(A.dir.c_str(), &fr, nullptr, nullptr); uint64_t need = (image ? A.disc.total + (256ull << 20) : 0) + (build ? 1ull << 30 : 0);
    if (fr.QuadPart < need) { say(FAIL, L"Not enough room on this drive: " + human(need) + L" needed, " + human(fr.QuadPart) + L" free."); return; }
    if (image) CreateDirectoryW((A.dir + L"\\disc").c_str(), nullptr);
    A.page = P_BUSY; say(INFO, L""); A.made_image = false; A.building = !image;
    Disc d = A.disc; wstring elf = A.elf;
    start_work([=] {
        wstring e; bool ok = true, made = false;
        if (image) made = ok = build_image(d, image_path(), progress_fn(), e);
        if (ok && build) { A.building = true; ok = build_game(elf, progress_fn(), e); }
        std::lock_guard<std::mutex> g(A.lock); A.work_ok = ok; A.made_image = made; A.work_error = e; });
}
// after a disc or program was dropped or chosen: go to the first page that still needs something, or start building at once
static void advance() {
    if (!disc_ok()) { A.page = P_DISC; return; }
    if (!elf_ok()) { A.page = P_ELF; return; }
    probe(); A.page = P_PC; if (needs_build() && worst(A.pc_f) < FAIL) finish_setup();
}
static Sounds g_sounds; static bool sounds_on();
static void sound(Snd k) { if (sounds_on() && g_sounds.ready(A.dir + L"\\data\\menu.sgd")) g_sounds.play(k); }
static void work_done() {
    join(); A.busy = false;
    if (A.page == P_BUSY) {
        wstring err; bool ok = A.work_ok;
        if (A.made_image) { A.disc = inspect_disc(image_path()); if (!disc_ok()) { ok = false; A.work_error = L"The new disc image did not pass the checks."; } else if (!save_paths(image_path(), err)) { ok = false; A.work_error = err; } }
        if (ok) { probe(); A.page = P_HOME; A.changing = false; A.focus = ID_TILE; say(OK, A.building ? L"Your game is ready. Press Play" : L"Setup finished"); sound(SE_NEXT); }
        else { probe(); A.page = P_PC; A.focus = ID_FINISH; say(A.cancel ? WARN : FAIL, A.work_error); if (!A.cancel) sound(SE_DISABLE); }
    } else if (A.page == P_ELF) {
        if (A.work_ok) { set_elf(A.dir + L"\\EMAIN.elf"); say(elf_ok() ? OK : FAIL, elf_ok() ? L"Unlocked" : L"The unlocked file does not match your disc."); if (elf_ok() && !A.changing) advance(); }
        else if (!A.cancel) { say(FAIL, A.work_error); sound(SE_DISABLE); }
    } else if (A.page == P_VERIFY) {
        Level w = worst(A.verify);
        say(w, w >= FAIL ? L"Some files are damaged or missing. Dump the disc again." : w == WARN ? L"Finished with notes." : L"All files are correct."); sound(w >= FAIL ? SE_DISABLE : SE_NEXT);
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
    if (!disc_ok() || !elf_ok() || !file_exists(A.disc.path) || !file_exists(A.elf)) { say(FAIL, L"The game files have moved or changed. Choose them again under Game Files."); return; }
    probe();
    for (auto& f : A.pc_f) if (f.level == FAIL) { say(FAIL, f.title + L". " + f.detail); return; }
    if (needs_build()) { finish_setup(); return; }
    wstring err; HANDLE p = start_game(L"", err);
    if (!p) { say(FAIL, err); return; }
    A.playing = true; say(INFO, L"The game is running.");
    if (g_still) ShowWindow(A.wnd, SW_MINIMIZE); else A.launch = ms();   // the game loads while the animation runs
    std::thread([p] { WaitForSingleObject(p, INFINITE); DWORD c = 1; GetExitCodeProcess(p, &c); CloseHandle(p); PostMessageW(A.wnd, WM_GAME_EXIT, c, 0); }).detach();
}

// ---- drawing ------------------------------------------------------------------------------------------
// The game's own screens, drawn again with lines and shapes: its main page (My Page) for the main screen, its Options and list screens for the rest.
// All positions are those of the game in a 1600x900 picture. Nothing here is taken from the disc; the photo behind the main screen is saved by the user's own game (data\mypage.bmp).
static const Color INK(255, 232, 232, 234), DIM(255, 158, 158, 162), FAINT(255, 112, 112, 116), LINE(255, 176, 176, 180), GOOD(255, 120, 206, 130), WARNC(255, 236, 188, 80), BAD(255, 240, 70, 70), RED(255, 224, 22, 34);
#define THIN L"Segoe UI Light"
#define SEMI L"Segoe UI"
#define BOLD L"Segoe UI Semibold"
#define NAV L"Arial"

static void round_rect(GraphicsPath& p, const RectF& r, float rad) {
    float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90); p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90); p.CloseFigure();
}
static void fill(Graphics& g, const RectF& r, Color c) { SolidBrush b(c); g.FillRectangle(&b, r); }
static void grad(Graphics& g, const RectF& r, Color a, Color b, bool across = false) {
    LinearGradientBrush br(RectF(r.X - 1, r.Y - 1, r.Width + 2, r.Height + 2), a, b, across ? LinearGradientModeHorizontal : LinearGradientModeVertical); g.FillRectangle(&br, r);
}
static void shade(Graphics& g, const RectF& r, Color top, Color bottom, float rad) {
    GraphicsPath p; round_rect(p, r, rad); LinearGradientBrush b(RectF(r.X, r.Y - 1, r.Width, r.Height + 2), top, bottom, LinearGradientModeVertical); g.FillPath(&b, &p);
}
static void edge(Graphics& g, const RectF& r, Color c, float rad, float w = 1) { GraphicsPath p; round_rect(p, r, rad); Pen pen(c, w); g.DrawPath(&pen, &p); }
enum { LEFT = 0, CENTER = 1, RIGHT = 2, WRAP = 4, PATH = 8, MIDDLE = 16 };
static float text(Graphics& g, const wstring& s, const RectF& r, float size, Color c, int flags = 0, const wchar_t* face = SEMI, int style = FontStyleRegular) {
    FontFamily fam(face); Font f(fam.IsAvailable() ? &fam : FontFamily::GenericSansSerif(), size, style, UnitPixel);
    StringFormat sf(StringFormat::GenericTypographic()); SolidBrush b(c);
    sf.SetFormatFlags(flags & WRAP ? 0 : StringFormatFlagsNoWrap);
    sf.SetAlignment(flags & CENTER ? StringAlignmentCenter : flags & RIGHT ? StringAlignmentFar : StringAlignmentNear);
    if (flags & MIDDLE) sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetTrimming(flags & PATH ? StringTrimmingEllipsisPath : StringTrimmingEllipsisWord);
    g.DrawString(s.c_str(), -1, &f, r, &sf, &b);
    RectF out; g.MeasureString(s.c_str(), -1, &f, RectF(0, 0, r.Width, 2000), &sf, &out); return out.Height;
}
// one line around the height cy
static void line(Graphics& g, const wstring& s, float x, float cy, float w, float size, Color c, int flags = 0, const wchar_t* face = SEMI) { text(g, s, RectF(x, cy - size, w, size * 2), size, c, flags | MIDDLE, face); }
// letters stretched to an exact width: logo and map names
static void stretched(Graphics& g, const wchar_t* s, float x, float base, float w, float size, Color c, const wchar_t* face, int style) {
    FontFamily fam(face); GraphicsPath p; p.AddString(s, -1, fam.IsAvailable() ? &fam : FontFamily::GenericSansSerif(), style, size, PointF(0, 0), StringFormat::GenericTypographic());
    RectF b; p.GetBounds(&b); if (b.Width <= 0) return; Matrix m(w / b.Width, 0, 0, 1, x - b.X * w / b.Width, base - b.Y - b.Height); p.Transform(&m); SolidBrush br(c); g.FillPath(&br, &p);
}
// draws something upside down below the line y, fading out
static void mirror(Graphics& g, const std::function<void(Graphics&)>& f, const RectF& r, float y, float depth, float alpha) {
    Matrix t; g.GetTransform(&t); REAL e[6]; t.GetElements(e); float s = e[0]; Bitmap b((int)(r.Width * s) + 1, (int)(r.Height * s) + 1, PixelFormat32bppPARGB);
    { Graphics q(&b); q.ScaleTransform(s, s); q.TranslateTransform(-r.X, -r.Y); q.SetSmoothingMode(SmoothingModeAntiAlias); q.SetTextRenderingHint(TextRenderingHintAntiAlias); f(q); }
    b.RotateFlip(RotateNoneFlipY); int h = (int)(depth * s), w = (int)b.GetWidth(), px = (int)(e[4] + r.X * s), py = (int)(e[5] + y * s);
    GraphicsState st = g.Save(); g.ResetTransform();
    for (int i = 0; i < h && i < (int)b.GetHeight(); i += 2) {
        ColorMatrix m = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, alpha * (1 - (float)i / h), 0}, {0, 0, 0, 0, 1}}}; ImageAttributes a; a.SetColorMatrix(&m);
        g.DrawImage(&b, Rect(px, py + i, w, 2), 0, i, w, 2, UnitPixel, &a);
    }
    g.Restore(st);
}
static Color fade(Color c, float k) { return Color((BYTE)(c.GetA() * clamp1(k)), c.GetR(), c.GetG(), c.GetB()); }
static Color mixc(Color a, Color b, float k) { auto m = [k](int x, int y) { return (BYTE)(x + (y - x) * k); }; return Color(m(a.GetA(), b.GetA()), m(a.GetR(), b.GetR()), m(a.GetG(), b.GetG()), m(a.GetB(), b.GetB())); }
static void setup(Graphics& g, float s, float ox = 0, float oy = 0) { g.TranslateTransform(-ox, -oy); g.ScaleTransform(s, s); g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetPixelOffsetMode(PixelOffsetModeHighQuality); g.SetTextRenderingHint(TextRenderingHintAntiAlias); }
// draws something into a layer of its own
static void make(Layer& l, const RectF& r, float s, const std::function<void(Graphics&)>& f) {
    l.x = (int)floorf(r.X * s); l.y = (int)floorf(r.Y * s); l.size((int)ceilf(r.Width * s) + 1, (int)ceilf(r.Height * s) + 1);
    Bitmap b(l.w, l.h, l.w * 4, PixelFormat32bppPARGB, (BYTE*)l.p.data()); Graphics g(&b); setup(g, s, (float)l.x, (float)l.y); f(g); g.Flush(FlushIntentionSync);
}
static bool hot(int id) { return A.hover == id || (A.keys && A.focus == id); }
static std::map<int, float> g_heat;   // how far each button is lit
static float heat(int id, bool en = true) { return glide(g_heat[id], en && hot(id) ? 1.f : 0.f, 16); }
static void hit(const RectF& r, int id, bool enabled = true) { hits.push_back({r, id, enabled}); }
// the arrow of the game
static void pointer(Graphics& g, float x, float y, float s = 1) {
    PointF a[] = {{x, y}, {x + 23 * s, y + 25 * s}, {x + 11.5f * s, y + 24.5f * s}, {x + 5 * s, y + 35 * s}}, l[] = {{x, y}, {x + 11.5f * s, y + 24.5f * s}, {x + 5 * s, y + 35 * s}};
    SolidBrush b(Color(255, 236, 236, 238)), d(Color(255, 120, 120, 126)); Pen p(Color(255, 20, 20, 22), 2.2f * s); p.SetLineJoin(LineJoinRound); g.DrawPolygon(&p, a, 4); g.FillPolygon(&b, a, 4); g.FillPolygon(&d, l, 3);
}
// button of the game's message boxes: black pill, red ring when chosen
static void button(Graphics& g, const RectF& at, const wstring& label, int id, bool chosen = false, bool enabled = true, float size = 24) {
    bool h = enabled && hot(id); float k = heat(id, enabled), in = enabled && A.down == id && !g_still ? 2.f : 0; RectF r(at.X + in, at.Y + in, at.Width - in * 2, at.Height - in * 2); float rad = r.Height / 2 - 0.5f;
    shade(g, r, in ? Color(255, 30, 30, 33) : mixc(Color(255, 58, 58, 62), Color(255, 96, 34, 40), k), Color(255, 4, 4, 5), rad);
    shade(g, RectF(r.X + 5, r.Y + 2, r.Width - 10, r.Height * 0.44f), Color(enabled ? 62 : 20, 255, 255, 255), Color(6, 255, 255, 255), r.Height * 0.2f);
    edge(g, r, chosen ? Color(255, 220, 220, 224) : Color(enabled ? 255 : 90, 104, 104, 110), rad, chosen ? 2.4f : 2.f);
    if (k > 0.01f) { for (int i = 0; i < 3; i++) edge(g, r, Color((BYTE)(48 * k), 240, 24, 38), rad, 5 + i * 4 * k); edge(g, r, Color((BYTE)(255 * k), 226, 44, 58), rad, 2.6f); }
    line(g, label, r.X, r.Y + r.Height / 2 - 1, r.Width, size, enabled ? h || chosen ? Color(255, 255, 255, 255) : INK : FAINT, CENTER);
    hit(at, id, enabled); if (h && A.keys) pointer(g, r.X + r.Width * 0.62f, r.Y + r.Height * 0.62f);
}
static Color level_color(Level l) { return l == OK ? GOOD : l == INFO ? DIM : l == WARN ? WARNC : BAD; }
static void mark(Graphics& g, float x, float y, Level l) {   // 22 wide
    SolidBrush b(level_color(l)); g.FillEllipse(&b, x, y, 22.f, 22.f);
    Pen p(Color(255, 8, 8, 9), 3.f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
    if (l == OK) { PointF v[] = {{x + 5.8f, y + 11.4f}, {x + 9.6f, y + 15.1f}, {x + 16.2f, y + 7.4f}}; g.DrawLines(&p, v, 3); }
    else if (l == FAIL) { g.DrawLine(&p, x + 7.2f, y + 7.2f, x + 14.8f, y + 14.8f); g.DrawLine(&p, x + 14.8f, y + 7.2f, x + 7.2f, y + 14.8f); }
    else { g.DrawLine(&p, x + 11, y + 5.8f, x + 11, y + 12.1f); g.DrawLine(&p, x + 11, y + 16.2f, x + 11, y + 16.3f); }
}
static float finding_list(Graphics& g, const Findings& f, float x, float y, float w, float bottom) {
    for (auto& i : f) {
        if (y > bottom - 28) break;
        mark(g, x, y + 3, i.level);
        y += text(g, i.title, RectF(x + 36, y, w - 36, 60), 20, INK, WRAP, BOLD) + 1;
        if (!i.detail.empty()) y += text(g, i.detail, RectF(x + 36, y, w - 36, std::max(24.f, bottom - y)), 17, DIM, WRAP);
        y += 13;
    }
    return y;
}

// ---- icons of the bottom row: a light double outline with a dark core ---------------------------------------
static void icon_path(GraphicsPath& p, int n) {   // about 84 x 66, centre 0
    auto poly = [&](std::initializer_list<PointF> v) { p.StartFigure(); p.AddLines(v.begin(), (INT)v.size()); p.CloseFigure(); };
    auto box = [&](float x, float y, float w, float h, float r) { p.StartFigure(); round_rect(p, RectF(x, y, w, h), r); };
    auto ring = [&](float x, float y, float r) { p.StartFigure(); p.AddEllipse(x - r, y - r, r * 2, r * 2); };
    if (n == 0) {   // steering wheel
        ring(0, 0, 39); ring(0, 0, 8);
        p.StartFigure(); p.AddArc(-29.f, -29.f, 58.f, 58.f, 200, 140); p.AddBezier(27.2f, -9.9f, 16.f, -9.f, 12.f, -14.f, 0.f, -14.f); p.AddBezier(0.f, -14.f, -12.f, -14.f, -16.f, -9.f, -27.2f, -9.9f); p.CloseFigure();
        for (int s = -1; s <= 1; s += 2) { p.StartFigure(); p.AddBezier(28.7f * s, 3.f, 26.f * s, 14.f, 20.f * s, 23.f, 9.f * s, 28.f); p.AddBezier(9.f * s, 28.f, 8.f * s, 18.f, 14.f * s, 6.f, 28.7f * s, 3.f); p.CloseFigure(); }
    } else if (n == 1) {   // television
        box(-41, -32, 82, 54, 2); box(-34, -25, 68, 40, 1); poly({{-9, 24}, {9, 24}, {10, 29}, {24, 29}, {24, 34}, {-24, 34}, {-24, 29}, {-10, 29}});
    } else if (n == 2) {   // car in a stack of frames
        box(-42, -34, 68, 52, 2); box(-34, -26, 68, 52, 2); box(-26, -18, 68, 52, 2);
        poly({{-12, 6}, {-6, -7}, {22, -7}, {28, 6}, {32, 10}, {32, 26}, {24, 26}, {24, 21}, {-8, 21}, {-8, 26}, {-16, 26}, {-16, 10}}); ring(-7, 13, 3); ring(23, 13, 3);
    } else if (n == 3) {   // gamepad
        p.StartFigure(); p.AddBezier(-22.f, -22.f, -10.f, -26.f, 10.f, -26.f, 22.f, -22.f); p.AddBezier(22.f, -22.f, 36.f, -18.f, 42.f, 8.f, 42.f, 20.f); p.AddBezier(42.f, 20.f, 42.f, 32.f, 30.f, 32.f, 25.f, 22.f);
        p.AddBezier(25.f, 22.f, 22.f, 14.f, 16.f, 11.f, 10.f, 11.f); p.AddLine(10.f, 11.f, -10.f, 11.f); p.AddBezier(-10.f, 11.f, -16.f, 11.f, -22.f, 14.f, -25.f, 22.f); p.AddBezier(-25.f, 22.f, -30.f, 32.f, -42.f, 32.f, -42.f, 20.f); p.AddBezier(-42.f, 20.f, -42.f, 8.f, -36.f, -18.f, -22.f, -22.f); p.CloseFigure();
        poly({{-26, -14}, {-19, -14}, {-19, -8}, {-13, -8}, {-13, -1}, {-19, -1}, {-19, 5}, {-26, 5}, {-26, -1}, {-32, -1}, {-32, -8}, {-26, -8}}); ring(22, -11, 3.6f); ring(22, 2, 3.6f); ring(15.5f, -4.5f, 3.6f); ring(28.5f, -4.5f, 3.6f);
    } else if (n == 4) {   // list
        box(-42, -32, 84, 64, 3); box(-34, -24, 68, 48, 2);
        for (int i = -1; i <= 1; i++) { ring(-22, i * 13.f, 3.8f); box(-13, i * 13.f - 3.4f, 38, 6.8f, 3); }
    } else if (n == 5) {   // shield with a tick
        for (int k = 0; k < 2; k++) { float s = k ? 0.8f : 1; p.StartFigure(); p.AddBezier(0.f, -39 * s, 14 * s, -36 * s, 30 * s, -33 * s, 43 * s, -31 * s); p.AddBezier(43 * s, -31 * s, 41 * s, 2 * s, 26 * s, 28 * s, 0.f, 39 * s); p.AddBezier(0.f, 39 * s, -26 * s, 28 * s, -41 * s, 2 * s, -43 * s, -31 * s); p.AddBezier(-43 * s, -31 * s, -30 * s, -33 * s, -14 * s, -36 * s, 0.f, -39 * s); p.CloseFigure(); }
        poly({{-18, -4}, {-11, -11}, {-4, -3}, {12, -19}, {19, -12}, {-4, 12}});
    } else {   // toolbox
        box(-16, -34, 32, 16, 4); box(-40, -20, 80, 23, 3); poly({{-37, 3}, {37, 3}, {37, 32}, {-37, 32}}); box(-27, -3, 13, 13, 2); box(14, -3, 13, 13, 2);
    }
}
static void icon(Graphics& g, int n, float cx, float cy, float s, float on, float turn = 0) {
    GraphicsPath p; icon_path(p, n); Matrix m(s, 0, 0, s, cx, cy); m.Rotate(turn); p.Transform(&m); p.SetFillMode(FillModeAlternate);
    if (on > 0.02f) for (int i = 0; i < 6; i++) { Pen q(Color((BYTE)(16 * std::min(on, 1.f) + 0.5f), 255, 255, 255), (24.f - i * 3.4f) * s); q.SetLineJoin(LineJoinRound); g.DrawPath(&q, &p); }
    float k = clamp1(on); SolidBrush core(Color((BYTE)(110 + 40 * k), 0, 0, 0)); g.FillPath(&core, &p);
    Pen dark(Color(200, 0, 0, 0), 7.4f * s), light(mixc(Color(255, 178, 178, 182), Color(255, 250, 250, 252), k), 4.6f * s), in(mixc(Color(255, 62, 62, 65), Color(255, 96, 96, 100), k), 1.5f * s);
    for (Pen* q : {&dark, &light, &in}) { q->SetLineJoin(LineJoinRound); g.DrawPath(q, &p); }
}
static void car_icon(Graphics& g, float cx, float cy) {
    SolidBrush b(Color(255, 208, 208, 212)); GraphicsPath p; PointF v[] = {{cx - 9, cy - 9}, {cx + 9, cy - 9}, {cx + 12, cy - 1}, {cx + 14, cy + 1}, {cx + 14, cy + 10}, {cx + 9, cy + 10}, {cx + 9, cy + 7}, {cx - 9, cy + 7}, {cx - 9, cy + 10}, {cx - 14, cy + 10}, {cx - 14, cy + 1}, {cx - 12, cy - 1}};
    p.AddPolygon(v, 12); PointF w[] = {{cx - 7.4f, cy - 6.6f}, {cx + 7.4f, cy - 6.6f}, {cx + 9.4f, cy - 1}, {cx - 9.4f, cy - 1}}; p.AddPolygon(w, 4); p.AddEllipse(cx - 11.5f, cy + 1.6f, 4.4f, 3.4f); p.AddEllipse(cx + 7.1f, cy + 1.6f, 4.4f, 3.4f); g.FillPath(&b, &p);
}

// ---- header parts of the main page -------------------------------------------------------------------------
// The steel emblem the game shows when it starts, saved by the game from the player's disc (data\\logo.bmp). Without it the header has only the lettering.
static Bitmap *g_emblem, *g_emblem_lit;
static bool load_emblem() {
    static bool tried = false; if (g_emblem || tried) return g_emblem != nullptr; Bitmap* f = Bitmap::FromFile((A.dir + L"\\data\\logo.bmp").c_str(), FALSE); int w = 0, h = 0;
    if (f && f->GetLastStatus() == Ok) { w = f->GetWidth(); h = f->GetHeight(); } if (w < 40 || h < 20 || w > 2000 || h > 2000) { delete f; tried = true; return false; }
    Bitmap* o[2]; for (int k = 0; k < 2; k++) { o[k] = new Bitmap(w, h, PixelFormat32bppARGB); for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { Color c; f->GetPixel(x, y, &c); int m = std::max({c.GetR(), c.GetG(), c.GetB()}), a = std::min(255, m * 5); auto up = [&](int v) { v = a ? std::min(255, v * 255 / a) : 0; return (BYTE)(k ? std::min(255, v * 3 / 2 + 60) : v); }; o[k]->SetPixel(x, y, Color((BYTE)a, up(c.GetR()), up(c.GetG()), up(c.GetB()))); } }
    delete f; g_emblem = o[0]; g_emblem_lit = o[1]; return true;
}
static void emblem(Graphics& g, const RectF& r, float shine = -1, float a = 1) {   // shine 0..1: a light glides over it
    if (!load_emblem() || a <= 0) return; ColorMatrix m = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, a, 0}, {0, 0, 0, 0, 1}}}; float w = (float)g_emblem->GetWidth(), h = (float)g_emblem->GetHeight();
    { ImageAttributes i; i.SetColorMatrix(&m); g.DrawImage(g_emblem, r, 0, 0, w, h, UnitPixel, &i); } if (shine <= 0 || shine >= 1) return;
    for (int k = 0; k < 5; k++) { float x = r.X - r.Height * 0.5f + shine * (r.Width + r.Height), b = r.Width * (0.17f - 0.032f * k), s = r.Height * 0.5f; PointF v[] = {{x - b + s, r.Y}, {x + b + s, r.Y}, {x + b - s, r.GetBottom()}, {x - b - s, r.GetBottom()}}; GraphicsPath p; p.AddPolygon(v, 4); GraphicsState st = g.Save(); g.SetClip(&p, CombineModeIntersect); m.m[3][3] = 0.26f * a; ImageAttributes i; i.SetColorMatrix(&m); g.DrawImage(g_emblem_lit, r, 0, 0, w, h, UnitPixel, &i); g.Restore(st); }
}
static RectF emblem_place() { float w = 124, h = load_emblem() ? w * g_emblem->GetHeight() / g_emblem->GetWidth() : 0; return RectF(84, 108 - h / 2, w, h); }
static float beside() { return load_emblem() ? 128.f : 0.f; }   // the lettering makes room for it
static void logo(Graphics& g, int a = 255) {
    stretched(g, L"GRAN TURISMO 5", 95, 74, 230, 24, Color((BYTE)a, 150, 150, 153), NAV, FontStyleBold); stretched(g, L"Prologue", 334, 78.5f, 104, 25, Color((BYTE)a, 118, 118, 121), THIN, FontStyleRegular);
}
static void big_title(Graphics& g, const wchar_t* s, bool sub) {
    auto f = [=](Graphics& q) {
        FontFamily fam(SEMI); GraphicsPath p; p.AddString(s, -1, fam.IsAvailable() ? &fam : FontFamily::GenericSansSerif(), FontStyleRegular, 68, PointF(127, 76), StringFormat::GenericTypographic());
        LinearGradientBrush b(RectF(0, 90, 10, 72), Color(sub ? 255 : 215, 112, 114, 117), Color(sub ? 255 : 200, 52, 53, 55), LinearGradientModeVertical); q.FillPath(&b, &p); Pen e(Color(sub ? 150 : 190, 128, 128, 132), 1.2f); q.DrawPath(&e, &p); };
    f(g); mirror(g, f, RectF(110, 84, 900, 68), sub ? 164.f : 153.f, 34, 0.34f);
}
static void prompt(Graphics& g, const wchar_t* key, const wchar_t* what) {
    RectF r(1361, 33, 39, 39);
    if (A.pad != PAD_NONE) {   // the button of the controller in the player's hands
        shade(g, r, Color(255, 70, 70, 76), Color(255, 18, 18, 22), 19); edge(g, r, Color(255, 128, 128, 136), 19, 1.6f);
        if (A.pad == PAD_PLAYSTATION) { Pen p(Color(255, 150, 178, 232), 3.4f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); g.DrawLine(&p, 1373.f, 45.f, 1388.f, 60.f); g.DrawLine(&p, 1388.f, 45.f, 1373.f, 60.f); }
        else line(g, A.pad == PAD_XBOX ? L"A" : L"B", r.X, 52, r.Width, 25, A.pad == PAD_XBOX ? Color(255, 128, 214, 98) : Color(255, 240, 240, 244), CENTER, BOLD);
        line(g, what, 1416, 52, 170, 27, Color(255, 205, 205, 208)); return; }
    if (key[1]) { r.X -= 32; r.Width += 32; }
    shade(g, r, Color(255, 84, 84, 92), Color(255, 26, 26, 31), 6); edge(g, r, Color(255, 128, 128, 136), 6, 1.6f); line(g, key, r.X, 51.5f, r.Width, key[1] ? 19.f : 27.f, Color(255, 250, 250, 252), CENTER, BOLD); line(g, what, 1416, 52, 170, 27, Color(255, 205, 205, 208));
}
static void world(Graphics& g) {   // tilted map with the race towns
    GraphicsState st = g.Save(); g.SetClip(RectF(430, 0, 1170, 233)); GraphicsPath p; std::vector<PointF> v;
    for (size_t i = 0; i < sizeof WORLD / sizeof *WORLD; i++) { if (WORLD[i] == -1) { if (v.size() > 2) { p.StartFigure(); p.AddPolygon(v.data(), (INT)v.size()); } v.clear(); } else { v.push_back({(REAL)WORLD[i], (REAL)WORLD[i + 1]}); i++; } }
    p.SetFillMode(FillModeWinding); Matrix dn(1, 0, 0, 1, 0, 2.4f); GraphicsPath* q = p.Clone(); q->Transform(&dn); SolidBrush low(Color(70, 0, 0, 0)), b(Color(56, 205, 208, 214)); g.FillPath(&low, q); delete q; g.FillPath(&b, &p); Pen e(Color(58, 220, 222, 228), 1); g.DrawPath(&e, &p);
    static const float DOT[][2] = {{607, 181}, {766, 158}, {1002, 87}, {994, 88}, {988, 87}, {1010, 86}, {1017, 88}, {1026, 87}, {983, 101}, {994, 100}, {1277, 43}, {1267, 52}}; SolidBrush r(Color(255, 240, 10, 10)), glow(Color(60, 255, 0, 0));
    for (auto& d : DOT) { float s = &d == &DOT[2] || &d == &DOT[10] ? 3.2f : 2.1f; g.FillEllipse(&glow, d[0] - s * 1.8f, d[1] - s * 1.8f, s * 3.6f, s * 3.6f); g.FillEllipse(&r, d[0] - s, d[1] - s, s * 2, s * 2); }
    Color c(118, 200, 200, 204); stretched(g, L"LOS ANGELES", 560, 173, 113, 13, c, NAV, 0); stretched(g, L"NEW YORK", 778, 143, 86, 13, c, NAV, 0); stretched(g, L"LONDON", 936, 79, 68, 13, c, NAV, 0); stretched(g, L"TOKYO", 1291, 49, 53, 13, c, NAV, 0);
    g.Restore(st);
}
// rings around the race towns and a light flying from one to the next
static void world_alive(Graphics& g, double t) {
    static const PointF C[] = {{607, 181}, {766, 158}, {1002, 87}, {1277, 43}};
    for (int i = 0; i < 4; i++) { float p = (float)fmod(t / 2600 + i * 0.27, 1.0), r = 3 + 17 * ease_out(p); Pen q(Color((BYTE)(190 * (1 - p) * (1 - p)), 255, 40, 40), 1.6f); g.DrawEllipse(&q, C[i].X - r, C[i].Y - r * 0.72f, r * 2, r * 1.44f); }
    double leg = fmod(t / 2100, 6.0); int n = (int)leg; bool back = n >= 3; int a = back ? 6 - n : n, b = back ? a - 1 : a + 1; float f = (float)(leg - n) * 1.35f;
    for (int i = 0; i < 16; i++) {
        float q = f - i * 0.017f; if (q < 0 || q > 1) continue; q = q * q * (3 - 2 * q); float x = C[a].X + (C[b].X - C[a].X) * q, y = C[a].Y + (C[b].Y - C[a].Y) * q - 34 * sinf(q * 3.1416f), r = 2.9f * (1 - i / 17.f) + 0.4f;
        SolidBrush s(Color((BYTE)(230 * (1 - i / 16.f)), 255, (BYTE)(210 - i * 10), (BYTE)(190 - i * 11))); g.FillEllipse(&s, x - r, y - r, r * 2, r * 2);
    }
}
static const float DIAL_X = 1158, DIAL_Y = 120;
static void clock_face(Graphics& g) {
    RectF r(DIAL_X - 90, DIAL_Y - 90, 180, 180); { GraphicsPath e; e.AddEllipse(r); LinearGradientBrush b(r, Color(190, 0, 0, 0), Color(24, 0, 0, 0), LinearGradientModeVertical); g.FillPath(&b, &e); }
    { LinearGradientBrush b(RectF(r.X - 2, r.Y - 2, 184, 110), Color(200, 170, 170, 174), Color(0, 170, 170, 174), LinearGradientModeVertical); b.SetWrapMode(WrapModeTileFlipXY); Pen p(&b, 2); g.DrawArc(&p, r, 190, 160); }
    for (int i = 0; i < 60; i++) { double a = i * 3.14159265 / 30; float s = (float)sin(a), c = -(float)cos(a), l = i % 5 ? 82.f : 77.f; Pen p(Color(i % 5 ? 120 : 190, 190, 190, 194), i % 5 ? 1.2f : 2.f); g.DrawLine(&p, DIAL_X + s * l, DIAL_Y + c * l, DIAL_X + s * 87, DIAL_Y + c * 87); }
    for (int i = 1; i <= 12; i++) { double a = i * 3.14159265 / 6; float x = DIAL_X + (float)sin(a) * 61, y = DIAL_Y - (float)cos(a) * 61; wchar_t t[4]; swprintf(t, 4, L"%d", i); float w = i < 10 ? i == 1 ? 5.f : 11.f : i == 11 ? 12.f : 20.f; stretched(g, t, x - w / 2, y + 6, w, 16.5f, Color(205, 170, 170, 174), NAV, 0); }
}
static void hand(Graphics& g, double turn, float len, float tail, float wide, Color c) {
    float s = (float)sin(turn * 6.2831853), k = -(float)cos(turn * 6.2831853); PointF v[] = {{DIAL_X + s * len, DIAL_Y + k * len}, {DIAL_X - k * wide - s * tail, DIAL_Y + s * wide - k * tail}, {DIAL_X + k * wide - s * tail, DIAL_Y - s * wide - k * tail}};
    PointF d[3]; for (int i = 0; i < 3; i++) d[i] = {v[i].X + 2, v[i].Y + 3}; SolidBrush sh(Color(110, 0, 0, 0)), b(c); g.FillPolygon(&sh, d, 3); g.FillPolygon(&b, v, 3);
}
static void clock_hands(Graphics& g, const SYSTEMTIME& t, float in) {   // in: 0..1, the hands run up from twelve when the page opens
    float f = t.wMilliseconds / 1000.f; double sec = g_still ? t.wSecond : t.wSecond - 1 + (f < 0.22f ? ease_back(f / 0.22f) : 1.f);   // a tick that swings a little too far
    double m = t.wMinute + t.wSecond / 60.0; hand(g, (t.wHour % 12 + m / 60) / 12 * in, 48, 10, 3.2f, Color(255, 214, 214, 218)); hand(g, m / 60 * in, 77, 12, 2.8f, Color(255, 214, 214, 218)); hand(g, sec / 60.0 + (in - 1) * 1.5, 82, 22, 2.6f, Color(255, 226, 8, 8));
}
static void cloud(Graphics& g, float x, float y, float s, Color c) {
    GraphicsPath p; p.SetFillMode(FillModeWinding); p.AddEllipse(x - 17 * s, y - 3 * s, 17 * s, 14 * s); p.AddEllipse(x - 10 * s, y - 12 * s, 20 * s, 20 * s); p.AddEllipse(x + 1 * s, y - 6 * s, 17 * s, 17 * s); p.AddRectangle(RectF(x - 9 * s, y + 2 * s, 19 * s, 9 * s));
    LinearGradientBrush b(RectF(x - 20 * s, y - 14 * s, 40 * s, 28 * s), c, Color(255, (BYTE)(c.GetR() * 0.68), (BYTE)(c.GetG() * 0.69), (BYTE)(c.GetB() * 0.72)), LinearGradientModeVertical); g.FillPath(&b, &p);
}
static void sky(Graphics& g, int n, float x, float y, float t) {   // t: seconds, moves sun, clouds, rain and snow
    bool sun = n == 1 || n == 2 || n == 4 || n == 5, moon = n >= 18 && n <= 20, wet = (n >= 6 && n <= 11) || n == 21;
    if (sun || moon) { float ox = n == 1 || n == 2 || n == 18 ? 0 : 7, oy = ox ? -7 : 0; GraphicsPath e; e.AddEllipse(x + ox - 17, y + oy - 17, 34.f, 34.f); PathGradientBrush b(&e); Color out = moon ? Color(255, 132, 132, 126) : n == 2 ? Color(255, 240, 90, 20) : Color(255, 250, 150, 20); int k = 1;
        b.SetCenterPoint(PointF(x + ox - 5, y + oy - 6)); b.SetCenterColor(moon ? Color(255, 226, 226, 216) : Color(255, 255, 236, 120)); b.SetSurroundColors(&out, &k);
        if (sun) for (int i = 0; i < 12; i++) { double a = i * 0.5236 + t * 0.35; Pen p(Color(210, 255, 190, 60), 2.6f); g.DrawLine(&p, x + ox + (float)cos(a) * 19, y + oy + (float)sin(a) * 19, x + ox + (float)cos(a) * (24 + 1.6f * sinf(t * 3 + i * 3.1416f)), y + oy + (float)sin(a) * (24 + 1.6f * sinf(t * 3 + i * 3.1416f))); } g.FillPath(&b, &e); }
    float cx = x; x += 2.4f * sinf(t * 0.9f); if (n == 5 || n == 20) cloud(g, x + 1, y + 5, 1.15f, Color(255, 232, 232, 236)); else if (n == 4 || n == 19) cloud(g, x - 7, y + 8, 0.8f, Color(255, 240, 240, 244)); else if (wet || n == 12 || n == 14) cloud(g, x, y - 5, 1.2f, n >= 7 && n != 12 ? Color(255, 176, 178, 186) : Color(255, 220, 221, 226));
    x = cx; if (wet) { int k = n == 6 ? 2 : n == 8 || n == 9 ? 5 : 3; for (int i = 0; i < k; i++) { float a = x - 14 + 28.f * (i + 0.5f) / k; Pen p(Color(255, 90, 160, 240), 2.4f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); float d = t > 0 ? fmodf(t * 1.9f + i * 0.37f, 1.f) : 0.4f; p.SetColor(Color((BYTE)(255 * std::min(1.f, 3.4f * (1 - d))), 90, 160, 240)); g.DrawLine(&p, a + 2 - d * 3, y + 8 + d * 11, a - 2 - d * 3, y + 16 + d * 11); } }
    if (n == 11 || n == 12 || n == 14) for (int i = 0; i < 3; i++) { float d = fmodf(t * 0.45f + i * 0.31f, 1.f), a = x - 10 + i * 10.f + (t > 0 ? 3 * sinf(t * 2 + i) : 0), b = t > 0 ? y + 9 + d * 18 : y + 16 + (i & 1) * 5; Pen p(Color(t > 0 ? (BYTE)(255 * std::min(1.f, 3 * (1 - d))) : 255, 245, 250, 255), 1.6f); for (int k = 0; k < 3; k++) { double q = k * 1.0472 + t; g.DrawLine(&p, a - (float)cos(q) * 4, b - (float)sin(q) * 4, a + (float)cos(q) * 4, b + (float)sin(q) * 4); } }
    if (n == 9 || n == 10) { PointF v[] = {{x + 3, y - 2}, {x - 7, y + 12}, {x - 1, y + 12}, {x - 5, y + 24}, {x + 8, y + 8}, {x + 1, y + 8}, {x + 8, y - 2}}; float f = t > 0 ? fmodf(t, 2.6f) : 0; SolidBrush b(f < 0.09f || (f > 0.17f && f < 0.4f) ? Color(255, 255, 236, 150) : Color(t > 0 ? 170 : 255, 255, 214, 60)); g.FillPolygon(&b, v, 7); }
}
static void now_utc(SYSTEMTIME& t, bool local) {   // the real time (moved on by the made-up clock while filming)
    FILETIME f; GetSystemTimeAsFileTime(&f); if (g_fake >= 0) { static uint64_t z = ((uint64_t)f.dwHighDateTime << 32) + f.dwLowDateTime; uint64_t v = z + (uint64_t)(g_fake * 10000); f.dwHighDateTime = (DWORD)(v >> 32); f.dwLowDateTime = (DWORD)v; }
    if (local) { SYSTEMTIME u; FileTimeToSystemTime(&f, &u); SystemTimeToTzSpecificLocalTime(nullptr, &u, &t); } else { FileTimeToSystemTime(&f, &t); }
}
static void weather(Graphics& g) {   // the same usual weather as in the game, one town after the other; not live
    SYSTEMTIME u; now_utc(u, false); int id = 1 + (int)((u.wHour * 3600 + u.wMinute * 60 + u.wSecond) / 10 % 21); MpWeather w = mp_forecast(id, u.wYear, u.wMonth, u.wDay, u.wHour);
    line(g, widen(w.name), 1311, 102, 200, 20, INK, 0, BOLD); grad(g, RectF(1311, 121, 153, 1.4f), Color(220, 190, 190, 194), Color(60, 190, 190, 194), true);
    sky(g, w.sky, 1347, 161, g_still ? 0.f : (float)fmod(ms() / 1000, 3600) + 0.01f); line(g, std::to_wstring(w.temp), 1380, 152, 74, 30, INK, RIGHT, BOLD); line(g, L"\u00B0C", 1380, 189, 74, 18, INK, RIGHT, BOLD);
}
static void calendar(Graphics& g, const SYSTEMTIME& t) {
    static const wchar_t* MONTH[] = {L"January", L"February", L"March", L"April", L"May", L"June", L"July", L"August", L"September", L"October", L"November", L"December"}; static const int DAYS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int y = t.wYear, m = t.wMonth, leap = (y % 4 == 0 && y % 100) || y % 400 == 0, n = DAYS[m - 1] + (m == 2 ? leap : 0), before = m == 1 ? 31 : DAYS[m - 2] + (m == 3 ? leap : 0), first = ((t.wDayOfWeek - (t.wDay - 1)) % 7 + 7) % 7;
    line(g, std::to_wstring(m), 127, 291, 376, 56, Color(255, 176, 176, 180), CENTER, BOLD); line(g, wstring(MONTH[m - 1]) + L" " + std::to_wstring(y), 127, 328, 376, 18, DIM, CENTER);
    for (int i = 0; i < 7; i++) line(g, wstring(1, L"SMTWTFS"[i]), 127 + i * 54.2f, 372, 52, 16, i ? DIM : RED, CENTER, BOLD);
    int rows = (first + n + 6) / 7;
    for (int i = 0; i < rows * 7; i++) {
        int d = i - first + 1; bool in = d >= 1 && d <= n; RectF r(127 + i % 7 * 54.2f, 392 + i / 7 * 41.7f, 51.5f, 38.5f); fill(g, r, Color(110, 0, 0, 0)); fill(g, r, Color(15, 255, 255, 255));
        line(g, std::to_wstring(in ? d : d < 1 ? before + d : d - n), r.X, r.Y + 18.6f, r.Width, 20.5f, in ? Color(255, 244, 244, 246) : Color(255, 84, 84, 87), CENTER, BOLD); if (in && d == t.wDay) grad(g, RectF(r.X, r.Y + 36.6f, r.Width, 2), Color(255, 240, 240, 242), Color(150, 200, 200, 204), true);
    }
}

// ---- backgrounds ---------------------------------------------------------------------------------------------
static const wchar_t* TILE[7] = {L"Play", L"Picture", L"Effects", L"Controls", L"Game Files", L"Verify", L"Folder"};
static float tile_x(int i) { return 265.f + i * 178; }
static bool tile_on(int i) { return i == 0 ? !A.playing : i == 5 ? disc_ok() && !A.playing : true; }
static void tile(Graphics& g, int i, float k, float lift = 0, float turn = 0, float grow = 0) {   // k: 0 resting .. 1 chosen (a little more while it springs)
    float x = tile_x(i), s = 1 + 0.1f * k + grow, y = 722 - lift;
    auto f = [=](Graphics& q) { icon(q, i, x, y, s, k, turn); }; mirror(g, f, RectF(x - 66, 660, 132, 104), 764, 44, 0.2f + 0.1f * clamp1(k)); f(g);
    if (k > 0.02f) { GraphicsPath e; e.AddEllipse(x - 100, 764.f, 200.f, 72.f); PathGradientBrush b(&e); Color none(0, 255, 255, 255); int n = 1; b.SetCenterColor(Color((BYTE)(34 * clamp1(k)), 255, 255, 255)); b.SetSurroundColors(&none, &n); g.FillPath(&b, &e); }
    line(g, i == 0 && A.playing ? L"Running" : TILE[i], x - 89, 800, 178, 25, mixc(tile_on(i) ? Color(255, 154, 154, 157) : FAINT, Color(255, 240, 240, 242), clamp1(k)), CENTER, BOLD);
}
static Bitmap* photo(int w, int h) {   // the user's car, saved by the game (which must be able to replace the file: do not keep it open)
    Bitmap f((A.dir + L"\\data\\mypage.bmp").c_str()); if (f.GetLastStatus() != Ok || f.GetWidth() < 640) return nullptr;
    Bitmap* b = new Bitmap(w, h, PixelFormat32bppPARGB); Graphics g(b); g.SetInterpolationMode(InterpolationModeHighQualityBicubic); g.DrawImage(&f, 0, 0, w, h); return b;
}
// The layers of the main page. Each is drawn once for a window size and day, then only moved.
static const float ROOM = 1.07f;   // the photo is this much larger than the window, so that it can wander
static struct { Layer photo, shade, map, dial, title, days, foot, tile[7], key, car; } L;
static void hall(Graphics& g) {   // no picture yet: an empty hall with one lamp
    grad(g, RectF(0, 0, W, 520), Color(255, 10, 11, 13), Color(255, 46, 48, 52)); grad(g, RectF(0, 520, W, 380), Color(255, 62, 63, 66), Color(255, 12, 12, 13));
    GraphicsPath e; e.AddEllipse(420.f, 380.f, 1000.f, 330.f); PathGradientBrush b(&e); Color none(0, 220, 220, 226); int n = 1; b.SetCenterColor(Color(110, 220, 222, 230)); b.SetSurroundColors(&none, &n); g.FillPath(&b, &e);
    GraphicsPath c; PointF v[] = {{860, 0}, {980, 0}, {1330, 545}, {510, 545}}; c.AddPolygon(v, 4); LinearGradientBrush l(RectF(0, 0, 10, 546), Color(44, 230, 232, 240), Color(0, 230, 232, 240), LinearGradientModeVertical); g.FillPath(&l, &c);
}
static void home_layers(float s, bool new_photo) {
    if (new_photo || L.photo.w != (int)(W * s * ROOM)) {
        L.photo.size((int)(W * s * ROOM), (int)(H * s * ROOM)); Bitmap b(L.photo.w, L.photo.h, L.photo.w * 4, PixelFormat32bppPARGB, (BYTE*)L.photo.p.data()); Graphics g(&b);
        if (Bitmap* p = photo(L.photo.w, L.photo.h)) { g.DrawImage(p, 0, 0, L.photo.w, L.photo.h); delete p; } else { setup(g, s * ROOM); hall(g); }
    }
    make(L.shade, RectF(0, 0, W, H), s, [](Graphics& g) {
        fill(g, RectF(0, 0, W + 2, H + 2), Color(46, 0, 0, 0)); fill(g, RectF(0, 0, W + 2, 233), Color(158, 8, 9, 11)); fill(g, RectF(0, 233, 548, 669), Color(128, 4, 4, 5)); grad(g, RectF(1180, 0, 422, H + 2), Color(0, 0, 0, 0), Color(96, 0, 0, 0), true);
        grad(g, RectF(0, 600, W + 2, 240), Color(0, 0, 0, 0), Color(232, 0, 0, 0)); fill(g, RectF(0, 840, W + 2, 62), Color(232, 0, 0, 0)); });
    make(L.map, RectF(430, 0, 1170, 234), s, world); make(L.dial, RectF(DIAL_X - 96, DIAL_Y - 96, 192, 192), s, clock_face); make(L.title, RectF(80, 44, 860, 158), s, [](Graphics& g) { g.TranslateTransform(beside(), 0); logo(g); big_title(g, L"My Page", false); });
    SYSTEMTIME t; GetLocalTime(&t); make(L.days, RectF(127, 256, 380, 390), s, [&](Graphics& g) { calendar(g, t); });
    make(L.foot, RectF(0, 836, W, 26), s, [](Graphics& g) { line(g, L"Unofficial PC port. Gran Turismo is a trademark of Sony Interactive Entertainment Inc.", 0, 849, W, 13, Color(255, 96, 96, 99), CENTER, NAV); });
    make(L.key, RectF(1318, 24, 282, 58), s, [](Graphics& g) { prompt(g, L"\u21B5", L"Accept"); }); make(L.car, RectF(120, 184, 44, 34), s, [](Graphics& g) { car_icon(g, 141, 200); });
    for (int i = 0; i < 7; i++) make(L.tile[i], RectF(tile_x(i) - 89, 656, 178, 172), s, [i](Graphics& g) { tile(g, i, 0); });
}

// ---- pages -----------------------------------------------------------------------------------------------------
static wstring value_label(const Ini& ini, const Opt& o) { string v = opt_value(ini, o); for (auto& c : o.values) if (v == c.first) return c.second; return widen(v); }
static int home_tile() { return A.hover >= ID_TILE && A.hover < ID_TILE + 7 ? A.hover - ID_TILE : A.focus >= ID_TILE && A.focus < ID_TILE + 7 ? A.focus - ID_TILE : 0; }
static bool home_box() { return A.page == P_HOME && !A.message.empty() && A.message_level >= WARN; }
static void box(Graphics& g, const RectF& r) { grad(g, r, Color(248, 52, 52, 54), Color(248, 26, 26, 27)); fill(g, RectF(r.X, r.Y, r.Width, 2), Color(255, 74, 74, 77)); grad(g, RectF(r.X, r.Y + 2, r.Width, 16), Color(150, 0, 0, 0), Color(0, 0, 0, 0)); }
static Layer g_before; static float g_intro = 1;   // the first opening takes a little longer
static void page_home(Layer& f, Graphics& g, float s) {
    SYSTEMTIME t; now_utc(t, true); bool modal = home_box(); double now = ms(), t0 = A.since; auto in = [&](double delay, double len) { return part(t0, delay * g_intro, len * g_intro); };
    float gone = A.launch ? clamp1((now - A.launch) / 380) : 0, stay = 1 - gone; auto px = [s](float v) { return (int)lroundf(v * s); };
    // the photo: wanders slowly, follows the mouse a little, and a light glides over the car
    float sec = g_still ? 0.f : (float)(now / 1000), rush = A.launch ? clamp1((now - A.launch) / 900) : 0; static float mx = 0, my = 0; glide(mx, A.mx, 5); glide(my, A.my, 5);
    float room = W * s * (ROOM - 1) / 2, roomy = H * s * (ROOM - 1) / 2, open = in(0, 1500), z = 1 + 0.10f * (1 - ease_out(open)) + 0.9f * rush * rush * rush, sweep = g_still ? -9999.f : (float)(fmod(now, 6500) / 2400) * 2.f * W * s - 0.2f * W * s;
    view(f, L.photo, L.photo.w / 2.f + room * (0.55f * sinf(sec * 0.21f) + 0.4f * mx), L.photo.h / 2.f + roomy * (0.5f * sinf(sec * 0.16f + 1) + 0.4f * my), z, sweep, 95 * s, 0.55f, ease_out(in(0, 700)));
    blit(f, L.shade, 0, 0, 1 - 0.8f * gone); if (!g_still && g_before.w == f.w && now - t0 < 260) blit(f, g_before, 0, 0, 1 - (float)(now - t0) / 260);   // the page before fades out
    if (stay > 0) {
        float a = ease_out(in(120, 520)), up = 1 - a;
        blit(f, L.map, L.map.x + px(60 * up), L.map.y, a * stay); blit(f, L.title, L.title.x - px(90 * up) - px(120 * gone), L.title.y, a * stay); a = in(200, 420); blit(f, L.dial, L.dial.x, L.dial.y - px(70 * (1 - ease_back(a))) - px(90 * gone), a * stay);
        // the calendar falls into place day by day
        if (in(0, 1200) >= 1) blit(f, L.days, L.days.x - px(80 * gone), L.days.y, stay);
        else { int top = px(392) - L.days.y; a = ease_out(in(160, 400)); blit(f, L.days, L.days.x, L.days.y + px(14 * (1 - a)), a, 0, 0, 1 << 20, top);
            for (int r = 0; r < 6; r++) for (int c = 0; c < 7; c++) { int x0 = c ? px(127 + c * 54.2f - 1.3f) - L.days.x : 0, x1 = c == 6 ? L.days.w : px(127 + (c + 1) * 54.2f - 1.3f) - L.days.x, y0 = r ? px(392 + r * 41.7f - 1.6f) - L.days.y : top, y1 = std::min(L.days.h, px(392 + (r + 1) * 41.7f - 1.6f) - L.days.y);
                a = in(240 + (r + c) * 45, 300); blit(f, L.days, L.days.x + x0, L.days.y + y0 + px(26 * (1 - ease_back(a))), a, x0, y0, x1 - x0, y1 - y0); } }
        blit(f, L.foot, L.foot.x, L.foot.y, stay);
        if (!A.splash && load_emblem()) { RectF r = emblem_place(); r.X -= 120 * gone; emblem(g, r, g_still ? -1.f : (float)(fmod(now, 7000) / 1300), stay); }
    }
    // the seven icons: the chosen one springs up and moves
    static Spring lit[7], hand_x; static double chosen = 0; static int before = -1; int sel = home_tile(); if (sel != before) { before = sel; chosen = now; } float q = g_still ? 0.f : (float)((now - chosen) / 1000);
    for (int i = 0; i < 7 && stay > 0.01f; i++) {
        float e = in(260 + i * 55, 460), k = lit[i].to(i == sel && !gone ? 1.f : 0.f); if (e < 1 || gone || k < 0.01f) { blit(f, L.tile[i], L.tile[i].x, L.tile[i].y + px(70 * (1 - ease_back(e)) + 60 * gone), e * stay); if (e < 1 || gone) continue; }
        if (k < 0.01f) continue;
        float w = clamp1(q * 2) * clamp1(k); tile(g, i, k, i == 0 || i == 3 ? 4 * k : 4 * k + 3.5f * w * sinf(q * 2.6f), i == 0 ? 16 * w * sinf(q * 1.9f) : i == 3 ? 5 * w * sinf(q * 3.1f) : 0, i == 5 ? 0.03f * w * sinf(q * 4) : A.down == ID_TILE + i ? -0.07f : 0);
    }
    if (stay < 0.02f) { hits.clear(); }
    else {
        float a = in(350, 400) * stay; if (!g_still && a > 0.5f) world_alive(g, now); static Layer c; float ca = in(200, 420) * stay; make(c, RectF(DIAL_X - 96, DIAL_Y - 96, 192, 192), s, [&](Graphics& q) { clock_hands(q, t, ease_out(in(250, 1100))); }); blit(f, c, c.x, c.y - px(70 * (1 - ease_back(in(200, 420)))) - px(90 * gone), ca);
        // weather: one town slides out, the next one in
        static Layer w; make(w, RectF(1300, 84, 190, 124), s, weather); SYSTEMTIME u; now_utc(u, false); float ph = u.wSecond % 10 + u.wMilliseconds / 1000.f, wi = g_still ? 1.f : ease_out(clamp1(ph / 0.45f)), wo = g_still ? 0.f : clamp1((ph - 9.75f) / 0.25f); blit(f, w, w.x + px(34 * (1 - wi) - 24 * wo), w.y, a * wi * (1 - wo));
        blit(f, L.key, L.key.x + px(40 * (1 - a)), L.key.y, a); blit(f, L.car, L.car.x, L.car.y, a); wstring info; int pr = current_preset(A.ini); bool own = !A.message.empty() && !modal; float five = (t.wMinute * 60 + t.wSecond) % 5 + t.wMilliseconds / 1000.f;
        switch (own ? 9 : (t.wMinute * 60 + t.wSecond) / 5 % 4) {   // the game shows car, money and days here in turn
        case 9: info = A.message; break; case 0: info = L"BCES00104  Version " + (A.have_disc && !A.disc.version.empty() ? wstring(A.disc.version.begin(), A.disc.version.end()) : wstring(L"01.00 or 03.00")); break; case 1: info = wstring(L"Picture: ") + (pr < 0 ? L"Custom" : PRESET_NAME[pr]) + L", " + value_label(A.ini, OPTS[opt_index("res")]); break;
        case 2: info = A.pc.gpu; break; default: info = A.pad == PAD_NONE ? L"F1 in the game opens the live menu" : L"Controller ready"; }
        float ii = g_still || own ? 1.f : ease_out(clamp1(five / 0.4f)) * (1 - clamp1((five - 4.8f) / 0.2f)); line(g, info, 171 + 22 * (1 - ii), 199, 440, 24, fade(INK, ii * a));
        if (!modal && in(0, 900) >= 1 && (A.keys || !A.hover)) { if (g_still || hand_x.x < 10) hand_x.x = tile_x(sel); hand_x.to(tile_x(sel), 500, 34); pointer(g, hand_x.x + 4, 736 + (g_still ? 0 : 3 * sinf(sec * 4))); }
    }
    static double boxed = 0; if (!modal) boxed = 0; else if (!boxed) boxed = now;
    if (modal) {
        float p = g_still ? 1.f : clamp1((now - boxed) / 260), e = 0.86f + 0.14f * ease_back(p); hits.clear(); fill(g, RectF(0, 0, W, H), Color((BYTE)(150 * p), 0, 0, 0)); RectF r(402, 325, 796, 249); GraphicsState st = g.Save(); g.TranslateTransform(800, 450); g.ScaleTransform(e, e); g.TranslateTransform(-800, -450);
        box(g, r); line(g, A.message_level == FAIL ? L"Error" : L"Note", 402, 350, 796, 24, DIM, CENTER); text(g, A.message, RectF(450, 376, 700, 110), 23, INK, CENTER | WRAP | MIDDLE);
        fill(g, RectF(402, 492, 796, 1.4f), Color(255, 84, 84, 88)); bool log = A.message_level == FAIL && file_exists(A.dir + L"\\game.log"); if (log) button(g, RectF(592, 514, 196, 42), L"Open log", ID_LOG); button(g, RectF(log ? 812.f : 702.f, 514, 196, 42), L"OK", ID_OK, !log); g.Restore(st);
    } else if (stay > 0.02f) for (int i = 0; i < 7; i++) hit(RectF(tile_x(i) - 88, 664, 176, 160), ID_TILE + i, tile_on(i));
    if (A.launch) {   // off to the race: streaks of light, then black
        unsigned r = 7; auto rnd = [&r] { r = r * 1103515245 + 12345; return (r >> 16 & 0x7FFF) / 32768.f; }; float v = clamp1((now - A.launch - 160) / 620);
        for (int i = 0; i < 90 && v > 0; i++) { float an = rnd() * 6.2832f, at = 130 + rnd() * 700, sp = 0.6f + rnd(), len = (60 + rnd() * 330) * v * v, d = at + 900 * v * v * sp, c = cosf(an), si = sinf(an); Pen p(Color((BYTE)(150 * v * rnd()), 255, 246, 238), 1.2f + 2.6f * rnd() * v); g.DrawLine(&p, 900 + c * d, 440 + si * d * 0.8f, 900 + c * (d + len), 440 + si * (d + len) * 0.8f); }
        float b = clamp1((now - A.launch - 640) / 260); if (b > 0) fill(g, RectF(-2, -2, W + 4, H + 4), Color((BYTE)(255 * b), 0, 0, 0));
    }
}
// frame of every other page: title, two light lines, buttons under them
static void sub_page(Graphics& g, const wchar_t* title, const wchar_t* what = L"Accept") {
    { GraphicsState st = g.Save(); g.TranslateTransform(beside(), 0); logo(g, 210); big_title(g, title, true); g.Restore(st); } emblem(g, emblem_place()); fill(g, RectF(80, 161, 1440, 2), LINE); fill(g, RectF(80, 781, 1440, 2), LINE); prompt(g, L"\u21B5", what);
}
static void bar(Graphics& g, const wstring& s, float y = 228) {
    grad(g, RectF(114, y, 1372, 65), Color(255, 20, 20, 21), Color(255, 54, 54, 56)); fill(g, RectF(114, y, 1372, 1.6f), Color(255, 118, 118, 122)); fill(g, RectF(114, y + 64, 1372, 1.6f), Color(255, 92, 92, 96)); line(g, s, 114, y + 32, 1372, 29, INK, CENTER, BOLD);
    for (float x : {173.f, 1427.f}) { SolidBrush a(Color(255, 58, 58, 61)), b(Color(255, 16, 16, 17)); g.FillEllipse(&a, x - 15, y + 23, 30.f, 21.f); Pen p(Color(255, 16, 16, 17), 5); g.DrawLine(&p, x - 9, y + 38, x + 9, y + 29); }
}
static void dots(Graphics& g, float x, float y0, float y1) { SolidBrush b(Color(255, 70, 70, 73)); for (float y = y0; y < y1; y += 8) g.FillRectangle(&b, x, y, 2.f, 3.f); }
static void message_line(Graphics& g) { if (!A.message.empty()) text(g, A.message, RectF(330, 806, 940, 70), 20, level_color(A.message_level), CENTER | WRAP | MIDDLE); }
static void nav(Graphics& g, const wchar_t* left, int lid, const wchar_t* right = nullptr, int rid = 0, bool en = true) { if (left) button(g, RectF(114, 818, 196, 44), left, lid); if (right) button(g, RectF(1290, 818, 196, 44), right, rid, en, en); message_line(g); }
// a choice of the Options page: name, picture, explanation
static void choice(Graphics& g, float x, float w, const wchar_t* name, int pic, const wchar_t* about, int id, bool en = true, float y = 318) {
    bool h = en && hot(id); float k = heat(id, en), press = A.down == id && en && !g_still ? 0.06f : 0; if (k > 0.01f) { GraphicsPath e; e.AddEllipse(x + w / 2 - 150, y + 20, 300.f, 170.f); PathGradientBrush b(&e); Color none(0, 255, 255, 255); int n = 1; b.SetCenterColor(Color((BYTE)(44 * k), 255, 255, 255)); b.SetSurroundColors(&none, &n); g.FillPath(&b, &e); }
    line(g, name, x, y + 12, w, 24, h ? Color(255, 255, 255, 255) : en ? DIM : FAINT, CENTER, BOLD); auto f = [=](Graphics& q) { icon(q, pic, x + w / 2, y + 88 - 6 * k, 1.15f + 0.13f * k - press, k); }; mirror(g, f, RectF(x + w / 2 - 74, y + 24, 148, 112), y + 136, 26, 0.2f + 0.08f * k); f(g);
    text(g, about, RectF(x + 26, y + 174, w - 52, 130), 20, en ? DIM : FAINT, CENTER | WRAP); hit(RectF(x + 6, y, w - 12, 270), id, en); if (h && A.keys) pointer(g, x + w / 2 + 12, y + 104);
}
// a line of the game's tables: black, the chosen one light with dark letters
static void row_back(Graphics& g, const RectF& r, bool on) { if (on) grad(g, r, Color(255, 226, 226, 228), Color(255, 150, 150, 154)); else grad(g, r, Color(255, 9, 9, 9), Color(255, 20, 20, 21)); fill(g, RectF(r.X, r.Y + r.Height - 1, r.Width, 1), Color(255, 46, 46, 48)); }
static void table_head(Graphics& g, float x, float y, float w, const wchar_t* a, const wchar_t* b) { grad(g, RectF(x, y, w, 30), Color(255, 88, 88, 91), Color(255, 44, 44, 46)); line(g, a, x + 20, y + 14.5f, w / 2, 18, Color(255, 214, 214, 217), 0, BOLD); line(g, b, x + w / 2, y + 14.5f, w / 2 - 20, 18, Color(255, 214, 214, 217), RIGHT, BOLD); }
static void file_row(Graphics& g, float y, const wchar_t* name, const wstring& path, bool ok) { RectF r(114, y, 1372, 40); row_back(g, r, false); mark(g, 134, y + 9, ok ? OK : FAIL); line(g, name, 172, y + 19, 300, 20, INK, 0, BOLD); line(g, path.empty() ? L"Not chosen" : path, 480, y + 19, 986, 18, DIM, PATH | RIGHT); }
static wstring disc_facts(const Disc& d) { return d.title_id.empty() ? L"" : widen(d.title_id + "   version " + d.version + "   " + d.region + "   ") + human(d.total); }

static void page_disc(Graphics& g) {
    sub_page(g, L"Disc"); bar(g, A.changing ? L"Change Disc" : L"Set Up  1 / 3"); dots(g, 440, 318, 716); dots(g, 768, 318, 760);
    choice(g, 114, 326, L"ISO File", 4, L"An image of your own Gran Turismo 5 Prologue disc (BCES00104).", ID_ISO); choice(g, 442, 326, L"Disc Folder", 6, L"The folder your disc was extracted to.", ID_FOLDER);
    line(g, L"Or just drag it onto this window. Your files are only read.", 114, 738, 654, 18, FAINT, CENTER);
    if (!A.have_disc) text(g, L"Drag your disc image here. The launcher checks it, builds the game from it and then you can play. Nothing else has to be installed.", RectF(806, 322, 660, 120), 21, DIM, WRAP);
    else { const Disc& d = A.disc; line(g, d.title.empty() ? L"Not recognised" : widen(d.title), 806, 330, 670, 27, INK, 0, BOLD); line(g, disc_facts(d), 806, 364, 670, 18, DIM); line(g, d.path, 806, 390, 670, 17, FAINT, PATH); fill(g, RectF(806, 412, 670, 1.2f), Color(255, 70, 70, 73)); finding_list(g, d.findings, 806, 426, 670, 772); }
    nav(g, A.changing ? L"Cancel" : nullptr, ID_CANCEL, L"Next", ID_NEXT, disc_ok());
}
static void page_elf(Graphics& g) {
    sub_page(g, L"Program"); bar(g, A.changing ? L"Game Program" : L"Set Up  2 / 3"); dots(g, 440, 318, 760); dots(g, 900, 318, 760); choice(g, 114, 326, L"EMAIN.elf", 4, L"Choose the unlocked game program, or drop it on this window.", ID_ELF); float y = 322;
    y += text(g, L"The disc stores its program in a locked form. The port needs the unlocked copy, a file called EMAIN.elf.", RectF(472, y, 398, 130), 19, INK, WRAP) + 14;
    y += text(g, L"It is PS3_GAME/USRDIR/EMAIN.SELF of your own disc, unlocked. With RPCS3 (free, rpcs3.net) press Unlock with RPCS3 and choose rpcs3.exe: everything else happens by itself.", RectF(472, y, 398, 160), 19, DIM, WRAP) + 14;
    text(g, L"The launcher holds no console keys and downloads nothing: the unlocking is done by your own copy of RPCS3.", RectF(472, y, 398, 160), 19, DIM, WRAP);
    if (A.elf.empty()) line(g, L"No file chosen yet.", 932, 334, 540, 21, DIM); else { line(g, A.elf, 932, 332, 540, 17, FAINT, PATH); finding_list(g, A.elf_f, 932, 360, 544, 772); }
    button(g, RectF(134, 650, 290, 46), A.busy ? L"Unlocking..." : L"Unlock with RPCS3", ID_UNLOCK, false, !A.busy && !elf_ok(), 22);
    nav(g, L"Back", ID_BACK, L"Next", ID_NEXT, elf_ok());
}
static void page_pc(Graphics& g) {
    sub_page(g, L"This PC"); bar(g, A.changing ? L"Check This PC" : L"Set Up  3 / 3"); dots(g, 960, 318, 760); finding_list(g, A.pc_f, 134, 320, 800, 772); float y = 322;
    y += text(g, L"Only the two file locations are written to gt5p.ini. Your other settings and your saves stay as they are.", RectF(992, y, 484, 120), 20, INK, WRAP) + 16;
    if (disc_ok() && A.disc.folder) y += text(g, L"The game reads disc images, so one is made from your folder in disc\\disc.iso (" + human(A.disc.total) + L"). The folder is not changed.", RectF(992, y, 484, 140), 20, WARNC, WRAP) + 16;
    text(g, L"Suggested picture preset for this PC: " + wstring(PRESET_NAME[suggested_preset(A.pc)]) + L". You can change it under Picture.", RectF(992, y, 484, 100), 20, DIM, WRAP); nav(g, L"Back", ID_BACK, needs_build() ? L"Build" : L"Finish", ID_FINISH, disc_ok() && elf_ok());
}
static void page_files(Graphics& g) {
    sub_page(g, L"Game Files"); const Disc& d = A.disc; bar(g, !A.have_disc ? L"No Disc Chosen" : d.title.empty() ? L"Not Recognised" : widen(d.title)); line(g, A.have_disc ? disc_facts(d) : L"", 114, 196, 1372, 20, DIM, CENTER);
    for (float x : {227.f, 606.f, 990.f, 1373.f}) dots(g, x, 318, 590);
    choice(g, 229, 377, L"Verify Files", 5, L"Compare every file on the disc with its checksum.", ID_VERIFY, A.have_disc && !A.playing); choice(g, 608, 382, L"Change Disc", 4, L"Run the setup again with another disc or program.", ID_CHANGE, !A.playing); choice(g, 992, 381, L"Open Folder", 6, L"The game, gt5p.ini and your saves (data).", ID_OPEN);
    table_head(g, 114, 610, 1372, L"File", L"Location"); file_row(g, 640, L"Disc image", d.path, disc_ok()); file_row(g, 680, L"Game program", A.elf, elf_ok()); line(g, L"You can also drop a disc image, a disc folder or EMAIN.elf on this window.", 114, 750, 1372, 18, FAINT, CENTER); nav(g, L"Back", ID_CANCEL);
}
static void chevron(Graphics& g, float x, float y, float dx, float dy, Color c, float w = 3) { Pen p(c, w); PointF v[] = {{x - dx - dy * 1.7f, y - dy - dx * 1.7f}, {x + dx, y + dy}, {x - dx + dy * 1.7f, y - dy + dx * 1.7f}}; g.DrawLines(&p, v, 3); }
static struct { int opt = -1, dir = 0; double at = -9999; wstring old; } g_val;   // the setting changed last: its value slides
static void names(Graphics& g, int i, const RectF& r, bool sel, float a) {   // one line of the settings table
    const Opt& o = OPTS[i]; float cy = r.Y + r.Height / 2 - 1, p = g_val.opt == i ? part(g_val.at, 0, 210) : 1.f, e = ease_out(p); if (p < 1) g_live = true;
    line(g, o.label, r.X + 24, cy, 480, 21, fade(sel ? Color(255, 12, 12, 13) : INK, a), 0, BOLD); Color c = sel ? Color(255, 12, 12, 13) : opt_value(A.edit, o) == "0" ? FAINT : INK;
    line(g, value_label(A.edit, o), r.X + 780 + g_val.dir * 70 * (1 - e), cy, 300, 21, fade(c, a * e), CENTER, BOLD); if (p < 1) line(g, g_val.old, r.X + 780 - g_val.dir * 70 * e, cy, 300, 21, fade(c, a * (1 - e)), CENTER, BOLD);
    for (int s = 0; s < 2; s++) { bool now = p < 1 && g_val.dir == (s ? 1 : -1), h = now || A.hover == (s ? ID_RIGHT : ID_LEFT) + i; float cx = r.X + (s ? 1116 : 744) + (now ? (s ? 9 : -9) * (1 - e) : 0); chevron(g, cx, cy, s ? 3.6f : -3.6f, 0, fade(h ? RED : sel ? Color(255, 12, 12, 13) : FAINT, a), h ? 4.f : 2.6f); }
}
static void page_settings(Graphics& g) {
    static const wchar_t* HEADING[] = {L"Picture", L"Effects", L"Controls"}; sub_page(g, L"Options", L"Change"); bar(g, HEADING[A.section]);
    for (int s = -1; s <= 1; s += 2) { int to = A.section + s; if (to < 0 || to > 2) continue; float y = s < 0 ? 194.f : 749.f; int id = ID_SECTION + to; Color c = hot(id) ? Color(255, 255, 255, 255) : FAINT; line(g, HEADING[to], 114, y, 1372, 25, c, CENTER, BOLD); chevron(g, 800, s < 0 ? 128.f : 806.f, 0, s < 0 ? -4.f : 4.f, hot(id) ? INK : DIM); hit(RectF(560, y - 24, 480, 48), id); }
    if (A.section != S_CONTROLS) { int pr = current_preset(A.edit); line(g, pr < 0 ? L"Preset: custom" : L"Preset", 850, 118, 170, 20, DIM, RIGHT); for (int i = 0; i < 4; i++) button(g, RectF(1036.f + i * 114, 100, 106, 36), PRESET_NAME[i], ID_PRESET + i, pr == i, true, 19); }
    const Opt* about = nullptr; int pick = -1; const auto& keys = SECTION_KEYS[A.section]; int n = 0, k = (int)keys.size(); float rh = std::min(38.f, 417.f / k);
    fill(g, RectF(114, 715, 1372, 1.6f), Color(255, 92, 92, 96));
    for (const char* key : keys) {
        int i = opt_index(key); if (i < 0) continue; const Opt& o = OPTS[i]; RectF r(220, 296.f + n * rh, 1160, rh); int id = A.keys ? A.focus : A.hover; bool sel = id == ID_ROW + i || (!A.keys && (id == ID_LEFT + i || id == ID_RIGHT + i));
        if (sel) { about = &o; pick = n; } row_back(g, r, false); names(g, i, r, false, 1);
        for (int s = 0; s < 2; s++) hit(RectF(r.X + (s ? 1092 : 720), r.Y, 48, rh), (s ? ID_RIGHT : ID_LEFT) + i); hit(r, ID_ROW + i); n++;
    }
    // the light bar glides from line to line; letters under it are dark
    static float at = 0, on = 0; static int of = -1; if (pick >= 0 && (of != A.section || on < 0.05f)) at = (float)pick; of = A.section; if (pick >= 0) glide(at, (float)pick, 26); glide(on, pick >= 0 ? 1.f : 0.f, 18);
    if (on > 0.01f) {
        RectF b(220, 296 + at * rh, 1160, rh); GraphicsState st = g.Save(); g.SetClip(b, CombineModeIntersect); grad(g, b, Color((BYTE)(255 * on), 226, 226, 228), Color((BYTE)(255 * on), 150, 150, 154));
        int m = 0; for (const char* key : keys) { int i = opt_index(key); if (i < 0) continue; if (fabsf(m - at) < 1) names(g, i, RectF(220, 296.f + m * rh, 1160, rh), true, on); m++; } g.Restore(st); if (A.keys && pick >= 0) pointer(g, 1366, b.Y + rh / 2 - 3, 0.85f);
    }
    if (A.section == S_CONTROLS) {   // the keys of the game, as information
        const wchar_t* map[][2] = {{L"Live settings menu", L"F1"}, {L"Fullscreen", L"Alt + Enter"}, {L"Accelerate / brake", L"RT / LT"}}; float y = 296 + k * rh + 12; table_head(g, 220, y, 1160, L"In the Game", L"Button"); y += 30;
        for (auto& m : map) { RectF r(220, y, 1160, rh); row_back(g, r, false); line(g, m[0], r.X + 24, y + 18, 480, 20, DIM); line(g, m[1], r.X + 560, y + 18, 576, 20, DIM, RIGHT); y += rh; }
    }
    if (A.message.empty()) line(g, about ? about->help : A.section == S_CONTROLS ? L"Choose a setting; left and right change it." : L"Suggested preset for this PC: " + wstring(PRESET_NAME[suggested_preset(A.pc)]), 330, 842, 940, 21, about ? INK : DIM, CENTER);
    nav(g, L"Cancel", ID_CANCEL, L"OK", ID_SAVE);
}
static void progress(Graphics& g, const wchar_t* title, const wchar_t* what) {   // message box with a bar
    RectF r(402, 325, 796, 249); box(g, r); line(g, title, 402, 350, 796, 24, DIM, CENTER); line(g, what, 442, 398, 716, 22, INK, CENTER); std::lock_guard<std::mutex> lk(A.lock); line(g, widen(A.current), 442, 430, 716, 17, FAINT, CENTER | PATH);
    float goal = A.total ? std::min(1.f, (float)((double)A.done / (double)A.total)) : 0; static float part = 0; if (goal < part) part = goal; glide(part, goal, 9); g_live = true; fill(g, RectF(462, 456, 600, 14), Color(255, 0, 0, 0)); grad(g, RectF(462, 456, 600 * part, 14), Color(255, 240, 60, 66), Color(255, 150, 8, 18));
    if (!g_still && part > 0.01f) { GraphicsState st = g.Save(); g.SetClip(RectF(462, 456, 600 * part, 14), CombineModeIntersect); float x = 462 - 90 + (float)fmod(ms() / 1300, 1.0) * (600 * part + 180); grad(g, RectF(x - 60, 456, 60, 14), Color(0, 255, 255, 255), Color(150, 255, 230, 230), true); grad(g, RectF(x, 456, 60, 14), Color(150, 255, 230, 230), Color(0, 255, 255, 255), true); g.Restore(st); }
    fill(g, RectF(462, 470, 600, 1.4f), Color(255, 120, 120, 124)); line(g, std::to_wstring((int)(part * 100)) + L"%", 1074, 462, 80, 20, INK);
    fill(g, RectF(402, 492, 796, 1.4f), Color(255, 84, 84, 88)); button(g, RectF(702, 514, 196, 42), L"Stop", ID_CANCEL, true);
}
static void page_verify(Graphics& g) {
    sub_page(g, L"Verify"); if (A.busy) { progress(g, L"Verify Files", L"Comparing every game file with its checksum."); return; }
    std::lock_guard<std::mutex> lk(A.lock); table_head(g, 114, 184, 1372, L"File", L"Result"); float y = 214, rh = A.verify.empty() ? 40 : std::min(44.f, 556.f / A.verify.size());
    for (auto& f : A.verify) { RectF r(114, y, 1372, rh); row_back(g, r, false); mark(g, 134, y + rh / 2 - 12, f.level); line(g, f.title, 172, y + rh / 2 - 1, 760, 20, INK, 0, BOLD); line(g, f.detail, 940, y + rh / 2 - 1, 526, 20, level_color(f.level), RIGHT); y += rh; }
    nav(g, L"Back", ID_CANCEL);
}
static void page_busy(Graphics& g) { if (A.building) { sub_page(g, L"Building"); progress(g, L"Building Your Game", L"This happens once. You can keep using your PC."); } else { sub_page(g, L"Disc Image"); progress(g, L"Making the Disc Image", L"Copying your disc folder into disc\\disc.iso."); } }

static bool g_new_photo;   // the game may have saved another picture
static Layer F, g_page;   // the picture, the page now (g_before: the last picture of the page before)
static void draw(float scale) {
    static double last = 0; double now = ms(); g_dt = std::min(0.05f, (float)((now - last) / 1000)); if (g_dt < 0) g_dt = 0; last = now;
    int bw = (int)(W * scale + 0.5f), bh = (int)(H * scale + 0.5f); bool home = A.page == P_HOME; if (F.w != bw || F.h != bh) { F.size(bw, bh); A.shown = -1; g_page.w = 0; }
    static int dir = 1; static bool down = false; int at = A.page * 8 + (A.page == P_SETTINGS ? A.section : A.page == P_VERIFY ? A.busy : 0);
    if (at != A.shown) {
        bool first = A.shown < 0; int old = A.shown / 8; g_before = F; if (first) g_before.w = 0; down = !first && old == A.page; dir = !first && (A.page == P_HOME || (down && at < A.shown)) ? -1 : 1; g_intro = first && home ? 1.5f : 1.f;
        A.shown = at; A.since = now; g_dirty = true; g_heat.clear();
    }
    if (home) {
        static int kind = -1; SYSTEMTIME d; GetLocalTime(&d); int k = (d.wDay * 4 + A.playing * 2 + disc_ok()) * 8 + A.pad; static int size = 0;
        if (kind != k || size != bw || g_new_photo) { home_layers(scale, g_new_photo || size != bw); kind = k; size = bw; g_new_photo = false; }
        hits.clear(); Bitmap b(F.w, F.h, F.w * 4, PixelFormat32bppPARGB, (BYTE*)F.p.data()); Graphics g(&b); setup(g, scale); page_home(F, g, scale); g.Flush(FlushIntentionSync);
    } else {
        // black hall with a soft light on the floor that moves slowly
        for (int y = 0; y < bh; y++) { float v = y / scale; int c = v < 690 ? 0 : (int)((v - 690) / 210 * 34); std::fill_n(&F.p[(size_t)y * bw], bw, 0xFF000000u | c << 16 | c << 8 | c); }
        static Layer glow, run; static int size = 0; if (size != bw) { size = bw;
            make(glow, RectF(0, 0, 900, 240), scale, [](Graphics& g) { GraphicsPath e; e.AddEllipse(0.f, 0.f, 900.f, 240.f); PathGradientBrush b(&e); Color none(0, 200, 206, 220); int n = 1; b.SetCenterColor(Color(46, 200, 206, 220)); b.SetSurroundColors(&none, &n); g.FillPath(&b, &e); });
            make(run, RectF(0, 0, 340, 8), scale, [](Graphics& g) { grad(g, RectF(0, 2, 300, 2), Color(0, 255, 40, 50), Color(255, 255, 70, 76), true); fill(g, RectF(300, 1, 26, 4), Color(255, 255, 226, 222)); }); }
        double sec = now / 1000; if (!g_still) blit(F, glow, (int)((350 + 420 * sin(sec * 0.37)) * scale), (int)(785 * scale));
        if (g_dirty || g_live || g_page.w != bw + 1) { g_dirty = g_live = false; hits.clear(); make(g_page, RectF(0, 0, W, H), scale, [](Graphics& g) {
            switch (A.page) { case P_DISC: page_disc(g); break; case P_ELF: page_elf(g); break; case P_PC: page_pc(g); break; case P_SETTINGS: page_settings(g); break; case P_VERIFY: page_verify(g); break; case P_BUSY: page_busy(g); break; default: page_files(g); } }); }
        float t = g_still ? 1e6f : (float)(now - A.since); if (g_before.w == bw && t < 200) blit(F, g_before, 0, 0, 1 - t / 200);
        if (t > 620) blit(F, g_page, 0, 0);
        else for (int y = 0; y < bh; y++) {   // every line comes in a moment after the one above it
            float d = (down && dir < 0 ? bh - y : y) / (float)bh * 230, p = ease_out(clamp1((t - 40 - d) / 330)); if (p > 0) blit(F, g_page, down ? 0 : (int)lroundf(dir * 110 * scale * (1 - p)), y + (down ? (int)lroundf(dir * 36 * scale * (1 - p)) : 0), p, 0, y, 1 << 20, 1); }
        if (!g_still && t > 500) for (int i = 0; i < 2; i++) {   // a light runs along the two lines
            float p = (float)fmod((now - A.since) / 5200 + i * 0.5, 1.0) * 2.4f; if (p >= 1) continue; int x = (int)((80 + (1440 + 340) * p - 340) * scale), l = (int)(80 * scale), r = (int)(1520 * scale), a = std::max(0, l - x); blit(F, run, x + a, (int)((i ? 779 : 159) * scale), 1, a, 0, std::min(run.w - a, r - x - a)); }
    }
    if (A.splash) {   // like the start of the game: the emblem alone, then it flies to its place in the header
        float t = (float)(now - A.splash), fly = clamp1((t - 1350) / 520), e = fly * fly * (3 - 2 * fly), in = ease_out(clamp1(t / 420)); if (t >= 1870 || !load_emblem()) A.splash = 0;
        else { Bitmap b(F.w, F.h, F.w * 4, PixelFormat32bppPARGB, (BYTE*)F.p.data()); Graphics g(&b); setup(g, scale); fill(g, RectF(-2, -2, W + 4, H + 4), Color((BYTE)(255 * (1 - clamp1((t - 1300) / 480))), 0, 0, 0));
            RectF z = emblem_place(); float w = 420 + t * 0.03f, h = w * z.Height / z.Width; RectF a((W - w) / 2, (H - h) / 2, w, h), r(a.X + (z.X - a.X) * e, a.Y + (z.Y - a.Y) * e, w + (z.Width - w) * e, h + (z.Height - h) * e); emblem(g, r, (t - 350) / 900, in); } }
    float c = part(A.pressed, 0, 420);   // a ring where the mouse was clicked
    if (c < 1 && A.px >= 0) { Bitmap b(F.w, F.h, F.w * 4, PixelFormat32bppPARGB, (BYTE*)F.p.data()); Graphics g(&b); setup(g, scale); float r = 6 + 46 * ease_out(c); Pen q(Color((BYTE)(200 * (1 - c)), 255, 255, 255), 3.4f * (1 - c) + 0.6f), e(Color((BYTE)(150 * (1 - c)), 236, 26, 40), 7 * (1 - c) + 0.6f); g.DrawEllipse(&e, A.px - r * 0.8f, A.py - r * 0.8f, r * 1.6f, r * 1.6f); g.DrawEllipse(&q, A.px - r, A.py - r, r * 2, r * 2); }
}
// is there anything to animate now? Nothing moves while the game runs or another program is in front.
static bool g_front = false;   // --front: animate even behind other windows (to measure)
static bool moving() { return !g_still && A.wnd && !IsIconic(A.wnd) && (A.launch || ms() - A.since < 1900 || (!A.playing && (g_front || GetForegroundWindow() == A.wnd))); }
static void launched() { if (A.launch && ms() - A.launch > 920) { A.launch = 0; if (A.playing) ShowWindow(A.wnd, SW_MINIMIZE); repaint(); } }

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
    const Opt& o = OPTS[i]; string v = opt_value(A.edit, o); int n = (int)o.values.size(), at = 0; g_val.opt = i; g_val.dir = step; g_val.at = ms(); g_val.old = value_label(A.edit, o);
    for (int k = 0; k < n; k++) if (v == o.values[k].first) at = k;
    const char* nv = o.values[(at + step + n) % n].first;
    A.edit.set(o.key, nv); sound(SE_PARAM);
    if (string(o.key) == "speedguard") A.edit.set("vramguard", nv);
}
static void act(int id);
static void open_section(int n) {
    if (A.page != P_SETTINGS) { load_ini(); A.edit = A.ini; say(INFO, L""); A.page = P_SETTINGS; A.focus = ID_NONE; }
    A.section = n;
}
static void open_tile(int t) {   // the seven icons of the main page
    A.focus = ID_TILE + t; if (t != 6) say(INFO, L"");
    if (t == 0) play(); else if (t <= 3) open_section(t - 1); else if (t == 4) { A.page = P_FILES; A.focus = ID_NONE; } else act(t == 5 ? ID_VERIFY : ID_OPEN);
}
static void act(int id) {
    if (A.busy && id != ID_CANCEL) return;
    if (id < ID_LEFT) sound(id >= ID_PRESET ? SE_PARAM : id >= ID_SECTION ? SE_SELECT : id == ID_CANCEL ? (A.busy ? SE_CANCEL : SE_RETURN) : id == ID_BACK || id == ID_OK ? SE_RETURN : SE_OK);   // before the action: Play minimises the launcher
    if (id >= ID_ROW) cycle(id - ID_ROW, 1);
    else if (id >= ID_RIGHT) cycle(id - ID_RIGHT, 1);
    else if (id >= ID_LEFT) cycle(id - ID_LEFT, -1);
    else if (id >= ID_PRESET) { for (int k = 0; k < NPRESET_KEYS; k++) A.edit.set(PRESET_KEYS[k], PRESET[id - ID_PRESET][k]); }
    else if (id >= ID_SECTION) open_section(id - ID_SECTION);
    else if (id >= ID_TILE) open_tile(id - ID_TILE);
    else switch (id) {
    case ID_ISO: { wstring p = pick(false, L"Choose your disc image", L"Disc images", L"*.iso"); if (!p.empty()) { set_disc(p); if (disc_ok() && !A.changing) advance(); } } break;
    case ID_FOLDER: { wstring p = pick(true, L"Choose the extracted disc folder", L"", L""); if (!p.empty()) { set_disc(p); if (disc_ok() && !A.changing) advance(); } } break;
    case ID_UNLOCK: { wstring r = find_rpcs3(); if (r.empty()) r = pick(false, L"Choose rpcs3.exe", L"RPCS3", L"rpcs3.exe"); if (!r.empty()) { say(INFO, L"Unlocking with RPCS3..."); Disc d = A.disc; wstring dir = A.dir;
        start_work([d, r, dir] { wstring e; A.work_ok = unlock_program(d, r, dir, [] { return !A.cancel; }, e); A.work_error = e; }); } } break;
    case ID_ELF: { wstring p = pick(false, L"Choose EMAIN.elf", L"Decrypted program", L"*.elf"); if (!p.empty()) { set_elf(p); if (elf_ok() && !A.changing) advance(); } } break;
    case ID_NEXT: say(INFO, L""); if (A.page == P_DISC && disc_ok()) { A.page = P_ELF; if (!A.elf.empty()) set_elf(A.elf); } else if (A.page == P_ELF && elf_ok()) { probe(); A.page = P_PC; } break;
    case ID_BACK: say(INFO, L""); A.page = A.page == P_PC ? P_ELF : P_DISC; break;
    case ID_FINISH: finish_setup(); break;
    case ID_PLAY: play(); break;
    case ID_SETTINGS: open_section(S_PICTURE); break;
    case ID_OK: say(INFO, L""); A.focus = ID_TILE; break;
    case ID_SAVE: if (A.edit.save(ini_path())) { A.ini = A.edit; A.page = P_HOME; A.focus = ID_TILE; say(OK, L"Saved for the next start"); } else say(FAIL, L"Cannot write gt5p.ini."); break;
    case ID_VERIFY: { A.from = A.page == P_FILES ? P_FILES : P_HOME; A.page = P_VERIFY; say(INFO, L""); { std::lock_guard<std::mutex> g(A.lock); A.verify.clear(); } Disc d = A.disc; wstring elf = A.elf;
        start_work([d, elf] { Findings f = verify_files(d, progress_fn()); if (!A.cancel) { Findings e = inspect_elf(elf, d); if (!e.empty()) f.push_back({e[0].level, "elf", L"EMAIN.elf", e[0].level == OK ? L"correct" : L"wrong or damaged"}); }
                              std::lock_guard<std::mutex> g(A.lock); A.verify = f; }); } break;
    case ID_CHANGE: begin_change(); say(INFO, L""); A.page = P_DISC; break;
    case ID_OPEN: ShellExecuteW(A.wnd, L"open", A.dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
    case ID_LOG: ShellExecuteW(A.wnd, L"open", L"notepad.exe", (L"\"" + A.dir + L"\\game.log\"").c_str(), nullptr, SW_SHOWNORMAL); break;
    case ID_CANCEL:
        if (A.busy) A.cancel = true;
        else { say(INFO, L""); A.focus = ID_NONE; int tile = A.page == P_SETTINGS ? 1 + A.section : A.page == P_FILES ? 4 : A.page == P_VERIFY ? 5 : 0; Page back = A.changing ? P_FILES : A.page == P_VERIFY ? A.from : P_HOME; if (A.changing) { A.disc = A.old_disc; A.elf = A.old_elf; A.elf_f = A.old_elf_f; A.changing = false; } A.page = back; if (back == P_HOME) A.focus = ID_TILE + tile; }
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
    int n = (int)ids.size(), at = step > 0 ? -1 : 0; if (A.page == P_HOME && !home_box()) A.focus = ID_TILE + home_tile(); else if (A.page == P_SETTINGS && A.focus == ID_NONE && step > 0) for (int i = n - 1; i >= 0; i--) if (ids[i] >= ID_ROW) at = i - 1;   // the list first
    for (int i = 0; i < n; i++) if (ids[i] == A.focus) at = i;
    int to = ids[(at + step + n) % n]; if (to != A.focus || !A.keys) sound(SE_CURSOR); A.focus = to; A.keys = true; repaint();
}
static void paint(HWND w) {
    PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps); RECT r; GetClientRect(w, &r);
    if (r.right > 0 && r.bottom > 0) {
        draw(A.scale); BITMAPINFO bi{}; bi.bmiHeader = {sizeof(BITMAPINFOHEADER), F.w, -F.h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        SetDIBitsToDevice(dc, 0, 0, F.w, F.h, 0, 0, 0, F.h, F.p.data(), &bi, DIB_RGB_COLORS);
    }
    EndPaint(w, &ps);
}
static void fit_window(HWND w, UINT dpi, const RECT* suggested) {
    MONITORINFO mi{sizeof mi}; GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi);
    RECT extra{0, 0, 0, 0}; DWORD style = (DWORD)GetWindowLongPtrW(w, GWL_STYLE); AdjustWindowRectExForDpi(&extra, style, FALSE, 0, dpi);
    int aw = mi.rcWork.right - mi.rcWork.left - (extra.right - extra.left), ah = mi.rcWork.bottom - mi.rcWork.top - (extra.bottom - extra.top);
    A.scale = std::min({dpi / 96.f * UNIT, (float)aw / W, (float)ah / H});
    int ww = (int)(W * A.scale + 0.5f) + extra.right - extra.left, wh = (int)(H * A.scale + 0.5f) + extra.bottom - extra.top;
    int x = suggested ? suggested->left : (mi.rcWork.left + mi.rcWork.right - ww) / 2, y = suggested ? suggested->top : (mi.rcWork.top + mi.rcWork.bottom - wh) / 2;
    SetWindowPos(w, nullptr, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
}
static HCURSOR make_arrow() {   // the game's pointer
    int n = (int)(44 * A.scale + 0.5f); Bitmap b(n, n, PixelFormat32bppARGB); { Graphics g(&b); g.SetSmoothingMode(SmoothingModeAntiAlias); g.ScaleTransform(A.scale, A.scale); pointer(g, 3, 3); }
    HICON h = nullptr; b.GetHICON(&h); ICONINFO i{}; if (!h || !GetIconInfo(h, &i)) return LoadCursorW(nullptr, IDC_ARROW);
    i.fIcon = FALSE; i.xHotspot = i.yHotspot = (DWORD)(3 * A.scale); HCURSOR c = CreateIconIndirect(&i); DeleteObject(i.hbmColor); DeleteObject(i.hbmMask); DestroyIcon(h); return c ? c : LoadCursorW(nullptr, IDC_ARROW);
}
static Music g_music;
static bool sounds_on() { return A.wnd && !A.playing && !IsIconic(A.wnd) && (g_front || GetForegroundWindow() == A.wnd) && A.ini.get("launchersounds", "1") != "0" && A.edit.get("launchersounds", A.ini.get("launchersounds", "1")) != "0"; }
static bool in_front() { return A.wnd && !A.playing && !A.launch && !IsIconic(A.wnd) && (g_front || GetForegroundWindow() == A.wnd); }
static void music() { g_music.play(in_front() && A.ini.get("launchermusic", "1") != "0", A.dir + L"\\data\\music"); }
static void switch_music() {
    Ini i; bool on = A.ini.get("launchermusic", "1") == "0"; A.ini.set("launchermusic", on ? "1" : "0"); A.edit.set("launchermusic", on ? "1" : "0"); A.ini.save(ini_path());
    if (A.page == P_HOME && !home_box()) say(INFO, !Music::any(A.dir + L"\\data\\music") ? L"Music comes after your first visit to My Page" : on ? L"Music on" : L"Music off"); music(); repaint();
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp);
// The controller does what the keyboard does: directions, A or cross = Enter, B or circle = Escape, L and R = other settings page, Start = race or save, Y or triangle = music.
static void pads() {
    static uint32_t was = ~0u; static double next = 0; if (!in_front()) { was = ~0u; return; }
    PadState s; if (!pad_read(s)) { was = 0; if (A.pad != PAD_NONE) { A.pad = PAD_NONE; repaint(); } return; }
    if (A.pad != s.style) { A.pad = s.style; repaint(); }
    uint32_t dir = PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT, hit = s.buttons & ~was; double now = ms(); if (hit & dir) next = now + 380; else if ((s.buttons & dir) && was != ~0u && now >= next) { hit |= s.buttons & dir; next = now + 110; } was = s.buttons; if (!hit) return;
    if (A.splash) { A.splash = 0; return; }
    auto key = [](WPARAM k) { proc(A.wnd, WM_KEYDOWN, k, 0); }; A.hover = ID_NONE; if (A.page == P_HOME && !home_box() && (A.focus < ID_TILE || A.focus >= ID_TILE + 7)) A.focus = ID_TILE + home_tile();
    if (hit & PAD_LEFT) key(VK_LEFT); else if (hit & PAD_RIGHT) key(VK_RIGHT); else if (hit & PAD_UP) key(VK_UP); else if (hit & PAD_DOWN) key(VK_DOWN);
    if (hit & PAD_A) { if (A.page != P_HOME && A.focus == ID_NONE) move_focus(1); else { A.keys = !home_box(); key(VK_RETURN); } }
    else if (hit & PAD_B) key(VK_ESCAPE); else if (hit & PAD_L) key(VK_PRIOR); else if (hit & PAD_R) key(VK_NEXT); else if (hit & PAD_Y) switch_music();
    else if ((hit & PAD_START) && A.page == P_SETTINGS) act(ID_SAVE); else if ((hit & PAD_START) && A.page == P_HOME) act(home_box() ? ID_OK : ID_TILE);
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: paint(w); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE: {
        int id = hit_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); A.mx = GET_X_LPARAM(lp) / A.scale / W * 2 - 1; A.my = GET_Y_LPARAM(lp) / A.scale / H * 2 - 1;
        static LPARAM last = -1; bool moved = lp != last; last = lp; if (id != A.hover || (moved && A.keys)) { if (moved && id && id != A.hover && !A.splash) sound(SE_CURSOR); A.hover = id; A.keys = false; if (id >= ID_TILE && id < ID_TILE + 7) A.focus = id; repaint(); }
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0}; TrackMouseEvent(&t); return 0;
    }
    case WM_MOUSELEAVE: A.hover = A.down = ID_NONE; A.mx = A.my = 0; repaint(); return 0;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) { static HCURSOR arrow = make_arrow(); SetCursor(A.keys ? nullptr : arrow); return TRUE; } break;
    case WM_LBUTTONDOWN: A.down = hit_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); A.px = GET_X_LPARAM(lp) / A.scale; A.py = GET_Y_LPARAM(lp) / A.scale; if (A.down) A.pressed = ms(); repaint(); return 0;
    case WM_LBUTTONUP: { A.down = ID_NONE; repaint(); int id = hit_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); if (id >= ID_ROW) { A.focus = id; repaint(); } else if (id) act(id); return 0; }
    case WM_KEYDOWN:
        if (A.splash) { A.splash = 0; return 0; } if (wp == 'M') { if (!(lp & 0x40000000)) switch_music(); return 0; }
        if (wp == VK_TAB) move_focus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
        else if ((wp == VK_LEFT || wp == VK_RIGHT) && A.keys && A.page == P_SETTINGS && A.focus >= ID_ROW) { cycle(A.focus - ID_ROW, wp == VK_LEFT ? -1 : 1); repaint(); }
        else if ((wp == VK_PRIOR || wp == VK_NEXT) && A.page == P_SETTINGS) { int to = A.section + (wp == VK_NEXT ? 1 : -1); if (to >= 0 && to <= 2) { sound(SE_SELECT); open_section(to); A.focus = ID_NONE; repaint(); } }
        else if (wp == VK_DOWN || wp == VK_RIGHT) move_focus(1);
        else if (wp == VK_UP || wp == VK_LEFT) move_focus(-1);
        else if ((wp == VK_RETURN || wp == VK_SPACE) && A.keys) { for (auto& h : hits) if (h.id == A.focus && h.enabled) { act(A.focus); break; } }
        else if (wp == VK_RETURN && A.page == P_PC && disc_ok() && elf_ok()) act(ID_FINISH);
        else if (wp == VK_RETURN && A.page == P_HOME) act(home_box() ? ID_OK : ID_TILE + home_tile());
        else if (wp == VK_ESCAPE && home_box()) act(ID_OK);
        else if (wp == VK_ESCAPE && (A.page == P_SETTINGS || A.page == P_VERIFY || A.page == P_BUSY)) act(ID_CANCEL);
        else if (wp == VK_ESCAPE && A.page == P_FILES) act(ID_CANCEL);
        return 0;
    case WM_DROPFILES: {
        HDROP d = (HDROP)wp; wchar_t p[1024];
        if (!A.busy && !A.playing && DragQueryFileW(d, 0, p, 1024)) {
            wstring s = p; auto ends = [&](const wchar_t* e) { size_t n = wcslen(e); return s.size() > n && !_wcsicmp(s.c_str() + s.size() - n, e); }; bool is_elf = ends(L".elf") || ends(L".self");
            begin_change();
            if (is_elf) { if (ends(L".self")) A.locked = s; set_elf(s); if (disc_ok()) A.page = P_ELF; else { A.page = P_DISC; say(INFO, L"Program file noted. Now choose the disc."); } }
            else { A.page = P_DISC; set_disc(s); }
            if (!A.changing && (is_elf ? elf_ok() : disc_ok()) && disc_ok()) advance();
        }
        DragFinish(d); SetForegroundWindow(w); repaint(); return 0;
    }
    case WM_TIMER:
        music(); if (g_still) pads(); launched(); if (moving()) InvalidateRect(w, nullptr, FALSE);   // also while a file dialog is open or the window is dragged
        if (A.page == P_ELF && !A.busy && !A.playing && disc_ok() && !elf_ok() && IsWindowEnabled(w) && elf_appeared()) { if (elf_ok() && !A.changing) advance(); repaint(); }
        if (moving()) return 0;
        if (A.busy) repaint();
        else if (A.page == P_HOME && !IsIconic(w)) { static WORD second = 99; SYSTEMTIME t; GetLocalTime(&t); if (t.wSecond != second) { second = t.wSecond; repaint(); } }   // the clock
        return 0;
    case WM_WORK_DONE: work_done(); return 0;
    case WM_GAME_EXIT:
        A.playing = false; A.launch = 0; g_new_photo = true; ShowWindow(w, SW_RESTORE); SetForegroundWindow(w);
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
    shade(g, RectF(1, 1, 62, 62), Color(255, 58, 58, 62), Color(255, 6, 6, 8), 12); edge(g, RectF(1.5f, 1.5f, 61, 61), Color(255, 130, 130, 136), 12, 1.5f);
    for (int i = 0; i < 3; i++) { SolidBrush s(Color((BYTE)(255 - i * 70), 232, 232, 236)); float x = 10.f + i * 13; PointF v[] = {{x + 17, 14}, {x + 27, 14}, {x + 10, 50}, {x, 50}}; g.FillPolygon(&s, v, 4); }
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
    Bitmap b((int)(W * scale * UNIT), (int)(H * scale * UNIT), PixelFormat32bppPARGB);
    { g_dirty = true; draw(scale * UNIT); Bitmap f(F.w, F.h, F.w * 4, PixelFormat32bppPARGB, (BYTE*)F.p.data()); Graphics g(&b); g.DrawImage(&f, 0, 0, F.w, F.h); }
    save_png(b, dir + L"\\launcher_" + name + (scale > 1.01f ? L"_150" : L"") + L".png");
}
static void shots(const wstring& out, float scale, const wstring& disc, const wstring& elf, const wstring& bad) {
    load_ini(); probe();
    A.page = P_DISC; shot(out, L"1_disc", scale);
    if (!bad.empty()) { set_disc(bad); shot(out, L"2_disc_wrong", scale); }
    set_disc(disc); shot(out, L"3_disc_ok", scale);
    A.page = P_ELF; A.elf.clear(); A.elf_f.clear(); if (!elf.empty()) set_elf(elf); shot(out, L"4_program", scale);
    A.page = P_PC; shot(out, L"5_pc", scale);
    A.page = P_HOME; say(OK, L"Setup finished"); shot(out, L"6_home", scale);
    say(FAIL, L"The game files have moved or changed. Choose them again under Game Files."); shot(out, L"6a_message", scale);
    A.page = P_FILES; say(INFO, L""); shot(out, L"6b_files", scale);
    A.page = P_SETTINGS; A.edit = A.ini; A.section = S_PICTURE; shot(out, L"7_settings", scale);
    A.section = S_EFFECTS; A.keys = true; A.focus = ID_ROW + opt_index("carpaint"); shot(out, L"7b_effects", scale);
    A.section = S_CONTROLS; A.keys = false; shot(out, L"7c_controls", scale);
    A.page = P_VERIFY; A.busy = true; A.done = 41; A.total = 100; A.current = "PS3_GAME/USRDIR/TV.DAT"; shot(out, L"8_verifying", scale);
    A.busy = false; A.verify = verify_files(A.disc, nullptr); say(worst(A.verify) >= FAIL ? FAIL : OK, worst(A.verify) >= FAIL ? L"Some files are damaged or missing. Dump the disc again." : L"All files are correct.");
    shot(out, L"9_verified", scale);
}

// one run through all pages with a made-up clock, every picture written to a file (raw BGRA): for looking at the motion
static void film(const wstring& file) {
    load_ini(); probe(); string iso = A.ini.get("iso"), elf = A.ini.get("elf"); set_disc(from_game_path(iso, A.dir)); set_elf(from_game_path(elf, A.dir)); g_still = false; g_fake = 1000; A.page = P_HOME; HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); DWORD n; if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER q, a, b; QueryPerformanceFrequency(&q); string out; double sum = 0, top = 0; int count = 0;
    auto run = [&](const char* name, double len) { double s = 0, m = 0; int k = 0; for (double e = g_fake + len; g_fake < e; g_fake += 1000 / 60.0) { QueryPerformanceCounter(&a); draw(UNIT); QueryPerformanceCounter(&b); double t = (b.QuadPart - a.QuadPart) * 1000.0 / q.QuadPart; s += t; if (k > 1) m = std::max(m, t); k++; WriteFile(h, F.p.data(), F.w * F.h * 4, &n, nullptr); }
        char l[120]; snprintf(l, sizeof l, "%-10s frame %4d  mean %5.2f ms  worst %5.2f ms\n", name, count, s / k, m); out += l; count += k; sum += s; top = std::max(top, m); };
    auto click = [&](float x, float y) { A.px = x; A.py = y; A.pressed = g_fake; g_dirty = true; };
    if (load_emblem()) { A.splash = g_fake; run("emblem", 1900); } run("open", 2600); for (int i = 1; i < 4; i++) { A.focus = ID_TILE + i; A.keys = true; run("icons", 420); } A.focus = ID_TILE; run("wheel", 1500); click(tile_x(1), 722); open_section(0); run("picture", 900); A.keys = true; for (int i = 0; i < 4; i++) { A.focus = ID_ROW + opt_index(SECTION_KEYS[0][i]); g_dirty = true; run("rows", 200); }
    cycle(A.focus - ID_ROW, 1); g_dirty = true; run("value", 400); open_section(1); A.focus = ID_NONE; run("section", 800); A.keys = false; A.hover = ID_SAVE; g_dirty = true; run("button", 400); A.edit = A.ini; A.hover = 0; A.page = P_HOME; run("back", 1300); A.page = P_FILES; run("files", 700); A.hover = ID_VERIFY; g_dirty = true; run("card", 400); A.hover = 0;
    A.page = P_VERIFY; A.busy = true; A.total = 100; A.current = "PS3_GAME/USRDIR/TV.DAT"; for (int i = 0; i < 5; i++) { A.done = i * 25; run("progress", 260); } A.busy = false; A.verify = {{OK, "a", L"PS3_GAME/PARAM.SFO", L"correct"}, {OK, "b", L"PS3_GAME/USRDIR/TV.DAT", L"correct"}, {OK, "c", L"EMAIN.elf", L"correct"}}; run("verified", 800);
    A.page = P_HOME; say(FAIL, L"The game files have moved or changed. Choose them again under Game Files."); run("message", 1200); say(INFO, L""); run("home", 500); A.launch = g_fake; run("launch", 950); CloseHandle(h); char l[120]; snprintf(l, sizeof l, "all: %d frames, mean %.2f ms, worst %.2f ms, %d x %d\n", count, sum / count, top, F.w, F.h); print(out + l);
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
    if (a.has(L"--unlock")) {   // --unlock DISC RPCS3: the button without the window
        A.disc = inspect_disc(a.get(L"--unlock")); A.have_disc = true; wstring err;
        if (!disc_ok()) { print(json_report(A.disc, nullptr, nullptr)); return 1; }
        if (!unlock_program(A.disc, full_path(a.get(L"--rpcs3")), A.dir, nullptr, err)) { print(narrow(err) + "\n"); return 4; }
        set_elf(A.dir + L"\\EMAIN.elf"); print(elf_ok() ? "OK\n" : "the unlocked file does not match the disc\n"); return elf_ok() ? 0 : 2;
    }
    if (a.has(L"--setup")) {   // the wizard without the window
        A.disc = inspect_disc(a.get(L"--setup")); A.have_disc = true; A.elf = full_path(a.get(L"--elf")); A.elf_f = inspect_elf(A.elf, A.disc);
        if (!disc_ok() || !elf_ok()) { print(json_report(A.disc, &A.elf_f, nullptr)); return disc_ok() ? 2 : 1; }
        wstring iso = A.disc.path, err;
        if (A.disc.folder) { CreateDirectoryW((A.dir + L"\\disc").c_str(), nullptr); iso = image_path(); if (!build_image(A.disc, iso, nullptr, err)) { print(narrow(err) + "\n"); return 4; } }
        if (!save_paths(iso, err)) { print(narrow(err) + "\n"); return 4; }
        if (needs_build()) { uint64_t was = ~0ull; if (!build_game(A.elf, [&](uint64_t d, uint64_t, const string& t) { if (d / 50 != was) { was = d / 50; print(std::to_string(d / 10) + "% " + t + "\n"); } return true; }, err)) { print(narrow(err) + "\n"); return 4; } }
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
    if (a.has(L"--check") || a.has(L"--unlock") || a.has(L"--make-image") || a.has(L"--setup") || a.has(L"--start")) return command_line(a);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    GdiplusStartupInput gi; ULONG_PTR token; GdiplusStartup(&token, &gi, nullptr);
    if (a.has(L"--shot")) {
        wstring s = a.get(L"--scale"); CreateDirectoryW(a.get(L"--shot").c_str(), nullptr);
        shots(full_path(a.get(L"--shot")), s.empty() ? 1.f : (float)_wtof(s.c_str()), a.get(L"--disc"), a.get(L"--elf"), a.get(L"--bad"));
        return 0;
    }
    if (a.has(L"--film")) { film(full_path(a.get(L"--film"))); return 0; }
    g_still = a.has(L"--still"); g_front = a.has(L"--front");   // Windows' own "animation effects" switch
    WNDCLASSEXW wc{}; wc.cbSize = sizeof wc; wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"PrologueLauncher";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hIcon = make_icon(64); wc.hIconSm = make_icon(32);
    RegisterClassExW(&wc);
    A.wnd = CreateWindowExW(WS_EX_ACCEPTFILES, wc.lpszClassName, L"Prologue Launcher", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, 0, 0, W, H, nullptr, nullptr, inst, nullptr);
    fit_window(A.wnd, GetDpiForWindow(A.wnd), nullptr);
    // first start: the game's own defaults may already find the files
    load_ini(); probe();
    string iso = A.ini.get("iso"), elf = A.ini.get("elf");
    wstring ip = from_game_path(iso.empty() ? "..\\..\\Gran Turismo 5 - Prologue (Europe) (En,Fr,De,Es,It,Nl,Pt) (v01.00).iso" : iso, A.dir);
    if (iso.empty() && GetFileAttributesW(ip.c_str()) == INVALID_FILE_ATTRIBUTES) ip = from_game_path("..\\..\\Gran Turismo 5 - Prologue (Europe) (En,Fr,De,Es,It,Nl,Pt) (v03.00).iso", A.dir);
    wstring ep = from_game_path(elf.empty() ? "..\\elf\\EMAIN.elf" : elf, A.dir);
    if (file_exists(ip) && file_exists(ep)) { A.elf = ep; set_disc(ip); set_elf(ep); }
    if (disc_ok() && elf_ok()) { if (needs_build()) { probe(); A.page = P_PC; A.focus = ID_FINISH; say(INFO, file_exists(game_exe()) ? L"This is a newer version. Press Build to update the game." : L"Press Build to make the game."); } else A.page = P_HOME; }
    else if (!iso.empty()) { set_disc(ip); if (file_exists(ep)) set_elf(ep); say(WARN, disc_ok() && !elf_ok() ? L"EMAIN.elf is missing or has changed. Continue to choose it again." : L"The files set up before cannot be used any more. Choose them again."); }
    if (!g_still && A.page == P_HOME && load_emblem()) A.splash = ms();
    SetTimer(A.wnd, 1, 100, nullptr);
    ShowWindow(A.wnd, show); UpdateWindow(A.wnd);
    // about 60 pictures a second while something moves, asleep otherwise
    timeBeginPeriod(1); double next = 0;
    for (MSG m;;) {
        bool quit = false; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { if (m.message == WM_QUIT) { quit = true; break; } TranslateMessage(&m); DispatchMessageW(&m); }
        if (quit) break; launched(); music(); if (!g_still) pads();
        if (!moving()) { MsgWaitForMultipleObjectsEx(0, nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE); continue; }
        double now = ms(), wait = next - now; if (wait > 1) { MsgWaitForMultipleObjectsEx(0, nullptr, (DWORD)wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE); continue; }
        next = std::max(next + 1000 / 60.0, now); InvalidateRect(A.wnd, nullptr, FALSE); UpdateWindow(A.wnd);
    }
    g_music.end(); g_sounds.end(); timeEndPeriod(1);
    GdiplusShutdown(token); CoUninitialize();
    return 0;
}
