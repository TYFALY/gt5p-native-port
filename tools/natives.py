"""Every engine function the menu scripts can call: name -> address, read from the recompiled registration code.  python tools/natives.py [filter]
Cached in ghidra_export/natives.txt (delete it after a new recompile)."""
import re, glob, struct, sys, os
C = 'ghidra_export/natives.txt'
def elf():   # guest address -> bytes, from the decrypted executable
    b = open(next(f for f in ('EMAIN.elf', 'disc/EMAIN.elf', '../EMAIN.elf', 'EBOOT.elf') + tuple(glob.glob('**/EMAIN.elf', recursive=True)) if os.path.exists(f)), 'rb').read()
    ph, = struct.unpack_from('>Q', b, 0x20); n, = struct.unpack_from('>H', b, 0x38); S = []
    for i in range(n):
        t, fl, off, va, pa, fs, ms, al = struct.unpack_from('>IIQQQQQQ', b, ph + 56 * i)
        if t == 1 and fs: S.append((va, off, fs))
    def rd(a, k):
        for va, off, fs in S:
            if va <= a and a + k <= va + fs: return b[off + a - va:off + a - va + k]
    return rd
def build():
    rd = elf(); u = lambda a: struct.unpack('>I', rd(a, 4))[0] if rd(a, 4) else 0
    st = lambda a: (rd(a, 64) or b'').split(b'\0')[0].decode('latin1') if a else ''
    toc = {}; o = rd(0x00F8D158, 74840 * 8)
    for i in range(0, len(o), 8): f, t = struct.unpack_from('>II', o, i); toc.setdefault(f, t)
    R = set(); val = lambda x: int(x, 16) - (1 << 64) if int(x, 16) >> 63 else int(x, 16)
    for g in glob.glob('recomp/gen/*.cpp'):
        for part in re.split(r'\nPPU_FUNC\(', open(g).read())[1:]:
            fa = int(part[:8], 16); t = toc.get(fa); r = {}
            if not t: continue
            for l in part.split('\n'):
                m = re.match(r'\s*c\.r\[(\d+)\] = \(uint64_t\)ld32\(m, \(uint32_t\)\(c\.r\[(\d+)\] \+ 0x([0-9A-F]+)\)\);', l)
                if m:
                    d, s, v = int(m[1]), int(m[2]), val(m[3]); base = t if s == 2 else r.get(s); r[d] = u((base + v) & 0xFFFFFFFF) if base else 0
                elif re.search(r' f_[0-9A-F]{8}\(c, m\)', l) and 5 in r and 6 in r:
                    n, opd = st(r.get(5, 0)), r.get(6, 0)
                    if 0xE00000 < r[5] < 0xF40000 and re.fullmatch(r'[A-Za-z_]\w{2,}', n or '') and 0xF00000 < opd < 0x1070000 and 0x10000 < u(opd) < 0xE00000: R.add((n, u(opd), fa))
                    r.pop(5, 0); r.pop(6, 0)
    a = 0x01066000   # static tables {name, opd, 0, x, x}
    for a in range(0x01060000, 0x01070000, 4):
        n, opd = u(a), u(a + 4)
        if 0xE00000 < n < 0xF00000 and 0xF00000 < opd < 0x1070000 and u(a + 8) == 0 and re.fullmatch(r'[a-z]\w{2,}', st(n) or '-') and 0x10000 < u(opd) < 0xE00000: R.add((st(n), u(opd), a))
    open(C, 'w').write('\n'.join('%s %08x %08x' % x for x in sorted(R))); return R
def table():
    if not os.path.exists(C): build()
    return [(a, int(b, 16), int(c, 16)) for a, b, c in (l.split() for l in open(C))]
if __name__ == '__main__':
    T = table(); f = sys.argv[1] if len(sys.argv) > 1 else ''; print(len(T), 'functions'); print('\n'.join('%08x %-34s registered by %08x' % (b, a, c) for a, b, c in T if re.search(f, a, re.I)))
