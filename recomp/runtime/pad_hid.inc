// Controllers that are not XInput, read straight from their HID reports on a background thread: DualShock 4, DualSense / Edge (USB and
// Bluetooth), Switch Pro (USB and Bluetooth), DualShock 3 behind a standard HID driver, and any other HID gamepad or joystick.
// Every device is turned into the XInput-shaped XPad (bottom face button = A = cross, whatever is printed on it), so pad.cpp treats all
// pads alike. Plug and unplug at any time: the thread looks for devices once a second; the game thread only copies the finished state.
// Tests without hardware: hidtest.txt in the cwd = "vvvv:pppp [bt] hex bytes of one input report" goes through the same parser.

enum { HK_DS4, HK_DS5, HK_SWITCH, HK_DS3, HK_GENERIC };
enum { PS_PLAYSTATION, PS_XBOX, PS_SWITCH, PS_KEYBOARD };   // prompt styles, same numbers as in gpu/padicons.inc

struct HidOver { uintptr_t a, b; DWORD off, offh; void* ev; };
struct HidCaps { uint16_t usage, page, inlen, outlen, featlen, rsv[17], nlink, nbtn, nval, rest[7]; };
struct HidValCap { uint16_t page; uint8_t rid, alias; uint16_t bitfield, link, linkusage, linkpage; uint8_t is_range, sr, dr, absolute, hasnull, r0; uint16_t bitsize, count, r1[5]; DWORD uexp, units; int32_t lmin, lmax, pmin, pmax; uint16_t usage, usage_max, r2[6]; };
struct HidDev {
    void* h; uint16_t vid, pid; int kind; bool bt, test, pending; uint64_t path;
    HidOver ov, wov; uint8_t in[1024], out[1024]; uint16_t inlen, outlen, featlen;
    void* pre; HidValCap vals[32]; uint16_t nvals;
    XPad x; bool have; unsigned long long active;          // active: time of the last real input
    XPad seen;                                             // state at that time
    uint16_t cal[4][3]; bool have_cal[2];                  // switch: lx ly rx ry = {min below, centre, max above}
    uint8_t seq; int init_step; unsigned long long init_t, rumble_t; uint8_t rs, rl;   // rumble already sent
};
enum { HID_MAX = 5, HID_TEST = 4 };
static HidDev g_hid[HID_MAX]; static SRWLOCK g_hid_lock; static void* g_hid_wake;
static volatile uint8_t g_hid_want_s, g_hid_want_l; static volatile int g_hid_rumble_dev = -1; static int g_hid_logs;

static struct {
    void (__stdcall* guid)(void*); int (__stdcall* attr)(void*, void*); int (__stdcall* prep)(void*, void**); int (__stdcall* unprep)(void*);
    int (__stdcall* getfeat)(void*, void*, DWORD); int (__stdcall* setfeat)(void*, void*, DWORD);
    long (__stdcall* caps)(void*, HidCaps*); long (__stdcall* valcaps)(int, HidValCap*, uint16_t*, void*);
    long (__stdcall* usages)(int, uint16_t, uint16_t, uint16_t*, DWORD*, void*, void*, DWORD);
    long (__stdcall* usageval)(int, uint16_t, uint16_t, uint16_t, DWORD*, void*, void*, DWORD);
    void* (__stdcall* classdevs)(const void*, const char*, void*, DWORD); int (__stdcall* enumif)(void*, void*, const void*, DWORD, void*);
    int (__stdcall* detail)(void*, void*, void*, DWORD, DWORD*, void*); int (__stdcall* destroy)(void*);
    int (__stdcall* overlapped)(void*, HidOver*, DWORD*, int); int (__stdcall* cancel)(void*); DWORD (__stdcall* waitany)(DWORD, void* const*, int, DWORD);
    int (__stdcall* reset)(void*); DWORD (__stdcall* error)();
} H;

static void hid_log_dev(const HidDev& d, const char* what) {
    if (g_hid_logs >= 400) return; g_hid_logs++;
    rt_print("[HID] "); rt_print_hex(d.vid, 4); rt_print(":"); rt_print_hex(d.pid, 4); rt_print(d.test ? " test" : ""); rt_print(d.bt ? " bt " : " usb "); rt_print(what); rt_print("\n");
}
static void hid_log_state(const HidDev& d) {
    if (g_hid_logs >= 400) return; g_hid_logs++;
    auto s = [](int v) { if (v < 0) { rt_print("-"); v = -v; } rt_print_dec((uint64_t)v); };
    rt_print("[PAD] hid "); rt_print_hex(d.vid, 4); rt_print(":"); rt_print_hex(d.pid, 4); rt_print(d.bt ? " bt" : " usb");
    rt_print(" buttons "); rt_print_hex(d.x.buttons, 4); rt_print(" lt "); s(d.x.lt); rt_print(" rt "); s(d.x.rt);
    rt_print(" lx "); s(d.x.lx); rt_print(" ly "); s(d.x.ly); rt_print(" rx "); s(d.x.rx); rt_print(" ry "); s(d.x.ry); rt_print("\n");
}
static int hid_kind(uint16_t vid, uint16_t pid) {
    if (vid == 0x054C && (pid == 0x05C4 || pid == 0x09CC || pid == 0x0BA0)) return HK_DS4;
    if (vid == 0x054C && (pid == 0x0CE6 || pid == 0x0DF2)) return HK_DS5;
    if (vid == 0x054C && pid == 0x0268) return HK_DS3;
    if (vid == 0x057E && pid == 0x2009) return HK_SWITCH;
    return HK_GENERIC;
}
static int hid_style(const HidDev& d) { return d.vid == 0x057E ? PS_SWITCH : d.vid == 0x045E ? PS_XBOX : PS_PLAYSTATION; }

