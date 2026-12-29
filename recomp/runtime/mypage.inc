// My Page gadgets: calendar, clock, world map and weather. The disc has all of them, but shows them only when Sony's server (closed in 2011) answers two
// questions: the options online.mypage.calendar and online.weather, and the weather of 21 cities. Here the port answers: 003F41E0 = getServerOption(game, key), 003E5460 = getWeather(city number).
// The weather is NOT live: a usual temperature for the city, month and hour, and a sky picked from the date. --mypage=0 (ini mypage=0) leaves everything as the server's silence left it.
struct MpDate { uint16_t year, month, wday, day, hour, minute, second, ms; };
extern "C" __declspec(dllimport) void __stdcall GetSystemTime(MpDate*);
#include "mypage_weather.h"
void (*g_mp_left)();   // gt5p_gpu.dll: the player pressed something, drop the picture that was waiting
void (*g_mp_shown)();   // gt5p_gpu.dll: save a picture of the scene for the launcher
static PPUFunc g_mp_opt, g_mp_wea;
static bool mp_text(uint8_t* m, uint32_t obj, const char* want, PPUContext& c) { char t[64]; sc_text(c, m, obj, t, sizeof t); int i = 0; while (want[i] && t[i] == want[i]) i++; return !want[i] && !t[i]; }
static void mp_str(PPUContext& c, uint8_t* m, uint32_t b, uint32_t h, const char* s) {   // text object into the handle h
    uint32_t t = b + 0x100, k = 0; do m[t + k] = (uint8_t)s[k]; while (s[k++]); st32(m, h, 0); sc_guest(c, m, v3_at(0x00A11BF8u), b + 0x180, t, 0, 0); sc_guest(c, m, v3_at(0x008678B0u), h, b + 0x180, 0, 0); }
