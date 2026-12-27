// Menu music for the launcher, from the player's own disc: the game reads its songs in pieces of three Dolby Digital frames (0x900 bytes; several at once after a delay) into a ring of buffers and decrypts them
// there. A few pieces later the plain sound is still in the buffer; a song heard for a minute or more in the menus is kept as data\\music\\<position on the disc>.ac3 (four songs at most).
extern bool rt_racing();   // gcm.cpp
static struct { uint8_t d[9u << 20]; uint32_t len, saved, fd, buf[16], n, got; uint64_t start, next; bool bad; volatile bool writing; uint32_t wlen; char name[48]; volatile uint32_t lock; } g_song;
static DWORD __stdcall song_write(void*) {
    HANDLE h = CreateFileA(g_song.name, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); int64_t had = -1;
    if (h != INVALID_HANDLE_VALUE) { GetFileSizeEx(h, &had); CloseHandle(h); }
    else { WIN32_FIND_DATAA f; int k = 0; HANDLE q = FindFirstFileA("data\\music\\*.ac3", &f); if (q != INVALID_HANDLE_VALUE) { do k++; while (FindNextFileA(q, &f)); FindClose(q); } if (k >= 4) had = 1ll << 40; }
    if (had < (int64_t)g_song.wlen) {
        CreateDirectoryA("data", nullptr); CreateDirectoryA("data\\music", nullptr); h = CreateFileA(g_song.name, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); DWORD w = 0;
        if (h != INVALID_HANDLE_VALUE) { WriteFile(h, g_song.d, g_song.wlen, &w, nullptr); CloseHandle(h); rt_print("[SONG] kept "); rt_print(g_song.name); rt_print(" seconds "); rt_print_dec(g_song.wlen / 24000); rt_print("\n"); }
    }
    g_song.writing = false; return 0;
}
static void song_keep() {
    if (g_song.bad || g_song.writing || g_song.len < 60 * 24000 || g_song.len == g_song.saved) return;
    const char* a = "data\\music\\"; int i = 0; for (; a[i]; i++) g_song.name[i] = a[i]; for (int k = 28; k >= 0; k -= 4) g_song.name[i++] = "0123456789abcdef"[(uint32_t)g_song.start >> k & 15]; a = ".ac3"; for (int k = 0; k < 5; k++) g_song.name[i++] = a[k];
    g_song.wlen = g_song.saved = g_song.len; g_song.writing = true; HANDLE t = CreateThread(nullptr, 0, song_write, nullptr, 0, nullptr); if (t) CloseHandle(t); else g_song.writing = false;
}
static void song_read(uint8_t* m, uint32_t fd, uint64_t pos, uint32_t buf, uint32_t pieces) {   // before the pieces at pos are read into buf
    if (__atomic_exchange_n(&g_song.lock, 1u, __ATOMIC_ACQUIRE)) return;
    if (fd != g_song.fd || pos != g_song.next) {   // another song: they begin with single pieces
        if (pieces > 1) { __atomic_store_n(&g_song.lock, 0u, __ATOMIC_RELEASE); return; }
        song_keep(); g_song.fd = fd; g_song.start = pos; g_song.n = g_song.got = g_song.len = g_song.saved = 0; g_song.bad = g_song.writing;
    }
    if (rt_racing()) g_song.bad = true;
    while (!g_song.bad && g_song.got + 3 <= g_song.n) {
        const uint8_t* p = m + g_song.buf[g_song.got & 15]; bool room = g_song.len + 0x900 <= sizeof g_song.d, ok = room; for (int k = 0; k < 3; k++) ok = ok && p[k * 0x300] == 0x0B && p[k * 0x300 + 1] == 0x77 && p[k * 0x300 + 4] == 0x14;
        if (ok) { __builtin_memcpy(g_song.d + g_song.len, p, 0x900); g_song.len += 0x900; g_song.got++; if (g_song.len >= 60 * 24000 && g_song.len >= g_song.saved * 2) song_keep(); }
        else if (room && g_song.len && g_song.n - g_song.got < 7) break;   // not decrypted yet: at the next read
        else { song_keep(); g_song.bad = true; static int nl; if (nl++ < 4) rt_print("[SONG] not plain sound, skipped\n"); }
    }
    for (uint32_t k = 0; k < pieces; k++) g_song.buf[g_song.n++ & 15] = buf + k * 0x900;
    g_song.next = pos + pieces * 0x900; __atomic_store_n(&g_song.lock, 0u, __ATOMIC_RELEASE);
}
