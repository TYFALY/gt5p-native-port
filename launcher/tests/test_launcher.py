#!/usr/bin/env python3
"""Checks PrologueLauncher.exe against made-up discs for every wrong case, and against your own disc if given.

  python -I test_launcher.py LAUNCHER.exe SCRATCH_FOLDER [--iso disc.iso --elf EMAIN.elf]

Everything is written into SCRATCH_FOLDER, which must not exist or be one an earlier run made. Your files are only read."""
import argparse, ctypes, json, os, shutil, struct, subprocess, sys

ap = argparse.ArgumentParser()
ap.add_argument("launcher"); ap.add_argument("scratch"); ap.add_argument("--iso"); ap.add_argument("--elf")
args = ap.parse_args()
LAUNCHER = os.path.abspath(args.launcher); T = os.path.abspath(args.scratch)
MARK = os.path.join(T, ".launcher_test")
if os.path.isdir(T) and os.listdir(T) and not os.path.exists(MARK):
    sys.exit("refusing to use a folder that this test did not make: " + T)
shutil.rmtree(T, ignore_errors=True); os.makedirs(T); open(MARK, "w").close()
failed = []


def check(name, ok, info=""):
    print(("ok    " if ok else "FAIL  ") + name + ("" if ok else "  " + str(info)[:600]))
    if not ok:
        failed.append(name)


def run(*a):
    p = subprocess.run([LAUNCHER, *a], capture_output=True, timeout=900)
    return p.returncode, p.stdout.decode("utf-8", "replace")


def report(*a):
    code, out = run("--check", *a)
    try:
        return code, json.loads(out)
    except ValueError:
        return code, {"disc": [], "elf": [], "raw": out}


def ids(rep, key="disc", level="fail"):
    return [f["id"] for f in rep.get(key, []) if f["level"] == level]


def sfo(**kv):
    keys = b""; vals = b""; entries = b""
    for k in sorted(kv):
        v = kv[k].encode() + b"\0"; size = (len(v) + 3) & ~3
        entries += struct.pack("<HHIII", len(keys), 0x0204, len(v), size, len(vals))
        keys += k.encode() + b"\0"; vals += v.ljust(size, b"\0")
    keys = keys.ljust((len(keys) + 3) & ~3, b"\0")
    k0 = 20 + len(entries)
    return b"\0PSF" + struct.pack("<IIII", 0x101, k0, k0 + len(keys), len(kv)) + entries + keys + vals


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def sparse(path, size, head=b""):
    """A file of the given size that takes no room on an NTFS drive."""
    write(path, head)
    subprocess.run(["fsutil", "sparse", "setflag", path], check=True, capture_output=True)
    with open(path, "r+b") as f:   # a write past the end of a sparse file takes no room (truncate() would write zeros)
        f.seek(size - 1); f.write(b"\0")


def disc(name, title_id="BCES00104", title="GRAN TURISMO 5 Prologue", ver="01.00", files=True):
    d = os.path.join(T, name)
    write(os.path.join(d, "PS3_GAME", "PARAM.SFO"), sfo(TITLE=title, TITLE_ID=title_id, APP_VER=ver, VERSION="01.00").ljust(1040, b"\0"))
    if files:
        u = os.path.join(d, "PS3_GAME", "USRDIR")
        sparse(os.path.join(u, "EBOOT.BIN"), 423144, b"SCE\0")
        sparse(os.path.join(u, "EMAIN.SELF"), 17159248, b"SCE\0")
        sparse(os.path.join(u, "GT.VOL"), 1946765312)
        sparse(os.path.join(u, "TV.DAT"), 4220491776)
    return d


def expect(name, src, want, code=1):
    c, r = report(src)
    check(name, c == code and want in ids(r), (c, r))


