// The game's own menu music, played quietly while the launcher is in front. The game keeps the songs in data\music (runtime/songs.inc); without them the launcher is silent.
#pragma once
#include "ac3.h"
#include <atomic>
#include <thread>
#include <string>
#include <random>
class Music {
    std::thread t; std::atomic<bool> want{false}, stop{false}; std::wstring dir; HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    enum { N = 6, FR = 3072 };
    static bool load(const std::wstring& f, std::vector<uint8_t>& d) {
        HANDLE h = CreateFileW(f.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); if (h == INVALID_HANDLE_VALUE) return false; LARGE_INTEGER s; DWORD n = 0; bool ok = GetFileSizeEx(h, &s) && s.QuadPart > 1000 && s.QuadPart < 64 << 20;
        if (ok) { d.resize((size_t)s.QuadPart); ok = ReadFile(h, d.data(), (DWORD)d.size(), &n, nullptr) && n == d.size(); } CloseHandle(h); return ok; }
    void run() {
        auto dec = std::make_unique<Ac3>(); std::mt19937 rnd(GetTickCount()); std::vector<std::wstring> list; size_t at = 0; std::vector<uint8_t> song; std::vector<size_t> frames; size_t pos = 0; float gain = 0;
        HWAVEOUT out = nullptr; WAVEHDR hd[N] = {}; static int16_t pcm[N][FR]; float mix[FR]; int k = 0;
        auto close = [&] { if (!out) return; waveOutReset(out); for (auto& h : hd) if (h.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(out, &h, sizeof h); waveOutClose(out); out = nullptr; };
        while (!stop) {
            if (!want && gain <= 0) { close(); WaitForSingleObject(wake, INFINITE); continue; }
            if (pos >= frames.size()) {   // next song; the order is mixed again after each round
                if (at >= list.size()) { std::wstring last = list.empty() ? L"" : list.back(); list.clear(); at = 0; WIN32_FIND_DATAW f; HANDLE q = FindFirstFileW((dir + L"\\*.ac3").c_str(), &f); if (q != INVALID_HANDLE_VALUE) { do list.push_back(dir + L"\\" + f.cFileName); while (FindNextFileW(q, &f)); FindClose(q); } std::shuffle(list.begin(), list.end(), rnd); if (list.size() > 1 && list[0] == last) std::swap(list[0], list.back()); }
                frames.clear(); pos = 0; if (list.empty()) { gain = 0; close(); WaitForSingleObject(wake, 5000); continue; }
                if (load(list[at++], song)) for (size_t p = 0; p < song.size();) { int n = Ac3::frame_size(&song[p], song.size() - p); if (!n) { p++; continue; } if (p + n > song.size()) break; frames.push_back(p); p += n; }
                if (frames.size() < 100) { frames.clear(); if (at >= list.size()) WaitForSingleObject(wake, 2000); }
                continue;
            }
            if (!out) { WAVEFORMATEX wf{WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0}; if (waveOutOpen(&out, WAVE_MAPPER, &wf, (DWORD_PTR)wake, 0, CALLBACK_EVENT)) { out = nullptr; WaitForSingleObject(wake, 3000); continue; } memset(hd, 0, sizeof hd); for (int i = 0; i < N; i++) { hd[i].lpData = (LPSTR)pcm[i]; hd[i].dwBufferLength = sizeof pcm[i]; waveOutPrepareHeader(out, &hd[i], sizeof hd[i]); hd[i].dwFlags |= WHDR_DONE; } k = 0; }
            if (!(hd[k].dwFlags & WHDR_DONE)) { WaitForSingleObject(wake, 200); continue; }
            size_t p = frames[pos], left = frames.size() - pos; int n = Ac3::frame_size(&song[p], song.size() - p); if (!dec->frame(&song[p], n, mix)) memset(mix, 0, sizeof mix); pos++;
            for (int i = 0; i < FR; i += 2) { gain = want ? std::min(1.f, gain + 1 / 38400.f) : std::max(0.f, gain - 1 / 14400.f); float e = std::min({gain, (pos * 1536.f - 1536 + i / 2) / 9600, (left * 1536.f - i / 2) / 144000}) ; e = std::max(0.f, e); e = 0.38f * e * e; for (int c = 0; c < 2; c++) pcm[k][i + c] = (int16_t)std::clamp(mix[i + c] * e * 32767, -32767.f, 32767.f); }
            hd[k].dwFlags &= ~WHDR_DONE; if (waveOutWrite(out, &hd[k], sizeof hd[k])) { close(); WaitForSingleObject(wake, 1000); continue; } k = (k + 1) % N;
        }
        close();
    }
public:
    void play(bool on, const std::wstring& folder) { if (on == want) return; if (on && !t.joinable()) { dir = folder; want = true; t = std::thread([this] { run(); }); return; } want = on; SetEvent(wake); }
    void end() { if (!t.joinable()) return; stop = true; SetEvent(wake); t.join(); }
    static bool any(const std::wstring& folder) { WIN32_FIND_DATAW f; HANDLE q = FindFirstFileW((folder + L"\\*.ac3").c_str(), &f); if (q == INVALID_HANDLE_VALUE) return false; FindClose(q); return true; }
};
