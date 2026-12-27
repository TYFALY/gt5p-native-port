// PS3 file system for the port.
//   /dev_bdvd/... and /app_home/...  -> read-only, served straight from the user's ISO (ISO 9660)
//   /dev_hdd0, /dev_hdd1, /dev_usb000 -> host folders under data\ (save data, game cache)
// Implements both the sys_fs PRX functions (cellFs*) and the lv2 fs syscalls (801..834).
#include "ppu.h"
#include "runtime.h"
#include "win_min.h"
#include "hle.h"

#include "debug.h"
extern GtDbg g_dbg;
enum : uint32_t { FS_OK = 0, FS_ENOENT = 0x80010006u, FS_EBADF = 0x8001002Au, FS_EEXIST = 0x80010014u,
                  FS_EINVAL = 0x80010002u, FS_EIO = 0x8001002Bu, FS_EMFILE = 0x8001002Cu, FS_EISDIR = 0x80010012u,
                  FS_ENOTDIR = 0x8001002Eu, FS_EROFS = 0x80010026u };

// ---- ISO 9660 index -----------------------------------------------------------
struct IsoEntry { char path[160]; uint32_t lba; uint64_t size; bool dir; };
static IsoEntry g_iso[256]; static int g_niso = 0;
static char g_iso_path[520];

static HANDLE iso_open() { return CreateFileA(g_iso_path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); }
void (*g_disc_read)(uint64_t off, uint32_t n) = nullptr;   // gpu dll: learns which textures follow which parts of the disc (texpack.inc)
static bool iso_read(HANDLE h, uint64_t off, void* buf, uint32_t n) {
    if (g_disc_read) g_disc_read(off, n);
    DWORD got = 0; if (!SetFilePointerEx(h, (int64_t)off, nullptr, 0)) return false;
    return ReadFile(h, buf, n, &got, nullptr) && got == n;
}
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static char lower(char ch) { return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch; }
static bool path_eq(const char* a, const char* b) { while (*a && lower(*a) == lower(*b)) { a++; b++; } return *a == *b; }

static void iso_walk(HANDLE h, uint32_t lba, uint32_t size, const char* prefix, int depth) {
    static uint8_t buf[8][65536];
    if (depth >= 8 || size > sizeof buf[0]) return;
    uint8_t* d = buf[depth];
    if (!iso_read(h, (uint64_t)lba * 2048, d, size)) return;
    for (uint32_t i = 0; i < size;) {
        uint8_t l = d[i];
        if (!l) { i = (i / 2048 + 1) * 2048; continue; }
        uint8_t* r = d + i; i += l;
        uint32_t elba = r[2] | r[3] << 8 | r[4] << 16 | (uint32_t)r[5] << 24;
        uint32_t esz = r[10] | r[11] << 8 | r[12] << 16 | (uint32_t)r[13] << 24;
        uint8_t fl = r[25], nl = r[32];
        if (nl == 1 && (r[33] == 0 || r[33] == 1)) continue;
        char name[128]; int k = 0;
        for (int j = 0; j < nl && r[33 + j] != ';' && k < 127; j++) name[k++] = (char)r[33 + j];
        name[k] = 0;
        char full[160]; int p = 0;
        for (const char* s = prefix; *s && p < 150; s++) full[p++] = *s;
        full[p++] = '/'; for (int j = 0; name[j] && p < 159; j++) full[p++] = name[j]; full[p] = 0;
        // multi-extent files (GT.VOL, TV.DAT) appear several times with contiguous extents: merge them
        if (g_niso && !(fl & 2) && path_eq(g_iso[g_niso - 1].path, full)) { g_iso[g_niso - 1].size += esz; continue; }
        if (g_niso >= 256) return;
        IsoEntry& e = g_iso[g_niso++];
        __builtin_memcpy(e.path, full, sizeof full); e.lba = elba; e.size = esz; e.dir = (fl & 2) != 0;
        if (e.dir) iso_walk(h, elba, esz, full, depth + 1);
    }
}

