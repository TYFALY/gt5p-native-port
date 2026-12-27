// Host window: shows the guest's current display buffer (BGRA after a byte swap) with GDI. The RSX renderer draws into
// that buffer on the CPU side for now; a GPU backend can replace this later.
#include "ppu.h"
#include "runtime.h"
#include "win_min.h"

typedef void* HW; typedef unsigned long long WP; typedef long long LP;
struct WNDCLASSA_ { unsigned style; LP (__stdcall *proc)(HW, unsigned, WP, LP); int cb, wb; void* inst; void* icon; void* cur; void* bg; const char* menu; const char* cls; };
struct MSG_ { HW h; unsigned m; WP w; LP l; unsigned t; long x, y; };
struct BMI { unsigned sz; int w, h; unsigned short pl, bc; unsigned comp, simg; int xp, yp; unsigned cu, ci; };
struct RECT_ { long l, t, r, b; };
extern "C" {
__declspec(dllimport) unsigned short __stdcall RegisterClassA(const WNDCLASSA_*);
__declspec(dllimport) HW __stdcall CreateWindowExA(unsigned, const char*, const char*, unsigned, int, int, int, int, HW, void*, void*, void*);
__declspec(dllimport) LP __stdcall DefWindowProcA(HW, unsigned, WP, LP);
__declspec(dllimport) int __stdcall PeekMessageA(MSG_*, HW, unsigned, unsigned, unsigned);
__declspec(dllimport) LP __stdcall DispatchMessageA(const MSG_*);
__declspec(dllimport) int __stdcall AdjustWindowRect(RECT_*, unsigned, int);
__declspec(dllimport) HW __stdcall GetDC(HW);
__declspec(dllimport) int __stdcall ReleaseDC(HW, HW);
__declspec(dllimport) int __stdcall GetClientRect(HW, RECT_*);
__declspec(dllimport) void* __stdcall LoadCursorA(void*, const char*);
__declspec(dllimport) int __stdcall SetProcessDPIAware();
__declspec(dllimport) int __stdcall GetSystemMetrics(int);
__declspec(dllimport) int __stdcall SetStretchBltMode(HW, int);
__declspec(dllimport) void* __stdcall GetPropA(HW, const char*); __declspec(dllimport) int __stdcall SetPropA(HW, const char*, void*);
__declspec(dllimport) int __stdcall StretchDIBits(HW, int, int, int, int, int, int, int, int, const void*, const BMI*, unsigned, unsigned);
__declspec(dllimport) LP __stdcall SetWindowLongPtrA(HW, int, LP);
__declspec(dllimport) int __stdcall SetWindowPos(HW, HW, int, int, int, int, unsigned);
__declspec(dllimport) int __stdcall GetWindowRect(HW, RECT_*);
__declspec(dllimport) HW __stdcall MonitorFromWindow(HW, unsigned);
__declspec(dllimport) int __stdcall GetMonitorInfoA(HW, void*);
__declspec(dllimport) int __stdcall PatBlt(HW, int, int, int, int, unsigned);
__declspec(dllimport) int __stdcall ShowCursor(int);
__declspec(dllimport) HANDLE __stdcall LoadLibraryA(const char*);
__declspec(dllimport) void* __stdcall GetProcAddress(HANDLE, const char*);
__declspec(dllimport) HW __stdcall GetForegroundWindow();
}
extern "C" __declspec(dllimport) unsigned long long __stdcall GetTickCount64();
extern uint8_t* g_mem;

