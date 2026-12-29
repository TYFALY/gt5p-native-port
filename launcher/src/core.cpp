#include "core.h"
#include "known.h"
#include <bcrypt.h>
#include <dxgi.h>
#include <d3d11.h>
#include <intrin.h>
#include <algorithm>
#include <map>
#include <cstdio>
#include <cstring>

wstring widen(const string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0); wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n); return w;
}
string narrow(const wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr); string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr); return s;
}
Level worst(const Findings& f) { Level l = OK; for (auto& x : f) if (x.level > l) l = x.level; return l; }
const Finding* first_problem(const Findings& f) { Level w = worst(f); if (w < WARN) return nullptr; for (auto& x : f) if (x.level == w) return &x; return nullptr; }
bool file_exists(const wstring& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static bool dir_exists(const wstring& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
wstring full_path(const wstring& p) {
    wchar_t b[2048]; DWORD n = GetFullPathNameW(p.c_str(), 2048, b, nullptr); return n && n < 2048 ? wstring(b, n) : p;
}
wstring human(uint64_t b) {
    wchar_t s[32];
    if (b >= (1ull << 30)) swprintf(s, 32, L"%.1f GB", b / 1073741824.0);
    else if (b >= (1ull << 20)) swprintf(s, 32, L"%.0f MB", b / 1048576.0);
    else swprintf(s, 32, L"%llu bytes", (unsigned long long)b);
    return s;
}

// ---- files and hashes ------------------------------------------------------------
struct File {
    HANDLE h = INVALID_HANDLE_VALUE; uint64_t size = 0;
    explicit File(const wstring& p) {
        h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        LARGE_INTEGER s; if (ok() && GetFileSizeEx(h, &s)) size = s.QuadPart;
    }
    ~File() { if (ok()) CloseHandle(h); }
    File(const File&) = delete;
    bool ok() const { return h != INVALID_HANDLE_VALUE; }
    bool read(uint64_t off, void* buf, uint32_t n) const {
        LARGE_INTEGER o; o.QuadPart = off; DWORD got = 0;
        return SetFilePointerEx(h, o, nullptr, FILE_BEGIN) && ReadFile(h, buf, n, &got, nullptr) && got == n;
    }
};
struct Sha {
    BCRYPT_ALG_HANDLE a = nullptr; BCRYPT_HASH_HANDLE h = nullptr;
    Sha() { BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0); BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0); }
    ~Sha() { BCryptDestroyHash(h); BCryptCloseAlgorithmProvider(a, 0); }
    void add(const void* p, size_t n) { BCryptHashData(h, (PUCHAR)p, (ULONG)n, 0); }
    string hex() { uint8_t d[32]; BCryptFinishHash(h, d, 32, 0); static const char* x = "0123456789abcdef"; string s; for (uint8_t c : d) { s += x[c >> 4]; s += x[c & 15]; } return s; }
};
static bool hash_range(const File& f, uint64_t off, uint64_t size, Sha& sha, const std::function<bool(uint32_t)>& step = nullptr) {
    std::vector<uint8_t> buf(4u << 20);
    while (size) {
        uint32_t n = (uint32_t)std::min<uint64_t>(size, buf.size());
        if (!f.read(off, buf.data(), n)) return false;
        sha.add(buf.data(), n); off += n; size -= n;
        if (step && !step(n)) return false;
    }
    return true;
}