static uint32_t mp_frame(PPUContext& c, uint8_t* m) { uint32_t b = (uint32_t)c.r[1] - 0x800; c.r[1] = b - 0x200; st64(m, (uint32_t)c.r[1], c.r[1] + 0xA00); return b; }
// The menu script shows them only while signed in: "isWeatherEnable = isOnline && GrimUtil::Weather::isEnable()", and the same for the calendar. In these two places the && becomes ||
// (both instructions have the same layout), so everything else that asks for a connection still hears "no". The script is loaded again now and then, so this looks each time the page is built.
#define MP_EVAL v3_at(0x00F63DB8u)
#define MP_AND v3_at(0x00F641D0u)
#define MP_OR v3_at(0x00F641A8u)
static bool mp_named(uint8_t* m, uint32_t ins, const char* want) {   // is this "evaluate a variable" with that full name?
    if (!sc_ptr(ins) || ld32(m, ins) != MP_EVAL) return false; uint32_t b = ld32(m, ins + 12), e = ld32(m, ins + 16); if (!sc_ptr(b) || e != b + 16) return false;
    uint32_t y = ld32(m, e - 4); if (!sc_ptr(y)) return false; uint32_t t = ld32(m, y + 8); if (t < 0x40000000u || t >= 0x50000000u) return false;
    int i = 0; while (want[i] && (char)m[t + i] == want[i]) i++; return !want[i] && !m[t + i];
}
static void mp_script(uint8_t* m) {
    static const char* const W[2] = {"GrimUtil::Weather::isEnable", "GrimUtil::Calendar::isEnable"}; static uint32_t at[2]; static const uint32_t R[2][2] = {{0x4E000000u, 0x4F000000u}, {0x40000000u, 0x41000000u}};
    int done = 0; for (int w = 0; w < 2; w++) done += at[w] && mp_named(m, ld32(m, at[w]), W[w]) && ld32(m, ld32(m, at[w] - 8)) == MP_OR; if (done == 2) return;
    uint32_t ev[16], who[16], n = 0; const uint32_t key = __builtin_bswap32(MP_EVAL);
    for (auto& r : R) for (uint32_t a = r[0]; a < r[1] && n < 16; a += 4) if (*(const uint32_t*)(m + a) == key) for (int w = 0; w < 2; w++) if (mp_named(m, a, W[w])) { ev[n] = __builtin_bswap32(a); who[n++] = w; }
    int hit = 0; if (n) for (auto& r : R) for (uint32_t a = r[0] + 8; a < r[1]; a += 4) { uint32_t v = *(const uint32_t*)(m + a); for (uint32_t i = 0; i < n; i++) if (v == ev[i]) { uint32_t op = ld32(m, a - 8); if (sc_ptr(op) && ld32(m, op) == MP_AND) { st32(m, op, MP_OR); at[who[i]] = a; hit++; } } }
    static int nl; if (nl < 6) { nl++; rt_print("[MYPAGE] calendar and weather: "); rt_print_dec(n); rt_print(" found, "); rt_print_dec(hit); rt_print(" switched on\n"); }
}
static void mp_option(PPUContext& c, uint8_t* m) {
    uint32_t out = (uint32_t)c.r[3], n = (uint32_t)c.r[5], av = (uint32_t)c.r[6]; bool cal = n >= 2 && sc_ptr(av) && (mp_text(m, ld32(m, av + 4), "online.mypage.calendar", c) || mp_text(m, ld32(m, av + 4), "online.weather", c));
    if (n >= 2 && sc_ptr(av) && mp_text(m, ld32(m, av + 4), "online.gtnews.enable", c)) { mp_script(m); if (g_mp_shown) g_mp_shown(); }
    g_mp_opt(c, m); if (!cal) return;
    PPUContext s = c; uint32_t b = mp_frame(c, m); mp_str(c, m, b, b + 16, "1"); st32(m, out, ld32(m, b + 16)); c = s; c.res_valid = false;
}
static void mp_weather(PPUContext& c, uint8_t* m) {
    uint32_t out = (uint32_t)c.r[3], self = (uint32_t)c.r[4], n = (uint32_t)c.r[5], av = (uint32_t)c.r[6]; char t[16] = {0}; if (n && sc_ptr(av)) sc_text(c, m, ld32(m, av), t, sizeof t);
    int id = 0; for (int i = 0; t[i] >= '0' && t[i] <= '9' && i < 4; i++) id = id * 10 + t[i] - '0'; if (id < 1 || id > 21) { g_mp_wea(c, m); return; }
    MpDate d; GetSystemTime(&d); const MpWeather w = mp_forecast(id, d.year, d.month, d.day, d.hour);
    PPUContext s = c; uint32_t b = mp_frame(c, m), map = b + 16, key = b + 20, val = b + 24; st32(m, map, 0); sc_guest(c, m, v3_at(0x008245B0u), map, 0, 0, 0); uint32_t o = ld32(m, map);
    if (sc_ptr(o)) { uint32_t opd = ld32(m, ld32(m, o) + (g_v1 ? 0x78 : 0x80));   // two more methods on v03.00
        auto put = [&](const char* k) { mp_str(c, m, b, key, k); kernel_call_guest(c, opd, o, key, val); };
        mp_str(c, m, b, val, w.name); put("city"); st32(m, val, 0); sc_guest(c, m, v3_at(0x00814770u), val, (uint64_t)(int64_t)w.temp, 0, 0); put("temp"); st32(m, val, 0); sc_guest(c, m, v3_at(0x00814770u), val, (uint64_t)w.sky, 0, 0); put("stat");
        st32(m, val, 0); sc_guest(c, m, v3_at(0x003E25E0u), val, self, 0, 0); put("update_time"); }   // getBetterTime: the game's own idea of now, or it takes the weather for out of date
    c = s; c.res_valid = false; st32(m, out, o);
}
static void mp_init() {   // the table of functions found so far is asked first, so nothing else gets slower
        for (const char* p = rt_cmdline(); *p; p++) if (!__builtin_memcmp(p, "--mypage=0", 10)) return;
    g_mp_opt = rt_lookup(v3_at(0x003F41E0u)); g_mp_wea = rt_lookup(v3_at(0x003E5460u)); if (!g_mp_opt || !g_mp_wea) return;
    g_fast_fn[(v3_at(0x003F41E0u) - FAST_LO) >> 2] = mp_option; bool nw = false; for (const char* p = rt_cmdline(); *p; p++) if (!__builtin_memcmp(p, "--noweather", 11)) nw = true; if (!nw) g_fast_fn[(v3_at(0x003E5460u) - FAST_LO) >> 2] = mp_weather;
}
