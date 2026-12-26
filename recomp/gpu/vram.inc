// Video memory guard (off with --vramguard=0, ini vramguard=0). Windows gives every program a share of the card that shrinks when others need memory. A game above its
// share is paged over PCIe: 1-2 pictures per second. Three times a second the use is compared with the share; if it stays above for a second, one quality
// step is given up (enlarged textures, then the scene's extra height, then its extra width). Steps are not taken back during a run. Included by gpu.cpp.
#include <dxgi1_4.h>
// Speed guard (off with --speedguard=0): when the card itself holds the game under 50 pictures a second for 2 s (each picture waits > 3 ms for it), the scene goes
// first loses the hardware ray tracing (--dxr), then goes from 4x to 2x height, then (res=2) from 5120 to 2560 columns, each time half the pixels. F8 still saves the values the user chose (vr_want).
static struct { int on = -1; int sp = -1, slow; uint32_t f0; uint64_t t0; int ssy0, ssx0, rt0, dl0, rtq; uint64_t t1; uint32_t f1; int sl1; bool tu0, tp0; IDXGIAdapter3* a; uint64_t next, use, share; int over, steps; } VR;
static double vr_want(const char* n, double v) { if (VR.rt0 && !strcmp(n, "dxr") && v == VR.rtq) return VR.rt0; if (VR.dl0 && !strcmp(n, "dlss") && v > VR.dl0) return VR.dl0; if (VR.ssy0 && !strcmp(n, "ssy") && v == 2) return VR.ssy0; if (VR.ssx0 && !strcmp(n, "ssx") && v == 1) return VR.ssx0; if (VR.tu0 && !strcmp(n, "texup")) return 1; if (VR.tp0 && !strcmp(n, "texpack")) return 1; return v; }
// Quick step for races: hardware ray tracing at level 3 costs 2.4 ms a picture more than level 1 (Daytona start 13.7 -> 11.3 ms) and little of it shows. Under 58 pictures a second for 0.6 s
// (3 readings): level 1. Not tied to g_rowwait: with the direct display that counter stays 0 even with the card at 98 %, so the older guard below never fires there either. It stays for the session (going back between races cost the next start its first seconds); F8 still saves the user's level.
static void speed_quick(uint64_t now, uint64_t hz) {
    bool race = GetTickCount64() - g_sun_ms < 1500; 
    if (!race) { VR.sl1 = 0; VR.t1 = now; VR.f1 = g_frame; return; }
    uint64_t dt = now - VR.t1; if (dt < hz / 5) return;
    uint32_t n = g_frame - VR.f1; double per = n ? 1000.0 * dt / hz / n : 999; VR.t1 = now; VR.f1 = g_frame;
    if (per < 17.2 || per > 200) { VR.sl1 = 0; return; }
    if (++VR.sl1 >= 8 && x_quality() < 2 && dl_on() && !dl_model() && DL.outh <= 1440 && !DL_fast) { DL_fast = true; VR.sl1 = 0; logf_("[SPEED] %.1f ms per picture: faster DLSS model from now on\n", per); return; }   // 1.6 s more
    if (VR.sl1 < 3 || x_quality() < 2) return;
    VR.sl1 = 0; VR.rt0 = X.qual; VR.rtq = X.qual = 1; logf_("[SPEED] %.1f ms per picture: ray tracing at level 1 from now on\n", per);
}
static void speed_tick() {
    if (VR.sp < 0) VR.sp = !strstr(opts(), "--speedguard=0") && !strstr(opts(), "--nospeedguard") && !strstr(opts(), "--replay=");
    if (!VR.sp || (x_quality() == 0 && (dl_on() ? dl_opt() >= 4 : g_ssy <= 2 && (g_ssx <= 1 || g_res <= 1)))) { g_rowwait = 0; return; }
    LARGE_INTEGER fq; QueryPerformanceFrequency(&fq); uint64_t now = qpc(), dt = now - VR.t0; speed_quick(now, fq.QuadPart); if (dt < (uint64_t)fq.QuadPart / 3) return;
    uint32_t n = g_frame - VR.f0; double ms = 1000.0 * dt / fq.QuadPart, per = n ? ms / n : 0, wait = n ? 1000.0 * g_rowwait / fq.QuadPart / n : 0; VR.t0 = now; VR.f0 = g_frame; g_rowwait = 0;
    if (ms > 1000 || per < 20 || per > 900 || wait < 3) { if (VR.slow > 0) VR.slow = 0; else if (VR.slow < 0) VR.slow++; return; }   // loading pauses do not count
    if (++VR.slow < 6) return;
    if (x_quality() > 0) { VR.slow = -9; if (!VR.rt0) VR.rt0 = X.qual; VR.rtq = X.qual = 0; logf_("[SPEED] %.0f ms per picture, %.0f ms of it waiting for the graphics card: hardware ray tracing off\n", per, wait); return; }
    if (dl_on()) { VR.slow = -9; if (!VR.dl0) VR.dl0 = DL.opt; DL.opt++; d_drop_later = true; logf_("[SPEED] %.0f ms per picture, %.0f ms of it waiting for the graphics card: DLSS step %d\n", per, wait, DL.opt); return; }
    bool hi = g_ssy > 2; VR.slow = -9; if (hi) { VR.ssy0 = g_ssy; g_ssy = 2; } else { VR.ssx0 = g_ssx; g_ssx = 1; }   // 5 s until the next step
    d_drop_surfaces(); logf_("[SPEED] %.0f ms per picture, %.0f ms of it waiting for the graphics card: 3D scene at half the %s\n", per, wait, hi ? "height" : "width");
}
static void vram_tick() {   // end of gpu_flip, renderer thread
    speed_tick(); if (!VR.on) return;
    if (VR.on < 0) {
        VR.on = !strstr(opts(), "--vramguard=0") && !strstr(opts(), "--novramguard") && !strstr(opts(), "--replay="); if (!VR.on) return;
        IDXGIDevice* d = NULL; IDXGIAdapter* a = NULL;
        if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&d))) { if (SUCCEEDED(d->GetAdapter(&a))) { a->QueryInterface(__uuidof(IDXGIAdapter3), (void**)&VR.a); a->Release(); } d->Release(); }
        if (!VR.a) { VR.on = 0; logf_("[VRAM] no budget information, guard off\n"); return; }
    }
    LARGE_INTEGER fq; QueryPerformanceFrequency(&fq); uint64_t now = qpc(); if (now < VR.next) return; VR.next = now + fq.QuadPart / 3;
    DXGI_QUERY_VIDEO_MEMORY_INFO i; if (FAILED(VR.a->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &i)) || !i.Budget) return;
    if (!VR.share) logf_("[VRAM] in use %u MB, share %u MB\n", (unsigned)(i.CurrentUsage >> 20), (unsigned)(i.Budget >> 20));
    VR.use = i.CurrentUsage; VR.share = i.Budget;
    if (i.CurrentUsage + (300ull << 20) > i.Budget && g_tu_budget > TU.bytes) g_tu_budget = g_tp_budget = TU.bytes;   // nearly full: enlarge no more textures
    if (i.CurrentUsage <= i.Budget) { VR.over = 0; return; }
    if (++VR.over < 4) return;
    const char* what = NULL; VR.over = -12;   // give a step 5 s to show
    if ((TU.on > 0 || TP.on > 0) && TU.bytes > (100ull << 20)) { VR.tu0 = TU.on > 0; VR.tp0 = TP.on > 0; g_tu_budget = g_tp_budget = 0; d_drop_textures(); TU.bytes = 0; what = "textures at their own size"; }
    else if (g_ssy > 2) { VR.ssy0 = g_ssy; g_ssy = 2; d_drop_surfaces(); what = "3D scene at half the height"; }
    else if (g_ssx > 1) { VR.ssx0 = g_ssx; g_ssx = 1; d_drop_surfaces(); what = "3D scene at half the width"; }
    if (what && VR.steps++ < 8) logf_("[VRAM] %u MB in use, share %u MB: %s\n", (unsigned)(i.CurrentUsage >> 20), (unsigned)(i.Budget >> 20), what);
}
