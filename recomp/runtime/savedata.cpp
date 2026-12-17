// cellSaveData: save games live in data\savedata\<dirName>\ next to the executable's working folder.
// The game drives everything through its callbacks (funcStat, funcFile, funcFixed, funcList), which are
// called here on the calling guest thread, exactly as the system software does it.
#include "ppu.h"
#include "runtime.h"
#include "win_min.h"
#include "hle.h"

void kernel_call_guest(PPUContext& c, uint32_t opd, uint64_t a0, uint64_t a1, uint64_t a2);

static const uint32_t ERR_CBRESULT = 0x8002B401, ERR_PARAM = 0x8002B404, ERR_NODATA = 0x8002B410;
enum { CB_OK_LAST_NOCONFIRM = 2, CB_OK_LAST = 1, CB_OK_NEXT = 0 };
enum { OP_READ = 0, OP_WRITE = 1, OP_DELETE = 2, OP_WRITE_NOTRUNC = 3 };

// guest structure sizes / offsets
static const uint32_t CBRESULT_SIZE = 0x20, STATGET_SIZE = 1704, STATSET_SIZE = 0x10, FILEGET_SIZE = 0x48, FILESET_SIZE = 0x30;
static const uint32_t SYSPARAM_SIZE = 1552, FILESTAT_SIZE = 56;

static void str_copy(char* d, const char* s, int max) { int i = 0; for (; s[i] && i < max - 1; i++) d[i] = s[i]; d[i] = 0; }
static void str_cat(char* d, const char* s, int max) { int n = 0; while (d[n]) n++; str_copy(d + n, s, max - n); }
static void guest_zero(uint8_t* m, uint32_t a, uint32_t n) { __builtin_memset(m + a, 0, n); }

static void save_root(char* out, int max) {
    str_copy(out, "data", max); CreateDirectoryA(out, nullptr);
    str_cat(out, "\\savedata", max); CreateDirectoryA(out, nullptr);
}
static void dir_path(char* out, int max, const char* dir) { save_root(out, max); str_cat(out, "\\", max); str_cat(out, dir, max); }
static bool dir_exists(const char* p) { DWORD a = GetFileAttributesA(p); return a != 0xFFFFFFFFu && (a & 0x10); }

static const char* content_name(uint32_t type) {
    switch (type) { case 2: return "ICON0.PNG"; case 3: return "ICON1.PAM"; case 4: return "PIC1.PNG"; case 5: return "SND0.AT3"; }
    return nullptr;
}

// Fills statGet for an existing or new directory and the file list in setBuf->buf.
static void fill_stat(uint8_t* m, uint32_t stat, uint32_t setbuf, const char* dir, const char* path, bool exists) {
    guest_zero(m, stat, STATGET_SIZE);
    st32(m, stat + 0, 10u * 1024 * 1024);                     // hddFreeSizeKB
    st32(m, stat + 4, exists ? 0 : 1);                         // isNewData
    str_copy((char*)m + stat + 8 + 24, dir, 32);               // dir.dirName
    uint32_t list = ld32(m, setbuf + 36), list_max = ld32(m, setbuf + 4), n = 0, total = 0;
    if (exists) {
        char p[300]; str_copy(p, path, 300); str_cat(p, "\\PARAM.bin", 300);
        HANDLE h = CreateFileA(p, 0x80000000, 1, nullptr, 3, 0x80, nullptr);
        if (h != (HANDLE)(intptr_t)-1) { DWORD got; ReadFile(h, m + stat + 64, SYSPARAM_SIZE, &got, nullptr); CloseHandle(h); }
        str_copy(p, path, 300); str_cat(p, "\\*", 300);
        WIN32_FIND_DATAA fd; HANDLE f = FindFirstFileA(p, &fd);
        if (f != (HANDLE)(intptr_t)-1) {
            do {
                if (fd.dwFileAttributes & 0x10) continue;
                bool param = true; const char* a = fd.cFileName; const char* b = "PARAM.bin";
                for (int i = 0; ; i++) { if (a[i] != b[i]) { param = false; break; } if (!a[i]) break; }
                if (param) continue;
                total += fd.nFileSizeLow;
                if (list && n < list_max) {
                    uint32_t e = list + FILESTAT_SIZE * n; guest_zero(m, e, FILESTAT_SIZE);
                    uint32_t type = 1;
                    for (uint32_t t = 2; t <= 5; t++) { const char* cn = content_name(t); bool eq = true;
                        for (int i = 0; ; i++) { if (cn[i] != a[i]) { eq = false; break; } if (!a[i]) break; } if (eq) type = t; }
                    st32(m, e + 0, type); st64(m, e + 8, fd.nFileSizeLow);
                    str_copy((char*)m + e + 40, a, 13);
                }
                n++;
            } while (FindNextFileA(f, &fd));
            FindClose(f);
        }
    }
    st32(m, stat + 1620, (total + 1023) / 1024);              // sizeKB
    st32(m, stat + 1628, n);                                   // fileNum
    st32(m, stat + 1632, n < ld32(m, setbuf + 4) ? n : ld32(m, setbuf + 4));   // fileListNum
    st32(m, stat + 1636, list);                                // fileList
}