static volatile uint32_t g_win_ea = 0, g_win_pitch = 0, g_win_w = 0, g_win_h = 0;
static volatile uint32_t g_win_seq = 0;
extern "C" void window_present(uint32_t ea, uint32_t pitch, uint32_t w, uint32_t h) {
    g_win_pitch = pitch; g_win_w = w; g_win_h = h; g_win_ea = ea; __atomic_fetch_add(&g_win_seq, 1, __ATOMIC_SEQ_CST);
}
// FPS overlay: guest flips per second, 3x5 digit font, top-right corner
static void draw_fps(uint32_t* px, uint32_t w, uint32_t h, uint32_t fps10) {
    static const uint16_t dig[10] = {0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF};
    char t[8]; int n = 0; uint32_t ip = fps10 / 10;
    if (ip >= 100) t[n++] = (char)(ip / 100 % 10); if (ip >= 10) t[n++] = (char)(ip / 10 % 10); t[n++] = (char)(ip % 10); t[n++] = 10; t[n++] = (char)(fps10 % 10);
    uint32_t s = w >= 1600 ? 9 : 6, cw = 4 * s, x0 = w - n * cw - 3 * s, y0 = 2 * s;
    if (x0 < s || y0 + 6 * s > h) return;
    for (uint32_t y = y0 - s; y < y0 + 6 * s; y++) for (uint32_t x = x0 - s; x < x0 + n * cw; x++) px[y * w + x] = 0xFF000000u;
    for (int i = 0; i < n; i++) for (uint32_t r = 0; r < 5; r++) for (uint32_t c = 0; c < 3; c++) {
        bool on = t[i] == 10 ? (r == 4 && c == 1) : (dig[(int)t[i]] >> (14 - (r * 3 + c))) & 1; if (!on) continue;
        for (uint32_t y = 0; y < s; y++) for (uint32_t x = 0; x < s; x++) px[(y0 + r * s + y) * w + x0 + i * cw + c * s + x] = 0xFF30FF60u; }
}
// Alt+Enter / F11: borderless fullscreen on the window's monitor and back. F9: vsync (present paced by DWM composition).
static const unsigned WIN_STYLE = 0x10CF0000;   // WS_VISIBLE | WS_OVERLAPPEDWINDOW (resizable)
static bool g_nofps = false, g_full = false, g_vsync = true, g_resized = true; static RECT_ g_saved;
static void set_fullscreen(HW h, bool on) {
    if (on == g_full) return;
    if (on) {
        GetWindowRect(h, &g_saved);
        struct { unsigned sz; RECT_ mon, work; unsigned fl; } mi = {sizeof(mi), {}, {}, 0};
        GetMonitorInfoA(MonitorFromWindow(h, 2), &mi);
        SetWindowLongPtrA(h, -16, 0x90000000);   // WS_POPUP | WS_VISIBLE
        SetWindowPos(h, nullptr, mi.mon.l, mi.mon.t, mi.mon.r - mi.mon.l, mi.mon.b - mi.mon.t, 0x0220);   // FRAMECHANGED | NOOWNERZORDER
        ShowCursor(0);
    } else {
        SetWindowLongPtrA(h, -16, WIN_STYLE);
        SetWindowPos(h, nullptr, g_saved.l, g_saved.t, g_saved.r - g_saved.l, g_saved.b - g_saved.t, 0x0220);
        ShowCursor(1);
    }
    g_full = on; g_resized = true;
}
static void vsync_prop(HW h) { SetPropA(h, "gt5p_novsync", g_vsync ? nullptr : (void*)1); }   // read by the DLL's presenter (present.inc)
static LP __stdcall wndproc(HW h, unsigned m, WP w, LP l) {
    if (m == 0x0010) { rt_print("[EXIT] window closed by the user\n"); ExitProcess(0); }   // WM_CLOSE
    if (m == 0x0005) g_resized = true;                                                       // WM_SIZE: repaint the bars
    if ((m == 0x0104 && w == 0x0D && (l & (1 << 29))) || (m == 0x0100 && w == 0x7A)) { set_fullscreen(h, !g_full); return 0; }   // Alt+Enter, F11
    if (m == 0x0100 && w == 0x78) { g_vsync = !g_vsync; vsync_prop(h); rt_print(g_vsync ? "[WIN] vsync on\n" : "[WIN] vsync off\n"); return 0; }   // F9
    if (m == 0x0106 && w == 0x0D) return 0;                                                 // WM_SYSCHAR Alt+Enter: no beep
    return DefWindowProcA(h, m, w, l); }
