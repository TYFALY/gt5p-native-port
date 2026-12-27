// cellPad: one DualShock 3 on port 0, driven from the host keyboard (GetAsyncKeyState) and any controller: XInput here, PlayStation,
// Switch Pro and other HID pads in pad_hid.inc. The device that gave input last is the active one; it also picks the button prompts
// the renderer shows (gpu/padicons.inc; --padicons=auto|ps|xbox|switch|keyboard, ini padicons).
// Keys: arrows = d-pad, Z/Enter = cross, X/Backspace = circle, A = square, S = triangle, Q/E = L1/R1,
// 1/3 = L2/R2, Space = start, Tab = select, W/A... are left stick: I/K/J/L = left stick.
#include "ppu.h"
#include "runtime.h"
#include "win_min.h"
#include "hle.h"

extern "C" __declspec(dllimport) short __stdcall GetAsyncKeyState(int vk);
extern "C" __declspec(dllimport) unsigned long long __stdcall GetTickCount64();
extern "C" __declspec(dllimport) unsigned long __stdcall GetFileAttributesA(const char*);
uint32_t gcm_flips(); uint32_t gcm_last_begin();
static bool autopress() { static unsigned long a = 0; static unsigned long long t = 0; unsigned long long n = GetTickCount64(); if (n - t > 1000) { t = n; a = GetFileAttributesA("autopress.txt"); } return a != 0xFFFFFFFFul && (gcm_flips() % 30) < 10; }
extern "C" __declspec(dllimport) void* __stdcall CreateFileA(const char*, unsigned long, unsigned long, void*, unsigned long, unsigned long, void*);
extern "C" __declspec(dllimport) int __stdcall ReadFile(void*, void*, unsigned long, unsigned long*, void*);
extern "C" __declspec(dllimport) int __stdcall CloseHandle(void*);
static char g_script[64]; static int g_script_n = -1;
static char script_tok() {
    if (g_script_n < 0) { g_script_n = 0; void* h = CreateFileA("autopress.txt", 0x80000000, 1, nullptr, 3, 0x80, nullptr); if ((long long)h != -1) { unsigned long got = 0; ReadFile(h, g_script, 63, &got, nullptr); CloseHandle(h); for (unsigned long i = 0; i < got; i++) if (g_script[i] > ' ') g_script[g_script_n++] = g_script[i]; } if (!g_script_n) { g_script[0] = 'R'; g_script[1] = 'C'; g_script_n = 2; } }
    static uint32_t t0 = 0; if (!t0 && gcm_last_begin() >= 200) t0 = gcm_flips() + 1; if (!t0) return 'N';
    return g_script[((gcm_flips() - t0) / 15) % (uint32_t)g_script_n];
}
static int autoslot() { return 0; }
// remote control: write "<seq> <keys> [flips]" to remote.txt in the cwd; each new seq holds those keys for that many flips
// (default 5). keys: C O R L U D S T as on the pad, Q = square, < > = left stick fully left/right, N = none; e.g. "7 C< 90".
static char g_remote[8];
static const char* remote_tok() {
    static unsigned long long t = 0; static int seq = -1; static uint32_t until = 0;
    unsigned long long n = GetTickCount64();
    if (n - t > 100) { t = n; void* h = CreateFileA("remote.txt", 0x80000000, 3, nullptr, 3, 0x80, nullptr);
        if ((long long)h != -1) { char b[48]; unsigned long got = 0; ReadFile(h, b, 47, &got, nullptr); CloseHandle(h);
            int v = 0; unsigned long i = 0; while (i < got && b[i] >= '0' && b[i] <= '9') v = v * 10 + (b[i++] - '0');
            if (i > 0 && i + 1 < got && b[i] == ' ' && v != seq) { seq = v; i++; int k = 0;
                while (i < got && b[i] > ' ' && k < 7) g_remote[k++] = b[i++];
                g_remote[k] = 0; uint32_t f = 0;
                if (i < got && b[i] == ' ') for (i++; i < got && b[i] >= '0' && b[i] <= '9'; i++) f = f * 10 + (b[i] - '0');
                until = gcm_flips() + (f ? f : 5); } } }
    return gcm_flips() <= until ? g_remote : "";
}
#include "debug.h"
extern GtDbg g_dbg;
extern "C" __declspec(dllimport) void* __stdcall GetForegroundWindow(); extern "C" __declspec(dllimport) unsigned long __stdcall GetCurrentProcessId(); extern "C" __declspec(dllimport) unsigned long __stdcall GetWindowThreadProcessId(void*, unsigned long*);
static bool in_front() { unsigned long pid = 0; void* w = GetForegroundWindow(); if (w) GetWindowThreadProcessId(w, &pid); return pid == GetCurrentProcessId(); }   // keys typed into another program are not for the game
static bool key(int vk) { return !g_dbg.menu && in_front() && (GetAsyncKeyState(vk) & 0x8000) != 0; }

