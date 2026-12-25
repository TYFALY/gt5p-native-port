// See build.sh. Prints the instructions whose result differs, with one example each.
#include "spu.h"
#include "ppu.h"
#include "runtime.h"
#include <immintrin.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
void rt_print(const char*) {} void rt_print_hex(uint64_t, int) {} void spu_code_store(SPUThread&, uint32_t, __m128i) {}
extern "C" { uint8_t g_dma_lock_state; uint32_t g_line_ver[65536]; }
namespace A {
#include "ops_old.inc"
}
#undef SPUOP
#undef SPU_RFA
#undef SPU_RFP
#undef R
#undef W_IMM
#undef H_IMM
#undef B_IMM
#undef W_RR
#undef H_RR
#undef B_RR
#undef W_RRT
#undef W_RI7
#undef H_RI7
#undef H_LANES
#undef W_LANES_T
#undef D_RR
#undef DC_RR
#undef VF_RR
namespace B {
#include "ops_new.inc"
}
typedef void (*F)(SPUThread&, uint32_t);
#define X(n) static void a_##n(SPUThread& t, uint32_t w) { A::n(t, w); } static void b_##n(SPUThread& t, uint32_t w) { B::n(t, w); }
#include "list.inc"
#undef X
static const struct { const char* n; F a, b; } L[] = {
#define X(n) {#n, a_##n, b_##n},
#include "list.inc"
};
static uint64_t s = 88172645463325252ull; static uint32_t rnd() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (uint32_t)(s >> 16); }
static uint32_t val() {
    static const uint32_t e[] = {0, 1, 2, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000, 0x80000001, 0xFFFFFFFF, 0xFFFFFFFE, 0x3F800000, 0xBF800000, 0x4F000000, 0xCF000000, 0x4EFFFFFF, 0x4F7FFFFF, 0x4F800000, 0x7F800000, 0xFF800000, 0x7FC00000, 0x7F7FFFFF, 0x00800000, 0x007FFFFF, 0x3EFFFFFF, 0x00FF00FF, 0x80008000, 0x7FFF7FFF};
    switch (rnd() % 5) { case 0: return e[rnd() % 32]; case 1: return rnd() % 70; case 2: return (rnd() % 60 + 100) << 23 | (rnd() & 0x807FFFFF); case 3: return e[rnd() % 32] + rnd() % 3 - 1; } return rnd(); }
alignas(64) static SPUThread T[3]; alignas(64) static uint8_t ls[3][0x40000 + 64], cm[0x4000 + 64];
int main(int argc, char** argv) {
    _mm_setcsr(_mm_getcsr() | 0x8040); long N = argc > 1 ? atol(argv[1]) : 300000; int bad = 0, n = 0;
    for (auto& o : L) { long d = 0; char ex[400] = ""; n++;
        for (long k = 0; k < N; k++) {
            uint32_t w = rnd(); SPUThread& t = T[0]; uint32_t f[4] = {w & 127, (w >> 7) & 127, (w >> 14) & 127, (w >> 21) & 127};
            for (uint32_t r : f) for (int i = 0; i < 4; i++) t.gpr[r].w[i] = val();
            t.pc = rnd() & 0x3FFFC; t.npc = (t.pc + 4) & 0x3FFFC; t.ie = rnd() & 1; t.event_stat = rnd() & 3; t.event_mask = rnd() & 3; t.srr0 = rnd() & 0x3FFFC;
            if (k % 1000 == 0) for (int i = 0; i < 0x40000; i += 4) *(uint32_t*)(ls[0] + i) = *(uint32_t*)(ls[1] + i) = *(uint32_t*)(ls[2] + i) = rnd();
            SPUThread &a = T[1], &b = T[2]; memcpy(&a, &t, sizeof t); memcpy(&b, &t, sizeof t); a.ls = ls[1]; b.ls = ls[2]; a.code_map = b.code_map = cm;
            o.a(a, w); o.b(b, w); a.ls = b.ls = nullptr;
            if (memcmp(&a, &b, sizeof a)) { d++; if (!ex[0]) for (int r = 0; r < 128; r++) if (memcmp(&a.gpr[r], &b.gpr[r], 16)) { SPUReg &p = t.gpr[f[1]], &q = t.gpr[f[2]];
                snprintf(ex, sizeof ex, "w %08X ra %08X %08X %08X %08X rb %08X %08X %08X %08X old %08X %08X %08X %08X new %08X %08X %08X %08X", w, p.w[0], p.w[1], p.w[2], p.w[3], q.w[0], q.w[1], q.w[2], q.w[3], a.gpr[r].w[0], a.gpr[r].w[1], a.gpr[r].w[2], a.gpr[r].w[3], b.gpr[r].w[0], b.gpr[r].w[1], b.gpr[r].w[2], b.gpr[r].w[3]); break; } }
        }
        if (memcmp(ls[1], ls[2], 0x40000)) { d++; strcat(ex, " MEMORY"); memcpy(ls[2], ls[1], 0x40000); }
        if (d) { bad++; printf("%-10s %ld of %ld differ: %s\n", o.n, d, N, ex); }
    }
    printf("%d instructions, %d differ\n", n, bad); return bad != 0;
}
