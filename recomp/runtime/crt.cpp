// Tiny CRT replacement (compiled with -fno-builtin so these don't call themselves).
#include <stdint.h>
#include <stddef.h>

extern "C" {
int _fltused = 0;

// Guest memory is shared between PPU, SPU and RSX threads: every aligned 32-bit word of the destination must be
// written by a single store (a byte loop lets the RSX read a half-written command word).
void* memcpy(void* d, const void* s, size_t n) {
    uint8_t* a = (uint8_t*)d; const uint8_t* b = (const uint8_t*)s;
    while (n && ((uintptr_t)a & 3)) { *a++ = *b++; n--; }
    for (; n >= 16; n -= 16, a += 16, b += 16) { typedef uint32_t v4 __attribute__((vector_size(16), aligned(1), may_alias)); *(volatile v4*)a = *(const v4*)b; }
    for (; n >= 4; n -= 4, a += 4, b += 4) { typedef uint32_t w1 __attribute__((aligned(1), may_alias)); *(volatile w1*)a = *(const w1*)b; }
    while (n--) *a++ = *b++;
    return d;
}
void* memmove(void* d, const void* s, size_t n) {
    uint8_t* a = (uint8_t*)d; const uint8_t* b = (const uint8_t*)s;
    if (a < b) return memcpy(d, s, n); else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
void* memset(void* d, int v, size_t n) {   // hot: every SPURS job starts by clearing a 256 KB local store
    uint8_t* a = (uint8_t*)d; const uint32_t w = (uint8_t)v * 0x01010101u;
    while (n && ((uintptr_t)a & 3)) { *a++ = (uint8_t)v; n--; }
    typedef uint32_t v8 __attribute__((vector_size(32), aligned(1), may_alias));
    typedef uint32_t w1 __attribute__((aligned(1), may_alias));
    for (const v8 q = {w, w, w, w, w, w, w, w}; n >= 32; n -= 32, a += 32) *(v8*)a = q;
    for (; n >= 4; n -= 4, a += 4) *(volatile w1*)a = w;
    while (n--) *a++ = (uint8_t)v;
    return d;
}
int memcmp(const void* x, const void* y, size_t n) {
    const uint8_t* a = (const uint8_t*)x; const uint8_t* b = (const uint8_t*)y;
    for (; n; n--, a++, b++) if (*a != *b) return *a < *b ? -1 : 1; return 0;
}
double ldexp(double x, int e) {
    while (e > 0) { int k = e > 1000 ? 1000 : e; uint64_t u = (uint64_t)(1023 + k) << 52; double p; memcpy(&p, &u, 8); x *= p; e -= k; }
    while (e < 0) { int k = e < -1000 ? 1000 : -e; uint64_t u = (uint64_t)(1023 - k) << 52; double p; memcpy(&p, &u, 8); x *= p; e += k; }
    return x;
}
float ldexpf(float x, int e) { return (float)ldexp((double)x, e); }
}