bool fs_init(const char* iso_path) {
    int n = slen(iso_path); if (n >= (int)sizeof g_iso_path) return false;
    __builtin_memcpy(g_iso_path, iso_path, n + 1);
    HANDLE h = iso_open(); if (h == INVALID_HANDLE_VALUE) return false;
    static uint8_t pvd[2048];
    bool ok = iso_read(h, 16 * 2048, pvd, 2048) && pvd[1] == 'C' && pvd[2] == 'D';
    if (ok) {
        uint8_t* root = pvd + 156;
        iso_walk(h, root[2] | root[3] << 8 | root[4] << 16 | (uint32_t)root[5] << 24,
                 root[10] | root[11] << 8 | root[12] << 16 | (uint32_t)root[13] << 24, "", 0);
    }
    CloseHandle(h);
    CreateDirectoryA("data", nullptr);
    rt_print("[FS] ISO entries: "); rt_print_dec(g_niso); rt_print("\n");
    return ok && g_niso > 0;
}

// ---- path resolution -----------------------------------------------------------
enum Kind { K_NONE, K_ISO_FILE, K_ISO_DIR, K_ISO_ROOT, K_HOST };
struct Resolved { Kind kind; const IsoEntry* iso; char host[400]; };

static bool starts(const char* s, const char* p, const char** rest) {
    while (*p) { if (lower(*s) != lower(*p)) return false; s++; p++; }
    if (*s && *s != '/') return false;
    *rest = s; return true;
}
static Resolved resolve(const char* gpath) {
    Resolved r; r.kind = K_NONE; r.iso = nullptr; r.host[0] = 0;
    const char* rest;
    char iso_rel[200]; iso_rel[0] = 0;
    if (starts(gpath, "/dev_bdvd", &rest)) { int n = slen(rest); if (n > 190) return r; __builtin_memcpy(iso_rel, rest, n + 1); }
    else if (starts(gpath, "/app_home", &rest)) {
        const char* base = "/PS3_GAME/USRDIR"; int b = slen(base), n = slen(rest); if (n > 180) return r;
        __builtin_memcpy(iso_rel, base, b); __builtin_memcpy(iso_rel + b, rest, n + 1);
    } else {
        static const char* host_roots[] = {"/dev_hdd0", "/dev_hdd1", "/dev_usb000"};
        for (const char* hr : host_roots) {
            if (!starts(gpath, hr, &rest)) continue;
            for (const char* q = rest; *q; q++) if (q[0] == '.' && q[1] == '.') return r;  // never escape the data folder
            int p = 0; const char* pre = "data\\";
            for (; pre[p]; p++) r.host[p] = pre[p];
            for (const char* q = hr + 1; *q; q++) r.host[p++] = *q;
            for (const char* q = rest; *q && p < 398; q++) r.host[p++] = *q == '/' ? '\\' : *q;
            while (p > 0 && r.host[p - 1] == '\\') p--;
            r.host[p] = 0; r.kind = K_HOST; return r;
        }
        return r;
    }
    int n = slen(iso_rel); while (n > 0 && iso_rel[n - 1] == '/') iso_rel[--n] = 0;
    if (!n) { r.kind = K_ISO_ROOT; return r; }
    for (int i = 0; i < g_niso; i++) if (path_eq(g_iso[i].path, iso_rel)) { r.iso = &g_iso[i]; r.kind = g_iso[i].dir ? K_ISO_DIR : K_ISO_FILE; return r; }
    return r;
}
static void make_host_dirs(const char* host) {  // create every parent folder of a host path
    char tmp[400]; int n = slen(host);
    for (int i = 0; i < n; i++) { tmp[i] = host[i]; if (host[i] == '\\') { tmp[i] = 0; CreateDirectoryA(tmp, nullptr); tmp[i] = '\\'; } }
}