// ---- ISO 9660 --------------------------------------------------------------------
static uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
// false: a directory lies outside the file or makes no sense
static bool iso_walk(const File& f, uint32_t lba, uint32_t size, const string& prefix, int depth, std::vector<DiscFile>& out) {
    if (depth > 8 || size > (4u << 20) || (uint64_t)lba * 2048 + size > f.size) return false;
    std::vector<uint8_t> d(size);
    if (!f.read((uint64_t)lba * 2048, d.data(), size)) return false;
    for (uint32_t i = 0; i < size;) {
        uint8_t l = d[i];
        if (!l) { i = (i / 2048 + 1) * 2048; continue; }
        if (l < 34 || i + l > size) return false;
        const uint8_t* r = d.data() + i; i += l;
        uint32_t elba = le32(r + 2), esz = le32(r + 10); uint8_t fl = r[25], nl = r[32];
        if (33u + nl > l) return false;
        if (nl == 1 && r[33] <= 1) continue;
        string name; for (int j = 0; j < nl && r[33 + j] != ';'; j++) name += (char)r[33 + j];
        string full = prefix.empty() ? name : prefix + "/" + name;
        if (!(fl & 2) && !out.empty() && out.back().path == full) { out.back().size += esz; continue; }   // multi-extent file
        if (out.size() >= 4096) return false;
        if (fl & 2) { if (!iso_walk(f, elba, esz, full, depth + 1, out)) return false; }
        else out.push_back({full, esz, (uint64_t)elba * 2048, L""});
    }
    return true;
}
static void folder_walk(const wstring& root, const wstring& rel, int depth, std::vector<DiscFile>& out) {
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((root + L"\\" + rel + (rel.empty() ? L"*" : L"\\*")).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        wstring n = fd.cFileName; if (n == L"." || n == L"..") continue;
        wstring r = rel.empty() ? n : rel + L"\\" + n;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth < 8 && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) folder_walk(root, r, depth + 1, out); }
        else if (out.size() < 4096) {
            string p = narrow(r); std::replace(p.begin(), p.end(), '\\', '/');
            out.push_back({p, (uint64_t)fd.nFileSizeHigh << 32 | fd.nFileSizeLow, 0, root + L"\\" + r});
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
const DiscFile* Disc::find(const char* p) const {
    for (auto& f : files) if (!_stricmp(f.path.c_str(), p)) return &f;
    return nullptr;
}
static bool read_part(const Disc& d, const char* name, uint64_t off, std::vector<uint8_t>& out, uint32_t n) {
    const DiscFile* f = d.find(name); if (!f || off > f->size) return false;
    n = (uint32_t)std::min<uint64_t>(n, f->size - off); out.assign(n, 0);
    File h(d.folder ? f->host : d.path);
    return h.ok() && h.read((d.folder ? 0 : f->offset) + off, out.data(), n);
}

bool unlock_program(const Disc& d, const wstring& rpcs3, const wstring& outdir, const std::function<bool()>& go_on, wstring& error) {
    const DiscFile* f = d.find("PS3_GAME/USRDIR/EMAIN.SELF"); if (!f) { error = L"EMAIN.SELF is not on this disc."; return false; }
    wstring self = outdir + L"\\EMAIN.SELF", elf = outdir + L"\\EMAIN.elf";
    std::vector<uint8_t> part;
    HANDLE out = CreateFileW(self.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);   // never over a file of the player's
    bool mine = out != INVALID_HANDLE_VALUE;
    if (!mine && GetLastError() != ERROR_FILE_EXISTS) { error = L"Cannot write next to the launcher. Move it to a folder you can write to."; return false; }
    for (uint64_t at = 0; mine && at < f->size;) {
        DWORD put = 0; if (!read_part(d, "PS3_GAME/USRDIR/EMAIN.SELF", at, part, 1 << 20) || part.empty() || !WriteFile(out, part.data(), (DWORD)part.size(), &put, nullptr) || put != part.size()) { CloseHandle(out); DeleteFileW(self.c_str()); error = L"EMAIN.SELF could not be copied from the disc."; return false; }
        at += put;
    }
    if (mine) CloseHandle(out);
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE}; HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, 3, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = si.hStdOutput = si.hStdError = nul; PROCESS_INFORMATION pi{};
    wstring cmd = L"\"" + rpcs3 + L"\" --decrypt \"" + self + L"\"", cwd = rpcs3.substr(0, rpcs3.find_last_of(L"\\/"));
    BOOL ok = CreateProcessW(rpcs3.c_str(), &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi);
    CloseHandle(nul);
    if (ok) {
        DWORD r = WAIT_TIMEOUT; for (int i = 0; i < 1800 && r == WAIT_TIMEOUT && (!go_on || go_on()); i++) r = WaitForSingleObject(pi.hProcess, 100);
        if (r == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
    if (mine) DeleteFileW(self.c_str());
    if (!ok) { error = L"RPCS3 could not be started. Pick rpcs3.exe from its folder."; return false; }
    if (GetFileAttributesW(elf.c_str()) == INVALID_FILE_ATTRIBUTES) { error = L"RPCS3 did not unlock the file. Update RPCS3 and try again, with no other RPCS3 window open."; return false; }
    return true;
}

// ---- PARAM.SFO --------------------------------------------------------------------
static std::map<string, string> parse_sfo(const std::vector<uint8_t>& d) {
    std::map<string, string> m;
    if (d.size() < 20 || memcmp(d.data(), "\0PSF", 4)) return m;
    uint32_t keys = le32(&d[8]), vals = le32(&d[12]), n = le32(&d[16]);
    for (uint32_t i = 0; i < n && i < 128 && 20 + (i + 1) * 16 <= d.size(); i++) {
        const uint8_t* e = &d[20 + i * 16];
        uint32_t k = keys + (e[0] | e[1] << 8), fmt = e[2] | e[3] << 8, len = le32(e + 4), v = vals + le32(e + 12);
        if (k >= d.size() || v >= d.size() || len > d.size() - v || (fmt != 0x0204 && fmt != 0x0004)) continue;
        string key((const char*)&d[k], strnlen((const char*)&d[k], d.size() - k));
        m[key] = string((const char*)&d[v], strnlen((const char*)&d[v], len));
    }
    return m;
}
static string region_of(const string& id) {
    if (id.size() < 4) return "unknown";
    switch (id[2]) { case 'E': return "Europe"; case 'U': return "USA"; case 'J': return "Japan"; case 'A': return "Asia"; case 'K': return "Korea"; }
    return "unknown";
}

static const wchar_t* OWN_DISC = L"This port needs the European disc of Gran Turismo 5 Prologue (BCES00104, version 01.00).";

Disc inspect_disc(const wstring& path) {
    Disc d; d.path = full_path(path);
    while (d.path.size() > 3 && (d.path.back() == L'\\' || d.path.back() == L'/')) d.path.pop_back();
    auto add = [&](Level l, const char* id, const wstring& t, const wstring& det = L"") { d.findings.push_back({l, id, t, det}); };
    d.folder = dir_exists(d.path);
    if (d.folder) {
        // accept the disc folder, or the PS3_GAME folder inside it
        wstring root = d.path, leaf = root.substr(root.find_last_of(L"\\/") + 1);
        if (!_wcsicmp(leaf.c_str(), L"PS3_GAME")) root = root.substr(0, root.find_last_of(L"\\/"));
        else if (!dir_exists(root + L"\\PS3_GAME") && file_exists(root + L"\\PARAM.SFO")) {
            add(FAIL, "download_version", L"This is an installed or downloaded copy, not a disc", wstring(L"A folder with PARAM.SFO and USRDIR is what the console keeps on its hard disk. ") + OWN_DISC);
            return d;
        }
        d.path = root;
        if (!dir_exists(root + L"\\PS3_GAME")) { add(FAIL, "not_ps3", L"This folder is not a PS3 disc", L"An extracted disc folder contains a folder named PS3_GAME. Choose the folder that holds it."); return d; }
        folder_walk(root, L"", 0, d.files);
        for (auto& f : d.files) d.total += f.size;
    } else {
        File f(d.path);
        if (!f.ok()) { add(FAIL, "cannot_open", L"The file cannot be opened", L"Check that it still exists and that no other program is holding it."); return d; }
        d.total = f.size;
        uint8_t magic[8] = {0}; f.read(0, magic, 8);
        if (!memcmp(magic, "PK\3\4", 4) || !memcmp(magic, "Rar!", 4) || !memcmp(magic, "7z\xbc\xaf", 4)) { add(FAIL, "archive", L"This is a compressed archive", L"Unpack it first, then choose the .iso inside."); return d; }
        uint8_t pvd[2048];
        if (f.size < 18 * 2048 || !f.read(16 * 2048, pvd, 2048) || memcmp(pvd + 1, "CD001", 5)) { add(FAIL, "not_iso", L"This is not a disc image", L"Choose an .iso image of the disc, or the folder it was extracted to."); return d; }
        uint64_t volume = (uint64_t)le32(pvd + 80) * 2048;
        bool walked = iso_walk(f, le32(pvd + 158), le32(pvd + 166), "", 0, d.files);
        bool cut = volume > f.size; for (auto& x : d.files) if (x.offset + x.size > f.size) cut = true;
        if (cut) { add(FAIL, "truncated", L"The disc image is incomplete", L"It should be " + human(volume) + L" but the file is " + human(f.size) + L". Copy or dump it again."); return d; }
        if (!walked) { add(FAIL, "damaged", L"The disc image is damaged", L"Its file list cannot be read. Dump the disc again."); return d; }
    }
    if (!d.find("PS3_GAME/PARAM.SFO")) {
        bool split = d.path.size() > 2 && !d.folder && d.path.find(L".iso.") != wstring::npos;
        add(FAIL, "not_ps3", L"This is not a PS3 game disc", split ? L"It looks like one part of a split image. Join the parts first." : L"There is no PS3_GAME/PARAM.SFO on it."); return d;
    }
    std::vector<uint8_t> sfo;
    std::map<string, string> m;
    if (read_part(d, "PS3_GAME/PARAM.SFO", 0, sfo, 65536)) m = parse_sfo(sfo);
    d.title = m["TITLE"]; d.title_id = m["TITLE_ID"]; d.version = std::max(m["VERSION"], m["APP_VER"]);   // the later disc release says 03.00 in VERSION and 01.00 in APP_VER d.region = region_of(d.title_id);
    d.kind = d.title_id.rfind("NP", 0) == 0 ? "download" : "disc";
    if (d.title_id.empty()) { add(FAIL, "damaged", L"The game information is unreadable", L"PS3_GAME/PARAM.SFO is damaged. Dump the disc again."); return d; }
    if (d.title_id != KNOWN_ID) {
        string t = d.title; for (auto& c : t) c = (char)tolower((unsigned char)c);
        if (t.find("prologue") != string::npos || t.find("\xe3\x83\x97\xe3\x83\xad\xe3\x83\xad\xe3\x83\xbc\xe3\x82\xb0") != string::npos)
            add(FAIL, "other_region", L"Another release of the game: " + widen(d.title_id + " (" + d.region + (d.kind == "download" ? ", download version)" : ")")), wstring(L"Each release has its own program code, so this build cannot run it yet. ") + OWN_DISC);
        else add(FAIL, "other_game", L"A different game: " + widen(d.title + " (" + d.title_id + ")"), OWN_DISC);
        return d;
    }
    add(OK, "game", L"Gran Turismo 5 Prologue, Europe (BCES00104)");
    const KnownRelease* rel = known_release(d.version);
    if (!rel) { add(FAIL, "other_version", L"Another version: " + widen(d.version), OWN_DISC); return d; }
    add(OK, "version", L"Disc version " + widen(d.version));

    wstring missing, wrong;
    for (auto& k : rel->files) {
        const DiscFile* f = d.find(k.path);
        if (!f) { if (k.required) missing += (missing.empty() ? L"" : L", ") + widen(k.path); }
        else if (k.required && f->size != k.size) wrong += (wrong.empty() ? L"" : L", ") + widen(k.path) + L" (" + human(f->size) + L", expected " + human(k.size) + L")";
    }
    if (!missing.empty()) add(FAIL, "missing_files", L"Files are missing", missing);
    if (!wrong.empty()) add(FAIL, "wrong_size", L"Files have the wrong size", wrong + L". The copy is damaged or was modified.");
    if (!missing.empty() || !wrong.empty()) return d;
    add(OK, "files", L"All needed game files are there");

    std::vector<uint8_t> self, boot;
    read_part(d, "PS3_GAME/USRDIR/EMAIN.SELF", 0, self, 0x2000); read_part(d, "PS3_GAME/USRDIR/EBOOT.BIN", 0, boot, 16);
    if (self.size() < 0x200 || memcmp(self.data(), "SCE\0", 4)) {
        bool enc = boot.size() < 4 || memcmp(boot.data(), "SCE\0", 4);
        add(FAIL, enc ? "encrypted" : "damaged", enc ? L"The disc image is encrypted" : L"The main program on the disc is damaged",
            enc ? L"The game files in it are still scrambled, as they are on the disc. Make a decrypted image with the tool you dump your discs with." : L"PS3_GAME/USRDIR/EMAIN.SELF is not a PS3 program. Dump the disc again.");
        return d;
    }
    d.self_head = self;
    const DiscFile* sf = d.find("PS3_GAME/USRDIR/EMAIN.SELF");
    File h(d.folder ? sf->host : d.path); Sha sha;
    if (!h.ok() || !hash_range(h, d.folder ? 0 : sf->offset, sf->size, sha)) { add(FAIL, "unreadable", L"The main program cannot be read", L"Check the drive the image is on."); return d; }
    bool same = sha.hex() == rel->files[KNOWN_SELF].sha;
    add(same ? OK : WARN, "self_hash", same ? L"Main program on the disc is the expected one" : L"Main program on the disc differs from the tested copy",
        same ? L"" : L"It may be another pressing, or damaged. Run Verify files.");
    return d;
}

// ---- the decrypted program ----------------------------------------------------------
static uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t* p) { return (uint32_t)be16(p) << 16 | be16(p + 2); }
static uint64_t be64(const uint8_t* p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }

// A SELF file carries a readable copy of the program's ELF header and program headers, and the size of the ELF. Nothing is decrypted.
static bool matches_disc(const std::vector<uint8_t>& self, const std::vector<uint8_t>& elf, uint64_t elf_size) {
    if (self.size() < 0x70 || elf.size() < 64) return false;
    uint64_t data_len = be64(&self[0x18]), eh = be64(&self[0x30]), ph = be64(&self[0x38]);
    if (data_len != elf_size || eh > self.size() - 64 || memcmp(&self[eh], &elf[0], 24 + 8)) return false;   // identity, type, machine, entry
    uint64_t po = be64(&elf[32]); uint32_t n = be16(&elf[56]), sz = be16(&elf[54]);
    if (sz != 56 || ph > self.size() || n * 56ull > self.size() - ph || po > elf.size() || n * 56ull > elf.size() - po) return false;
    return !memcmp(&self[ph], &elf[po], n * 56ull);
}
Findings inspect_elf(const wstring& path, const Disc& disc) {
    Findings out;
    auto add = [&](Level l, const char* id, const wstring& t, const wstring& det = L"") { out.push_back({l, id, t, det}); };
    File f(path);
    if (!f.ok()) { add(FAIL, "cannot_open", L"The file cannot be opened", L"Check that it still exists."); return out; }
    std::vector<uint8_t> head((size_t)std::min<uint64_t>(f.size, 0x2000));
    if (head.size() < 64 || !f.read(0, head.data(), (uint32_t)head.size())) { add(FAIL, "not_elf", L"This is not a PS3 program file", L"The file is too small."); return out; }
    if (!memcmp(head.data(), "SCE\0", 4)) { add(FAIL, "still_encrypted", L"This is still the encrypted file from the disc", L"The port needs the decrypted program, EMAIN.elf, which you make from EMAIN.SELF of your own disc."); return out; }
    if (memcmp(head.data(), "\x7f" "ELF", 4)) { add(FAIL, "not_elf", L"This is not a PS3 program file", L"A decrypted EMAIN.elf is needed."); return out; }
    if (head[4] != 2 || head[5] != 2 || be16(&head[18]) != 21) { add(FAIL, "not_ps3_elf", L"This program is not for the PS3's main processor", L"Choose the EMAIN.elf made from your disc."); return out; }
    if (f.size < 1000000) { add(FAIL, "eboot", L"This is the small start program, not the game", L"EBOOT.BIN only starts the game. The port needs EMAIN.elf, made from EMAIN.SELF."); return out; }

    Sha whole; bool read_ok = hash_range(f, 0, f.size, whole); const std::string all = read_ok ? whole.hex() : std::string();
    bool exact = false, loaded = false, inside = true;
    const KnownRelease* want = known_release(disc.version);   // no disc chosen yet: either release will do
    for (auto& r : KNOWN_RELEASES) if (read_ok && (!want || want == &r) && f.size == r.elf_size && all == r.elf_sha) exact = true;
    if (!exact && read_ok) {
        Sha load; uint64_t po = be64(&head[32]); uint32_t n = be16(&head[56]), sz = be16(&head[54]);
        if (sz == 56 && po <= head.size() && n * 56ull <= head.size() - po)
            for (uint32_t i = 0; i < n; i++) {
                const uint8_t* p = &head[po + i * 56];
                if (be32(p) != 1) continue;
                uint64_t off = be64(p + 8), len = be64(p + 32);
                if (off > f.size || len > f.size - off || !hash_range(f, off, len, load)) { inside = false; break; }
            }
        if (inside) { const std::string got = load.hex(); for (auto& r : KNOWN_RELEASES) if ((!want || want == &r) && got == r.elf_load) loaded = true; }
    }
    bool from_disc = !disc.self_head.empty() && matches_disc(disc.self_head, head, f.size);
    if (exact) add(OK, "elf_hash", L"EMAIN.elf is exactly the expected program", L"Checksum correct.");
    else if (loaded) add(OK, "elf_hash", L"EMAIN.elf holds the expected program", L"The file differs only outside the parts the game loads.");
    else if (from_disc) add(FAIL, "elf_damaged", L"EMAIN.elf is damaged or incompletely decrypted", L"Its header matches your disc but its contents do not. Make it again.");
    else if (!inside) add(FAIL, "elf_truncated", L"EMAIN.elf is cut off", L"The file ends before the program does. Make it again.");
    else add(FAIL, "elf_other", L"This program does not belong to the European disc", L"It may come from another release, version or game.");
    if ((exact || loaded) && !disc.self_head.empty()) {
        if (from_disc) add(OK, "elf_disc", L"It matches the program on your disc");
        else if (loaded) add(INFO, "elf_disc", L"Its size differs from what the disc records");
        else add(WARN, "elf_disc", L"It does not match the header on your disc", L"Run Verify files to check the disc image.");
    }
    return out;
}

// ---- full verification ---------------------------------------------------------------
Findings verify_files(const Disc& d, const Progress& progress) {
    Findings out; uint64_t total = 0, done = 0;
    const KnownRelease* rel = known_release(d.version); if (!rel) rel = &KNOWN_RELEASES[0];
    for (auto& k : rel->files) if (d.find(k.path)) total += k.size;
    for (auto& k : rel->files) {
        const DiscFile* f = d.find(k.path); wstring name = widen(k.path);
        if (!f) { out.push_back({k.required ? FAIL : INFO, k.path, name, k.required ? L"missing" : L"not there (not needed)"}); continue; }
        File h(d.folder ? f->host : d.path); Sha sha; bool cancelled = false;
        bool read = h.ok() && hash_range(h, d.folder ? 0 : f->offset, f->size, sha, [&](uint32_t n) { done += n; if (progress && !progress(done, total, k.path)) cancelled = true; return !cancelled; });
        if (cancelled) { out.push_back({WARN, "cancelled", L"Stopped", L"Not every file was checked."}); break; }
        bool good = read && f->size == k.size && sha.hex() == k.sha;
        out.push_back({good ? OK : k.required ? FAIL : WARN, k.path, name, good ? L"correct" : !read ? L"cannot be read" : L"damaged or modified"});
    }
    return out;
}

// ---- ISO from a folder -----------------------------------------------------------------
namespace {
struct Node { string name; bool dir; const DiscFile* file; std::vector<int> kids; int parent; uint64_t size; uint32_t lba, sectors; uint16_t number; };
void both32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) { p[i] = (uint8_t)(v >> (8 * i)); p[7 - i] = (uint8_t)(v >> (8 * i)); } }
void both16(uint8_t* p, uint16_t v) { p[0] = p[3] = (uint8_t)v; p[1] = p[2] = (uint8_t)(v >> 8); }
void record(std::vector<uint8_t>& d, const string& id, uint32_t lba, uint32_t size, uint8_t flags) {
    uint32_t len = 33 + (uint32_t)id.size(); if (len & 1) len++;
    if (d.size() % 2048 + len > 2048) d.resize((d.size() / 2048 + 1) * 2048, 0);
    size_t at = d.size(); d.resize(at + len, 0); uint8_t* r = &d[at];
    r[0] = (uint8_t)len; both32(r + 2, lba); both32(r + 10, size); r[18] = 108; r[19] = 1; r[20] = 1; r[25] = flags; both16(r + 28, 1);
    r[32] = (uint8_t)id.size(); memcpy(r + 33, id.data(), id.size());
}
}
bool build_image(const Disc& disc, const wstring& out, const Progress& progress, wstring& error, uint32_t max_extent) {
    std::vector<Node> nodes{{"", true, nullptr, {}, 0, 0, 0, 0, 1}};
    auto child = [&](int at, const string& name, bool dir) {
        for (int k : nodes[at].kids) if (nodes[k].name == name) return k;
        nodes.push_back({name, dir, nullptr, {}, at, 0, 0, 0, 0}); nodes[at].kids.push_back((int)nodes.size() - 1); return (int)nodes.size() - 1;
    };
    for (auto& f : disc.files) {
        int at = 0; size_t from = 0, slash;
        while ((slash = f.path.find('/', from)) != string::npos) { at = child(at, f.path.substr(from, slash - from), true); from = slash + 1; }
        string leaf = f.path.substr(from);
        if (leaf.size() > 120 || f.path.size() > 150) { error = L"A file name is too long for a disc image: " + widen(f.path); return false; }
        int n = child(at, leaf, false); nodes[n].file = &f; nodes[n].size = f.size;
    }
    if (nodes.size() > 250) { error = L"The folder has too many files for the game to index."; return false; }
    for (auto& n : nodes) std::sort(n.kids.begin(), n.kids.end(), [&](int a, int b) { return nodes[a].name < nodes[b].name; });
    std::vector<int> dirs{0};
    for (size_t i = 0; i < dirs.size(); i++) for (int k : nodes[dirs[i]].kids) if (nodes[k].dir) { nodes[k].number = (uint16_t)(dirs.size() + 1); dirs.push_back(k); }
    auto directory = [&](int at) {
        std::vector<uint8_t> d; Node& n = nodes[at];
        record(d, string(1, '\0'), n.lba, n.sectors * 2048, 2);
        record(d, string(1, '\1'), nodes[n.parent].lba, nodes[n.parent].sectors * 2048, 2);
        for (int k : n.kids) {
            Node& c = nodes[k];
            if (c.dir) { record(d, c.name, c.lba, c.sectors * 2048, 2); continue; }
            uint64_t left = c.size; uint32_t lba = c.lba;
            do {   // one record per extent; all but the last carry the "more follows" flag
                uint32_t part = (uint32_t)std::min<uint64_t>(left, max_extent); left -= part;
                record(d, c.name + ";1", lba, part, left ? 0x80 : 0); lba += (part + 2047) / 2048;
            } while (left);
        }
        d.resize((d.size() + 2047) / 2048 * 2048, 0); return d;
    };
    uint32_t next = 20;   // 16 volume descriptor, 17 terminator, 18 and 19 path tables
    for (int at : dirs) { nodes[at].sectors = (uint32_t)directory(at).size() / 2048; nodes[at].lba = next; next += nodes[at].sectors; }
    std::vector<int> files;
    for (int at : dirs) for (int k : nodes[at].kids) if (!nodes[k].dir) files.push_back(k);
    uint64_t total = 0;
    for (int k : files) { nodes[k].lba = next; next += (uint32_t)((nodes[k].size + 2047) / 2048); total += nodes[k].size; }

    std::vector<uint8_t> little, big;
    for (int at : dirs) {
        Node& n = nodes[at]; string id = at ? n.name : string(1, '\0'); uint16_t p = nodes[n.parent].number;
        for (int e = 0; e < 2; e++) {
            auto& t = e ? big : little; t.push_back((uint8_t)id.size()); t.push_back(0);
            for (int i = 0; i < 4; i++) t.push_back((uint8_t)(n.lba >> (8 * (e ? 3 - i : i))));
            t.push_back((uint8_t)(p >> (e ? 8 : 0))); t.push_back((uint8_t)(p >> (e ? 0 : 8)));
            t.insert(t.end(), id.begin(), id.end()); if (id.size() & 1) t.push_back(0);
        }
    }
    if (little.size() > 2048) { error = L"Too many folders for a disc image."; return false; }
    std::vector<uint8_t> pvd(2048, 0);
    pvd[0] = 1; memcpy(&pvd[1], "CD001", 5); pvd[6] = 1; memset(&pvd[8], ' ', 64); memcpy(&pvd[40], "PS3VOLUME", 9);
    both32(&pvd[80], next); both16(&pvd[120], 1); both16(&pvd[124], 1); both16(&pvd[128], 2048); both32(&pvd[132], (uint32_t)little.size());
    pvd[140] = 18; pvd[151] = 19;
    std::vector<uint8_t> root; record(root, string(1, '\0'), nodes[0].lba, nodes[0].sectors * 2048, 2); memcpy(&pvd[156], root.data(), 34);
    memset(&pvd[190], ' ', 623); pvd[881] = 1;

    wstring tmp = out + L".part";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { error = L"Cannot write " + out; return false; }
    bool ok = true, cancelled = false; DWORD got;
    auto put = [&](const void* p, size_t n) { if (ok && (!WriteFile(h, p, (DWORD)n, &got, nullptr) || got != n)) ok = false; };
    auto put_sector = [&](const std::vector<uint8_t>& v) { std::vector<uint8_t> s = v; s.resize((s.size() + 2047) / 2048 * 2048, 0); put(s.data(), s.size()); };
    std::vector<uint8_t> zero(16 * 2048, 0), term(2048, 0); term[0] = 255; memcpy(&term[1], "CD001", 5); term[6] = 1;
    put(zero.data(), zero.size()); put(pvd.data(), 2048); put(term.data(), 2048); put_sector(little); put_sector(big);
    for (int at : dirs) put_sector(directory(at));
    std::vector<uint8_t> buf(4u << 20); uint64_t done = 0;
    for (int k : files) {
        Node& n = nodes[k]; File in(n.file->host);
        if (!in.ok() || in.size != n.size) { error = L"Cannot read " + n.file->host; ok = false; }
        for (uint64_t off = 0; ok && off < n.size;) {
            uint32_t part = (uint32_t)std::min<uint64_t>(n.size - off, buf.size());
            if (!in.read(off, buf.data(), part)) { error = L"Cannot read " + n.file->host; ok = false; break; }
            uint32_t pad = (part + 2047) / 2048 * 2048; if (pad > part) memset(&buf[part], 0, pad - part);
            put(buf.data(), pad); off += part; done += part;
            if (progress && !progress(done, total, n.file->path)) { cancelled = true; ok = false; }
        }
        if (!ok) break;
    }
    CloseHandle(h);
    if (ok && !MoveFileExW(tmp.c_str(), out.c_str(), MOVEFILE_REPLACE_EXISTING)) ok = false;
    if (!ok) { DeleteFileW(tmp.c_str()); if (error.empty()) error = cancelled ? L"Stopped." : L"Writing the disc image failed. Is the drive full?"; }
    return ok;
}