static int32_t file_ops(PPUContext& c, uint8_t* m, uint32_t funcFile, uint32_t res, uint32_t userdata, const char* path) {
    uint32_t fget = res + CBRESULT_SIZE, fset = fget + FILEGET_SIZE;
    guest_zero(m, fget, FILEGET_SIZE);
    for (int iter = 0; iter < 4096; iter++) {
        guest_zero(m, res, CBRESULT_SIZE); st32(m, res + 16, userdata);
        guest_zero(m, fset, FILESET_SIZE);
        kernel_call_guest(c, funcFile, res, fget, fset);
        int32_t r = (int32_t)ld32(m, res);
        if (r < 0) return (int32_t)ERR_CBRESULT;
        if (r == CB_OK_LAST || r == CB_OK_LAST_NOCONFIRM) return 0;
        uint32_t op = ld32(m, fset + 0), type = ld32(m, fset + 8), name = ld32(m, fset + 28);
        uint32_t off = ld32(m, fset + 32), size = ld32(m, fset + 36), bufsize = ld32(m, fset + 40), buf = ld32(m, fset + 44);
        char p[300]; str_copy(p, path, 300); str_cat(p, "\\", 300);
        const char* cn = content_name(type);
        str_cat(p, cn ? cn : (name ? (const char*)m + name : "NONAME"), 300);
        uint32_t done = 0;
        if (op == OP_READ) {
            HANDLE h = CreateFileA(p, 0x80000000, 1, nullptr, 3, 0x80, nullptr);
            if (h == (HANDLE)(intptr_t)-1) { rt_print("[SAVE] read missing "); rt_print(p); rt_print("\n"); return (int32_t)ERR_CBRESULT; }
            SetFilePointerEx(h, off, nullptr, 0);
            DWORD got = 0; uint32_t want = size < bufsize ? size : bufsize; if (!want) want = bufsize;
            ReadFile(h, m + buf, want, &got, nullptr); CloseHandle(h); done = got;
        } else if (op == OP_WRITE || op == OP_WRITE_NOTRUNC) {
            CreateDirectoryA(path, nullptr);
            HANDLE h = CreateFileA(p, 0xC0000000, 0, nullptr, 4 /*OPEN_ALWAYS*/, 0x80, nullptr);
            if (h == (HANDLE)(intptr_t)-1) return (int32_t)ERR_CBRESULT;
            SetFilePointerEx(h, off, nullptr, 0);
            DWORD wr = 0; WriteFile(h, m + buf, size, &wr, nullptr);
            if (op == OP_WRITE) SetEndOfFile(h);
            CloseHandle(h); done = wr;
        } else if (op == OP_DELETE) {
            DeleteFileA(p);
        }
        rt_print("[SAVE] "); rt_print(op == OP_READ ? "read " : op == OP_DELETE ? "delete " : "write "); rt_print(p);
        rt_print(" "); rt_print_dec(done); rt_print(" bytes\n");
        st32(m, fget + 0, done);                                // excSize
    }
    return 0;
}

