"""Every engine function the menu scripts can call: name -> address, read from the recompiled registration code.  python tools/natives.py [filter]
Cached in ghidra_export/natives.txt (delete it after a new recompile)."""
import re, glob, struct, sys, os
C = 'ghidra_export/natives.txt'
C3 = 'recomp/v3/natives.txt'   # v03.00: the same names at other addresses (NOTES bx)
V = {'v1': ('EMAIN.elf', 0x00F8D158, 74840, 'recomp/gen/*.cpp', (0xE00000, 0xF40000), (0xF00000, 0x1070000), 0xE00000),
     'v3': ('elf3/EMAIN.elf', 0x01291FF0, 82832, 'recomp/v3/gen/*.cpp', (0xE3A000, 0x1200000), (0x1100000, 0x1340000), 0xE3F004)}
def elf(path=None):   # guest address -> bytes, from the decrypted executable
    b = open(path or next(f for f in ('EMAIN.elf', 'disc/EMAIN.elf', '../EMAIN.elf', 'EBOOT.elf') + tuple(glob.glob('**/EMAIN.elf', recursive=True)) if os.path.exists(f)), 'rb').read()
    ph, = struct.unpack_from('>Q', b, 0x20); n, = struct.unpack_from('>H', b, 0x38); S = []
    for i in range(n):
        t, fl, off, va, pa, fs, ms, al = struct.unpack_from('>IIQQQQQQ', b, ph + 56 * i)
        if t == 1 and fs: S.append((va, off, fs))
    def rd(a, k):
        for va, off, fs in S:
            if va <= a and a + k <= va + fs: return b[off + a - va:off + a - va + k]
    return rd
def build(ver='v1'):
    path, opdva, opdn, gen, names, opds, text = V[ver]; rd = elf(path if ver == 'v3' else None); u = lambda a: struct.unpack('>I', rd(a, 4))[0] if rd(a, 4) else 0
    st = lambda a: (rd(a, 64) or b'').split(b'\0')[0].decode('latin1') if a else ''
    toc = {}; o = rd(opdva, opdn * 8)
    for i in range(0, len(o), 8): f, t = struct.unpack_from('>II', o, i); toc.setdefault(f, t)
    R = set(); val = lambda x: int(x, 16) - (1 << 64) if int(x, 16) >> 63 else int(x, 16)
    for g in glob.glob(gen):
        for part in re.split(r'\nPPU_FUNC\(', open(g).read())[1:]:
            fa = int(part[:8], 16); t = toc.get(fa); r = {}
            if not t: continue
            for l in part.split('\n'):
                m = re.match(r'\s*c\.r\[(\d+)\] = \(uint64_t\)ld32\(m, \(uint32_t\)\(c\.r\[(\d+)\] \+ 0x([0-9A-F]+)\)\);', l)
                if m:
                    d, s, v = int(m[1]), int(m[2]), val(m[3]); base = t if s == 2 else r.get(s); r[d] = u((base + v) & 0xFFFFFFFF) if base else 0
                elif re.match(r'\s*c\.r\[(\d+)\] = c\.r\[2\] \+ 0x([0-9A-F]+);', l):   # v03.00: first half of a far table load
                    m = re.match(r'\s*c\.r\[(\d+)\] = c\.r\[2\] \+ 0x([0-9A-F]+);', l); r[int(m[1])] = (t + val(m[2])) & 0xFFFFFFFF
                elif re.search(r' f_[0-9A-F]{8}\(c, m\)', l) and 5 in r and 6 in r:
                    n, opd = st(r.get(5, 0)), r.get(6, 0)
                    if names[0] < r[5] < names[1] and re.fullmatch(r'[A-Za-z_]\w{2,}', n or '') and opds[0] < opd < opds[1] and 0x10000 < u(opd) < text: R.add((n, u(opd), fa))
                    r.pop(5, 0); r.pop(6, 0)
    a = 0x01066000   # static tables {name, opd, 0, x, x}
    for a in (range(0) if ver == 'v3' else range(0x01060000, 0x01070000, 4)):
        n, opd = u(a), u(a + 4)
        if 0xE00000 < n < 0xF00000 and 0xF00000 < opd < 0x1070000 and u(a + 8) == 0 and re.fullmatch(r'[a-z]\w{2,}', st(n) or '-') and 0x10000 < u(opd) < 0xE00000: R.add((st(n), u(opd), a))
    open(C3 if ver == 'v3' else C, 'w').write('\n'.join('%s %08x %08x' % x for x in sorted(R))); return R
def read(path): return [(a, int(b, 16), int(c, 16)) for a, b, c in (l.split() for l in open(path))]
def table(ver='v1'):
    if not os.path.exists(C): build()
    if ver == 'v1': return read(C)
    if not os.path.exists(C3): build('v3')
    old, new = read(C), read(C3); A, B = {}, {}
    for n, f, r in old: A.setdefault(r, set()).add(n)
    for n, f, r in new: B.setdefault(r, set()).add(n)
    same = {r: max(A, key=lambda x: (len(A[x] & B[r]), -abs(len(A[x]) - len(B[r])))) for r in B}   # name the registering function by its v01.00 twin
    return [(n, f, same[r]) for n, f, r in new]
if __name__ == '__main__':
    T = table(); f = sys.argv[1] if len(sys.argv) > 1 else ''; print(len(T), 'functions'); print('\n'.join('%08x %-34s registered by %08x' % (b, a, c) for a, b, c in T if re.search(f, a, re.I)))
