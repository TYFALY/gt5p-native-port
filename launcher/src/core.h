// Launcher core: disc and program checks, gt5p.ini, disc image from a folder, PC check. No window code here.
#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>
#include <functional>

using std::string;
using std::wstring;

enum Level { OK = 0, INFO = 1, WARN = 2, FAIL = 3 };
struct Finding { Level level; string id; wstring title, detail; };
using Findings = std::vector<Finding>;
Level worst(const Findings&);
const Finding* first_problem(const Findings&);

struct DiscFile { string path; uint64_t size; uint64_t offset; wstring host; };   // offset: in an ISO; host: in a folder
struct Disc {
    wstring path; bool folder = false; uint64_t total = 0;
    string title, title_id, version, region, kind;
    std::vector<DiscFile> files; std::vector<uint8_t> self_head;
    Findings findings;
    bool usable() const { return !path.empty() && worst(findings) < FAIL; }
    const DiscFile* find(const char* p) const;
};
Disc inspect_disc(const wstring& path);
Findings inspect_elf(const wstring& path, const Disc& disc);

// done/total bytes, current file; return false to cancel
using Progress = std::function<bool(uint64_t, uint64_t, const string&)>;
Findings verify_files(const Disc&, const Progress&);
// Copies EMAIN.SELF of the disc into outdir and has the player's own RPCS3 unlock it there (rpcs3 --decrypt). The keys are RPCS3's: none are in here.
bool unlock_program(const Disc&, const wstring& rpcs3, const wstring& outdir, const std::function<bool()>& go_on, wstring& error);
// Writes an ISO 9660 image of an extracted disc folder. The folder is only read.
bool build_image(const Disc&, const wstring& out, const Progress&, wstring& error, uint32_t max_extent = 0xFFFFF800u);

// gt5p.ini: every line is kept as it is, only the values that are set change
struct Ini {
    std::vector<string> lines;
    bool load(const wstring& file);
    bool save(const wstring& file) const;
    void parse(const string& text);
    string get(const string& key, const string& def = "") const;
    void set(const string& key, const string& value);
};
string default_ini();   // the copy built into the launcher

// The path in the form the game can read (it uses the ANSI code page and 259 characters). False if there is none.
bool game_path(const wstring& abs, const wstring& game_dir, string& out);
wstring from_game_path(const string& s, const wstring& game_dir);

struct Pc { wstring gpu, cpu; uint64_t vram = 0, ram = 0, ram_free = 0, disk_free = 0; int threads = 0; bool d3d11 = false, avx2 = false; };
Pc probe_pc(const wstring& dir);
Findings check_pc(const Pc&);

wstring widen(const string&);
string narrow(const wstring&);          // UTF-8
string json_report(const Disc&, const Findings* elf, const Findings* pc);
bool file_exists(const wstring&);
wstring full_path(const wstring&);
wstring human(uint64_t bytes);