// Shared body: dir chosen; run funcStat then funcFile.
static bool g_try_stat_new = true;
static int32_t run_op(PPUContext& c, uint8_t* m, bool load, const char* dir, uint32_t setbuf, uint32_t funcStat,
                      uint32_t funcFile, uint32_t userdata, uint32_t scratch) {
    char path[300]; dir_path(path, 300, dir);
    bool exists = dir_exists(path);
    rt_print("[SAVE] "); rt_print(load ? "load " : "save "); rt_print(dir); rt_print(exists ? " (exists)\n" : " (no data)\n");
    if (load && !exists && !g_try_stat_new) return (int32_t)ERR_NODATA;
    uint32_t res = scratch, stat = res + 0x100, sset = stat + 0x700;
    fill_stat(m, stat, setbuf, dir, path, exists);
    guest_zero(m, res, CBRESULT_SIZE); st32(m, res + 16, userdata);
    guest_zero(m, sset, STATSET_SIZE);
    kernel_call_guest(c, funcStat, res, stat, sset);
    int32_t r = (int32_t)ld32(m, res);
    rt_print("[SAVE] funcStat result "); rt_print_dec((uint32_t)r); rt_print("\n");
    if (r < 0) return (int32_t)ERR_CBRESULT;
    uint32_t setParam = ld32(m, sset + 0), recreate = ld32(m, sset + 4) & 0xFFFF;
    if (!load && (recreate == 1 || recreate == 2) && exists) {        // overwrite: drop the old files
        char p[300]; str_copy(p, path, 300); str_cat(p, "\\*", 300);
        WIN32_FIND_DATAA fd; HANDLE f = FindFirstFileA(p, &fd);
        if (f != (HANDLE)(intptr_t)-1) {
            do { if (!(fd.dwFileAttributes & 0x10)) { char q[300]; str_copy(q, path, 300); str_cat(q, "\\", 300); str_cat(q, fd.cFileName, 300); DeleteFileA(q); } }
            while (FindNextFileA(f, &fd));
            FindClose(f);
        }
    }
    if (setParam && !load) {
        CreateDirectoryA(path, nullptr);
        char p[300]; str_copy(p, path, 300); str_cat(p, "\\PARAM.bin", 300);
        HANDLE h = CreateFileA(p, 0x40000000, 0, nullptr, 2, 0x80, nullptr);
        if (h != (HANDLE)(intptr_t)-1) { DWORD wr; WriteFile(h, m + setParam, SYSPARAM_SIZE, &wr, nullptr); CloseHandle(h); }
    }
    if (r == CB_OK_LAST || r == CB_OK_LAST_NOCONFIRM) return 0;
    return file_ops(c, m, funcFile, sset + STATSET_SIZE, userdata, path);
}

// Guest scratch for the callback structures: below the caller's stack pointer.
static uint32_t scratch_of(PPUContext& c) { return ((uint32_t)c.r[1] - 0x3000) & ~0xFFu; }
static void with_stack(PPUContext& c, uint32_t scratch) { c.r[1] = scratch - 0x200; }

// cellSaveDataAutoLoad2/AutoSave2(version, dirName, errDialog, setBuf, funcStat, funcFile, container, userdata)
static void auto_op(PPUContext& c, uint8_t* m, bool load) {
    char dir[33]; str_copy(dir, (const char*)m + (uint32_t)c.r[4], 33);
    uint32_t setbuf = (uint32_t)c.r[6], fstat = (uint32_t)c.r[7], ffile = (uint32_t)c.r[8], ud = (uint32_t)c.r[10];
    uint64_t sp = c.r[1]; uint32_t scr = scratch_of(c); with_stack(c, scr);
    rt_print("[SAVE] caller lr=0x"); rt_print_hex((uint32_t)c.lr, 8); rt_print(" fstat=0x"); rt_print_hex(fstat,8); rt_print(" ffile=0x"); rt_print_hex(ffile,8); rt_print("\n");
    int32_t r = run_op(c, m, load, dir, setbuf, fstat, ffile, ud, scr);
    c.r[1] = sp; c.r[3] = (uint32_t)r;
}
static void h_AutoLoad2(PPUContext& c, uint8_t* m) { auto_op(c, m, true); }
static void h_AutoSave2(PPUContext& c, uint8_t* m) { auto_op(c, m, false); }

// Lists the existing save directories whose names start with setList->dirNamePrefix into listGet.
// CellSaveDataSetList { u32 sortType, sortOrder; char* dirNamePrefix; void* reserved }
// CellSaveDataListGet { u32 dirNum, dirListNum; CellSaveDataDirList* dirList; char reserved[64] }
// CellSaveDataDirList { char dirName[32]; char listParam[8]; char reserved[8] } (48 bytes)
static uint32_t list_dirs(uint8_t* m, uint32_t setlist, uint32_t setbuf, uint32_t listget) {
    const char* prefix = (const char*)m + ld32(m, setlist + 8);
    uint32_t list = ld32(m, setbuf + 36), max = ld32(m, setbuf + 0), n = 0;
    char root[300]; save_root(root, 300); str_cat(root, "\\*", 300);
    WIN32_FIND_DATAA fd; HANDLE f = FindFirstFileA(root, &fd);
    if (f != (HANDLE)(intptr_t)-1) {
        do {
            if (!(fd.dwFileAttributes & 0x10) || fd.cFileName[0] == '.') continue;
            bool ok = true; for (int i = 0; prefix[i]; i++) if (fd.cFileName[i] != prefix[i]) { ok = false; break; }
            if (!ok) continue;
            if (list && n < max) { uint32_t e = list + 48 * n; guest_zero(m, e, 48); str_copy((char*)m + e, fd.cFileName, 32); }
            n++;
        } while (FindNextFileA(f, &fd));
        FindClose(f);
    }
    guest_zero(m, listget, 0x50);
    st32(m, listget + 0, n); st32(m, listget + 4, n < max ? n : max); st32(m, listget + 8, list);
    return n;
}

