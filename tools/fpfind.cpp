// fpfind file.cap KEY [KEY...]: finds fragment programs (low 32 bits of the renderer's key, as in gt5.py draws "fp") in a frame capture and disassembles them.
// fpfind file.cap --branches: only counts programs that use branch instructions (word 2 bit 31). Build: g++ -O2 -static tools/fpfind.cpp -o tools/fpfind.exe
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <set>
static uint32_t rd(const uint8_t* p) { uint32_t v = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; return v << 16 | v >> 16; }
static const char* N[128] = {"NOP","MOV","MUL","ADD","MAD","DP3","DP4","DST","MIN","MAX","SLT","SGE","SLE","SGT","SNE","SEQ","FRC","FLR","KIL","PK4","UP4","DDX","DDY","TEX","TXP","TXD","RCP","RSQ","EX2","LG2","LIT","LRP","STR","SFL","COS","SIN","PK2","UP2","POW","PKB","UPB","PK16","UP16","BEM","PKG","UPG","DP2A","TXL","?30","TXB","?32","TEXBEM","TXPBEM","BEMLUM","REFL","TIMESWTEX","DP2","NRM","DIV","DIVSQ","LIF","FENCT","FENCB","?3F","BRK","CAL","IFE","LOOP","REP","RET"};
int main(int c, char** v) {
    FILE* f = fopen(v[1], "rb"); if (!f) return 1; std::vector<uint8_t> b(600u << 20); size_t n = fread(b.data(), 1, b.size(), f); fclose(f);
    bool br = !strcmp(v[2], "--branches"); uint32_t ph = br && c > 3 ? strtoul(v[3], NULL, 16) : 0; std::set<uint64_t> seen; int cnt[128] = {0}, tot = 0; int nb = 0, all = 0;
    for (size_t o = 0; o + 16 < n; o += 4) {
        uint32_t w0 = rd(&b[o]); if (!(w0 & ~1u) || (br && (o & 63) != ph)) continue;
        struct I { uint32_t w[4], k[4]; bool hk; }; static I p[2048]; int np = 0; bool ok = false, hb = false; size_t q = o;
        while (np < 2048 && q + 32 < n) { I& i = p[np]; for (int k = 0; k < 4; k++) i.w[k] = rd(&b[q + 4 * k]); q += 16; bool hi = i.w[2] >> 31; i.hk = false; uint32_t op = i.w[0] >> 24 & 63;
            if (br && ((!hi && (op == 0x30 || op == 0x32 || op == 0x3F)) || (hi && op > 5))) break;
            { bool bad = false; for (int k = 1; k < 4; k++) { if ((i.w[k] & 3) == 2) i.hk = true; if ((i.w[k] & 3) == 3) bad = true; } if (bad && br) break; }
            if (hi) hb = true;
            if (i.hk) { for (int k = 0; k < 4; k++) i.k[k] = rd(&b[q + 4 * k]); q += 16; } np++; if (i.w[0] & 1) { ok = true; break; } }
        if (!ok) continue;
        uint64_t h = 1469598103934665603ull ^ (uint64_t)np; for (int i = 0; i < np; i++) for (int k = 0; k < 4; k++) h = (h ^ p[i].w[k]) * 1099511628211ull;
        if (br) { bool pl = np > 2; for (int i = 0; i < np; i++) { uint32_t x = p[i].w[0]; if (!(x >> 9 & 15) && !(p[i].w[2] >> 31) && (x >> 24 & 63) != 0 && (x >> 24 & 63) != 18 && (x >> 24 & 63) < 61) pl = false; } if (!pl) continue; if (seen.count(h ^ 1)) continue; seen.insert(h ^ 1); tot++; for (int i = 0; i < np; i++) cnt[(p[i].w[0] >> 24 & 63) | (p[i].w[2] >> 31) << 6]++;
            if (np > 8 && hb && seen.insert(h).second) { nb++; if (nb < 6) printf("branch program at %zx key %08X, %d instructions\n", o, (uint32_t)(h ^ h >> 32), np); } continue; }
        for (int a = 2; a < c; a++) if ((uint32_t)(h ^ h >> 32) == strtoul(v[a], NULL, 16) && seen.insert(h).second) {
            printf("== %s at %zx, %d instructions\n", v[a], o, np);
            for (int i = 0; i < np; i++) { uint32_t* w = p[i].w; uint32_t op = (w[0] >> 24 & 63) | (w[2] >> 31) << 6; char m[5]; int l = 0; for (int k = 0; k < 4; k++) if (w[0] >> (9 + k) & 1) m[l++] = "xyzw"[k]; m[l] = 0;
                printf("%3d %-6s%s%s %s%d.%s%s", i, N[op] ? N[op] : "?", w[0] >> 31 ? "_sat" : "", w[0] >> 21 & 1 ? "_bx2" : "", w[0] >> 7 & 1 ? "H" : "R", w[0] >> 1 & 63, m, w[0] >> 30 & 1 ? "(none)" : ""); if (w[0] >> 8 & 1) printf(" ->cc%d", w[1] >> 30 & 1);
                if (op >= 0x17 && op <= 0x19 || op == 0x2F || op == 0x31) printf(" t%d", w[0] >> 17 & 15);
                if (op >= 64) { printf(" else %u end %u w1 %08X\n", w[2] & 0x7FFFFFFF, w[3], w[1]); continue; }
                for (int k = 0; k < 3; k++) { uint32_t s = w[1 + k]; const char* X = "xyzw"; bool ab = s >> (k ? 18 : 29) & 1; printf(", %s%s", s >> 17 & 1 ? "-" : "", ab ? "|" : ""); int t = s & 3; if (t == 0) printf("%s%d", s >> 8 & 1 ? "H" : "R", s >> 2 & 63); else if (t == 1) printf("f%d", w[0] >> 13 & 15); else printf("K"); printf(".%c%c%c%c%s", X[s >> 9 & 3], X[s >> 11 & 3], X[s >> 13 & 3], X[s >> 15 & 3], ab ? "|" : ""); }
                uint32_t cn = w[1] >> 18 & 7, sc = w[2] >> 28 & 7, pm = w[2] >> 19 & 511; if (cn != 7) printf(" if cc%d:%d swz %02X", w[1] >> 31, cn, w[1] >> 21 & 255); if (sc) printf(" scale%d", sc); if (pm) printf(" mod%03o", pm); if (w[0] >> 22 & 3) printf(" prec%d", w[0] >> 22 & 3); if (w[3] >> 30 & 1) printf(" INDEX%u", w[3] >> 19 & 2047);
                if (p[i].hk) { float k[4]; memcpy(k, p[i].k, 16); printf("  K=%g %g %g %g", k[0], k[1], k[2], k[3]); } printf("\n"); } } }
    if (br) { printf("%d programs with branches of %d; instructions:", nb, tot); for (int i = 0; i < 128; i++) if (cnt[i]) printf(" %s %d", N[i] ? N[i] : "?", cnt[i]); printf("\n"); } return 0;
}
