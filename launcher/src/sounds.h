// The game's own menu sounds (cursor, ok, cancel ...), decoded from data\\menu.sgd: the bank "gt5psys", which the game keeps there from the player's disc. Without the file the launcher makes no sounds.
#pragma once
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
enum Snd { SE_OK, SE_CURSOR, SE_NEXT, SE_RETURN, SE_CANCEL, SE_DISABLE, SE_SELECT, SE_PARAM, SE_COUNT };   // the order of the game's list
class Sounds {
    struct Voice { HWAVEOUT out = nullptr; WAVEHDR h{}; };
    std::vector<int16_t> pcm[SE_COUNT]; Voice v[4]; int at = 0; bool good = false; ULONGLONG next_try = 0; int rate = 44100;
    static uint32_t u32(const std::vector<uint8_t>& d, size_t o) { uint32_t x = 0; if (o + 4 <= d.size()) memcpy(&x, &d[o], 4); return x; }
    static std::vector<int16_t> adpcm(const uint8_t* p, size_t n, size_t samples) {   // Sony's 16-byte blocks of 28 samples
        static const int F[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}}; std::vector<int16_t> o; o.reserve(n / 16 * 28); int a = 0, b = 0;
        for (size_t i = 0; i + 16 <= n; i += 16) { int sh = p[i] & 15, f = std::min(p[i] >> 4, 4); if (sh > 12) sh = 9;
            for (int k = 0; k < 28; k++) { int q = p[i + 2 + k / 2] >> (k & 1) * 4 & 15; if (q > 7) q -= 16; int x = std::clamp((q * 4096 >> sh) + ((a * F[f][0] + b * F[f][1]) >> 6), -32768, 32767); b = a; a = x; o.push_back((int16_t)x); } }
        if (o.size() > samples) o.resize(samples); return o; }
public:
    bool load(const std::wstring& file) {
        HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); if (h == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER s; DWORD n = 0; std::vector<uint8_t> d; if (GetFileSizeEx(h, &s) && s.QuadPart > 64 && s.QuadPart < 4 << 20) { d.resize((size_t)s.QuadPart); if (!ReadFile(h, d.data(), (DWORD)d.size(), &n, nullptr)) n = 0; } CloseHandle(h);
        if (n < 64 || n != d.size() || memcmp(d.data(), "SGXD", 4)) return false;
        size_t head = u32(d, 8), o = 16; while (o + 8 < head && o + 8 < d.size() && memcmp(&d[o], "WAVE", 4)) o += 8 + (size_t)u32(d, o + 4);
        if (o + 16 > head || head > d.size() || u32(d, o + 12) < 10) return false;
        std::vector<int16_t> w[10];
        for (int i = 0; i < 10; i++) { size_t e = o + 16 + 56 * i, len = u32(d, e + 44), from = head + (size_t)u32(d, e + 48); if (e + 56 > head || (u32(d, e + 8) & 0xFFFF) != 0x0103 || from > d.size() || len > d.size() - from) return false; rate = (int)u32(d, e + 12); w[i] = adpcm(&d[from], len, u32(d, e + 32)); }
        if (rate < 8000 || rate > 96000) return false;
        static const int L[SE_COUNT] = {0, 1, 2, 4, 6, 7, 8, 9}, R[SE_COUNT] = {0, 1, 3, 5, 6, 7, 8, 9};   // next and return are recorded in stereo
        static const float G[SE_COUNT] = {.40f, .40f, .30f, .30f, .40f, .34f, .40f, .40f};
        for (int k = 0; k < SE_COUNT; k++) { auto &a = w[L[k]], &b = w[R[k]]; size_t m = std::min(a.size(), b.size()); pcm[k].resize(m * 2); for (size_t i = 0; i < m; i++) { pcm[k][i * 2] = (int16_t)(a[i] * G[k]); pcm[k][i * 2 + 1] = (int16_t)(b[i] * G[k]); } }
        return good = true;
    }
    bool ready(const std::wstring& file) { if (!good && GetTickCount64() >= next_try) { next_try = GetTickCount64() + 2000; load(file); } return good; }   // it may appear while the launcher is open
    size_t frames(int k) const { return pcm[k].size() / 2; }
    const std::vector<int16_t>& data(int k) const { return pcm[k]; }
    int hz() const { return rate; }
    void play(Snd k) {
        if (!good || pcm[k].empty()) return; Voice& o = v[at]; at = (at + 1) % 4;
        if (!o.out) { WAVEFORMATEX f{WAVE_FORMAT_PCM, 2, (DWORD)rate, (DWORD)rate * 4, 4, 16, 0}; if (waveOutOpen(&o.out, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL)) { o.out = nullptr; return; } }
        waveOutReset(o.out); if (o.h.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(o.out, &o.h, sizeof o.h);
        o.h = WAVEHDR{}; o.h.lpData = (LPSTR)pcm[k].data(); o.h.dwBufferLength = (DWORD)(pcm[k].size() * 2);
        if (waveOutPrepareHeader(o.out, &o.h, sizeof o.h) || waveOutWrite(o.out, &o.h, sizeof o.h)) close(o);   // another output device by now: opened again next time
    }
    static void close(Voice& o) { if (!o.out) return; waveOutReset(o.out); if (o.h.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(o.out, &o.h, sizeof o.h); waveOutClose(o.out); o.out = nullptr; }
    void end() { for (auto& o : v) close(o); }
};
