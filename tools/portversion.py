#!/usr/bin/env python3
"""Finds, in the executable of another release of the game, the places the port depends on (docs/VERSIONS.md).

  python -I tools/portversion.py reference EMAIN.elf [-o versions/BCES00104_v0100.json]
        the profile of the release the port was made from: addresses plus hashes of their masked code
  python -I tools/portversion.py port OTHER.elf [--ref versions/BCES00104_v0100.json] [-o draft.json]
        a draft profile for OTHER.elf; what cannot be found is listed, never guessed.
        --functions functions.csv also writes the function starts in the form ppurecomp.py reads
  python -I tools/portversion.py selftest EMAIN.elf
        moves the code of a copy (in memory) around and checks that everything is found again

"Masked" = branch targets and address parts of instructions removed, so that the same source code compiled at
another place gives the same hash. The profile holds hashes only, no instructions."""
import argparse, bisect, hashlib, json, os, random, struct, sys

# What the port has hard-coded for BCES00104 v01.00 (name -> address, who uses it)
FUNCTIONS = {
    "setjmp":          (0x009FD348, "ppurecomp.py SETJMP"),
    "longjmp":         (0x009FD46C, "ppurecomp.py LONGJMP"),
    "spu_job_wait":    (0x009798A8, "build.sh: yield inside the busy wait"),
    "script_frame":    (0x0012D3F0, "build.sh: rt_script_frame"),
    "render_setup":    (0x0099B240, "build.sh: rt_vring"),
    "frame_pace":      (0x006722A0, "build.sh: rt_pace"),
    "pace_history":    (0x009605C0, "build.sh: g_free_pace"),
    "script_call_a":   (0x000CAD50, "script.inc (debug): page start"),
    "script_call_b":   (0x000CB5E0, "script.inc (debug): page push"),
    "script_pop":      (0x000C1A18, "script.inc (debug): page pop"),
    "script_command":  (0x0002BCF8, "script.inc (debug): 3D scene"),
    "script_course":   (0x004BBFC0, "script.inc (debug): course label"),
    "script_new_int":  (0x0081ADB8, "script.inc (debug): integer object"),
    "script_new_str":  (0x00A11BF8, "script.inc (debug): std::string"),
    "script_str_obj":  (0x008678B0, "script.inc (debug): string object"),
}
POINTS = {   # places inside a function
    "spu_job_wait_loop": (0x00979928, "build.sh: target of the goto that gets the yield"),
    "spu_job_wait_exit": (0x00979984, "build.sh: end of the sed range"),
    "script_method_lr":  (0x007E7370, "runtime.cpp, script.inc: return address of a script method call"),
    "script_function_lr": (0x007E6B68, "runtime.cpp, script.inc: return address of a script function call"),
}
GLOBALS = {
    "spu_job_queue":   (0x0102233C, "gcm.cpp jobq_report: pointer to the job queue"),
    "vertex_rings":    (0x0119CAA0, "gcm.cpp rt_vring: two ring records"),
}
GRAM = 8          # instructions per partial hash
DEFAULT_REF = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "versions", "BCES00104_v0100.json")


def sx(v, bits):
    return v - (1 << bits) if v >> (bits - 1) & 1 else v


class Elf:
    def __init__(self, data):
        self.d = bytearray(data)
        if self.d[:4] != b"\x7fELF" or self.d[4] != 2 or self.d[5] != 2:
            raise SystemExit("not a decrypted PS3 executable (64-bit big-endian ELF)")
        phoff, phnum = struct.unpack_from(">Q", self.d, 32)[0], struct.unpack_from(">H", self.d, 56)[0]
        self.entry = struct.unpack_from(">Q", self.d, 24)[0]
        self.loads, self.prx = [], None
        for i in range(phnum):
            t, flags, off, va, _, fs, ms, _ = struct.unpack_from(">IIQQQQQQ", self.d, phoff + 56 * i)
            if t == 1 and ms:
                self.loads.append((va, off, fs, ms, flags))
            if t == 0x60000002:
                self.prx = va
        self.toc = self.u32(self.entry + 4)

    def offset(self, a):
        for va, off, fs, _, _ in self.loads:
            if va <= a < va + fs - 3:
                return off + a - va

    def u32(self, a):
        o = self.offset(a)
        return None if o is None else struct.unpack_from(">I", self.d, o)[0]

    def put(self, a, w):
        struct.pack_into(">I", self.d, self.offset(a), w & 0xFFFFFFFF)


