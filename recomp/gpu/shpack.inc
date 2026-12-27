// Compiled-shader cache in one file (shadercache.pak next to the exe), read once at start-up. It used to be one small file per shader: opening ~120
// of them on a hard disk at the start of a race froze the game for 2-4 s. Records: u64 hash, u32 kind (first letter of the target), u32 size, bytes.
// Append-only; a cut-off last record is removed at the next start. An existing shadercache/ folder is imported by tools/shpack.py. Included by gpu.cpp.
#include <unordered_map>
static struct { bool open; HANDLE f; uint8_t* data; uint64_t size; std::unordered_map<uint64_t, std::pair<const uint8_t*, uint32_t>>* map; CRITICAL_SECTION cs; } SP;
typedef std::unordered_map<uint64_t, std::pair<const uint8_t*, uint32_t>> SPMap; static SPMap* sp_old;   // shadercache.old: an earlier pack; what is used from it moves to the new one, the rest is dead weight (delete the file when done)
static void sp_put(uint64_t h, char kind, const void* p, uint32_t n);
static uint64_t sp_key(uint64_t h, char kind) { return h ^ (kind == 'p' ? 0 : 0x9E3779B97F4A7C15ull); }
static uint64_t sp_index(const uint8_t* d, uint64_t size, SPMap& m) {
    uint64_t o = 0; while (o + 16 <= size) { uint64_t h; uint32_t k, n; memcpy(&h, d + o, 8); memcpy(&k, d + o + 8, 4); memcpy(&n, d + o + 12, 4); if (n > (8u << 20) || o + 16 + n > size) break; m[sp_key(h, (char)k)] = {d + o + 16, n}; o += 16 + n; }
    return o;
}
static uint8_t* sp_read(HANDLE f, uint64_t* size) {
    LARGE_INTEGER sz; GetFileSizeEx(f, &sz); uint64_t n = sz.QuadPart, o = 0; uint8_t* d = (uint8_t*)malloc(n + 1);
    while (o < n) { DWORD g = 0, w = (DWORD)(n - o > (16u << 20) ? 16u << 20 : n - o); if (!ReadFile(f, d + o, w, &g, NULL) || !g) break; o += g; } *size = o; return d;
}
// shadercache.old is not read into memory: mapped, and its list made in the background. 760 MB of shaders for settings nobody uses any more cost that much memory and 3-7 s at every start.
static DWORD WINAPI sp_old_open(void* a) {
    char* p = (char*)a; strcpy(p + strlen(p) - 3, "old"); HANDLE g = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL); free(p); if (g == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER sz; GetFileSizeEx(g, &sz); HANDLE m = CreateFileMappingA(g, NULL, PAGE_READONLY, 0, 0, NULL); CloseHandle(g); if (!m) return 0; const uint8_t* d = (const uint8_t*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0); CloseHandle(m); if (!d) return 0;
    SPMap* q = new SPMap(); sp_index(d, sz.QuadPart, *q); MemoryBarrier(); sp_old = q; logf_("[GPU] older shaders within reach: %u\n", (unsigned)q->size()); return 0;
}
static void sp_open() {
    if (SP.open) return; SP.open = true; InitializeCriticalSection(&SP.cs); SP.map = new std::unordered_map<uint64_t, std::pair<const uint8_t*, uint32_t>>();
    char p[MAX_PATH]; GetModuleFileNameA(NULL, p, MAX_PATH - 32); char* q = strrchr(p, '\\'); strcpy(q ? q + 1 : p, "shadercache.pak");
    SP.f = CreateFileA(p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (SP.f == INVALID_HANDLE_VALUE) return;
    SP.data = sp_read(SP.f, &SP.size); uint64_t o = sp_index(SP.data, SP.size, *SP.map);
    { HANDLE t = CreateThread(NULL, 0, sp_old_open, _strdup(p), CREATE_SUSPENDED, NULL); if (t) { SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); ResumeThread(t); CloseHandle(t); } }
    if (o < SP.size) { LARGE_INTEGER e; e.QuadPart = o; SetFilePointerEx(SP.f, e, NULL, FILE_BEGIN); SetEndOfFile(SP.f); }   // cut-off tail
    CloseHandle(SP.f); SP.f = CreateFileA(p, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);   // atomic appends: several copies of the game may share the file
    logf_("[GPU] shader cache: %u shaders, %u KB\n", (unsigned)SP.map->size(), (unsigned)(o >> 10));
}
static ID3DBlob* sp_get(uint64_t h, char kind) {
    ID3DBlob* b = NULL; EnterCriticalSection(&SP.cs); auto it = SP.map->find(sp_key(h, kind));
    if (it != SP.map->end() && it->second.second && SUCCEEDED(D3DCreateBlob(it->second.second, &b))) memcpy(b->GetBufferPointer(), it->second.first, it->second.second);
    LeaveCriticalSection(&SP.cs);
    if (!b && sp_old) { auto q = sp_old->find(sp_key(h, kind)); if (q != sp_old->end() && SUCCEEDED(D3DCreateBlob(q->second.second, &b))) { memcpy(b->GetBufferPointer(), q->second.first, q->second.second); sp_put(h, kind, q->second.first, q->second.second); } }
    return b;
}
static void sp_put(uint64_t h, char kind, const void* p, uint32_t n) {   // also called from the compile threads
    ID3DBlob* st = NULL; if (SUCCEEDED(D3DStripShader(p, n, D3DCOMPILER_STRIP_REFLECTION_DATA | D3DCOMPILER_STRIP_DEBUG_INFO, &st)) && st->GetBufferSize() < n) { p = st->GetBufferPointer(); n = (uint32_t)st->GetBufferSize(); }
    EnterCriticalSection(&SP.cs);
    if (SP.map->find(sp_key(h, kind)) == SP.map->end()) {
        uint8_t* r = (uint8_t*)malloc(16 + n); uint32_t k = (uint8_t)kind; memcpy(r, &h, 8); memcpy(r + 8, &k, 4); memcpy(r + 12, &n, 4); memcpy(r + 16, p, n);
        (*SP.map)[sp_key(h, kind)] = {r + 16, n};
        if (SP.f != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(SP.f, r, 16 + n, &w, NULL); }
    }
    LeaveCriticalSection(&SP.cs); if (st) st->Release();
}