// cellSaveDataFixedLoad2/FixedSave2(version, setList, setBuf, funcFixed, funcStat, funcFile, container, userdata)
// funcFixed(cbResult, listGet, fixedSet) names the directory: CellSaveDataFixedSet { char* dirName; ... }
static void fixed_op(PPUContext& c, uint8_t* m, bool load) {
    uint32_t setlist = (uint32_t)c.r[4], setbuf = (uint32_t)c.r[5], ffixed = (uint32_t)c.r[6];
    uint32_t fstat = (uint32_t)c.r[7], ffile = (uint32_t)c.r[8], ud = (uint32_t)c.r[10];
    uint64_t sp = c.r[1]; uint32_t scr = scratch_of(c); with_stack(c, scr);
    uint32_t res = scr, lget = scr + 0x40, fset = scr + 0xA0;
    list_dirs(m, setlist, setbuf, lget);
    guest_zero(m, res, CBRESULT_SIZE); st32(m, res + 16, ud); guest_zero(m, fset, 0x10);
    kernel_call_guest(c, ffixed, res, lget, fset);
    int32_t r = (int32_t)ld32(m, res);
    if (r < 0) r = (int32_t)ERR_CBRESULT;
    else if (!ld32(m, fset)) r = (int32_t)ERR_PARAM;
    else {
        char dir[33]; str_copy(dir, (const char*)m + ld32(m, fset), 33);
        r = run_op(c, m, load, dir, setbuf, fstat, ffile, ud, scr + 0x200);
    }
    c.r[1] = sp; c.r[3] = (uint32_t)r;
}
static void h_FixedLoad2(PPUContext& c, uint8_t* m) { fixed_op(c, m, true); }
static void h_FixedSave2(PPUContext& c, uint8_t* m) { fixed_op(c, m, false); }

// cellSaveDataListLoad2/ListSave2(version, setList, setBuf, funcList, funcStat, funcFile, container, userdata)
// funcList(cbResult, listGet, listSet): CellSaveDataListSet { u32 focusPosition; char* focusDirName; u32 fixedListNum;
// CellSaveDataDirList* fixedList; CellSaveDataListNewData* newData; void* reserved }. Without a selection dialog the
// focused (or first fixed / new) entry is taken.
static void list_op(PPUContext& c, uint8_t* m, bool load) {
    uint32_t setlist = (uint32_t)c.r[4], setbuf = (uint32_t)c.r[5], flist = (uint32_t)c.r[6];
    uint32_t fstat = (uint32_t)c.r[7], ffile = (uint32_t)c.r[8], ud = (uint32_t)c.r[10];
    uint64_t sp = c.r[1]; uint32_t scr = scratch_of(c); with_stack(c, scr);
    uint32_t res = scr, lget = scr + 0x40, lset = scr + 0xA0;
    list_dirs(m, setlist, setbuf, lget);
    guest_zero(m, res, CBRESULT_SIZE); st32(m, res + 16, ud); guest_zero(m, lset, 0x20);
    kernel_call_guest(c, flist, res, lget, lset);
    int32_t r = (int32_t)ld32(m, res);
    char dir[33]; dir[0] = 0;
    if (r >= 0) {
        uint32_t focus = ld32(m, lset + 4), fixedn = ld32(m, lset + 8), fixed = ld32(m, lset + 12), nd = ld32(m, lset + 16);
        if (focus) str_copy(dir, (const char*)m + focus, 33);
        else if (fixedn && fixed) str_copy(dir, (const char*)m + fixed, 33);
        else if (!load && nd && ld32(m, nd + 4)) str_copy(dir, (const char*)m + ld32(m, nd + 4), 33);   // newData->dirName
    }
    if (r < 0) r = (int32_t)ERR_CBRESULT;
    else if (!dir[0]) r = load ? (int32_t)ERR_NODATA : (int32_t)ERR_PARAM;
    else r = run_op(c, m, load, dir, setbuf, fstat, ffile, ud, scr + 0x200);
    c.r[1] = sp; c.r[3] = (uint32_t)r;
}
static void h_ListLoad2(PPUContext& c, uint8_t* m) { list_op(c, m, true); }
static void h_ListSave2(PPUContext& c, uint8_t* m) { list_op(c, m, false); }