// ---- input reports -> XPad
static int16_t axis8(uint8_t v) { return (int16_t)(v * 257 - 32768); }
static int16_t flip16(int16_t v) { return (int16_t)(-v - 1); }
static uint16_t hat_bits(int h) { static const uint8_t m[8] = {1, 9, 8, 10, 2, 6, 4, 5}; return h >= 0 && h < 8 ? m[h] : 0; }
// the three bytes of a DualShock 4 / DualSense: hat + face, shoulders, system
static uint16_t sony_buttons(uint8_t a, uint8_t b) {
    uint16_t w = hat_bits(a & 15);
    if (a & 0x10) w |= 0x4000; if (a & 0x20) w |= 0x1000; if (a & 0x40) w |= 0x2000; if (a & 0x80) w |= 0x8000;
    if (b & 0x01) w |= 0x0100; if (b & 0x02) w |= 0x0200; if (b & 0x10) w |= 0x0020; if (b & 0x20) w |= 0x0010; if (b & 0x40) w |= 0x0040; if (b & 0x80) w |= 0x0080;
    return w;
}
static void sony_fill(XPad& x, const uint8_t* stick4, uint8_t face, uint8_t shoulder, uint8_t l2, uint8_t r2) {
    x.lx = axis8(stick4[0]); x.ly = flip16(axis8(stick4[1])); x.rx = axis8(stick4[2]); x.ry = flip16(axis8(stick4[3]));
    x.buttons = sony_buttons(face, shoulder); x.lt = l2; x.rt = r2;
    if ((shoulder & 4) && !l2) x.lt = 255; if ((shoulder & 8) && !r2) x.rt = 255;
}
static bool parse_ds4(HidDev& d, const uint8_t* b, DWORD n, XPad& x) {
    const uint8_t* p;
    if (b[0] == 0x01 && n >= 10) p = b + 1;                              // USB, or the short Bluetooth report
    else if (b[0] >= 0x11 && b[0] <= 0x19 && n >= 12) p = b + 3;         // Bluetooth full report
    else return false;
    sony_fill(x, p, p[4], p[5], p[7], p[8]); return true;
}
static bool parse_ds5(HidDev& d, const uint8_t* b, DWORD n, XPad& x) {
    if (b[0] == 0x31 && n >= 12) { sony_fill(x, b + 2, b[9], b[10], b[6], b[7]); return true; }          // Bluetooth full
    if (b[0] == 0x01 && d.bt && n >= 10) { sony_fill(x, b + 1, b[5], b[6], b[8], b[9]); return true; }    // Bluetooth short (DualShock 4 layout)
    if (b[0] == 0x01 && n >= 11) { sony_fill(x, b + 1, b[8], b[9], b[5], b[6]); return true; }           // USB
    return false;
}
static bool parse_ds3(HidDev& d, const uint8_t* b, DWORD n, XPad& x) {
    if (b[0] != 0x01 || n < 20) return false;
    uint16_t w = 0;
    if (b[2] & 0x01) w |= 0x0020; if (b[2] & 0x02) w |= 0x0040; if (b[2] & 0x04) w |= 0x0080; if (b[2] & 0x08) w |= 0x0010;
    if (b[2] & 0x10) w |= 0x0001; if (b[2] & 0x20) w |= 0x0008; if (b[2] & 0x40) w |= 0x0002; if (b[2] & 0x80) w |= 0x0004;
    if (b[3] & 0x04) w |= 0x0100; if (b[3] & 0x08) w |= 0x0200; if (b[3] & 0x10) w |= 0x8000; if (b[3] & 0x20) w |= 0x2000; if (b[3] & 0x40) w |= 0x1000; if (b[3] & 0x80) w |= 0x4000;
    x.buttons = w; x.lx = axis8(b[6]); x.ly = flip16(axis8(b[7])); x.rx = axis8(b[8]); x.ry = flip16(axis8(b[9])); x.lt = b[18]; x.rt = b[19]; return true;
}
static void sw_cal_default(HidDev& d) { for (auto& c : d.cal) { c[0] = 1500; c[1] = 2048; c[2] = 1500; } d.have_cal[0] = d.have_cal[1] = false; }
static void sw_cal_set(HidDev& d, int stick, const uint8_t* p, bool user) {   // 9 bytes of stick calibration from SPI flash
    if (d.have_cal[stick] && !user) return;
    uint16_t v[6]; for (int i = 0; i < 3; i++) { v[2 * i] = (uint16_t)(p[3 * i] | ((p[3 * i + 1] & 15) << 8)); v[2 * i + 1] = (uint16_t)((p[3 * i + 1] >> 4) | (p[3 * i + 2] << 4)); }
    int mx = stick ? 4 : 0, ce = stick ? 0 : 2, mn = stick ? 2 : 4;          // left: above, centre, below; right: centre, below, above
    for (int a = 0; a < 2; a++) {
        uint16_t c = v[ce + a], lo = v[mn + a], hi = v[mx + a];
        if (c < 1000 || c > 3100 || lo < 400 || lo > 2400 || hi < 400 || hi > 2400) return;   // blank or implausible: keep the defaults
    }
    for (int a = 0; a < 2; a++) { uint16_t* c = d.cal[2 * stick + a]; c[0] = v[mn + a]; c[1] = v[ce + a]; c[2] = v[mx + a]; }
    if (user) d.have_cal[stick] = true;
    hid_log_dev(d, user ? (stick ? "right stick: user calibration" : "left stick: user calibration") : (stick ? "right stick: factory calibration" : "left stick: factory calibration"));
}
static int16_t sw_axis(const uint16_t* c, int raw) {
    int v = raw - c[1]; int r = v < 0 ? c[0] : c[2]; if (r < 100) r = 1500;
    v = v * 32767 / (r * 9 / 10);                      // full deflection a little before the measured stop
    return (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
}
static bool parse_switch(HidDev& d, const uint8_t* b, DWORD n, XPad& x) {
    if (b[0] == 0x21 && n >= 20 && b[14] == 0x10 && (b[13] & 0x80) && n >= 20u + b[19]) {     // SPI flash read reply
        uint32_t at = b[15] | (b[16] << 8) | (b[17] << 16) | ((uint32_t)b[18] << 24); const uint8_t* q = b + 20;
        if (at == 0x603D && b[19] >= 18) { sw_cal_set(d, 0, q, false); sw_cal_set(d, 1, q + 9, false); }
        if (at == 0x8010 && b[19] >= 22) { if (q[0] == 0xB2 && q[1] == 0xA1) sw_cal_set(d, 0, q + 2, true); if (q[11] == 0xB2 && q[12] == 0xA1) sw_cal_set(d, 1, q + 13, true); }
    }
    uint16_t w = 0;
    if ((b[0] == 0x30 || b[0] == 0x21 || b[0] == 0x31) && n >= 12) {
        uint8_t r = b[3], s = b[4], l = b[5];
        if (r & 0x01) w |= 0x4000; if (r & 0x02) w |= 0x8000; if (r & 0x04) w |= 0x1000; if (r & 0x08) w |= 0x2000; if (r & 0x40) w |= 0x0200;   // Y X B A R: by position
        if (s & 0x01) w |= 0x0020; if (s & 0x02) w |= 0x0010; if (s & 0x04) w |= 0x0080; if (s & 0x08) w |= 0x0040;
        if (l & 0x01) w |= 0x0002; if (l & 0x02) w |= 0x0001; if (l & 0x04) w |= 0x0008; if (l & 0x08) w |= 0x0004; if (l & 0x40) w |= 0x0100;
        x.buttons = w; x.rt = (r & 0x80) ? 255 : 0; x.lt = (l & 0x80) ? 255 : 0;
        x.lx = sw_axis(d.cal[0], b[6] | ((b[7] & 15) << 8)); x.ly = sw_axis(d.cal[1], (b[7] >> 4) | (b[8] << 4));
        x.rx = sw_axis(d.cal[2], b[9] | ((b[10] & 15) << 8)); x.ry = sw_axis(d.cal[3], (b[10] >> 4) | (b[11] << 4));
        return true;
    }
    if (b[0] == 0x3F && n >= 12) {                       // the simple report a Bluetooth pad sends before full mode is set
        if (b[1] & 0x01) w |= 0x1000; if (b[1] & 0x02) w |= 0x2000; if (b[1] & 0x04) w |= 0x4000; if (b[1] & 0x08) w |= 0x8000; if (b[1] & 0x10) w |= 0x0100; if (b[1] & 0x20) w |= 0x0200;
        if (b[2] & 0x01) w |= 0x0020; if (b[2] & 0x02) w |= 0x0010; if (b[2] & 0x04) w |= 0x0040; if (b[2] & 0x08) w |= 0x0080;
        x.buttons = w | hat_bits(b[3]); x.lt = (b[1] & 0x40) ? 255 : 0; x.rt = (b[1] & 0x80) ? 255 : 0;
        auto a = [&](int i) { return (int16_t)((int)(b[i] | (b[i + 1] << 8)) - 32768); };
        x.lx = a(4); x.ly = flip16(a(6)); x.rx = a(8); x.ry = flip16(a(10)); return true;
    }
    return false;
}
static bool parse_generic(HidDev& d, const uint8_t* b, DWORD n, XPad& x) {
    if (!d.pre) return false;
    uint16_t list[64]; DWORD cnt = 64; uint32_t btn = 0;
    if (H.usages(0, 9, 0, list, &cnt, d.pre, (void*)b, n) == 0x00110000) for (DWORD i = 0; i < cnt; i++) if (list[i] >= 1 && list[i] <= 32) btn |= 1u << (list[i] - 1);
    int16_t ax[6] = {0}; bool has[6] = {false}; int hat = -1; bool any = false;    // X Y Z Rx Ry Rz
    for (int i = 0; i < d.nvals; i++) {
        const HidValCap& c = d.vals[i]; DWORD v = 0;
        if (c.page != 1 || H.usageval(0, 1, 0, c.usage, &v, d.pre, (void*)b, n) != 0x00110000) continue;
        any = true;
        int64_t lo = c.lmin, hi = c.lmax, val = v;
        if (hi <= lo) hi = (c.bitsize >= 32 ? 0xFFFFFFFFll : (1ll << c.bitsize) - 1);
        if (lo < 0 && c.bitsize < 32 && (v >> (c.bitsize - 1))) val = (int64_t)v - (1ll << c.bitsize);
        if (c.usage == 0x39) { hat = val >= lo && val <= hi ? (int)((val - lo) * ((hi - lo) == 3 ? 2 : 1)) : -1; continue; }
        if (c.usage < 0x30 || c.usage > 0x35) continue;
        int64_t r = (val - lo) * 65535 / (hi - lo) - 32768; ax[c.usage - 0x30] = (int16_t)(r < -32768 ? -32768 : r > 32767 ? 32767 : r); has[c.usage - 0x30] = true;
    }
    if (!any && !cnt) return false;
    // common PlayStation order of a plain HID pad: 1 square 2 cross 3 circle 4 triangle 5 L1 6 R1 7 L2 8 R2 9 select 10 start 11 L3 12 R3
    static const uint16_t MAP[12] = {0x4000, 0x1000, 0x2000, 0x8000, 0x0100, 0x0200, 0, 0, 0x0020, 0x0010, 0x0040, 0x0080};
    uint16_t w = hat_bits(hat); for (int i = 0; i < 12; i++) if (btn >> i & 1) w |= MAP[i];
    x.buttons = w; x.lx = ax[0]; x.ly = has[1] ? flip16(ax[1]) : 0;
    bool zr = has[2] && has[5];
    x.rx = zr ? ax[2] : has[3] ? ax[3] : 0; x.ry = zr ? flip16(ax[5]) : has[4] ? flip16(ax[4]) : 0;
    x.lt = (btn >> 6 & 1) ? 255 : 0; x.rt = (btn >> 7 & 1) ? 255 : 0;
    if (zr && has[3] && has[4]) { x.lt = (uint8_t)((ax[3] + 32768) >> 8); x.rt = (uint8_t)((ax[4] + 32768) >> 8); }   // analog triggers on Rx / Ry
    return true;
}
static bool pad_moved(const XPad& a, const XPad& b) {      // a real input, not stick noise
    auto moved = [](int u, int v) { int d = u - v; return (d > 6000 || d < -6000) && (u > 12000 || u < -12000); };
    auto trg = [](int u, int v) { return u - v > 40 && u > 60; };
    return (a.buttons & ~b.buttons) || trg(a.lt, b.lt) || trg(a.rt, b.rt) || moved(a.lx, b.lx) || moved(a.ly, b.ly) || moved(a.rx, b.rx) || moved(a.ry, b.ry);
}
// let go of what was released, so the same input counts again
static void pad_follow(XPad& seen, const XPad& x) {
    auto back = [](int16_t& s, int16_t v) { if ((v < 0 ? -v : v) < 8000) s = v; };
    seen.buttons &= x.buttons; if (x.lt < seen.lt) seen.lt = x.lt; if (x.rt < seen.rt) seen.rt = x.rt;
    back(seen.lx, x.lx); back(seen.ly, x.ly); back(seen.rx, x.rx); back(seen.ry, x.ry);
}
static void hid_parse(HidDev& d, const uint8_t* b, DWORD n) {
    XPad x = d.x; bool ok;
    switch (d.kind) {
    case HK_DS4: ok = parse_ds4(d, b, n, x); break;
    case HK_DS5: ok = parse_ds5(d, b, n, x); break;
    case HK_SWITCH: ok = parse_switch(d, b, n, x); break;
    case HK_DS3: ok = parse_ds3(d, b, n, x); break;
    default: ok = parse_generic(d, b, n, x); break;
    }
    if (!ok) return;
    AcquireSRWLockExclusive(&g_hid_lock);
    bool first = !d.have, changed = first || x.buttons != d.x.buttons || (x.lt > 8) != (d.x.lt > 8) || (x.rt > 8) != (d.x.rt > 8);
    d.x = x; d.x.packet++; d.have = true;
    if (first) d.seen = x;
    if (pad_moved(x, d.seen)) { d.active = GetTickCount64(); d.seen = x; }
    pad_follow(d.seen, x);
    ReleaseSRWLockExclusive(&g_hid_lock);
    if (changed || d.test) hid_log_state(d);
}

// ---- output reports (initialisation, rumble)
static uint32_t crc32_of(uint32_t c, const uint8_t* p, uint32_t n) { for (uint32_t i = 0; i < n; i++) { c ^= p[i]; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); } return c; }
static void hid_send(HidDev& d, uint32_t len) {          // d.out holds the report, zero padded to the device's output length
    if (d.test) {
        if (g_hid_logs >= 400) return; g_hid_logs++;
        rt_print("[HID] out "); for (uint32_t i = 0; i < len; i++) rt_print_hex(d.out[i], 2); rt_print("\n"); return;
    }
    uint32_t n = d.outlen > len ? d.outlen : len; if (!d.outlen || n > sizeof d.out) return;
    DWORD done = 0; H.reset(d.wov.ev);
    if (!WriteFile(d.h, d.out, n, &done, &d.wov)) {
        if (H.error() != 997) return;                     // not ERROR_IO_PENDING: the device is gone, the read loop will see it
        if (WaitForSingleObject(d.wov.ev, 100) == WAIT_TIMEOUT) { H.cancel(d.h); if (d.pending) { DWORD m; H.overlapped(d.h, &d.ov, &m, 1); d.pending = false; } }   // CancelIo drops the pending read too: it is issued again
        H.overlapped(d.h, &d.wov, &done, 1);
    }
}
static void sw_usb(HidDev& d, uint8_t cmd) { __builtin_memset(d.out, 0, 64); d.out[0] = 0x80; d.out[1] = cmd; hid_send(d, 2); }
static void sw_rumble_bytes(uint8_t* q, uint8_t small_, uint8_t large) {   // 320 Hz band from the small motor, 160 Hz from the large one; left and right alike
    uint32_t hf = small_ ? 0x40 : 0, lf = (uint32_t)large * 0x64 / 255;
    q[0] = 0x00; q[1] = (uint8_t)(0x01 + 2 * hf); q[2] = (uint8_t)(0x40 + ((lf & 1) ? 0x80 : 0)); q[3] = (uint8_t)(0x40 + lf / 2);
    for (int i = 0; i < 4; i++) q[4 + i] = q[i];
}
static void sw_sub(HidDev& d, uint8_t sub, const uint8_t* args, int n) {
    __builtin_memset(d.out, 0, 64); d.out[0] = 0x01; d.out[1] = d.seq++ & 15; sw_rumble_bytes(d.out + 2, d.rs, d.rl); d.out[10] = sub;
    for (int i = 0; i < n; i++) d.out[11 + i] = args[i];
    hid_send(d, 11 + n);
}
static void sw_spi(HidDev& d, uint32_t at, uint8_t len) { uint8_t a[5] = {(uint8_t)at, (uint8_t)(at >> 8), (uint8_t)(at >> 16), (uint8_t)(at >> 24), len}; sw_sub(d, 0x10, a, 5); }
// one step every 60 ms, so reading goes on in between
static void sw_init_step(HidDev& d, unsigned long long now) {
    if (d.kind != HK_SWITCH || d.test || d.init_step >= 12 || now - d.init_t < 60) return;
    d.init_t = now; uint8_t a;
    switch (d.init_step++) {
    case 0: if (!d.bt) sw_usb(d, 0x02); break;          // handshake
    case 1: if (!d.bt) sw_usb(d, 0x03); break;          // 3 Mbit
    case 2: if (!d.bt) sw_usb(d, 0x02); break;
    case 3: if (!d.bt) sw_usb(d, 0x04); break;          // stay on USB HID
    case 4: a = 0x30; sw_sub(d, 0x03, &a, 1); break;    // full input reports
    case 5: a = 0x01; sw_sub(d, 0x48, &a, 1); break;    // vibration on
    case 6: sw_spi(d, 0x603D, 18); break;
    case 8: sw_spi(d, 0x8010, 22); break;
    case 9: a = 0x01; sw_sub(d, 0x30, &a, 1); break;    // player 1 light
    case 10: a = 0x30; sw_sub(d, 0x03, &a, 1); sw_spi(d, 0x603D, 18); break;   // once more, in case a command was lost
    case 11: sw_spi(d, 0x8010, 22); break;
    }
}
static void hid_rumble_out(HidDev& d, uint8_t small_, uint8_t large, unsigned long long now) {
    bool same = small_ == d.rs && large == d.rl;
    if (d.kind == HK_SWITCH) { if (same && (!(small_ | large) || now - d.rumble_t < 30)) return; }    // the Switch motor stops by itself unless fed
    else if (same) return;
    d.rs = small_; d.rl = large; d.rumble_t = now;
    uint8_t weak = small_ ? 0xC0 : 0; uint32_t n;
    __builtin_memset(d.out, 0, sizeof d.out);
    if (d.kind == HK_DS4 && !d.bt) { d.out[0] = 0x05; d.out[1] = 0x01; d.out[4] = weak; d.out[5] = large; n = 32; }
    else if (d.kind == HK_DS4) { d.out[0] = 0x11; d.out[1] = 0xC0; d.out[3] = 0x01; d.out[6] = weak; d.out[7] = large; n = 78; }
    else if (d.kind == HK_DS5 && !d.bt) { d.out[0] = 0x02; d.out[1] = 0x03; d.out[3] = weak; d.out[4] = large; d.out[39] = 0x04; n = 48; }
    else if (d.kind == HK_DS5) { d.out[0] = 0x31; d.out[1] = (uint8_t)(d.seq++ << 4); d.out[2] = 0x10; d.out[3] = 0x03; d.out[5] = weak; d.out[6] = large; d.out[41] = 0x04; n = 78; }
    else if (d.kind == HK_SWITCH) { d.out[0] = 0x10; d.out[1] = d.seq++ & 15; sw_rumble_bytes(d.out + 2, small_, large); n = 10; }
    else return;
    if (d.bt && (d.kind == HK_DS4 || d.kind == HK_DS5)) {       // Bluetooth output reports end in a CRC32 over 0xA2 + the report
        uint8_t seed = 0xA2; uint32_t c = ~crc32_of(crc32_of(0xFFFFFFFFu, &seed, 1), d.out, 74);
        for (int i = 0; i < 4; i++) d.out[74 + i] = (uint8_t)(c >> (8 * i));
    }
    hid_send(d, n);
}

