"""Finds functions of one version of the game's program in another, by their instructions with addresses blanked out.
   python tools/vermatch.py OLD.elf [NEW.elf]     without NEW.elf: says how many of the spots our code names could be told apart at all"""
import struct, sys, re, glob, bisect, hashlib, collections, difflib

def load(path):
    d = open(path, 'rb').read(); assert d[:4] == b'\x7fELF'
    off, = struct.unpack_from('>Q', d, 0x20); size, n = struct.unpack_from('>HH', d, 0x36)
    segs = [struct.unpack_from('>IIQQQQ', d, off + i * size) for i in range(n)]
    loads = [(v, d[o:o + fs], f) for t, f, o, v, p, fs in segs if t == 1 and fs]
    base, code = next((v, b) for v, b, f in loads if f & 1)
    w = struct.unpack('>%dI' % (len(code) // 4), code[:len(code) & ~3])
    starts = {base + i * 4 + (((x & 0x03FFFFFC) ^ 0x02000000) - 0x02000000) for i, x in enumerate(w) if x >> 26 == 18 and x & 3 == 1}
    for v, b, f in loads:   # function descriptors: {code address, table pointer}
        for i in range(0, len(b) - 7, 4):
            a, toc = struct.unpack_from('>II', b, i)
            if base <= a < base + len(code) and not a & 3 and toc and not toc & 3 and any(x <= toc < x + len(y) for x, y, g in loads): starts.add(a)
    return base, w, sorted(s for s in starts if base <= s < base + len(w) * 4)

def mask(x):
    op = x >> 26
    if op == 16: return x & 0xFFFF0003
    if op == 18: return x & 0xFC000003                          # branch: target blanked
    if op in (14, 15, 24, 25, 32, 34, 36, 38, 40, 42, 44, 46, 48, 50, 52, 54, 58, 62): return x & 0xFFFF0000   # constants and offsets
    return x

def prints(base, w, starts):
    out = {}
    for i, s in enumerate(starts):
        a = (s - base) // 4; b = (starts[i + 1] - base) // 4 if i + 1 < len(starts) else len(w)
        out[s] = hashlib.sha1(struct.pack('>%dI' % (b - a), *map(mask, w[a:b]))).digest()
    return out

def named():   # code addresses written into our own sources
    r = set()
    for f in glob.glob('recomp/runtime/*.*') + glob.glob('recomp/gpu/*.inc') + ['recomp/gpu/gpu.cpp', 'recomp/hooks.py', 'recomp/build.sh', 'recomp/ppurecomp.py']:
        for m in re.finditer(r"0x(0[01][0-9A-Fa-f]{6})\b|0x([0-9A-Fa-f]{6})\b|['(_](00[0-9A-F]{6})\b", open(f, encoding='utf-8', errors='ignore').read()): r.add(int(next(filter(None, m.groups())), 16))
    return r

def bodies(base, w, starts):
    return {s: ((s - base) // 4, (starts[i + 1] - base) // 4 if i + 1 < len(starts) else len(w)) for i, s in enumerate(starts)}

class Ver:
    def __init__(s, path):
        s.base, s.w, s.starts = load(path); s.B = bodies(s.base, s.w, s.starts); s.P = prints(s.base, s.w, s.starts); s.M = {}
    def ins(s, f):
        if f not in s.M: a, b = s.B[f]; s.M[f] = [mask(x) for x in s.w[a:b]]
        return s.M[f]
    def target(s, f, i):   # where the call at word i of function f goes
        x = s.w[s.B[f][0] + i]
        if x >> 26 != 18 or not x & 1: return None
        t = f + i * 4 + (((x & 0x03FFFFFC) ^ 0x02000000) - 0x02000000)
        return t if t in s.B else None

def match(O, N, log=False):
    count = collections.Counter(O.P.values()); found = collections.defaultdict(list)
    for f, h in N.P.items(): found[h].append(f)
    M = {f: found[h][0] for f, h in O.P.items() if count[h] == 1 and len(found[h]) == 1}
    taken = set(M.values()); done = set()
    def add(a, b):
        if a in M or b in taken: return
        M[a] = b; taken.add(b)
    def like(a, b):
        x, y = O.ins(a), N.ins(b)
        if min(len(x), len(y)) < 0.6 * max(len(x), len(y)): return 0
        return difflib.SequenceMatcher(None, x[:1500], y[:1500], autojunk=False).ratio()
    for turn in range(8):
        before = len(M); votes = collections.defaultdict(collections.Counter)
        for a, b in list(M.items()):   # calls made at the same place of two matched functions
            if (a, b) in done: continue
            done.add((a, b)); x, y = O.ins(a), N.ins(b)
            if len(x) > 4000: continue
            for i, j, n in difflib.SequenceMatcher(None, x, y, autojunk=False).get_matching_blocks():
                for k in range(n):
                    s, t = O.target(a, i + k), N.target(b, j + k)
                    if s and t: votes[s][t] += 1
        for s, c in votes.items():
            (t, n), rest = c.most_common(1)[0], sum(c.values())
            if n * 3 >= rest * 2 and (n > 1 or like(s, t) > 0.5): add(s, t)
        anchors = sorted(M.items()); at = {f: i for i, f in enumerate(N.starts)}; ao = {f: i for i, f in enumerate(O.starts)}
        for (a, b), (c, d) in zip(anchors, anchors[1:]):   # code that lies between the same two neighbours
            if not d > b: continue
            x = O.starts[ao[a] + 1:ao[c]]; y = N.starts[at[b] + 1:at[d]]
            if not x or not y or len(x) > 60 or len(y) > 90: continue
            lo = 0
            for f in x:
                if f in M: continue
                score = sorted(((like(f, g), g) for g in y[lo:] if g not in taken), reverse=True)[:2]
                if score and score[0][0] > 0.72 and (len(score) == 1 or score[0][0] - score[1][0] > 0.05): add(f, score[0][1]); lo = y.index(score[0][1]) + 1
        if log: print('turn %d: %d functions matched' % (turn + 1, len(M)), flush=True)
        if len(M) - before < 100: break
    return M

def spot(O, N, M, a):   # the address in the new program that does what address a did in the old one, or None
    f = O.starts[bisect.bisect_right(O.starts, a) - 1]
    if f not in M: return None
    i = (a - f) // 4
    if i == 0: return M[f]
    for x, y, n in difflib.SequenceMatcher(None, O.ins(f), N.ins(M[f]), autojunk=False).get_matching_blocks():
        if x <= i < x + n: return M[f] + (y + i - x) * 4

O = Ver(sys.argv[1]); N = Ver(sys.argv[2] if len(sys.argv) > 2 else sys.argv[1]); M = match(O, N, True)
spots = sorted(a for a in named() if O.base + 0x1000 <= a < O.base + len(O.w) * 4 and not a & 3 and a >= O.starts[0])
R = {a: spot(O, N, M, a) for a in spots}
print('%d functions in the old program, %d in the new, %d matched' % (len(O.P), len(N.P), len(M)))
print('%d of %d spots named in our code are found' % (sum(1 for v in R.values() if v), len(R)))
for a, v in R.items(): print('%08X -> %s' % (a, '%08X' % v if v else '?'))