// ---- gt5p.ini ----------------------------------------------------------------------------
static string trim(const string& s) { size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r"); return a == string::npos ? "" : s.substr(a, b - a + 1); }
static bool line_key(const string& l, string& k, string& v);
void Ini::parse(const string& t) {
    lines.clear(); size_t a = 0;
    while (a < t.size()) { size_t e = t.find('\n', a); if (e == string::npos) e = t.size(); string l = t.substr(a, e - a); if (!l.empty() && l.back() == '\r') l.pop_back(); lines.push_back(l); a = e + 1; }
}
bool Ini::load(const wstring& file) {
    File f(file); if (!f.ok() || f.size > (1u << 20)) return false;
    string t((size_t)f.size, 0); if (f.size && !f.read(0, &t[0], (uint32_t)f.size)) return false;
    parse(t); return true;
}
bool Ini::save(const wstring& file) const {
    string t; for (auto& l : lines) t += l + "\r\n";
    wstring tmp = file + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0; bool ok = WriteFile(h, t.data(), (DWORD)t.size(), &got, nullptr) && got == t.size(); CloseHandle(h);
    return ok && MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
}
static bool line_key(const string& l, string& k, string& v) {
    string s = trim(l); if (s.empty() || s[0] == ';' || s[0] == '#' || s[0] == '[') return false;
    size_t q = s.find('='); if (q == string::npos) return false;
    k = trim(s.substr(0, q)); v = trim(s.substr(q + 1)); return true;
}
string Ini::get(const string& key, const string& def) const {
    string k, v;
    for (auto& l : lines) if (line_key(l, k, v) && k == key && !v.empty()) return v;   // the game takes the first one
    return def;
}
void Ini::set(const string& key, const string& value) {
    string k, v; bool found = false;
    for (auto& l : lines) if (line_key(l, k, v) && k == key) { l = key + "=" + value; found = true; }
    if (!found) lines.push_back(key + "=" + value);
}
string default_ini() {
    HRSRC r = FindResourceW(nullptr, L"DEFAULTINI", MAKEINTRESOURCEW(10)); if (!r) return "iso=\r\nelf=\r\n";
    HGLOBAL g = LoadResource(nullptr, r); return string((const char*)LockResource(g), SizeofResource(nullptr, r));
}

// ---- paths the game can open ---------------------------------------------------------------
static bool to_ansi(const wstring& w, string& out) {
    BOOL lost = FALSE; bool utf8 = GetACP() == CP_UTF8;
    int n = WideCharToMultiByte(CP_ACP, utf8 ? 0 : WC_NO_BEST_FIT_CHARS, w.c_str(), -1, nullptr, 0, nullptr, utf8 ? nullptr : &lost);
    if (n <= 0 || lost) return false;
    out.assign(n - 1, 0); WideCharToMultiByte(CP_ACP, utf8 ? 0 : WC_NO_BEST_FIT_CHARS, w.c_str(), -1, &out[0], n, nullptr, nullptr);
    // the game finds its options anywhere in the line, so a path must not contain "--"
    return !lost && out.size() < 260 && out.find("--") == string::npos;
}
bool game_path(const wstring& abs, const wstring& game_dir, string& out) {
    wstring a = full_path(abs), g = full_path(game_dir) + L"\\";
    if (a.size() > g.size() && !_wcsnicmp(a.c_str(), g.c_str(), g.size()) && to_ansi(a.substr(g.size()), out)) return true;
    if (to_ansi(a, out)) return true;
    wchar_t s[1024]; DWORD n = GetShortPathNameW(a.c_str(), s, 1024);   // 8.3 names, where the drive has them
    return n && n < 1024 && to_ansi(wstring(s, n), out);
}
wstring from_game_path(const string& s, const wstring& game_dir) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, nullptr, 0); wstring w(n ? n - 1 : 0, 0);
    if (n > 1) MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, &w[0], n);
    bool absolute = (w.size() > 1 && w[1] == L':') || (!w.empty() && (w[0] == L'\\' || w[0] == L'/'));
    return full_path(absolute ? w : game_dir + L"\\" + w);
}