// XInput controller (first connected one). Mapping: A cross, B circle, X square, Y triangle, LB/RB L1/R1, sticks, LS/RS L3/R3,
// Start/Back. Triggers: default = GT5P's own scheme, RT -> Cross pressure (gas), LT -> Square pressure (brake);
// --padmap=ps3 sends them to R2/L2 instead. Vibration from cellPadSetActDirect.
extern "C" __declspec(dllimport) void* __stdcall LoadLibraryA(const char*);
extern "C" __declspec(dllimport) void* __stdcall GetProcAddress(void*, const char*);
static bool has_arg(const char* a) {
    for (const char* p = rt_cmdline(); *p; p++) { int i = 0; while (a[i] && p[i] == a[i]) i++; if (!a[i]) return true; }
    return false;
}
struct XPad { uint32_t packet; uint16_t buttons; uint8_t lt, rt; int16_t lx, ly, rx, ry; };
typedef unsigned long (__stdcall* XGetState)(unsigned long, XPad*);
typedef unsigned long (__stdcall* XSetState)(unsigned long, uint16_t*);
static XGetState g_xget; static XSetState g_xset; static int g_xslot = -1; static bool g_ps3map;
#include "pad_hid.inc"
static void xinput_init() {
    static bool done = false; if (done) return; done = true;
    g_ps3map = has_arg("--padmap=ps3"); hid_init();
    void* h = LoadLibraryA("xinput1_4.dll"); if (!h) h = LoadLibraryA("xinput9_1_0.dll"); if (!h) return;
    g_xget = (XGetState)GetProcAddress(h, "XInputGetState"); g_xset = (XSetState)GetProcAddress(h, "XInputSetState");
}
// Virtual controller for tests: xinput.txt in the cwd = "buttons lt rt lx ly rx ry" (decimal, XInput units, buttons may be 0x..).
// Read every 100 ms; when present it replaces the physical pad, so the whole XInput mapping can be checked without hardware.
static bool g_vpad;
static bool vpad_read(XPad& x) {
    static unsigned long long t = 0; static bool have = false; static XPad v;
    unsigned long long n = GetTickCount64();
    if (n - t >= 100) { t = n; have = false;
        void* h = CreateFileA("xinput.txt", 0x80000000, 3, nullptr, 3, 0x80, nullptr);
        if ((long long)h != -1) { char b[96]; unsigned long got = 0; ReadFile(h, b, 95, &got, nullptr); CloseHandle(h); b[got] = 0;
            long f[7] = {0}; int k = 0; const char* q = b;
            while (*q && k < 7) { while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++; if (!*q) break;
                bool neg = *q == '-'; if (neg) q++; long val = 0;
                if (q[0] == '0' && (q[1] == 'x' || q[1] == 'X')) { q += 2; for (;; q++) { int d = *q >= '0' && *q <= '9' ? *q - '0' : (*q | 32) >= 'a' && (*q | 32) <= 'f' ? (*q | 32) - 'a' + 10 : -1; if (d < 0) break; val = val * 16 + d; } }
                else for (; *q >= '0' && *q <= '9'; q++) val = val * 10 + (*q - '0');
                f[k++] = neg ? -val : val; while (*q && *q != ' ' && *q != '\t' && *q != '\n') q++; }
            if (k) { v.packet = (uint32_t)n; v.buttons = (uint16_t)f[0]; v.lt = (uint8_t)f[1]; v.rt = (uint8_t)f[2];
                v.lx = (int16_t)f[3]; v.ly = (int16_t)f[4]; v.rx = (int16_t)f[5]; v.ry = (int16_t)f[6]; have = true; } } }
    g_vpad = have; if (have) x = v; return have;
}
static bool xinput_read(XPad& x) {
    if (vpad_read(x)) return true;
    if (!g_xget) return false;
    static unsigned long long t = 0; unsigned long long n = GetTickCount64();
    if (g_xslot >= 0 && g_xget(g_xslot, &x) == 0) return true;
    if (n - t < 1000) return false;          // a missing controller costs a lot to poll; rescan once a second
    t = n; g_xslot = -1;
    for (int i = 0; i < 4; i++) if (g_xget(i, &x) == 0) { g_xslot = i; return true; }
    return false;
}
// The pad to read this frame: the XInput one or a HID one, whichever gave input last; `keys` = a mapped key is down.
// Also tells the renderer which prompts to draw.
static int g_hid_active = -1;
static void pad_style(int style) {
    static int forced = -2, shown = -1;
    if (forced == -2) {
        forced = -1; static char buf[16]; const char* v = rt_option("--padicons=", buf, sizeof buf);
        if (v) forced = has_text(v, "xbox") ? PS_XBOX : has_text(v, "switch") ? PS_SWITCH : has_text(v, "key") ? PS_KEYBOARD : has_text(v, "ps") ? PS_PLAYSTATION : -1;
    }
    if (forced >= 0) style = forced;
    if (style == shown) return;
    static void (*set)(int); static HANDLE (__stdcall* module)(const char*);
    if (!set) {
        if (!module) module = (HANDLE (__stdcall*)(const char*))GetProcAddress(LoadLibraryA("kernel32.dll"), "GetModuleHandleA");
        HANDLE dll = module ? module("gt5p_gpu.dll") : nullptr; if (dll) set = (void (*)(int))GetProcAddress(dll, "gpu_padstyle");
        if (!set) return;
    }
    shown = style; set(style);
    static int n; if (n++ < 200) rt_print(style == PS_XBOX ? "[PAD] prompts: xbox\n" : style == PS_SWITCH ? "[PAD] prompts: switch\n" : style == PS_KEYBOARD ? "[PAD] prompts: keyboard\n" : "[PAD] prompts: playstation\n");
}
static bool pad_read(XPad& x, bool keys) {
    static unsigned long long t_key, t_xi; static XPad seen; static bool had;
    unsigned long long now = GetTickCount64();
    if (keys) t_key = now;
    XPad xi; bool have_xi = xinput_read(xi);
    if (have_xi) {
        if (!had) seen = xi;
        if (pad_moved(xi, seen)) { t_xi = now; seen = xi; }
        pad_follow(seen, xi);
    } else t_xi = 0;
    had = have_xi;
    XPad hx; unsigned long long t_hid = 0; int hstyle = 0, h = hid_get(hx, t_hid, hstyle);
    bool use_hid = h >= 0 && (!have_xi || t_hid > t_xi);
    g_hid_active = use_hid ? h : -1;
    unsigned long long t_pad = use_hid ? t_hid : t_xi;
    int style = (!have_xi && h < 0) || (t_key > t_pad) ? PS_KEYBOARD : use_hid ? hstyle : PS_XBOX;
    pad_style(style);
    if (use_hid) x = hx; else if (have_xi) x = xi;
    return use_hid || have_xi;
}
static uint8_t stick(int v, bool inv) {      // -32768..32767 -> 0..255 with a small dead zone, PS3 y grows downward
    if (inv) v = -v - 1; if (v > -2500 && v < 2500) return 0x80;
    int r = (v + 32768) >> 8; return (uint8_t)(r < 0 ? 0 : r > 255 ? 255 : r);
}
static bool g_pad_init = false;

