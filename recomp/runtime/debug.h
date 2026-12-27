// Block shared between the game (runtime/*.cpp) and the renderer DLL (gpu/debug.inc) for the debug menu / pipe. Enabled by --debug (ini debug=1).
#pragma once
#include <stdint.h>
struct GtDbg {
    uint32_t size; volatile uint32_t on;
    volatile uint32_t paused, step, frozen;      // paused: stop at the next flip; step: flips to let through; frozen: the game stands still right now
    volatile uint32_t speed;                     // game clock in percent (100 = normal)
    volatile uint32_t menu;                      // menu open: the game ignores the keyboard
    volatile uint32_t pad_until, pad_d1, pad_d2; // injected buttons (cellPad digital words) until this flip
    volatile uint8_t pad_stick[4], pad_gas, pad_brake; volatile uint8_t pad_sticks_on, pad_;   // rx ry lx ly
    volatile uint32_t capture;                   // 1: write the next frame as frameNNNN.cap
    volatile uint32_t flips;
    struct Tr { uint32_t who, kind, id, pad; uint64_t t0, t1; } *trace; volatile uint32_t trace_on, trace_n;   // timeline (command `trace`): who did what from t0 to t1 (rdtsc)
    uint8_t* mem; uint32_t* volatile* hits; void (*hits_start)(); int (*threads)(char* out, int cap); int (*script)(const char* cmd, char* out, int cap);
    volatile uint32_t knob[16];                  // `knob N V`: switches for live A/B tests; 0 vblanks stay at 60 Hz when the clock is slowed, 3 mesh cache off, 4 check it, 6 microseconds between vblanks, 7 SPU loops go through the dispatcher at every pass (NOTES aq)
    volatile uint32_t crash, smoke;              // options --chaos and --smoke, set by the renderer (gpu_debug, F1 menu), used by runtime/crash.inc
    struct CarFx { float dent[8]; float scratch; uint32_t seq; } cars[32];   // damage of each race car: dents by direction (front, front right, right ... clockwise), 0..1; seq changes with every hit
    struct CarView { float p[32][3]; } view[4]; volatile uint32_t view_n;   // where the cars are as the last four views (screen, mirror) see them: right, up, towards the viewer; x > 1e8 = no car. The renderer finds the car of a draw with it
   volatile uint32_t msg, msg_until;   // line shown to the player (1 cut, 2 rammed, 3 puncture, 4 engine, 5 steering) until this GetTickCount
    volatile float ffb, ffb_speed; volatile uint32_t ffb_t;   // steering wheel: force -1..1 from the front tyres, speed m/s, when it was made
    volatile uint32_t wheel_on; volatile int32_t wheel_x; volatile uint8_t wheel_gas, wheel_brake; volatile uint16_t wheel_btn;   // what gpu/wheel.inc reads from it (x: -32768..32767, buttons as XInput)
};
enum { TR_N = 1 << 18 };
// kinds: 1 guest syscall that took long (id = number << 24 | object), 2 signal / post (same id), 3 RSX idle, 4 RSX semaphore wait, 5 flip, 6 vblank, 7 SPU workload busy (id = workload << 8 | spu), 8 SPURS job (id = binary),
// 9 renderer thread idle, 10 renderer thread flip, 11 RSX waits for the renderer thread
static inline void dbg_tr(GtDbg& g, uint32_t who, uint32_t kind, uint32_t id, uint64_t t0, uint64_t t1) {
    if (!g.trace_on || !g.trace) return; uint32_t n = __atomic_fetch_add(&g.trace_n, 1, __ATOMIC_RELAXED); if (n >= TR_N) return; GtDbg::Tr& r = g.trace[n]; r.who = who; r.kind = kind; r.id = id; r.t0 = t0; r.t1 = t1; }