// ---- devices
static void hid_close(HidDev& d) {
    hid_log_dev(d, "disconnected");
    AcquireSRWLockExclusive(&g_hid_lock); d.have = false; d.active = 0; ReleaseSRWLockExclusive(&g_hid_lock);
    if (d.h) { DWORD n; H.cancel(d.h); if (d.pending) H.overlapped(d.h, &d.ov, &n, 1); CloseHandle(d.h); d.h = nullptr; }
    if (d.ov.ev) CloseHandle(d.ov.ev); if (d.wov.ev) CloseHandle(d.wov.ev); if (d.pre) H.unprep(d.pre);
    d.pre = nullptr; d.ov.ev = d.wov.ev = nullptr; d.pending = false;
}
static void hid_reset(HidDev& d) { __builtin_memset(&d, 0, sizeof d); sw_cal_default(d); }
static bool has_text(const char* s, const char* t) {      // case-insensitive
    for (; *s; s++) { int i = 0; while (t[i] && (s[i] | 32) == (t[i] | 32)) i++; if (!t[i]) return true; }
    return false;
}
static uint64_t g_hid_no[64]; static int g_hid_nno;       // devices already looked at and not a controller
static void hid_open(const char* path, uint64_t key) {
    int slot = -1; for (int i = 0; i < HID_TEST; i++) if (!g_hid[i].h) { slot = i; break; }
    if (slot < 0) return;
    void* h = CreateFileA(path, 0, 3, nullptr, 3, 0, nullptr); if (h == INVALID_HANDLE_VALUE) return;
    struct { DWORD size; uint16_t vid, pid, ver, pad; } at = {12, 0, 0, 0, 0}; void* pre = nullptr; static HidCaps caps;
    bool ok = H.attr(h, &at) && H.prep(h, &pre) && H.caps(pre, &caps) == 0x00110000;
    CloseHandle(h);
    if (!ok || caps.page != 1 || (caps.usage != 4 && caps.usage != 5) || !caps.inlen || caps.inlen > sizeof g_hid[0].in) {
        if (pre) H.unprep(pre); g_hid_no[g_hid_nno++ & 63] = key; return; }
    h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 3, nullptr, 3, 0x40000000, nullptr);
    if (h == INVALID_HANDLE_VALUE) h = CreateFileA(path, GENERIC_READ, 3, nullptr, 3, 0x40000000, nullptr);
    if (h == INVALID_HANDLE_VALUE) { H.unprep(pre); return; }
    HidDev& d = g_hid[slot]; hid_reset(d);
    d.h = h; d.vid = at.vid; d.pid = at.pid; d.path = key; d.pre = pre; d.kind = hid_kind(at.vid, at.pid);
    d.bt = has_text(path, "{00001124") || has_text(path, "{00001812") || has_text(path, "bthenum");
    d.inlen = caps.inlen; d.outlen = caps.outlen <= sizeof d.out ? caps.outlen : 0; d.featlen = caps.featlen;
    d.ov.ev = CreateEventA(nullptr, 1, 0, nullptr); d.wov.ev = CreateEventA(nullptr, 1, 0, nullptr);
    if (d.kind == HK_GENERIC) { uint16_t n = 32; if (H.valcaps(0, d.vals, &n, pre) == 0x00110000) d.nvals = n; }
    static uint8_t feat[1024];
    auto get = [&](uint8_t id) { if (d.featlen && d.featlen <= sizeof feat) { __builtin_memset(feat, 0, d.featlen); feat[0] = id; H.getfeat(h, feat, d.featlen); } };
    if (d.bt && d.kind == HK_DS4) { get(0x02); get(0x05); }     // reading a calibration report switches a Bluetooth pad to full reports
    if (d.bt && d.kind == HK_DS5) get(0x05);
    if (d.kind == HK_DS3 && d.featlen && d.featlen <= sizeof feat) { __builtin_memset(feat, 0, d.featlen); feat[0] = 0xF4; feat[1] = 0x42; feat[2] = 0x0C; H.setfeat(h, feat, d.featlen); }
    hid_log_dev(d, d.kind == HK_DS4 ? "DualShock 4" : d.kind == HK_DS5 ? "DualSense" : d.kind == HK_SWITCH ? "Switch Pro Controller" : d.kind == HK_DS3 ? "DualShock 3" : "gamepad (generic HID)");
}
static void hid_scan() {
    struct { uint32_t a; uint16_t b, c; uint8_t d[8]; } g; H.guid(&g);
    void* set = H.classdevs(&g, nullptr, nullptr, 0x12); if (set == INVALID_HANDLE_VALUE) return;
    struct { DWORD size; uint8_t guid[16]; DWORD flags; uintptr_t rsv; } ifd;
    static struct { DWORD size; char path[1020]; } det;
    for (DWORD i = 0; i < 256; i++) {
        ifd.size = sizeof ifd; if (!H.enumif(set, nullptr, &g, i, &ifd)) break;
        det.size = 8; if (!H.detail(set, &ifd, &det, sizeof det, nullptr, nullptr)) continue;
        if (has_text(det.path, "IG_")) continue;            // an XInput device: XInput reads it
        uint64_t key = 1469598103934665603ull; for (const char* p = det.path; *p; p++) key = (key ^ (uint8_t)(*p | 32)) * 1099511628211ull;
        bool known = false; for (auto& d : g_hid) if (d.h && d.path == key) known = true;
        for (auto v : g_hid_no) if (v == key) known = true;
        if (!known) hid_open(det.path, key);
    }
    H.destroy(set);
}
static void hid_test_poll() {
    static char t[2048]; static uint8_t rep[1024]; HidDev& d = g_hid[HID_TEST];
    void* h = CreateFileA("hidtest.txt", 0x80000000, 3, nullptr, 3, 0x80, nullptr);
    if (h == INVALID_HANDLE_VALUE) { if (d.test) { hid_close(d); d.test = false; } return; }
    DWORD got = 0; ReadFile(h, t, sizeof t - 1, &got, nullptr); CloseHandle(h); t[got] = 0;
    static uint64_t last; uint64_t key = 1469598103934665603ull; for (DWORD i = 0; i < got; i++) key = (key ^ (uint8_t)t[i]) * 1099511628211ull;
    if (d.test && key == last) return; last = key;
    auto nib = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
    const char* p = t; uint32_t id[2] = {0, 0};
    for (int k = 0; k < 2; k++) { while (*p == ' ') p++; while (nib(*p) >= 0) id[k] = id[k] * 16 + nib(*p++); if (k == 0 && *p == ':') p++; }
    bool bt = false; while (*p == ' ') p++; if (p[0] == 'b' && p[1] == 't') { bt = true; p += 2; }
    uint32_t n = 0; while (*p && n < sizeof rep) { int a = nib(*p); if (a < 0) { p++; continue; } p++; int b = nib(*p); if (b >= 0) { p++; a = a * 16 + b; } rep[n++] = (uint8_t)a; }
    if (!id[0] || !n) return;
    if (!d.test || d.vid != id[0] || d.pid != id[1] || d.bt != bt) { if (d.test) hid_close(d); hid_reset(d); d.test = true; d.vid = (uint16_t)id[0]; d.pid = (uint16_t)id[1]; d.bt = bt; d.kind = hid_kind(d.vid, d.pid); hid_log_dev(d, "added"); }
    hid_parse(d, rep, n);
}
static DWORD __stdcall hid_thread(void*) {
    unsigned long long scan = 0, test = 0;
    for (;;) {
        unsigned long long now = GetTickCount64();
        if (now - scan >= 1000) { scan = now; hid_scan(); static int k; if (++k % 30 == 0) { __builtin_memset(g_hid_no, 0, sizeof g_hid_no); g_hid_nno = 0; } }
        if (now - test >= 100) { test = now; hid_test_poll(); }
        void* ev[HID_MAX + 1]; ev[0] = g_hid_wake; DWORD ne = 1; bool feed = false;
        for (int i = 0; i < HID_MAX; i++) {
            HidDev& d = g_hid[i]; if (!d.h && !d.test) continue;
            sw_init_step(d, now);
            bool mine = g_hid_rumble_dev == i; hid_rumble_out(d, mine ? g_hid_want_s : 0, mine ? g_hid_want_l : 0, now);
            if (d.kind == HK_SWITCH && (d.rs | d.rl || d.init_step < 12)) feed = true;
            if (!d.h) continue;
            for (int burst = 0; burst < 64; burst++) {       // take everything that has arrived
                DWORD n = 0;
                if (!d.pending) {
                    H.reset(d.ov.ev);
                    if (ReadFile(d.h, d.in, d.inlen, &n, &d.ov)) { hid_parse(d, d.in, n); continue; }
                    if (H.error() != 997) { hid_close(d); break; }    // not ERROR_IO_PENDING: unplugged
                    d.pending = true; break;
                }
                if (H.overlapped(d.h, &d.ov, &n, 0)) { d.pending = false; hid_parse(d, d.in, n); continue; }
                if (WaitForSingleObject(d.ov.ev, 0) != WAIT_TIMEOUT) hid_close(d);    // unplugged
                break;
            }
            if (d.h) ev[ne++] = d.ov.ev;
        }
        H.waitany(ne, ev, 0, feed ? 15 : 50);
        if (ne > 1) Sleep(1);
    }
}
static void hid_init() {
    void* hid = LoadLibraryA("hid.dll"); void* su = LoadLibraryA("setupapi.dll"); void* k = LoadLibraryA("kernel32.dll"); if (!hid || !su || !k) return;
    #define HID_F(m, lib, name) H.m = (decltype(H.m))GetProcAddress(lib, name); if (!H.m) return;
    HID_F(guid, hid, "HidD_GetHidGuid") HID_F(attr, hid, "HidD_GetAttributes") HID_F(prep, hid, "HidD_GetPreparsedData") HID_F(unprep, hid, "HidD_FreePreparsedData")
    HID_F(getfeat, hid, "HidD_GetFeature") HID_F(setfeat, hid, "HidD_SetFeature") HID_F(caps, hid, "HidP_GetCaps") HID_F(valcaps, hid, "HidP_GetValueCaps")
    HID_F(usages, hid, "HidP_GetUsages") HID_F(usageval, hid, "HidP_GetUsageValue")
    HID_F(classdevs, su, "SetupDiGetClassDevsA") HID_F(enumif, su, "SetupDiEnumDeviceInterfaces") HID_F(detail, su, "SetupDiGetDeviceInterfaceDetailA") HID_F(destroy, su, "SetupDiDestroyDeviceInfoList")
    HID_F(overlapped, k, "GetOverlappedResult") HID_F(cancel, k, "CancelIo") HID_F(waitany, k, "WaitForMultipleObjects") HID_F(reset, k, "ResetEvent") HID_F(error, k, "GetLastError")
    #undef HID_F
    g_hid_wake = CreateEventA(nullptr, 0, 0, nullptr);
    DWORD id; void* t = CreateThread(nullptr, 0, hid_thread, nullptr, 0, &id); if (t) CloseHandle(t);
}
// game thread: the pad used last among the HID devices (slot), or -1
static int hid_get(XPad& x, unsigned long long& active, int& style) {
    int best = -1;
    AcquireSRWLockExclusive(&g_hid_lock);
    for (int i = 0; i < HID_MAX; i++) if (g_hid[i].have && (best < 0 || g_hid[i].active > g_hid[best].active)) best = i;
    if (best >= 0) { x = g_hid[best].x; active = g_hid[best].active; style = hid_style(g_hid[best]); }
    ReleaseSRWLockExclusive(&g_hid_lock);
    return best;
}
static void hid_rumble(int dev, uint8_t small_, uint8_t large) {
    g_hid_want_s = small_; g_hid_want_l = large; g_hid_rumble_dev = dev; if (g_hid_wake) SetEvent(g_hid_wake);
}