# --- sources that must be refused ------------------------------------------------
write(os.path.join(T, "notes.iso"), b"hello" * 20000); expect("a file that is not a disc image", os.path.join(T, "notes.iso"), "not_iso")
write(os.path.join(T, "game.zip"), b"PK\3\4" + bytes(100000)); expect("compressed archive", os.path.join(T, "game.zip"), "archive")
expect("file that does not exist", os.path.join(T, "nothing.iso"), "cannot_open")
write(os.path.join(T, "empty_folder", "readme.txt"), b"x"); expect("folder without PS3_GAME", os.path.join(T, "empty_folder"), "not_ps3")
write(os.path.join(T, "installed", "PARAM.SFO"), sfo(TITLE_ID="NPEA00050")); expect("installed/download folder", os.path.join(T, "installed"), "download_version")
expect("another game", disc("other", "BCES00001", "Some Other Game", files=False), "other_game")
expect("US release", disc("usa", "BCUS98158", files=False), "other_region")
expect("download release", disc("psn", "NPEA00050", "Gran Turismo 5 Prologue", files=False), "other_region")
expect("another version of the disc", disc("v2", ver="02.00", files=False), "other_version")
expect("files missing", disc("missing", files=False), "missing_files")
d = disc("short"); sparse(os.path.join(d, "PS3_GAME", "USRDIR", "GT.VOL"), 1000000); expect("a file cut short", d, "wrong_size")
d = disc("enc"); sparse(os.path.join(d, "PS3_GAME", "USRDIR", "EMAIN.SELF"), 17159248, b"\x8a\x11" * 40)
sparse(os.path.join(d, "PS3_GAME", "USRDIR", "EBOOT.BIN"), 423144, b"\x13\x37" * 40); expect("encrypted files", d, "encrypted")
d = disc("good_folder")
c, r = report(d); check("complete folder (contents unknown) is accepted with a warning", c == 0 and "self_hash" in ids(r, level="warn"), (c, r))
c, r = report(os.path.join(d, "PS3_GAME")); check("choosing PS3_GAME itself works", c == 0, (c, r))

# --- images made from a folder ---------------------------------------------------
tree = disc("tree", files=False)
payload = {"PS3_DISC.SFB": os.urandom(1536), "PS3_GAME/USRDIR/EBOOT.BIN": os.urandom(5000), "PS3_GAME/USRDIR/BIG.DAT": os.urandom(20000),
           "PS3_GAME/ICON0.PNG": os.urandom(2048), "PS3_GAME/USRDIR/EMPTY": b""}
for k, v in payload.items():
    write(os.path.join(tree, k), v)
iso = os.path.join(T, "tree.iso")
c, out = run("--make-image", tree, iso, "--extent-limit", "4096"); check("image is written", c == 0 and os.path.exists(iso), out)


