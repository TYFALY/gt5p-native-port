// Controllers in the launcher: Xbox and other XInput pads, and PlayStation, Switch and generic pads through the game's own reader (recomp/runtime/pad_hid.inc).
#include <windows.h>
#include "pad.h"
struct XPad { uint32_t packet; uint16_t buttons; uint8_t lt, rt; int16_t lx, ly, rx, ry; };
static void rt_print(const char*) {}
static void rt_print_hex(uint64_t, int) {}
static void rt_print_dec(uint64_t) {}
// the reader is written against the runtime's own small Windows header: the same calls with its types
static FARPROC GetProcAddress(void* m, const char* name) { return GetProcAddress((HMODULE)m, name); }
template <class O> static BOOL ReadFile(HANDLE h, void* b, DWORD n, DWORD* got, O* o) { return ReadFile(h, b, n, got, (OVERLAPPED*)o); }
template <class O> static BOOL WriteFile(HANDLE h, const void* b, DWORD n, DWORD* got, O* o) { return WriteFile(h, b, n, got, (OVERLAPPED*)o); }
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../recomp/runtime/pad_hid.inc"

static DWORD(WINAPI* g_get)(DWORD, void*);
// xinput.txt in the current folder = "buttons lt rt lx ly rx ry": a made-up pad for tests, like in the game
static bool test_pad(XPad& x) {
    static uint64_t t = 0; static bool have = false; static XPad v; uint64_t n = GetTickCount64(); if (n - t < 50) { x = v; return have; } t = n; have = false;
    HANDLE h = CreateFileA("xinput.txt", GENERIC_READ, 3, nullptr, OPEN_EXISTING, 0, nullptr); if (h == INVALID_HANDLE_VALUE) return false;
    char b[96]; DWORD k = 0; ReadFile(h, b, 95, &k, nullptr); CloseHandle(h); b[k] = 0; char* p = b; long f[5] = {}; for (long& i : f) i = strtol(p, &p, 0);
    v = {}; v.buttons = (uint16_t)f[0]; v.lx = (int16_t)f[3]; v.ly = (int16_t)f[4]; x = v; return have = true;
}
bool pad_read(PadState& s) {
    static bool once = false; if (!once) { once = true; hid_init(); HMODULE m = LoadLibraryW(L"xinput1_4.dll"); if (!m) m = LoadLibraryW(L"xinput9_1_0.dll"); if (m) g_get = (decltype(g_get))(void*)GetProcAddress(m, "XInputGetState"); }
    static int slot = -1, style = PAD_XBOX; static uint64_t scan = 0, xactive = 0; static XPad was; XPad x{}, y{}; bool hx = test_pad(x);
    if (!hx && g_get) { if (slot >= 0 && !g_get(slot, &x)) hx = true; else { slot = -1; uint64_t n = GetTickCount64(); if (n - scan >= 1000) { scan = n; for (int i = 0; i < 4 && !hx; i++) if (!g_get(i, &x)) { slot = i; hx = true; } } } }
    if (hx && (x.buttons != was.buttons || abs(x.lx - was.lx) > 6000 || abs(x.ly - was.ly) > 6000)) { was = x; xactive = GetTickCount64(); }
    unsigned long long hactive = 0; int hs = 0; bool hh = hid_get(y, hactive, hs) >= 0; if (!hx && !hh) return false;
    if (hh && (!hx || hactive > xactive)) { x = y; style = hs == PS_SWITCH ? PAD_SWITCH : hs == PS_XBOX ? PAD_XBOX : PAD_PLAYSTATION; } else style = PAD_XBOX;
    s.buttons = x.buttons; s.style = style; const int T = 16000;
    if (x.lx < -T && abs(x.lx) > abs(x.ly)) s.buttons |= PAD_LEFT; else if (x.lx > T && abs(x.lx) > abs(x.ly)) s.buttons |= PAD_RIGHT; else if (x.ly > T) s.buttons |= PAD_UP; else if (x.ly < -T) s.buttons |= PAD_DOWN;
    return true;
}
