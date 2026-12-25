// Replacement textures (texpack.pak next to the exe, made on the player's PC by tools/texpack.py; ini texpack=0 = off). A texture is recognised by a hash of its guest
// texels, so the same picture is replaced wherever the game loads it. The game's own version is shown until a background thread has handed the big one to the driver.
// File: "GT5PTEX1", u32 count, u32 0, count x TPEnt, then BC7 data (all mip levels, largest first). Debug channel: "texexport <folder>" writes every texture in use as RGBA8.
#include <unordered_map>
#include <vector>
#pragma pack(push, 1)
struct TPEnt { uint64_t key, off; uint32_t size; uint16_t w, h, mips, fmt; uint32_t zero; };
#pragma pack(pop)
struct TPJob { Tex* e; uint64_t key; const TPEnt* p; ID3D11Texture2D* t; ID3D11ShaderResourceView* srv; };
static struct { int on = -1; const uint8_t* d; uint64_t size; std::unordered_map<uint64_t, const TPEnt*>* map; CRITICAL_SECTION cs; HANDLE sem; std::vector<TPJob>*todo, *done; volatile LONG nd; uint32_t n; char exp[MAX_PATH]; } TP;
static uint64_t g_tp_budget = 2600ull << 20;   // video memory for replacements and enlarged copies together (vram.inc lowers it when the card is full)
static uint64_t tp_key(uint64_t hs, uint32_t w, uint32_t h, uint32_t f) { uint64_t k = (hs ^ ((uint64_t)w << 40 | (uint64_t)h << 20 | (f & 0x9F))) * 0x9E3779B97F4A7C15ull; return k ^ k >> 31; }
static DWORD WINAPI tp_worker(void*) {
    for (;;) {
        WaitForSingleObject(TP.sem, INFINITE); EnterCriticalSection(&TP.cs); TPJob j = TP.todo->front(); TP.todo->erase(TP.todo->begin()); LeaveCriticalSection(&TP.cs);
        D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = j.p->w; d.Height = j.p->h; d.MipLevels = j.p->mips; d.ArraySize = 1; d.Format = (DXGI_FORMAT)j.p->fmt; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd[16]; const uint8_t* q = TP.d + j.p->off; uint32_t w = d.Width, h = d.Height;
        for (uint32_t i = 0; i < d.MipLevels; i++) { uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4; sd[i].pSysMem = q; sd[i].SysMemPitch = bw * 16; sd[i].SysMemSlicePitch = 0; q += (size_t)bw * bh * 16; w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; }
        j.t = NULL; j.srv = NULL; if (SUCCEEDED(dev->CreateTexture2D(&d, sd, &j.t)) && FAILED(dev->CreateShaderResourceView(j.t, NULL, &j.srv))) { j.t->Release(); j.t = NULL; }
        EnterCriticalSection(&TP.cs); TP.done->push_back(j); LeaveCriticalSection(&TP.cs); InterlockedIncrement(&TP.nd);
    }
}
static int tp_on() {
    if (TP.on >= 0) return TP.on;
    TP.on = !strstr(opts(), "--texpack=0") && !strstr(opts(), "--notexpack") && !strstr(opts(), "--replay="); InitializeCriticalSection(&TP.cs); TP.map = new std::unordered_map<uint64_t, const TPEnt*>();
    char p[MAX_PATH]; GetModuleFileNameA(NULL, p, MAX_PATH - 32); char* q = strrchr(p, '\\'); strcpy(q ? q + 1 : p, "texpack.pak");
    HANDLE f = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL); if (f == INVALID_HANDLE_VALUE) return TP.on;
    LARGE_INTEGER sz; GetFileSizeEx(f, &sz); HANDLE m = CreateFileMappingA(f, NULL, PAGE_READONLY, 0, 0, NULL); TP.d = m ? (const uint8_t*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : NULL; TP.size = sz.QuadPart; if (m) CloseHandle(m); CloseHandle(f);
    if (!TP.d || TP.size < 16 || memcmp(TP.d, "GT5PTEX1", 8)) { logf_("[TEXPACK] %s is not a texture pack\n", p); TP.d = NULL; return TP.on; }
    uint32_t n; memcpy(&n, TP.d + 8, 4); const TPEnt* e = (const TPEnt*)(TP.d + 16); uint32_t bad = 0; if (16 + (uint64_t)n * sizeof(TPEnt) > TP.size) n = 0;
    for (uint32_t i = 0; i < n; i++) {   // nothing outside the file is ever read, whatever the table says
        uint64_t need = 0; uint32_t w = e[i].w, h = e[i].h; bool ok = w && h && !(w & 3) && !(h & 3) && w <= 8192 && h <= 8192 && e[i].fmt == DXGI_FORMAT_BC7_UNORM && e[i].mips >= 1 && e[i].mips <= ilog2u(w > h ? w : h) + 1;
        if (ok) for (uint32_t k = 0; k < e[i].mips; k++) { need += (uint64_t)((w + 3) / 4) * ((h + 3) / 4) * 16; w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; }
        if (!ok || need != e[i].size || e[i].off > TP.size || e[i].size > TP.size - e[i].off) { bad++; continue; } (*TP.map)[e[i].key] = &e[i]; }
    TP.todo = new std::vector<TPJob>(); TP.done = new std::vector<TPJob>(); TP.sem = CreateSemaphoreA(NULL, 0, 1 << 20, NULL);
    for (int i = 0; i < 2; i++) { HANDLE t = CreateThread(NULL, 0, tp_worker, NULL, 0, NULL); if (t) { SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(t); } }
    logf_("[TEXPACK] %u replacement textures, %u MB, %u bad entries\n", (unsigned)TP.map->size(), (unsigned)(TP.size >> 20), bad); return TP.on;
}
// after a decode: asks for the replacement of this texture; true = there is one, so the enlarger need not run
static bool tp_ask(Tex* e, uint64_t hs) {
    e->tp = 0; if (!tp_on() || !TP.d || g_noup) return false; uint64_t k = tp_key(hs, e->w, e->h, e->fmt); auto it = TP.map->find(k); if (it == TP.map->end() || TU.bytes + it->second->size > g_tp_budget) return false;
    e->tp = k; TPJob j = {e, k, it->second, NULL, NULL}; EnterCriticalSection(&TP.cs); TP.todo->push_back(j); LeaveCriticalSection(&TP.cs); ReleaseSemaphore(TP.sem, 1, NULL); return true;
}
static void tp_tick() {   // end of gpu_flip, renderer thread
    // big copies nothing has drawn for 10 s (the last track's) make room once half of the budget is taken; they come back when they are needed again
    if (TU.bytes > g_tp_budget / 2 && g_frame % 64 == 0) { uint32_t n = 0; uint64_t b = TU.bytes; for (auto& e : g_tc) if (e.srv && e.up && g_frame - e.checked > 600) { tex_drop(&e); e.decoded = 0; e.tp = 0; if (++n == 24) break; }
        static int nl; if (n && nl++ < 40) logf_("[TEXPACK] %u unused big textures freed, %u MB\n", n, (unsigned)((b - TU.bytes) >> 20)); }
    if (!TP.nd) return; std::vector<TPJob> v; EnterCriticalSection(&TP.cs); v.swap(*TP.done); TP.nd = 0; LeaveCriticalSection(&TP.cs);
    for (auto& j : v) { Tex* e = j.e; if (!j.t) continue; if (!e->srv || e->tp != j.key || e->up || !TP.on) { j.srv->Release(); j.t->Release(); continue; }   // the slot has another texture by now
        tex_drop(e); e->t = j.t; e->srv = j.srv; e->up = j.p->size; TU.bytes += e->up; TP.n++; }
}
static void tp_export(uint64_t hs, uint32_t w, uint32_t h, uint32_t f, int u, const uint8_t* px) {
    char n[MAX_PATH + 64]; unsigned long long k = tp_key(hs, w, h, f); snprintf(n, sizeof n, "%s\\%016llx_%ux%u.rgba", TP.exp, k, w, h);
    HANDLE g = CreateFileA(n, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL); if (g == INVALID_HANDLE_VALUE) return; DWORD wr; WriteFile(g, px, w * h * 4, &wr, NULL); CloseHandle(g);
    snprintf(n, sizeof n, "%s\\index.txt", TP.exp); g = CreateFileA(n, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL); if (g == INVALID_HANDLE_VALUE) return;
    uint32_t A = g_reg[(0x1A08 + 0x20 * u) / 4], R = g_reg[(0x1A10 + 0x20 * u) / 4]; int c = snprintf(n, sizeof n, "%016llx %u %u %02x unit %d gamma %x wrap %x remap %08x\n", k, w, h, f, u, (A >> 20) & 15, A & 0xF0F, R); WriteFile(g, n, c, &wr, NULL); CloseHandle(g);
}