// cellGameDataCheckCreate2(version, dirName, errDialog, funcCb, container): report a fresh, empty game-data dir with lots of
// free space, run the game's callback (cbResult OK), and accept whatever it sets.
static void h_GameDataCheckCreate2(PPUContext& c, uint8_t* m) {
    uint32_t cb = (uint32_t)c.r[6]; uint64_t sp = c.r[1]; uint32_t scr = scratch_of(c); with_stack(c, scr);
    uint32_t res = scr + 0x400, get = scr + 0x600, set = scr + 0xE00;
    __builtin_memset(m + res, 0, 0x20); __builtin_memset(m + get, 0, 0x800); __builtin_memset(m + set, 0, 0x20);
    st32(m, get + 0, 0x40000000);            // hddFreeSizeKB (1 TB)
    st32(m, get + 4, 1);                     // isNewData
    __builtin_memcpy(m + get + 8, "/dev_hdd0/game/BCES00104", 25);          // contentInfoPath
    __builtin_memcpy(m + get + 8 + 256, "/dev_hdd0/game/BCES00104/USRDIR", 31);   // gameDataPath
    st32(m, get + 8 + 512 + 4, 0);           // sizeKB / sysSizeKB
    if (cb) kernel_call_guest(c, cb, res, get, set);
    rt_print("[GAMEDATA] cb result "); rt_print_hex(ld32(m, res), 8); rt_print(" needKB "); rt_print_hex(ld32(m, res + 4), 8); rt_print(" msg "); rt_print_hex(ld32(m, res + 8), 8);
    rt_print(" setParam "); rt_print_hex(ld32(m, set), 8); rt_print(" dir "); rt_print((const char*)m + (uint32_t)c.r[4]); rt_print("\n");
    { uint32_t sp2 = ld32(m, set); if (sp2) { rt_print("   title: "); rt_print((const char*)m + sp2 + 4); rt_print(" id: "); rt_print((const char*)m + sp2 + 4 + 128); rt_print("\n"); } }
    c.r[1] = sp; c.r[3] = 0;
}
// cellHttpUtilFormUrlEncode(buf, bufLen, src, srcLen, size_t* required): percent-encodes src, always NUL terminated.
static void h_HttpUtilFormUrlEncode(PPUContext& c, uint8_t* m) {
    uint32_t buf = (uint32_t)c.r[3], len = (uint32_t)c.r[4], src = (uint32_t)c.r[5], slen = (uint32_t)c.r[6], req = (uint32_t)c.r[7];
    static const char hex[] = "0123456789ABCDEF";
    uint32_t need = 0;
    for (uint32_t i = 0; i < slen; i++) {
        uint8_t ch = m[src + i];
        bool plain = (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '-' || ch == '_' || ch == '.' || ch == '~';
        uint32_t n = plain ? 1 : 3;
        if (buf && need + n < len) {
            if (plain) m[buf + need] = ch; else { m[buf + need] = '%'; m[buf + need + 1] = hex[ch >> 4]; m[buf + need + 2] = hex[ch & 15]; }
        }
        need += n;
    }
    if (req) st32(m, req, need + 1);
    if (buf && len) { if (need + 1 > len) { m[buf + len - 1] = 0; c.r[3] = 0x80710004u; return; } m[buf + need] = 0; }
    c.r[3] = 0;
}
extern const HleReg g_savedata_handlers[] = {
    {"cellHttpUtilFormUrlEncode", h_HttpUtilFormUrlEncode},
    {"cellGameDataCheckCreate2", h_GameDataCheckCreate2},
    {"cellSaveDataAutoLoad2", h_AutoLoad2}, {"cellSaveDataAutoSave2", h_AutoSave2},
    {"cellSaveDataFixedLoad2", h_FixedLoad2}, {"cellSaveDataFixedSave2", h_FixedSave2},
    {"cellSaveDataListLoad2", h_ListLoad2}, {"cellSaveDataListSave2", h_ListSave2},
};
extern const size_t g_savedata_handler_count = sizeof(g_savedata_handlers) / sizeof(g_savedata_handlers[0]);