// ---- this PC ------------------------------------------------------------------------------------
Pc probe_pc(const wstring& dir) {
    Pc p;
    MEMORYSTATUSEX m; m.dwLength = sizeof m; if (GlobalMemoryStatusEx(&m)) { p.ram = m.ullTotalPhys; p.ram_free = m.ullAvailPhys; }
    ULARGE_INTEGER fr; if (GetDiskFreeSpaceExW(dir.c_str(), &fr, nullptr, nullptr)) p.disk_free = fr.QuadPart;
    SYSTEM_INFO si; GetSystemInfo(&si); p.threads = si.dwNumberOfProcessors;
    __builtin_cpu_init();
    p.avx2 = __builtin_cpu_supports("avx2") && __builtin_cpu_supports("bmi2") && __builtin_cpu_supports("fma");
    int r[4]; char brand[49] = {0};
    for (int i = 0; i < 3; i++) { __cpuid(r, 0x80000002 + i); memcpy(brand + 16 * i, r, 16); }
    p.cpu = widen(trim(brand));
    IDXGIFactory1* f = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f))) {
        IDXGIAdapter1* a = nullptr;
        for (UINT i = 0; f->EnumAdapters1(i, &a) == S_OK; i++) {
            DXGI_ADAPTER_DESC1 d;
            if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.VendorId != 0x1414 && (p.gpu.empty() || d.DedicatedVideoMemory > p.vram)) {
                D3D_FEATURE_LEVEL want = D3D_FEATURE_LEVEL_11_0, got;
                bool ok = SUCCEEDED(D3D11CreateDevice(a, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &want, 1, D3D11_SDK_VERSION, nullptr, &got, nullptr));
                p.gpu = d.Description; p.vram = d.DedicatedVideoMemory; p.d3d11 = ok;
            }
            a->Release();
        }
        f->Release();
    }
    return p;
}
Findings check_pc(const Pc& p) {
    Findings out;
    auto add = [&](Level l, const char* id, const wstring& t, const wstring& det = L"") { out.push_back({l, id, t, det}); };
    if (p.gpu.empty() || !p.d3d11) add(FAIL, "gpu", L"No Direct3D 11 graphics card found", L"Install the graphics driver from the card maker.");
    else add(p.vram < (3ull << 30) ? WARN : OK, "gpu", p.gpu + (p.vram >= (1ull << 30) ? L", " + human(p.vram) : L""), p.vram < (3ull << 30) ? L"Little video memory: use the Low preset." : L"");
    if (!p.avx2) add(FAIL, "cpu", L"The processor lacks AVX2", L"The game program needs it (Intel from 2013, AMD from 2015).");
    else add(p.threads < 8 ? WARN : OK, "cpu", p.cpu, p.threads < 8 ? L"Few threads: full races may run below 60 fps." : std::to_wstring(p.threads) + L" threads, AVX2.");
    add(p.ram < (7ull << 30) || p.ram_free < (3ull << 30) ? WARN : OK, "memory", human(p.ram) + L" memory, " + human(p.ram_free) + L" free",
        p.ram_free < (3ull << 30) ? L"Close other programs before playing." : p.ram < (7ull << 30) ? L"8 GB or more is recommended." : L"");
    add(p.disk_free < (1ull << 30) ? WARN : OK, "disk", human(p.disk_free) + L" free on this drive", p.disk_free < (1ull << 30) ? L"Saves and shaders need room." : L"");
    return out;
}