static void h_PadInit(PPUContext& c, uint8_t*) { g_pad_init = true; c.r[3] = 0; }
static void h_PadEnd(PPUContext& c, uint8_t*) { g_pad_init = false; c.r[3] = 0; }
static void h_ok(PPUContext& c, uint8_t*) { c.r[3] = 0; }
static void h_PadGetInfo(PPUContext& c, uint8_t* m) {          // CellPadInfo: arrays are CELL_MAX_PADS (127) long
    uint32_t p = (uint32_t)c.r[3]; __builtin_memset(m + p, 0, 0x290);
    st32(m, p, 7); st32(m, p + 4, 1); st32(m, p + 8, 0);
    st16(m, p + 12, 0x054C);               // vendor_id[0] (Sony)
    st16(m, p + 12 + 254, 0x0268);         // product_id[0] (DualShock 3)
    m[p + 12 + 508] = 1;                   // status[0] = connected
    c.r[3] = 0;
}
static void h_PadGetInfo2(PPUContext& c, uint8_t* m) {         // CellPadInfo2
    uint32_t p = (uint32_t)c.r[3]; __builtin_memset(m + p, 0, 0x80);
    st32(m, p, 7); st32(m, p + 4, 1); st32(m, p + 8, 0);
    st32(m, p + 12, 1);                    // port_status[0]: connected
    st32(m, p + 12 + 28, 0);               // port_setting
    st32(m, p + 12 + 56, 0x13);            // capability: PS3 spec, press mode, actuator
    st32(m, p + 12 + 84, 0);               // device type: standard
    c.r[3] = 0;
}
void rt_script_poll(PPUContext& c, uint8_t* m);
// vibration = what the game asks for and what the tyres do (runtime/drive.inc rt_feel: low byte fine buzz near the limit of grip, next byte strong: locked wheel, flat tyre, grass)
uint32_t rt_feel(); static uint8_t g_rum_s, g_rum_l;
static void feel_out() {
    const uint32_t f = rt_feel(); const uint8_t s = (uint8_t)f, l = (uint8_t)(f >> 8); static uint32_t was; static unsigned long long t; const unsigned long long now = GetTickCount64(); const bool hid = g_hid_active >= 0;
    const uint8_t big = l > g_rum_l ? l : g_rum_l; const uint32_t key = (uint32_t)(g_rum_s ? 1 : 0) | (uint32_t)(s & 0xF0) << 4 | (uint32_t)(big & 0xF8) << 16 | (uint32_t)hid << 24; if (key == was || now - t < 30) return; was = key; t = now;
    hid_rumble(g_hid_active, hid ? (g_rum_s || s > 90) : 0, hid ? (big > s / 3 ? big : s / 3) : 0);
    if (g_xset && g_xslot >= 0 && !g_vpad) { uint16_t v[2] = {(uint16_t)(hid ? 0 : big * 257), (uint16_t)(hid ? 0 : g_rum_s ? 0xC000 : s * 257)}; g_xset(g_xslot, v); }
}
static void h_PadGetData(PPUContext& c, uint8_t* m) {
    rt_script_poll(c, m);   // debug: page jumps etc., once per frame on the game's main thread
    uint32_t port = (uint32_t)c.r[3], p = (uint32_t)c.r[4];
    __builtin_memset(m + p, 0, 4 + 48);
    if (port != 0) { st32(m, p, 0); c.r[3] = 0; return; }
    uint16_t d1 = 0, d2 = 0;
    if (key(0x25)) d1 |= 0x80; if (key(0x28)) d1 |= 0x40; if (key(0x27)) d1 |= 0x20; if (key(0x26)) d1 |= 0x10;   // left down right up
    if (key(0x20)) d1 |= 0x08; if (key(0x09)) d1 |= 0x01;                                                            // start select
    if (key('1')) d2 |= 1; if (key('3')) d2 |= 2; if (key('Q')) d2 |= 4; if (key('E')) d2 |= 8;
    if (key('S')) d2 |= 0x10; if (key('X') || key(0x08)) d2 |= 0x20; if (key('Z') || key(0x0D)) d2 |= 0x40; if (key('A')) d2 |= 0x80;
    bool keys = d1 || d2; if (key('J') || key('L') || key('I') || key('K')) keys = true;   // the real keyboard, before any injected input
    uint16_t lx = 0x80, ly = 0x80;
    {   char one[2] = {0, 0}; const char* ks = remote_tok();
        if (!*ks && autopress()) { one[0] = script_tok(); ks = one; }
        (void)autoslot();
        for (; *ks; ks++) switch (*ks) {
            case 'C': d2 |= 0x40; break; case 'O': d2 |= 0x20; break; case 'T': d2 |= 0x10; break; case 'Q': d2 |= 0x80; break;
            case 'R': d1 |= 0x20; break; case 'L': d1 |= 0x80; break; case 'U': d1 |= 0x10; break; case 'D': d1 |= 0x40; break;
            case 'S': d1 |= 0x08; break; case 'E': d1 |= 0x01; break; case '<': lx = 0x00; break; case '>': lx = 0xFF; break; } }
    if (g_dbg.on && gcm_flips() <= g_dbg.pad_until) { d1 |= (uint16_t)g_dbg.pad_d1; d2 |= (uint16_t)g_dbg.pad_d2; if (g_dbg.pad_sticks_on) { lx = g_dbg.pad_stick[2]; ly = g_dbg.pad_stick[3]; } }   // debug pipe input
    d2 |= 0x0100;
    if (key('J')) lx = 0x00; if (key('L')) lx = 0xFF; if (key('I')) ly = 0x00; if (key('K')) ly = 0xFF;
    uint16_t rx = 0x80, ry = 0x80; uint8_t pr[12] = {0};      // pressure override (0 = derive from the digital bit)
    xinput_init(); XPad x; feel_out();
    if (g_dbg.wheel_on) {   // a steering wheel (gpu/wheel.inc)
        const int wx = (g_dbg.wheel_x + 32768) >> 8; lx = (uint16_t)(wx < 0 ? 0 : wx > 255 ? 255 : wx); const uint16_t w = g_dbg.wheel_btn; keys = true;
        if (w & 1) d1 |= 0x10; if (w & 2) d1 |= 0x40; if (w & 4) d1 |= 0x80; if (w & 8) d1 |= 0x20; if (w & 0x10) d1 |= 0x08; if (w & 0x20) d1 |= 0x01; if (w & 0x40) d1 |= 0x02; if (w & 0x80) d1 |= 0x04;
        if (w & 0x0100) d2 |= 0x04; if (w & 0x0200) d2 |= 0x08; if (w & 0x1000) d2 |= 0x40; if (w & 0x2000) d2 |= 0x20; if (w & 0x4000) d2 |= 0x80; if (w & 0x8000) d2 |= 0x10;
        if (g_dbg.wheel_gas) { d2 |= 0x40; if (!(w & 0x1000)) pr[6] = g_dbg.wheel_gas; } if (g_dbg.wheel_brake) { d2 |= 0x80; if (!(w & 0x4000)) pr[7] = g_dbg.wheel_brake; }
    }
    if (pad_read(x, keys)) {
        uint16_t w = x.buttons;
        if (w & 0x0001) d1 |= 0x10; if (w & 0x0002) d1 |= 0x40; if (w & 0x0004) d1 |= 0x80; if (w & 0x0008) d1 |= 0x20;
        if (w & 0x0010) d1 |= 0x08; if (w & 0x0020) d1 |= 0x01; if (w & 0x0040) d1 |= 0x02; if (w & 0x0080) d1 |= 0x04;
        if (w & 0x0100) d2 |= 0x04; if (w & 0x0200) d2 |= 0x08;
        if (w & 0x1000) d2 |= 0x40; if (w & 0x2000) d2 |= 0x20; if (w & 0x4000) d2 |= 0x80; if (w & 0x8000) d2 |= 0x10;
        uint8_t l = stick(x.lx, false), u = stick(x.ly, true);
        if (l != 0x80) lx = l; if (u != 0x80) ly = u;
        rx = stick(x.rx, false); ry = stick(x.ry, true);
        uint8_t lt = x.lt > 8 ? x.lt : 0, rt = x.rt > 8 ? x.rt : 0;
        if (g_ps3map) { if (lt) { d2 |= 1; pr[10] = lt; } if (rt) { d2 |= 2; pr[11] = rt; } }
        else { if (rt) { d2 |= 0x40; if (!(w & 0x1000)) pr[6] = rt; } if (lt) { d2 |= 0x80; if (!(w & 0x4000)) pr[7] = lt; } }
    }
    uint16_t b[24] = {0};
    b[1] = 0x007C;          // pad code 7 in bits 4-7, data length in words/2 (0xC -> 24 words)
    { extern void (*g_mp_left)(); static uint32_t was; uint32_t now = (d1 & 0x08) | (d2 & 0xF0); if ((now & ~was) && g_mp_left) g_mp_left(); was = now; }   // a press on My Page may open another page: no launcher picture this time
    b[2] = d1; b[3] = d2; b[4] = rx; b[5] = ry; b[6] = lx; b[7] = ly;
    b[8] = (d1 & 0x20) ? 0xFF : 0; b[9] = (d1 & 0x80) ? 0xFF : 0; b[10] = (d1 & 0x10) ? 0xFF : 0; b[11] = (d1 & 0x40) ? 0xFF : 0;
    b[12] = (d2 & 0x10) ? 0xFF : 0; b[13] = (d2 & 0x20) ? 0xFF : 0; b[14] = (d2 & 0x40) ? 0xFF : 0; b[15] = (d2 & 0x80) ? 0xFF : 0;
    b[16] = (d2 & 4) ? 0xFF : 0; b[17] = (d2 & 8) ? 0xFF : 0; b[18] = (d2 & 1) ? 0xFF : 0; b[19] = (d2 & 2) ? 0xFF : 0;
    for (int i = 0; i < 12; i++) if (pr[i]) b[8 + i] = pr[i];
    b[20] = 0x01FF; b[21] = 0x01FF; b[22] = 0x0200; b[23] = 0x0200;
    st32(m, p, 24);
    for (int i = 0; i < 24; i++) st16(m, p + 4 + 2 * i, b[i]);
    c.r[3] = 0;
}
static void h_PadGetCaps(PPUContext& c, uint8_t* m) {
    uint32_t p = (uint32_t)c.r[4]; __builtin_memset(m + p, 0, 0x80); st32(m, p, 0x13); c.r[3] = 0;   // PS3 conformity | press mode | actuator (rumble is gated on 0x10)
}
// cellPadSetActDirect(port, CellPadActParam*): motor[0] small on/off, motor[1] large 0..255
static void h_PadSetActDirect(PPUContext& c, uint8_t* m) {
    uint32_t p = (uint32_t)c.r[4]; xinput_init();
    { static int n = 0; static uint8_t l0 = 0, l1 = 0; if (p && (m[p] != l0 || m[p + 1] != l1) && n < 40) { n++; l0 = m[p]; l1 = m[p + 1];
        rt_print("[RUMBLE] port "); rt_print_dec(c.r[3]); rt_print(" small "); rt_print_dec(m[p]); rt_print(" large "); rt_print_dec(m[p + 1]);
        rt_print(g_hid_active >= 0 ? " -> HID\n" : g_xslot >= 0 ? " -> XInput\n" : " (no controller)\n"); } }
    if (c.r[3] == 0 && p) {
        bool hid = g_hid_active >= 0; g_rum_s = m[p]; g_rum_l = m[p + 1];
        hid_rumble(g_hid_active, hid ? m[p] : 0, hid ? m[p + 1] : 0);
        if (g_xset && g_xslot >= 0 && !g_vpad) { uint16_t v[2] = { (uint16_t)(hid ? 0 : m[p + 1] * 257), (uint16_t)(!hid && m[p] ? 0xC000 : 0) }; g_xset(g_xslot, v); }
    }
    c.r[3] = 0;
}
extern const HleReg g_pad_handlers[] = {
    {"cellPadSetActDirect", h_PadSetActDirect},
    {"cellPadInit", h_PadInit}, {"cellPadEnd", h_PadEnd}, {"cellPadGetInfo", h_PadGetInfo}, {"cellPadGetInfo2", h_PadGetInfo2},
    {"cellPadGetData", h_PadGetData}, {"cellPadClearBuf", h_ok}, {"cellPadSetPressMode", h_ok}, {"cellPadSetSensorMode", h_ok},
    {"cellPadInfoPressMode", h_ok}, {"cellPadInfoSensorMode", h_ok}, {"cellPadGetCapabilityInfo", h_PadGetCaps},
};
extern const size_t g_pad_handler_count = sizeof(g_pad_handlers) / sizeof(g_pad_handlers[0]);