def read_like_the_game(path):
    """The same walk as recomp/runtime/fs.cpp: records of one name that follow each other are one file."""
    f = open(path, "rb"); out = []

    def rd(off, n):
        f.seek(off); return f.read(n)

    def walk(lba, size, prefix):
        d = rd(lba * 2048, size); i = 0
        while i < size:
            n = d[i]
            if not n:
                i = (i // 2048 + 1) * 2048; continue
            r = d[i:i + n]; i += n
            elba, esz, flags, nl = struct.unpack_from("<I", r, 2)[0], struct.unpack_from("<I", r, 10)[0], r[25], r[32]
            if nl == 1 and r[33] <= 1:
                continue
            full = prefix + "/" + r[33:33 + nl].split(b";")[0].decode()
            if out and not flags & 2 and out[-1][0] == full:
                out[-1][2] += esz; continue
            out.append([full, elba, esz, bool(flags & 2)])
            if flags & 2:
                walk(elba, esz, full)
    pvd = rd(32768, 2048); walk(struct.unpack_from("<I", pvd, 158)[0], struct.unpack_from("<I", pvd, 166)[0], "")
    return {p[1:]: rd(lba * 2048, s) for p, lba, s, isdir in out if not isdir}, struct.unpack_from("<I", pvd, 80)[0] * 2048


got, volume = read_like_the_game(iso)
payload["PS3_GAME/PARAM.SFO"] = open(os.path.join(tree, "PS3_GAME", "PARAM.SFO"), "rb").read()
check("every file in the image reads back, split files included", got == payload, sorted(got))
check("image size matches its header", volume == os.path.getsize(iso), (volume, os.path.getsize(iso)))
c, r = report(iso); check("the image is recognised as the game", "wrong_size" in ids(r) and r.get("title_id") == "BCES00104", r)
write(os.path.join(T, "cut.iso"), open(iso, "rb").read()[:-6000]); expect("truncated image", os.path.join(T, "cut.iso"), "truncated")

# --- your own disc ---------------------------------------------------------------
if args.iso and args.elf:
    iso, elf = os.path.abspath(args.iso), os.path.abspath(args.elf)
    c, r = report(iso, "--elf", elf); check("your disc and EMAIN.elf pass", c == 0 and r["ok"] and "elf_hash" in ids(r, "elf", "ok") and "elf_disc" in ids(r, "elf", "ok"), (c, r))
    part = os.path.join(T, "part.iso")
    with open(iso, "rb") as f:
        write(part, f.read(48 << 20))
    expect("the first 48 MB of your disc image", part, "truncated")
    data = bytearray(open(elf, "rb").read())

    def elf_case(name, blob, want):
        p = os.path.join(T, "case.elf"); write(p, blob)
        c, r = report(iso, "--elf", p); check(name, c == 2 and want in ids(r, "elf"), (c, r.get("elf")))

    elf_case("the encrypted SELF instead of the ELF", b"SCE\0" + bytes(5000), "still_encrypted")
    elf_case("not a program", b"plain text " * 500, "not_elf")
    elf_case("a small program (EBOOT)", data[:400000], "eboot")
    bad = bytearray(data); bad[0x200000] ^= 1; elf_case("one bit changed", bad, "elf_damaged")
    elf_case("cut off", data[:len(data) // 2], "elf_truncated")
    other = bytearray(data[:5000000]); other[24:32] = struct.pack(">Q", 0x1234); elf_case("another program", other, "elf_truncated")
    p = os.path.join(T, "extra.elf"); write(p, data + b"extra"); c, r = report(iso, "--elf", p)
    check("extra bytes after the program are tolerated", c == 0 and "elf_hash" in ids(r, "elf", "ok"), (c, r.get("elf")))

    # --- gt5p.ini --------------------------------------------------------------
    game = os.path.join(T, "game"); os.makedirs(game)
    before = "; my notes\r\niso=old\r\nres=1\r\nmy_key = keep me\r\n\r\n; elf comment\r\nelf=\r\nrtgi=2\r\n"
    write(os.path.join(game, "gt5p.ini"), before.encode())
    write(os.path.join(game, "data", "savedata", "SAVE", "x.bin"), b"precious")
    odd = os.path.join(T, "Spiele Äöü (é, ñ)", "EMAIN copy.elf"); write(odd, data)
    c, out = run("--setup", iso, "--elf", odd, "--dir", game)
    ini = open(os.path.join(game, "gt5p.ini"), "rb").read().decode("mbcs").split("\r\n")
    check("setup succeeds with spaces and accented letters", c == 0, out)
    check("only iso= and elf= change", [l for l in ini if not l.startswith(("iso=", "elf="))] == [l for l in before.split("\r\n") if not l.startswith(("iso=", "elf="))], ini)
    e = next((l[4:] for l in ini if l.startswith("elf=")), "")
    check("the elf path in the ini opens the file", os.path.exists(e if os.path.isabs(e) else os.path.join(game, e)), e)
    check("saves are untouched", open(os.path.join(game, "data", "savedata", "SAVE", "x.bin"), "rb").read() == b"precious")
    cjk = os.path.join(T, "テスト Тест", "EMAIN.elf"); write(cjk, data)
    c, out = run("--setup", iso, "--elf", cjk, "--dir", game)
    ini2 = open(os.path.join(game, "gt5p.ini"), "rb").read()
    e = next((l[4:] for l in ini2.decode("mbcs").split("\r\n") if l.startswith("elf=")), "")
    check("letters outside the code page: a working short path, or a clear refusal",
          (c == 0 and os.path.exists(e if os.path.isabs(e) else os.path.join(game, e))) or (c == 4 and "plain name" in out), (c, out, e))
    print("      (code page %d, result %d: %s)" % (ctypes.windll.kernel32.GetACP(), c, "short path " + e if c == 0 else "refused"))

print("\n%d failed" % len(failed) if failed else "\nall passed")
sys.exit(1 if failed else 0)