// ---- JSON ------------------------------------------------------------------------------------------
static string js(const string& s) {
    string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 32) { char b[8]; snprintf(b, 8, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}
static string js(const Findings& f) {
    static const char* L[] = {"ok", "info", "warn", "fail"};
    string o = "[";
    for (size_t i = 0; i < f.size(); i++) o += string(i ? "," : "") + "\n    {\"level\":\"" + L[f[i].level] + "\",\"id\":" + js(f[i].id) + ",\"title\":" + js(narrow(f[i].title)) + ",\"detail\":" + js(narrow(f[i].detail)) + "}";
    return o + "]";
}
string json_report(const Disc& d, const Findings* elf, const Findings* pc) {
    bool ok = d.usable() && (!elf || worst(*elf) < FAIL);
    string o = string("{\n  \"ok\": ") + (ok ? "true" : "false") + ",\n  \"source\": " + js(d.folder ? "folder" : "iso") +
        ",\n  \"title\": " + js(d.title) + ",\n  \"title_id\": " + js(d.title_id) + ",\n  \"version\": " + js(d.version) + ",\n  \"region\": " + js(d.region) +
        ",\n  \"kind\": " + js(d.kind) + ",\n  \"size\": " + std::to_string(d.total) + ",\n  \"files\": " + std::to_string(d.files.size()) + ",\n  \"disc\": " + js(d.findings);
    if (elf) o += ",\n  \"elf\": " + js(*elf);
    if (pc) o += ",\n  \"pc\": " + js(*pc);
    return o + "\n}\n";
}