static DWORD WINAPI window_thread(void*) {
    WNDCLASSA_ wc = {}; wc.proc = wndproc; wc.cls = "gt5p"; wc.cur = LoadCursorA(nullptr, (const char*)32512);
    RegisterClassA(&wc);
    SetProcessDPIAware();   // otherwise Windows bitmap-scales the window on high-DPI screens
    int sw = GetSystemMetrics(0), sh = GetSystemMetrics(1), cw = 1920, ch = 1080;   // largest 16:9 client that fits, up to 1:1
    { char b[32]; if (const char* sc = rt_option("--scale=", b, 32)) {          // --scale=1.5 (gt5p.ini scale=): client = 1280x720 * scale
        int x = 0, f = 0; bool frac = false; for (const char* p = sc; *p; p++) if (*p == '.') frac = true; else if (*p >= '0' && *p <= '9') { x = x * 10 + (*p - '0'); if (frac) f++; }
        int div = 1; while (f--) div *= 10; if (x > 0) { cw = 1280 * x / div; ch = 720 * x / div; } } }
    if (cw > sw - 40) { cw = sw - 40; ch = cw * 9 / 16; }
    if (ch > sh - 110) { ch = sh - 110; cw = ch * 16 / 9; }
    RECT_ r = {0, 0, cw, ch}; AdjustWindowRect(&r, 0x00CF0000, 0);
    int wx = (sw - (int)(r.r - r.l)) / 2, wy = (sh - 48 - (int)(r.b - r.t)) / 2; if (wx < 0) wx = 0; if (wy < 0) wy = 0;
    char bgb[8]; bool bg = rt_option("--bg=", bgb, 8) != nullptr;   // --bg=1 (test runs): off-screen, no taskbar button, never takes the focus
    if (bg) wx = -20000;
    HW win = CreateWindowExA(bg ? 0x08000080 : 0, "gt5p", "Gran Turismo 5 Prologue (native recompilation)", 0x10CF0000, wx, wy, r.r - r.l, r.b - r.t, nullptr, nullptr, nullptr, nullptr);
    HW dc = GetDC(win);
    for (const char* p = rt_cmdline(); *p; p++) {
        const char* k = "--fullscreen"; int i = 0; while (k[i] && p[i] == k[i]) i++; if (!k[i]) set_fullscreen(win, true);
        const char* k2 = "--novsync"; i = 0; while (k2[i] && p[i] == k2[i]) i++; if (!k2[i]) g_vsync = false;
        const char* k3 = "--nofps"; i = 0; while (k3[i] && p[i] == k3[i]) i++; if (!k3[i]) g_nofps = true; }
    vsync_prop(win);
    HANDLE dwm = LoadLibraryA("dwmapi.dll"); auto dwm_flush = dwm ? (long (__stdcall*)())GetProcAddress(dwm, "DwmFlush") : nullptr;
    uint32_t* px = (uint32_t*)VirtualAlloc(nullptr, 1920 * 1080 * 4, 0x3000, 4);
    HANDLE k32 = LoadLibraryA("kernel32.dll"); auto stay_awake = k32 ? (unsigned (__stdcall*)(unsigned))GetProcAddress(k32, "SetThreadExecutionState") : nullptr; unsigned long long awake = 0;
    uint32_t seen = 0, fps10 = 0, fseq = 0; unsigned long long ft = GetTickCount64();
    MSG_ msg;
    for (;;) {
        while (PeekMessageA(&msg, nullptr, 0, 0, 1)) DispatchMessageA(&msg);
        uint32_t seq = g_win_seq;
        { unsigned long long now = GetTickCount64();
          if (now - ft >= 1000) { fps10 = (uint32_t)((seq - fseq) * 10000ull / (now - ft)); fseq = seq; ft = now;
            // Windows does not count a controller as somebody being there and turned the screen off in the middle of a race: say so while the game is the window in front
            if (stay_awake && now - awake > 20000 && GetForegroundWindow() == win) { awake = now; stay_awake(3); }   // ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED: restarts both clocks once
            static int nl = 0; if (nl++ < 3600) { char b[24] = "[FPS] "; int k = 6, v = fps10 / 10; char d[8]; int m = 0;
                do { d[m++] = '0' + v % 10; v /= 10; } while (v && m < 8);
                while (m) b[k++] = d[--m];
                b[k++] = '.'; b[k++] = '0' + fps10 % 10; b[k++] = '\n'; b[k] = 0; rt_print(b); } } }
        if (seq != seen && GetPropA(win, "gt5p_dx")) seen = seq;   // the GPU DLL presents through its own swapchain
        if (seq != seen && g_win_ea) {
            seen = seq;
            uint32_t w = g_win_w, h = g_win_h, pitch = g_win_pitch, ea = g_win_ea;
            if (w > 1920) w = 1920; if (h > 1080) h = 1080;
            for (uint32_t y = 0; y < h; y++) {
                const uint32_t* s = (const uint32_t*)(g_mem + ea + y * pitch); uint32_t* d = px + y * w;
                for (uint32_t x = 0; x < w; x++) d[x] = __builtin_bswap32(s[x]) | 0xFF000000u;
            }
            if (!g_nofps) draw_fps(px, w, h, fps10);
            BMI bi = {40, (int)w, -(int)h, 1, 32, 0, 0, 0, 0, 0, 0};
            RECT_ cr; GetClientRect(win, &cr);
            int dw = cr.r, dh = (int)((long long)cr.r * h / w);                       // keep the picture's aspect: letterbox / pillarbox
            if (dh > cr.b) { dh = cr.b; dw = (int)((long long)cr.b * w / h); }
            int dx = (cr.r - dw) / 2, dy = (cr.b - dh) / 2;
            if (g_resized) { g_resized = false; PatBlt(dc, 0, 0, cr.r, dy, 0x42); PatBlt(dc, 0, dy + dh, cr.r, cr.b - dy - dh, 0x42);
                             PatBlt(dc, 0, 0, dx, cr.b, 0x42); PatBlt(dc, dx + dw, 0, cr.r - dx - dw, cr.b, 0x42); }   // BLACKNESS
            if (g_vsync && dwm_flush) dwm_flush();                                    // wait for the next composition: no tearing
            SetStretchBltMode(dc, (uint32_t)dw == w && (uint32_t)dh == h ? 3 : 4);   // HALFTONE when scaling
            StretchDIBits(dc, dx, dy, dw, dh, 0, 0, w, h, px, &bi, 0, 0x00CC0020);
            continue;                                                                 // a new frame may already be waiting
        }
        Sleep(g_vsync ? 2 : 8);
    }
}
extern "C" void window_start() {
    static volatile uint32_t started = 0;
    if (__atomic_exchange_n(&started, 1, __ATOMIC_SEQ_CST)) return;
    CreateThread(nullptr, 1 << 20, window_thread, nullptr, 0, nullptr);
}