class Image:
    """An executable with its layout and function list worked out from the file alone."""

    def __init__(self, data):
        e = self.elf = Elf(data)
        code_va, code_off, code_fs = e.loads[0][:3]
        self.words = struct.unpack_from(">%dI" % (code_fs // 4), e.d, code_off)
        self.base = code_va
        self.stubs, self.stub_end = self._stubs()
        self.opd, self.opd_count = self._opd_table()
        opd_code = [e.u32(self.opd + 8 * i) for i in range(self.opd_count)]
        self.text = min(a for a in opd_code if a >= code_va + 0x100)
        starts = {a for a in opd_code if self.text <= a < self.stubs} | {self.text}
        w, n = self.words, (self.stubs - code_va) // 4
        for i in range((self.text - code_va) // 4, n):
            x = w[i]
            if x >> 26 == 18 and x & 1 and not x & 2:                       # bl target
                t = code_va + 4 * i + sx(x & 0x3FFFFFC, 26)
                if self.text <= t < self.stubs:
                    starts.add(t)
            elif x == 0x4E800020 and i + 1 < n:                             # blr, then a new prologue
                j = i + 1
                while j < n and w[j] in (0, 0x60000000):
                    j += 1
                if j < n and (w[j] == 0x7C0802A6 or w[j] >> 16 == 0xF821 and w[j] & 0x8000):
                    starts.add(code_va + 4 * j)
        self.starts = sorted(starts)
        self._sig, self._words, self._index, self._by_sig = {}, {}, None, None

    def _stubs(self):
        w = self.words
        def stub(i):
            return (w[i] == 0x39800000 and w[i + 1] >> 16 == 0x658C and w[i + 2] >> 16 == 0x818C and w[i + 3] == 0xF8410028
                    and w[i + 6] == 0x7C0903A6 and w[i + 7] == 0x4E800420)
        for i in range(len(w) - 8):
            if stub(i):
                j = i
                while j + 8 <= len(w) and stub(j):
                    j += 8
                return self.base + 4 * i, self.base + 4 * j
        raise SystemExit("no import stubs found")

    def _opd_table(self):
        """The longest run of {code address, TOC} pairs."""
        e, best = self.elf, (0, 0)
        for va, off, fs, _, _ in e.loads:
            v = struct.unpack_from(">%dI" % (fs // 4), e.d, off)
            for first in (0, 1):
                i = first
                while i + 1 < len(v):
                    j = i
                    while j + 1 < len(v) and v[j + 1] == e.toc and self.base <= v[j] < self.stubs:
                        j += 2
                    if (j - i) // 2 > best[1]:
                        best = (va + 4 * i, (j - i) // 2)
                    i = j + 2
        if best[1] < 100:
            raise SystemExit("no function descriptor table found")
        return best

    def function_at(self, a):
        i = bisect.bisect_right(self.starts, a) - 1
        return self.starts[i] if i >= 0 and a < self.stubs else None

    def end(self, start):
        i = bisect.bisect_right(self.starts, start)
        return self.starts[i] if i < len(self.starts) else self.stubs

    def masked(self, start):
        if start not in self._words:
            w = self.words[(start - self.base) // 4:(self.end(start) - self.base) // 4]
            out, addr = [], {2}                                              # registers holding part of an address
            for x in w:
                op, rd, ra = x >> 26, x >> 21 & 31, x >> 16 & 31
                if op == 18:
                    x &= 0xFC000003
                elif op == 16:
                    x &= 0xFFFF0003
                elif op == 15:                                               # lis / addis
                    if ra == 0 or ra in addr:
                        x &= 0xFFFF0000
                    addr.add(rd)
                elif op == 14 or 32 <= op <= 55 or op in (58, 62):
                    if ra in addr:
                        x &= 0xFFFF0003 if op in (58, 62) else 0xFFFF0000
                    if op == 14 or 32 <= op <= 35 or op in (40, 41, 42, 43, 58):
                        addr.discard(rd)
                elif op == 24 and rd in addr:                                # ori on an address
                    x &= 0xFFFF0000
                out.append(x)
            while out and out[-1] in (0, 0x60000000):                        # alignment padding
                out.pop()
            self._words[start] = out
        return self._words[start]

    def sig(self, start):
        if start not in self._sig:
            self._sig[start] = digest(self.masked(start))
        return self._sig[start]

    def by_sig(self, s):
        if self._by_sig is None:
            self._by_sig = {}
            for a in self.starts:
                self._by_sig.setdefault(self.sig(a), []).append(a)
        return self._by_sig.get(s, [])

    def gram_index(self):
        if self._index is None:
            self._index = {}
            for a in self.starts:
                w = self.masked(a)
                for i in range(len(w) - GRAM + 1):
                    self._index.setdefault(digest(w[i:i + GRAM], 16), set()).add(a)
        return self._index

    def callees(self, start):
        out = []
        for i in range((start - self.base) // 4, (self.end(start) - self.base) // 4):
            x = self.words[i]
            if x >> 26 == 18 and x & 1 and not x & 2:
                t = self.base + 4 * i + sx(x & 0x3FFFFFC, 26)
                if self.text <= t < self.stubs:
                    out.append(self.sig(t))
        return out

    def describe(self, start):
        """Everything needed to find this function elsewhere, as hashes."""
        w, i = self.masked(start), bisect.bisect_left(self.starts, start)
        return {"sig": self.sig(start), "size": len(w), "grams": [digest(w[k:k + GRAM], 16) for k in range(0, len(w) - GRAM + 1, GRAM)],
                "callees": self.callees(start)[:24], "before": self.sig(self.starts[i - 1]) if i else "",
                "after": self.sig(self.starts[i + 1]) if i + 1 < len(self.starts) else ""}

    def find(self, d):
        """(address or None, how, score 0..1)"""
        hits = self.by_sig(d["sig"])
        if len(hits) == 1:
            return hits[0], "exact", 1.0
        if hits:   # identical functions: tell them apart by what they call and by their neighbours
            def context(a):
                x = self.describe(a)
                same = sum(p == q for p, q in zip(x["callees"], d["callees"])) / max(1, len(d["callees"]))
                return same + (x["before"] == d["before"]) + (x["after"] == d["after"])
            ranked = sorted(((context(a), a) for a in hits), reverse=True)
            if ranked[0][0] > ranked[1][0]:
                return ranked[0][1], "exact, chosen by callees and neighbours", 1.0
            return None, "ambiguous: %d identical functions" % len(hits), 0.0
        if len(d["grams"]) >= 2:
            index, score = self.gram_index(), {}
            for g in d["grams"]:
                for a in index.get(g, ()):
                    score[a] = score.get(a, 0) + 1
            ranked = sorted(((n / len(d["grams"]), a) for a, n in score.items()), reverse=True)[:2]
            if ranked and ranked[0][0] >= 0.5 and (len(ranked) == 1 or ranked[0][0] - ranked[1][0] >= 0.2):
                return ranked[0][1], "SIMILAR, check by hand", round(ranked[0][0], 2)
        return None, "not found", 0.0

    def addresses(self, start):
        """Per instruction index: the data address it forms or uses, and the address it reads from the TOC."""
        # out[(index, "at")] = address used, out[(index, "value")] = entry of the table of contents it loads
        e, reg, out = self.elf, {2: self.elf.toc}, {}
        for n in range((self.end(start) - start) // 4):
            x = self.words[(start - self.base) // 4 + n]
            op, rd, ra, imm = x >> 26, x >> 21 & 31, x >> 16 & 31, sx(x & 0xFFFF, 16)
            if op in (14, 15):
                v = (0 if ra == 0 else reg.get(ra))
                if v is None:
                    reg.pop(rd, None)
                else:
                    reg[rd] = (v + (imm << 16 if op == 15 else imm)) & 0xFFFFFFFF
                    if op == 14 and ra:
                        out[n, "at"] = reg[rd]
            elif 32 <= op <= 55 or op in (58, 62):
                v = reg.get(ra) if ra else None
                ea = None if v is None else (v + (imm & ~3 if op in (58, 62) else imm)) & 0xFFFFFFFF
                if ea is not None:
                    out[n, "at"] = ea
                if op in (32, 33, 34, 35, 40, 41, 42, 43, 58):
                    reg.pop(rd, None)
                    if op == 32 and ea is not None and abs(ea - e.toc) <= 0x8000 and e.u32(ea) is not None:
                        reg[rd] = out[n, "value"] = e.u32(ea)
            elif op == 18 and x & 1:
                for r in (0, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12):
                    reg.pop(r, None)
            elif op in (20, 21, 23, 24, 25, 26, 27, 28, 29, 30):
                reg.pop(ra, None)
            elif op in (31, 19):
                reg.pop(rd, None)
                reg.pop(ra, None)
        return out

    def layout(self):
        e = self.elf
        data = [v for v, _, fs, _, _ in e.loads[1:] if fs]
        return {"ENTRY_OPD": e.entry, "TOC": e.toc, "TEXT_VA": self.text, "STUB_VA": self.stubs, "TEXT_END": self.stub_end,
                "STUB_INIT": self.function_at(self.stubs - 4), "STUB_BEGIN_FIELD": e.prx, "OPD_TABLE": self.opd,
                "OPD_COUNT": self.opd_count, "DATA_VA": data[0] if data else None}


def digest(words, chars=32):
    return hashlib.sha256(struct.pack(">%dI" % len(words), *words)).hexdigest()[:chars]


def hx(v):
    return None if v is None else "0x%08X" % v


def make_reference(data, ident):
    img = Image(data)
    ref = {"id": ident, "elf_sha256": hashlib.sha256(bytes(data)).hexdigest(), "elf_size": len(data),
           "layout": {k: hx(v) for k, v in img.layout().items()}, "functions": {}, "points": {}, "globals": {}}
    for name, (a, use) in FUNCTIONS.items():
        if img.function_at(a) != a:
            raise SystemExit("%s: 0x%08X is not a function start found by this tool" % (name, a))
        ref["functions"][name] = dict(address=hx(a), use=use, **img.describe(a))
    for name, (a, use) in POINTS.items():
        f = img.function_at(a)
        w, i = img.masked(f), (a - f) // 4
        ref["points"][name] = {"address": hx(a), "use": use, "function": img.describe(f), "offset": a - f,
                               "around": digest(w[max(0, i - 4):i + 4], 16), "around_at": i - max(0, i - 4)}
    want = {a: n for n, (a, _) in GLOBALS.items()}
    refs = {n: [] for n in GLOBALS}
    for f in img.starts:
        for key, a in img.addresses(f).items():
            if a in want and len(img.by_sig(img.sig(f))) == 1 and all(r[0] != f for r in refs[want[a]]):
                refs[want[a]].append((f, key))
    for name, (a, use) in GLOBALS.items():
        pick = sorted(refs[name], key=lambda r: img.end(r[0]) - r[0])[:8]
        ref["globals"][name] = {"address": hx(a), "use": use, "seen_in": [{"function": img.describe(f), "index": k[0], "kind": k[1]} for f, k in pick]}
    return ref


def port(data, ref):
    img = Image(data)
    out = {"id": "DRAFT", "from": ref["id"], "elf_sha256": hashlib.sha256(bytes(data)).hexdigest(), "elf_size": len(data),
           "layout": {k: hx(v) for k, v in img.layout().items()}, "functions": {}, "points": {}, "globals": {}, "unresolved": []}

    def note(kind, name, address, how, score, use):
        out[kind][name] = {"address": hx(address), "match": how, "score": score, "use": use}
        if address is None or score < 1:
            out["unresolved"].append("%s %s: %s (%s)" % (kind[:-1], name, how, use))

    for name, d in ref["functions"].items():
        note("functions", name, *img.find(d), d["use"])
    for name, p in ref["points"].items():
        f, how, score = img.find(p["function"])
        a = None
        if f is not None:
            w, i = img.masked(f), p["offset"] // 4
            at = [k + p["around_at"] for k in range(len(w)) if digest(w[k:k + 8 if i >= 4 else k + i + 4], 16) == p["around"]]
            if i in at:
                a = f + 4 * i
            elif len(at) == 1:
                a, how, score = f + 4 * at[0], how + ", moved inside the function", min(score, 0.9)
            else:
                how, score = "function found, place inside it not", 0.0
        note("points", name, a, how, score, p["use"])
    for name, g in ref["globals"].items():
        votes = {}
        for s in g["seen_in"]:
            f, how, score = img.find(s["function"])
            if f is None or score < 1:
                continue
            v = img.addresses(f).get((s["index"], s["kind"]))
            if v is not None:
                votes[v] = votes.get(v, 0) + 1
        if not votes:
            note("globals", name, None, "not found", 0.0, g["use"])
            continue
        best = max(votes, key=votes.get)
        total = sum(votes.values())
        note("globals", name, best, "%d of %d references agree" % (votes[best], total), 1.0 if votes[best] == total else round(votes[best] / total, 2), g["use"])
    return out


# ---- self test: the same program, everything somewhere else ------------------------------------------------
def shuffle_code(data, seed=1):
    """A copy with the code cut into blocks and the blocks reordered; branches and descriptors follow. Returns (bytes, map)."""
    img = Image(data)
    w, base = img.words, img.base
    lo, hi = img.text, img.stubs
    crossing = set()     # a conditional branch cannot reach far: never cut between it and its target
    for i in range((lo - base) // 4, (hi - base) // 4):
        x = w[i]
        if x >> 26 == 16 and not x & 2:
            a, t = base + 4 * i, base + 4 * i + sx(x & 0xFFFC, 16)
            l = img.starts[bisect.bisect_right(img.starts, min(a, t)):bisect.bisect_right(img.starts, max(a, t))]
            crossing.update(l)
    cuts = [lo]
    for s in img.starts:
        if s - cuts[-1] >= 0x8000 and s not in crossing and s < hi:
            p = w[(s - base) // 4 - 1]
            if p in (0x4E800020, 0x4E800420, 0x60000000) or (p >> 26 == 18 and not p & 1):
                cuts.append(s)
    blocks = [(a, b) for a, b in zip(cuts, cuts[1:] + [hi])]
    order = blocks[:]
    random.Random(seed).shuffle(order)
    new_at, pos = {}, lo
    for a, b in order:
        new_at[a] = pos
        pos += b - a

    def move(a):
        if not lo <= a < hi:
            return a
        k = cuts[bisect.bisect_right(cuts, a) - 1]
        return new_at[k] + a - k

    e = Elf(data)
    for i in range((lo - base) // 4, (hi - base) // 4):
        a, x = base + 4 * i, w[i]
        if x >> 26 == 18 and not x & 2:
            x = x & 0xFC000003 | (move(a + sx(x & 0x3FFFFFC, 26)) - move(a)) & 0x3FFFFFC
        e.put(move(a), x)
    for i in range(img.opd_count):
        e.put(img.opd + 8 * i, move(e.u32(img.opd + 8 * i)))
    return bytes(e.d), move, len(blocks)


def selftest(data):
    ref = make_reference(data, "self")
    bad = []

    def check(title, out, want_f, want_p, want_g):
        n = 0
        for kind, want in (("functions", want_f), ("points", want_p), ("globals", want_g)):
            for name, a in want.items():
                got = out[kind][name]
                if got["address"] != hx(a) or got["score"] < 1:
                    bad.append("%s: %s %s expected %s, got %s (%s)" % (title, kind, name, hx(a), got["address"], got["match"]))
                else:
                    n += 1
        print("%-34s %d of %d places found" % (title, n, len(want_f) + len(want_p) + len(want_g)))

    F = {n: a for n, (a, _) in FUNCTIONS.items()}
    P = {n: a for n, (a, _) in POINTS.items()}
    G = {n: a for n, (a, _) in GLOBALS.items()}
    check("same file", port(data, ref), F, P, G)
    for seed in (1, 2):
        moved, move, blocks = shuffle_code(data, seed)
        print("shuffle %d: %d blocks, %d of %d hooked functions moved" % (seed, blocks, sum(move(a) != a for a in F.values()), len(F)))
        check("code moved, order %d" % seed, port(moved, ref), {n: move(a) for n, a in F.items()}, {n: move(a) for n, a in P.items()}, G)
    # a global moved: the table-of-contents entries that point at it say so
    e = Elf(data)
    n = 0
    for a in range(e.toc - 0x8000, e.toc + 0x8000, 4):
        v = e.u32(a)
        if v is not None and G["vertex_rings"] - 0x8000 < v <= G["vertex_rings"]:
            e.put(a, v + 0x1230)
            n += 1
    out = port(bytes(e.d), ref)
    print("vertex_rings moved (%d entries): %s, %s" % (n, out["globals"]["vertex_rings"]["address"], out["globals"]["vertex_rings"]["match"]))
    if n and out["globals"]["vertex_rings"]["address"] != hx(G["vertex_rings"] + 0x1230):
        bad.append("moved global not followed")
    # a changed function must never be reported as exact
    e = Elf(data)
    a = F["frame_pace"] + 4 * (len(Image(data).masked(F["frame_pace"])) // 2)
    e.put(a, 0x7C631A14)
    got = port(bytes(e.d), ref)["functions"]["frame_pace"]
    print("changed frame_pace: %s, %s, score %s" % (got["address"], got["match"], got["score"]))
    if got["score"] >= 1:
        bad.append("a changed function was reported as exact")
    for b in bad:
        print("FAIL", b)
    print("all passed" if not bad else "%d failures" % len(bad))
    return not bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["reference", "port", "selftest"])
    ap.add_argument("elf")
    ap.add_argument("--ref", default=DEFAULT_REF)
    ap.add_argument("--id", default="BCES00104 v01.00")
    ap.add_argument("-o", "--out")
    ap.add_argument("--functions")
    a = ap.parse_args()
    with open(a.elf, "rb") as f:
        data = f.read()
    if a.functions:
        img = Image(data)
        with open(a.functions, "w", newline="\n") as f:
            f.write("entry,size,name\n" + "".join("0x%08X,%d,FUN_%08x\n" % (s, img.end(s) - s, s) for s in img.starts))
    if a.mode == "selftest":
        sys.exit(0 if selftest(data) else 1)
    if a.mode == "reference":
        result, out = make_reference(data, a.id), a.out or DEFAULT_REF
    else:
        with open(a.ref) as f:
            result = port(data, json.load(f))
        out = a.out or "draft_profile.json"
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with open(out, "w", newline="\n") as f:
        json.dump(result, f, indent=1)
    print("written", out)
    for u in result.get("unresolved", []):
        print("  unresolved:", u)
    sys.exit(1 if result.get("unresolved") else 0)


if __name__ == "__main__":
    main()