// ---- descriptors -------------------------------------------------------------------
struct Fd { bool used, dir; HANDLE h; const IsoEntry* iso; uint64_t pos; int dir_next; char dir_path[400]; HANDLE find; bool find_first; WIN32_FIND_DATAA fd; Kind kind; };
static Fd g_fds[64];
static volatile int g_fs_lock = 0;
static void lock() { while (__atomic_exchange_n(&g_fs_lock, 1, __ATOMIC_ACQUIRE)) Sleep(0); }
static void unlock() { __atomic_store_n(&g_fs_lock, 0, __ATOMIC_RELEASE); }
static int fd_alloc() { lock(); for (int i = 3; i < 64; i++) if (!g_fds[i].used) { __builtin_memset(&g_fds[i], 0, sizeof g_fds[i]); g_fds[i].used = true; unlock(); return i; } unlock(); return -1; }
static Fd* fd_get(uint32_t fd) { return fd < 64 && g_fds[fd].used ? &g_fds[fd] : nullptr; }

static void fill_stat(uint8_t* m, uint32_t p, bool dir, uint64_t size, bool ro) {
    __builtin_memset(m + p, 0, 52);
    st32(m, p, dir ? (0040000u | (ro ? 0555u : 0777u)) : (0100000u | (ro ? 0444u : 0666u)));
    st64(m, p + 36, size); st64(m, p + 44, 512);
}
static uint32_t fs_stat(uint8_t* m, const char* path, uint32_t sb) {
    Resolved r = resolve(path);
    switch (r.kind) {
    case K_ISO_ROOT: fill_stat(m, sb, true, 0, true); return FS_OK;
    case K_ISO_DIR: fill_stat(m, sb, true, 0, true); return FS_OK;
    case K_ISO_FILE: fill_stat(m, sb, false, r.iso->size, true); return FS_OK;
    case K_HOST: {
        DWORD a = GetFileAttributesA(r.host); if (a == INVALID_FILE_ATTRIBUTES) return FS_ENOENT;
        uint64_t size = 0;
        if (!(a & FILE_ATTRIBUTE_DIRECTORY)) { HANDLE h = CreateFileA(r.host, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) { int64_t s; GetFileSizeEx(h, &s); size = (uint64_t)s; CloseHandle(h); } }
        fill_stat(m, sb, (a & FILE_ATTRIBUTE_DIRECTORY) != 0, size, false); return FS_OK;
    }
    default: return FS_ENOENT;
    }
}
static uint32_t fs_open(uint8_t* m, const char* path, uint32_t flags, uint32_t pfd) {
    rt_print("[FS] open "); rt_print(path); rt_print("\n");
    Resolved r = resolve(path);
    int fd;
    if (r.kind == K_ISO_FILE) {
        if (flags & 3) return FS_EROFS;
        if ((fd = fd_alloc()) < 0) return FS_EMFILE;
        g_fds[fd].h = iso_open(); g_fds[fd].iso = r.iso; g_fds[fd].kind = K_ISO_FILE;
    } else if (r.kind == K_HOST) {
        DWORD access = (flags & 3) == 0 ? GENERIC_READ : (flags & 3) == 1 ? GENERIC_WRITE : (GENERIC_READ | GENERIC_WRITE);
        DWORD disp = (flags & 0x40) ? ((flags & 0x80) ? CREATE_NEW : (flags & 0x200) ? CREATE_ALWAYS : OPEN_ALWAYS)
                                    : ((flags & 0x200) ? TRUNCATE_EXISTING : OPEN_EXISTING);
        if (flags & 0x40) make_host_dirs(r.host);
        HANDLE h = CreateFileA(r.host, access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, disp, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return (flags & 0x80) && GetFileAttributesA(r.host) != INVALID_FILE_ATTRIBUTES ? FS_EEXIST : FS_ENOENT;
        if ((fd = fd_alloc()) < 0) { CloseHandle(h); return FS_EMFILE; }
        g_fds[fd].h = h; g_fds[fd].kind = K_HOST;
        if (flags & 0x400) { int64_t s; GetFileSizeEx(h, &s); g_fds[fd].pos = (uint64_t)s; }
    } else if (r.kind == K_ISO_DIR || r.kind == K_ISO_ROOT) return FS_EISDIR;
    else { rt_print("[FS] open missing \""); rt_print(path); rt_print("\"\n"); return FS_ENOENT; }
    st32(m, pfd, (uint32_t)fd);
    return FS_OK;
}
#include "songs.inc"
static uint32_t fs_read(uint8_t* m, uint32_t fd, uint32_t buf, uint64_t n, uint32_t pnread) {
    Fd* f = fd_get(fd); if (!f || f->dir) return FS_EBADF;
    uint64_t got = 0;
    if (uint32_t k = g_dbg.knob[13]) { uint32_t t = (uint32_t)(__builtin_ia32_rdtsc() >> 4) * 2654435761u >> 16; if (t % 1000 < (k & 0xFFFF)) Sleep(k >> 16); }   // `gt5.py knob 13 (ms << 16 | per mille)`: a slow disk, to provoke loading races
    if (f->kind == K_ISO_FILE) {
        if (n >= 0x900 && n <= 0x4800 && n % 0x900 == 0) song_read(m, fd, f->pos, buf, (uint32_t)n / 0x900);
        if (f->pos < f->iso->size) {
            uint64_t take = f->iso->size - f->pos; if (take > n) take = n;
            if (!iso_read(f->h, (uint64_t)f->iso->lba * 2048 + f->pos, m + buf, (uint32_t)take)) return FS_EIO;
            got = take;
        }
    } else {
        DWORD g = 0; SetFilePointerEx(f->h, (int64_t)f->pos, nullptr, 0);
        extern void rt_mem_touched(uint32_t, uint32_t);
        if (!ReadFile(f->h, m + buf, (DWORD)n, &g, nullptr)) return FS_EIO; rt_mem_touched((uint32_t)buf, g);
        got = g;
    }
    rt_print("[FS] read fd "); rt_print_dec(fd); rt_print(" pos "); rt_print_hex(f->pos, 8); rt_print(" nfull "); rt_print_hex(n >> 24, 4); rt_print(" n "); rt_print_hex(n, 6); rt_print(" got "); rt_print_hex(got, 6);
    rt_print(" -> "); rt_print_hex(buf, 8); rt_print(" thr "); rt_print_hex(GetCurrentThreadId(), 4); rt_print(" :");
    for (uint32_t i = 0; i < 16 && i < got; i++) { rt_print(" "); rt_print_hex(m[buf + i], 2); }
    rt_print("\n");
    f->pos += got;
    if (pnread) st64(m, pnread, got);
    return FS_OK;
}
static uint32_t fs_write(uint8_t* m, uint32_t fd, uint32_t buf, uint64_t n, uint32_t pnw) {
    Fd* f = fd_get(fd); if (!f || f->dir) return FS_EBADF;
    if (f->kind != K_HOST) return FS_EROFS;
    DWORD w = 0; SetFilePointerEx(f->h, (int64_t)f->pos, nullptr, 0);
    if (!WriteFile(f->h, m + buf, (DWORD)n, &w, nullptr)) return FS_EIO;
    f->pos += w; if (pnw) st64(m, pnw, w);
    return FS_OK;
}
static uint32_t fs_close(uint32_t fd) {
    Fd* f = fd_get(fd); if (!f) return FS_EBADF;
    if (f->h) CloseHandle(f->h);
    if (f->find && f->find != INVALID_HANDLE_VALUE) FindClose(f->find);
    f->used = false; return FS_OK;
}
static uint32_t fs_lseek(uint8_t* m, uint32_t fd, int64_t off, uint32_t whence, uint32_t ppos) {
    Fd* f = fd_get(fd); if (!f || f->dir) return FS_EBADF;
    int64_t size = 0;
    if (f->kind == K_ISO_FILE) size = (int64_t)f->iso->size; else GetFileSizeEx(f->h, &size);
    int64_t np = whence == 0 ? off : whence == 1 ? (int64_t)f->pos + off : whence == 2 ? size + off : -1;
    if (np < 0) return FS_EINVAL;
    f->pos = (uint64_t)np; if (ppos) st64(m, ppos, f->pos);
    return FS_OK;
}
static uint32_t fs_fstat(uint8_t* m, uint32_t fd, uint32_t sb) {
    Fd* f = fd_get(fd); if (!f) return FS_EBADF;
    if (f->dir) { fill_stat(m, sb, true, 0, f->kind != K_HOST); return FS_OK; }
    int64_t size = 0;
    if (f->kind == K_ISO_FILE) size = (int64_t)f->iso->size; else GetFileSizeEx(f->h, &size);
    fill_stat(m, sb, false, (uint64_t)size, f->kind != K_HOST); return FS_OK;
}
static uint32_t fs_opendir(uint8_t* m, const char* path, uint32_t pfd) {
    Resolved r = resolve(path);
    if (r.kind == K_ISO_FILE) return FS_ENOTDIR;
    if (r.kind == K_NONE) return FS_ENOENT;
    int fd = fd_alloc(); if (fd < 0) return FS_EMFILE;
    Fd& f = g_fds[fd]; f.dir = true; f.kind = r.kind;
    if (r.kind == K_HOST) {
        int n = slen(r.host); __builtin_memcpy(f.dir_path, r.host, n); __builtin_memcpy(f.dir_path + n, "\\*", 3);
        f.find = FindFirstFileA(f.dir_path, &f.fd); f.find_first = true;
        if (f.find == INVALID_HANDLE_VALUE && GetFileAttributesA(r.host) == INVALID_FILE_ATTRIBUTES) { f.used = false; return FS_ENOENT; }
    } else {
        const char* p = r.iso ? r.iso->path : ""; int n = slen(p);
        __builtin_memcpy(f.dir_path, p, n + 1); f.dir_next = 0;
    }
    st32(m, pfd, (uint32_t)fd); return FS_OK;
}
static uint32_t fs_readdir(uint8_t* m, uint32_t fd, uint32_t pent, uint32_t pnread) {
    Fd* f = fd_get(fd); if (!f || !f->dir) return FS_EBADF;
    const char* name = nullptr; bool isdir = false;
    if (f->kind == K_HOST) {
        if (f->find != INVALID_HANDLE_VALUE && (f->find_first || FindNextFileA(f->find, &f->fd))) {
            f->find_first = false; name = f->fd.cFileName; isdir = (f->fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        }
    } else {
        int plen = slen(f->dir_path);
        for (; f->dir_next < g_niso; f->dir_next++) {
            const char* p = g_iso[f->dir_next].path;
            bool child = true;
            for (int i = 0; i < plen; i++) if (lower(p[i]) != lower(f->dir_path[i])) { child = false; break; }
            if (!child || p[plen] != '/') continue;
            bool direct = true; for (const char* q = p + plen + 1; *q; q++) if (*q == '/') direct = false;
            if (!direct) continue;
            name = p + plen + 1; isdir = g_iso[f->dir_next].dir; f->dir_next++; break;
        }
    }
    if (!name) { st64(m, pnread, 0); return FS_OK; }
    int n = slen(name); if (n > 255) n = 255;
    m[pent] = isdir ? 1 : 2; m[pent + 1] = (uint8_t)n;
    __builtin_memcpy(m + pent + 2, name, n); m[pent + 2 + n] = 0;
    st64(m, pnread, 258);
    return FS_OK;
}
static uint32_t fs_mkdir(const char* path) {
    Resolved r = resolve(path); if (r.kind != K_HOST) return r.kind == K_NONE ? FS_ENOENT : FS_EROFS;
    make_host_dirs(r.host);
    if (CreateDirectoryA(r.host, nullptr)) return FS_OK;
    return GetFileAttributesA(r.host) != INVALID_FILE_ATTRIBUTES ? FS_EEXIST : FS_EIO;
}
static uint32_t fs_unlink(const char* path, bool dir) {
    Resolved r = resolve(path); if (r.kind != K_HOST) return r.kind == K_NONE ? FS_ENOENT : FS_EROFS;
    return (dir ? RemoveDirectoryA(r.host) : DeleteFileA(r.host)) ? FS_OK : FS_ENOENT;
}
static uint32_t fs_rename(const char* a, const char* b) {
    Resolved ra = resolve(a), rb = resolve(b);
    if (ra.kind != K_HOST || rb.kind != K_HOST) return FS_EROFS;
    return MoveFileExA(ra.host, rb.host, MOVEFILE_REPLACE_EXISTING) ? FS_OK : FS_ENOENT;
}
static uint32_t fs_truncate_fd(uint32_t fd, uint64_t size) {
    Fd* f = fd_get(fd); if (!f || f->kind != K_HOST) return FS_EBADF;
    SetFilePointerEx(f->h, (int64_t)size, nullptr, 0); SetEndOfFile(f->h); return FS_OK;
}
static uint32_t fs_truncate(const char* path, uint64_t size) {
    Resolved r = resolve(path); if (r.kind != K_HOST) return FS_EROFS;
    HANDLE h = CreateFileA(r.host, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return FS_ENOENT;
    SetFilePointerEx(h, (int64_t)size, nullptr, 0); SetEndOfFile(h); CloseHandle(h); return FS_OK;
}

static const char* gstr(uint8_t* m, uint64_t a) { return (const char*)m + (uint32_t)a; }

// ---- lv2 syscalls (called from lv2.cpp); returns true when handled
bool fs_syscall(PPUContext& c, uint8_t* m, int n) {
    uint64_t* r = c.r;
    switch (n) {
    case 801: r[3] = fs_open(m, gstr(m, r[3]), (uint32_t)r[4], (uint32_t)r[5]); return true;
    case 802: r[3] = fs_read(m, (uint32_t)r[3], (uint32_t)r[4], r[5], (uint32_t)r[6]); return true;
    case 803: r[3] = fs_write(m, (uint32_t)r[3], (uint32_t)r[4], r[5], (uint32_t)r[6]); return true;
    case 804: r[3] = fs_close((uint32_t)r[3]); return true;
    case 805: r[3] = fs_opendir(m, gstr(m, r[3]), (uint32_t)r[4]); return true;
    case 806: r[3] = fs_readdir(m, (uint32_t)r[3], (uint32_t)r[4], (uint32_t)r[5]); return true;
    case 807: r[3] = fs_close((uint32_t)r[3]); return true;
    case 808: r[3] = fs_stat(m, gstr(m, r[3]), (uint32_t)r[4]); return true;
    case 809: r[3] = fs_fstat(m, (uint32_t)r[3], (uint32_t)r[4]); return true;
    case 811: r[3] = fs_mkdir(gstr(m, r[3])); return true;
    case 812: r[3] = fs_rename(gstr(m, r[3]), gstr(m, r[4])); return true;
    case 813: r[3] = fs_unlink(gstr(m, r[3]), true); return true;
    case 814: r[3] = fs_unlink(gstr(m, r[3]), false); return true;
    case 815: case 834: case 820: case 819: r[3] = FS_OK; return true;      // utime, chmod, fsync, fdatasync
    case 818: r[3] = fs_lseek(m, (uint32_t)r[3], (int64_t)r[4], (uint32_t)r[5], (uint32_t)r[6]); return true;
    case 831: r[3] = fs_truncate(gstr(m, r[3]), r[4]); return true;
    case 832: r[3] = fs_truncate_fd((uint32_t)r[3], r[4]); return true;
    case 821: case 822:                                                      // fget_block_size / get_block_size
        if (r[5]) st64(m, (uint32_t)r[5], 2048); if (r[6]) st64(m, (uint32_t)r[6], 2048); r[3] = FS_OK; return true;
    case 817: r[3] = FS_OK; return true;                                     // fcntl
    }
    return false;
}

// ---- cellFs PRX functions
static void h_Open(PPUContext& c, uint8_t* m) { c.r[3] = fs_open(m, gstr(m, c.r[3]), (uint32_t)c.r[4], (uint32_t)c.r[5]); }
static void h_Read(PPUContext& c, uint8_t* m) { c.r[3] = fs_read(m, (uint32_t)c.r[3], (uint32_t)c.r[4], c.r[5], (uint32_t)c.r[6]); }
static void h_Write(PPUContext& c, uint8_t* m) { c.r[3] = fs_write(m, (uint32_t)c.r[3], (uint32_t)c.r[4], c.r[5], (uint32_t)c.r[6]); }
static void h_Close(PPUContext& c, uint8_t*) { c.r[3] = fs_close((uint32_t)c.r[3]); }
static void h_Opendir(PPUContext& c, uint8_t* m) { c.r[3] = fs_opendir(m, gstr(m, c.r[3]), (uint32_t)c.r[4]); }
static void h_Readdir(PPUContext& c, uint8_t* m) { c.r[3] = fs_readdir(m, (uint32_t)c.r[3], (uint32_t)c.r[4], (uint32_t)c.r[5]); }
static void h_Stat(PPUContext& c, uint8_t* m) { c.r[3] = fs_stat(m, gstr(m, c.r[3]), (uint32_t)c.r[4]); }
static void h_Fstat(PPUContext& c, uint8_t* m) { c.r[3] = fs_fstat(m, (uint32_t)c.r[3], (uint32_t)c.r[4]); }
static void h_Lseek(PPUContext& c, uint8_t* m) { c.r[3] = fs_lseek(m, (uint32_t)c.r[3], (int64_t)c.r[4], (uint32_t)c.r[5], (uint32_t)c.r[6]); }
static void h_Mkdir(PPUContext& c, uint8_t* m) { c.r[3] = fs_mkdir(gstr(m, c.r[3])); }
static void h_Rmdir(PPUContext& c, uint8_t* m) { c.r[3] = fs_unlink(gstr(m, c.r[3]), true); }
static void h_Unlink(PPUContext& c, uint8_t* m) { c.r[3] = fs_unlink(gstr(m, c.r[3]), false); }
static void h_Rename(PPUContext& c, uint8_t* m) { c.r[3] = fs_rename(gstr(m, c.r[3]), gstr(m, c.r[4])); }
static void h_Truncate(PPUContext& c, uint8_t* m) { c.r[3] = fs_truncate(gstr(m, c.r[3]), c.r[4]); }
static void h_Ftruncate(PPUContext& c, uint8_t*) { c.r[3] = fs_truncate_fd((uint32_t)c.r[3], c.r[4]); }
static void h_okfs(PPUContext& c, uint8_t*) { c.r[3] = 0; }
static void h_GetBlockSize(PPUContext& c, uint8_t* m) {  // (path|fd, *sector_size, *block_size)
    if (c.r[4]) st64(m, (uint32_t)c.r[4], 2048); if (c.r[5]) st64(m, (uint32_t)c.r[5], 2048); c.r[3] = 0;
}
static void h_GetFreeSize(PPUContext& c, uint8_t* m) {   // (path, *block_size u32, *block_count u64)
    st32(m, (uint32_t)c.r[4], 4096); st64(m, (uint32_t)c.r[5], 8ull << 20); c.r[3] = 0;   // report 32 GiB free
}

extern const HleReg g_fs_handlers[] = {
    {"cellFsOpen", h_Open}, {"cellFsRead", h_Read}, {"cellFsWrite", h_Write}, {"cellFsClose", h_Close},
    {"cellFsOpendir", h_Opendir}, {"cellFsReaddir", h_Readdir}, {"cellFsClosedir", h_Close},
    {"cellFsStat", h_Stat}, {"cellFsFstat", h_Fstat}, {"cellFsLseek", h_Lseek}, {"cellFsMkdir", h_Mkdir},
    {"cellFsRmdir", h_Rmdir}, {"cellFsUnlink", h_Unlink}, {"cellFsRename", h_Rename},
    {"cellFsTruncate", h_Truncate}, {"cellFsFtruncate", h_Ftruncate}, {"cellFsFsync", h_okfs},
    {"cellFsChmod", h_okfs}, {"cellFsUtime", h_okfs}, {"cellFsGetBlockSize", h_GetBlockSize},
    {"cellFsFGetBlockSize", h_GetBlockSize}, {"cellFsGetFreeSize", h_GetFreeSize},
};
extern const size_t g_fs_handler_count = sizeof(g_fs_handlers) / sizeof(g_fs_handlers[0]);
