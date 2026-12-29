"""Second pass over the translated game code: guest registers live in local variables instead of the context in memory.

usage: python ppulocal.py gen genl [--stats]

ppurecomp.py writes every guest register to PPUContext. The compiler then has to store all changed registers before each call and return and read
them back afterwards. This pass looks at the whole program (which registers each function reads, changes, preserves; which ones its callers read
afterwards) and emits only the transfers that are needed. Nothing is assumed about direct calls; for indirect calls the PPC64 calling convention is
used (arguments r3-r12, f1-f13, v2-v13; callee preserves r14-r31, f14-f31, v20-v31, cr2-cr4). The table of contents pointer r2 has a single value in
the whole program and becomes a constant.

Sets of registers are bit masks: r0-31, f0-31, v0-31, then cr fields, ctr, lr, xer, fpscr, vrsave."""
import re, sys, os, glob, collections
R, F, V, CR = 0, 32, 64, 96
CTR, LR, SO, OV, CA, FPSCR, VRSAVE = (1 << (104 + i) for i in range(7))
def rng(b, lo, hi): return sum(1 << (b + i) for i in range(lo, hi + 1))
CRALL = rng(CR, 0, 7)
NV = rng(R, 13, 31) | rng(F, 14, 31) | rng(V, 20, 31) | rng(CR, 2, 4) | 1 << 1 | 1 << 2 | FPSCR | VRSAVE | SO | OV        # preserved by the convention
IND_USE = rng(R, 1, 13) | rng(F, 1, 13) | rng(V, 2, 13) | LR                                                      # what an unknown callee may read
ALL = (1 << 111) - 1; IND_MOD = ALL & ~NV
ABIRET = rng(R, 3, 6) | rng(F, 1, 4) | 1 << (V + 2)                                                                # what an unknown caller may read (next to NV)
IND_RES = rng(R, 1, 4) | 1 << 13 | 1 << (F + 1) | 1 << (V + 2)   # of those: what can be the result of an earlier call that is passed straight on (the other argument registers do not survive a call)
TOC = 0x01027418   # the v01.00 value; main() takes the real one from gen/toc.txt
TOC_BIT = 1 << 2

RE_REG = re.compile(r'c\.(r|f|v|cr)\[(\d+)\]'); BASE = {'r': R, 'f': F, 'v': V}
SPEC = {'c.ctr': CTR, 'c.lr': LR, 'c.xer_so': SO, 'c.xer_ov': OV, 'c.xer_ca': CA, 'c.fpscr': FPSCR, 'c.vrsave': VRSAVE}
RE_SPEC = re.compile(r'c\.(ctr|lr|xer_so|xer_ov|xer_ca|fpscr|vrsave)\b')
RE_HELP = re.compile(r'\b(ppu_\w+)\(')
def bit(m): return 1 << (CR + int(m[2]) // 4) if m[1] == 'cr' else 1 << (BASE[m[1]] + int(m[2]))
def scan(t):
    u = 0
    for m in RE_REG.finditer(t): u |= bit(m)
    for m in RE_SPEC.finditer(t): u |= SPEC[m[0]]
    return u
class Unknown(Exception): pass
NOCTX = {'ppu_rotl64', 'ppu_rotl32', 'ppu_cntlzw', 'ppu_cntlzd', 'ppu_slw', 'ppu_srw', 'ppu_sld', 'ppu_srd', 'ppu_mulhd', 'ppu_mulhdu', 'ppu_divw', 'ppu_divwu', 'ppu_divd', 'ppu_divdu', 'ppu_round_s',
         'ppu_f2u', 'ppu_u2f', 'ppu_fctiwz', 'ppu_fctiw', 'ppu_fctidz', 'ppu_fctid', 'ppu_sat32', 'ppu_sat64', 'ppu_trap_cond', 'ppu_fence', 'ppu_mftb', 'ppu_dcbz', 'ppu_spin_wait'}
VLOAD = {'ppu_lvx', 'ppu_lvlx', 'ppu_lvrx', 'ppu_lvsl', 'ppu_lvsr'}; VPART = {'ppu_lvebx', 'ppu_lvehx', 'ppu_lvewx'}; VSTORE = {'ppu_stvx', 'ppu_stvlx', 'ppu_stvrx', 'ppu_stvebx', 'ppu_stvehx', 'ppu_stvewx'}
V1 = {'ppu_vspltisb', 'ppu_vspltish', 'ppu_vspltisw', 'ppu_mfvscr'}                                                                  # d, constant
V2 = {'ppu_vrefp', 'ppu_vrsqrtefp', 'ppu_vrfiz', 'ppu_vrfin', 'ppu_vspltw', 'ppu_vsplth', 'ppu_vspltb', 'ppu_vcfsx', 'ppu_vcfux', 'ppu_vctsxs', 'ppu_vctuxs'}   # d, b, constant
V3X = {'ppu_vsldoi'}                                                                                                                 # d, a, b, constant
def stmt(t):   # one simple statement -> (uses, defs, partial defs)
    u = d = p = 0; body = t
    m = re.match(r'^c\.(r|f|v|cr)\[(\d+)\] = ', t)
    if m:
        body = t[m.end():]
        if m[1] == 'cr': p |= bit(m)
        else: d |= bit(m)
    else:
        m = re.match(r'^c\.(ctr|lr|fpscr|vrsave) = ', t)
        if m: d |= SPEC['c.' + m[1]]; body = t[m.end():]
        elif t == 'c.ctr--;': return CTR, CTR, 0
        elif re.match(r'^c\.', t) or re.search(r'c\.\w+(\[\d+\])? ?([-+|&^*/]|<<|>>)?= (?!=)', re.sub(r'[=!<>]=', '', t)): raise Unknown(t)
    u |= scan(body)
    for h in RE_HELP.finditer(body):
        n = h[1]
        if n in NOCTX: continue
        a = [x.strip() for x in re.match(r'\((c)((?:, *(?:m|-?\d+|true|false)\b)*)', body[h.end() - 1:])[2].split(',')[1:]] if re.match(r'\(c\b', body[h.end() - 1:]) else None
        if a is None: raise Unknown(t)
        a = [x for x in a if x != 'm']; I = [int(x) for x in a if re.match(r'-?\d+$', x)]
        if n in ('ppu_cmp_s', 'ppu_cmp_u'): d |= 1 << (CR + I[0]); u |= SO
        elif n == 'ppu_fcmp': d |= 1 << (CR + I[0])
        elif n == 'ppu_cr0': d |= 1 << CR; u |= SO
        elif n == 'ppu_cr1': d |= 1 << (CR + 1); u |= FPSCR
        elif n == 'ppu_get_cr': u |= CRALL
        elif n == 'ppu_get_cr24': u |= rng(CR, 2, 4)
        elif n == 'ppu_set_cr':
            fx = int(re.search(r', (0x[0-9A-F]+)\)', body[h.end():])[1], 16); d |= sum(1 << (CR + f) for f in range(8) if fx & (0x80 >> f))
        elif n == 'ppu_get_xer': u |= SO | OV | CA
        elif n == 'ppu_set_xer': d |= SO | OV | CA
        elif n in ('ppu_addc', 'ppu_sraw', 'ppu_srad'): d |= CA
        elif n in ('ppu_lwarx', 'ppu_ldarx'): pass
        elif n in ('ppu_stwcx', 'ppu_stdcx'): d |= 1 << CR; u |= SO
        elif n in VLOAD: d |= 1 << (V + I[0])
        elif n in VPART: p |= 1 << (V + I[0])
        elif n in VSTORE: u |= 1 << (V + I[0])
        elif n in V1: d |= 1 << (V + I[0])
        elif n in V2: d |= 1 << (V + I[0]); u |= 1 << (V + I[1])
        elif n in V3X: d |= 1 << (V + I[0]); u |= 1 << (V + I[1]) | 1 << (V + I[2])
        elif n.startswith('ppu_v'):
            d |= 1 << (V + I[0])
            for x in I[1:]: u |= 1 << (V + x)
            if n.startswith('ppu_vcmp') and a[-1] == 'true': d |= 1 << (CR + 6)
        else: raise Unknown(t)
    return u | p, d, p
_c = {}
def stm(t):
    r = _c.get(t)
    if r is None:
        u = d = p = 0; parts = [t]
        if t.startswith('{ uint32_t ea = '): parts = [x + ';' for x in t[2:-1].strip().rstrip(';').split(';')]; parts[0] = parts[0].replace('uint32_t ea = ', '', 1); parts = [x.strip() for x in parts]
        elif t.startswith('for (int i = 0; i < 4; i++) c.cr['):
            m = re.search(r'c\.cr\[(\d) \* 4 \+ i\] = c\.cr\[(\d) \* 4 \+ i\]', t); r = _c[t] = (1 << (CR + int(m[2])), 1 << (CR + int(m[1])), 0); return r
        else: parts = [x.strip() + ';' for x in t.rstrip(';').split('; ')]
        for x in parts:
            a, b, q = stmt(x); u |= a & ~d; d |= b & ~q; p |= q
        r = _c[t] = (u, d, p)
    return r

# kinds: 0 plain, 1 label, 2 goto, 3 conditional goto, 4 return, 5 conditional return, 6 call, 7 tail call, 8 indirect call, 9 indirect tail call, 10 switch, 11 no return, 12 everything (runtime hook with context)
RE_NOP = re.compile(r'^c\.r\[(\d+)\] = c\.r\[\1\] \| 0x0;$')
RE_FCALL = re.compile(r'^(?:c\.lr = 0x[0-9A-F]+; )?f_([0-9A-F]{8})\(c, m\);( return;)?$')
RE_CG = re.compile(r'^(c\.ctr--; )?if \((.*)\) \{ (goto L_([0-9A-F]{8});|return;|f_([0-9A-F]{8})\(c, m\); return;) \}$')
class Fn:
    __slots__ = ('addr', 'ins', 'raw', 'conv', 'blk', 'use', 'res', 'mod', 'ret', 'saves', 'pres', 'callers', 'unit', 'head', 'nv', 'toc', 'syms')
def parse(lines):
    f = Fn(); f.raw = lines; f.addr = int(re.match(r'PPU_FUNC\((\w+)\)', lines[0])[1], 16); f.conv = True; ins = []; f.toc = True
    for t in lines[1:]:
        t = t.strip()
        if not t or t == ';' or RE_NOP.match(t): continue
        if t == '}': break
        if t == 'c.r[12] = ppu_get_cr(c);': t = 'c.r[12] = ppu_get_cr24(c);'   # always the register save at the start of a function (checked: r12 then goes to the stack)
        m = RE_FCALL.match(t)
        if re.match(r'L_\w+:$', t): ins.append((1, int(t[2:10], 16), t))
        elif re.match(r'goto L_\w+;$', t): ins.append((2, int(t[7:15], 16), t))
        elif t == 'return;': ins.append((4, 0, t))
        elif m:
            if t.startswith('c.lr'): ins.append((0, (0, LR, 0), t.split('; ')[0] + ';')); t = t.split('; ', 1)[1]
            ins.append((7 if m[2] else 6, int(m[1], 16), 'f_%s(c, m);' % m[1]))
        elif 'host_setjmp' in t or 'ppu_longjmp_host' in t:
            a = int(re.search(r'f_(\w{8})\(c', t)[1], 16)
            if 'host_setjmp' in t: f.conv = False
            ins.append((0, (0, LR, 0), re.search(r'c\.lr = \w+;', t)[0])); ins.append((13, a, t))
        elif 'ppu_call_indirect(c, m, ' in t and not t.startswith('switch') and not t.startswith('if'):
            if t.startswith('c.lr'): ins.append((0, (0, LR, 0), t.split('; ')[0] + ';')); t = t.split('; ', 1)[1]
            tail = t.endswith(' return;'); ins.append((9 if tail else 8, scan(t), t[:-8] if tail else t))
        elif t.startswith('switch'): ins.append((10, [int(x, 16) for x in re.findall(r'goto L_(\w{8});', t)], t))
        elif t.startswith('ppu_illegal'): ins.append((11, 0, t))
        elif t.startswith('ppu_syscall'): ins.append((12, 0, t))
        elif t.startswith('if (ppu_trap_cond'): ins.append((0, (scan(t), 0, 0), t.replace('ppu_trap(c, m', 'ppu_trap(C, m')))
        elif t.startswith('{ extern'):
            if 'rt_script_frame' in t: ins.append((14, 0, t))
            elif 'return' in t: ins.append((5, 0, t))
            else:
                g = re.search(r'\} (goto L_(\w{8});)$', t); ins.append((0, (scan(t), 0, 0), t[:g.start(1)] if g else t))
                if g: ins.append((2, int(g[2], 16), g[1]))
        elif RE_CG.match(t):
            m = RE_CG.match(t)
            if m[1]: ins.append((0, (CTR, CTR, 0), 'c.ctr--;'))
            u = scan(m[2])
            if m[4]: ins.append((3, int(m[4], 16), 'if (%s) {' % m[2], u))
            elif m[5]: ins.append((15, int(m[5], 16), 'if (%s) {' % m[2], u))
            else: ins.append((5, u, 'if (%s) {' % m[2]))
        else:
            if re.search(r'ppu_(lswi|stswi)|^for \(int i = \d+; i < 32', t): f.conv = False; ins.append((0, (rng(R, 0, 31), rng(R, 0, 31), rng(R, 0, 31)), t)); continue
            ins.append((0, stm(t), t))
    if ins and ins[-1][0] == 6: ins[-1] = (7,) + ins[-1][1:]        # runs on into the next function
    elif ins and ins[-1][0] not in (2, 4, 7, 9, 10, 11): ins.append((4, 0, 'return;'))
    f.ins = ins; return f

def toc_pass(f):   # r2 is a constant except in the few functions that load another value
    ok = True
    for i in f.ins:
        if i[0] == 0 and i[1][1] & TOC_BIT and not re.match(r'c\.r\[2\] = (ld64\(m, \(uint32_t\)\(c\.r\[1\] \+ 0x28\)\)|\(uint64_t\)ld32\(m, \(uint32_t\)\(c\.r\[\d+\] \+ 0x4\)\));$', i[2]): ok = False
    f.toc = ok and f.conv
    if not f.toc: return
    out = []
    for i in f.ins:
        if i[0] == 0 and i[1][1] & TOC_BIT: continue
        if i[0] == 0 and i[1][0] & TOC_BIT: i = (0, (i[1][0] & ~TOC_BIT, i[1][1], i[1][2]), i[2].replace('c.r[2]', '0x%Xull' % TOC))
        out.append(i)
    f.ins = out

class Blk: __slots__ = ('a', 'b', 'succ', 'uex', 'kill', 'may', 'uexs', 'term', 'pred')
def blocks(f):
    ins = f.ins; n = len(ins); lead = {0}; lab = {}
    for i, x in enumerate(ins):
        if x[0] == 1: lead.add(i); lab[x[1]] = i
        elif x[0] != 0 and i + 1 < n: lead.add(i + 1)
    L = sorted(lead); idx = {s: k for k, s in enumerate(L)}; B = []
    for k, s in enumerate(L):
        b = Blk(); b.a = s; b.b = L[k + 1] if k + 1 < len(L) else n; b.pred = []; B.append(b)
    for k, b in enumerate(B):
        x = ins[b.b - 1] if b.b > b.a else (0,); nx = [k + 1] if k + 1 < len(B) else []; t = x[0]
        b.succ = nx if t in (0, 1, 5, 6, 8, 12, 13, 14, 15) else [idx[lab[x[1]]]] if t == 2 else nx + [idx[lab[x[1]]]] if t == 3 else [idx[lab[q]] for q in dict.fromkeys(x[1])] if t == 10 else []
        for q in b.succ: B[q].pred.append(k)
        b.term = t if t not in (0, 1) else 0
        if t in (0, 1) and not nx: b.term = 4   # falls out of the function
    # unreachable code would only add false uses
    seen = {0}; w = [0]
    while w:
        for q in B[w.pop()].succ:
            if q not in seen: seen.add(q); w.append(q)
    for k, b in enumerate(B):
        if k not in seen: b.a = b.b = -1; b.succ = []; b.term = -1
        b.pred = [q for q in b.pred if q in seen]
    f.blk = B
RE_SAVE = re.compile(r'^st(64|f64)\(m, \(uint32_t\)\(c\.r\[1\] \+ (0x[0-9A-F]+)\), c\.(r|f)\[(\d+)\]\);$'); RE_REST = re.compile(r'^c\.(r|f)\[(\d+)\] = ld(64|f64)\(m, \(uint32_t\)\(c\.r\[1\] \+ (0x[0-9A-F]+)\)\);$')
RE_PUSH = re.compile(r'^\{ uint32_t ea = \(uint32_t\)\(c\.r\[1\] \+ (0x[0-9A-F]+)\); st64\(m, ea, c\.r\[1\]\); c\.r\[1\] = ea; \}$'); RE_POP = re.compile(r'^c\.r\[1\] = c\.r\[1\] \+ (0x[0-9A-F]+);$')
def s64(x): x = int(x, 16); return x - (1 << 64) if x >> 63 else x
NVS = (rng(R, 14, 31) | rng(F, 14, 31))
def summarise(f):   # per block: upward exposed uses (with and without register saves), sure and possible definitions
    f.saves = 0; f.syms = {}
    for b in f.blk:
        if b.term == -1: b.uex = b.uexs = b.kill = b.may = 0; continue
        u = us = k = y = 0
        for i in range(b.a, b.b):
            x = f.ins[i]; t = x[0]
            if t == 0:
                q, d, p = x[1]; sv = 0
                if q & NVS and x[2].startswith('st'):
                    m = RE_SAVE.match(x[2])
                    if m: sv = 1 << ((R if m[3] == 'r' else F) + int(m[4])) & NVS & ~y; f.saves |= sv
                u |= q & ~k; us |= q & ~sv & ~k; k |= d & ~p; y |= d | p
            elif t == 3 or t == 15: u |= x[3] & ~k; us |= x[3] & ~k
            elif t in (5, 8, 9): u |= x[1] & ~k; us |= x[1] & ~k
            elif t == 10: u |= CTR & ~k; us |= CTR & ~k
        b.uex, b.uexs, b.kill, b.may = u, us, k, y
def preserved(f, FN):   # registers r14-31, f14-31 (and r1) that hold their entry value again at every exit
    d = 0
    for b in f.blk: d |= b.may
    for b in f.blk:
        if b.term in (6, 7, 15, 13): g = FN.get(f.ins[b.b - 1][1]); d |= g.mod if g else 0
    want = d & (NVS | 2)
    if not want: return NVS | 2
    st = {0: (0, NVS, frozenset())}; w = [0]; bad = 0
    while w:
        k = w.pop(); off, P, S = st[k]; b = f.blk[k]
        for i in range(b.a, b.b):
            x = f.ins[i]; t = x[0]
            if t == 0:
                q, dd, p = x[1]
                if dd & 2:
                    m = RE_PUSH.match(x[2])
                    if m and off is not None: off += s64(m[1]); continue
                    m = RE_POP.match(x[2])
                    if m and off is not None: off += s64(m[1])
                    else:
                        off = None
                if dd & NVS & ~p:
                    m = RE_REST.match(x[2]); r = dd & NVS
                    if m and off is not None and (off + s64(m[4]), r) in S: P |= r
                    else: P &= ~r
                elif dd & NVS: P &= ~dd
                elif x[2].startswith('st') and off is not None:
                    m = RE_SAVE.match(x[2])
                    if m:
                        s = off + s64(m[2]); r = 1 << ((R if m[3] == 'r' else F) + int(m[4])); S = frozenset(z for z in S if z[0] != s) | ({(s, r)} if r & P else frozenset())
            elif t in (6, 7, 13, 15):
                g = FN.get(x[1]); mm = g.mod if g else 0
                if t in (7, 15): bad |= (NVS & ~P) | (2 if off != 0 else 0) | (mm & (NVS | 2))
                else:
                    P &= ~mm
                    if mm & 2: off = None
            if t in (4, 5, 7, 9, 15) : bad |= (NVS & ~P) | (2 if off != 0 else 0)
        if b.term == 4: bad |= (NVS & ~P) | (2 if off != 0 else 0)
        for q in b.succ:
            o = st.get(q); n = (off, P, S) if o is None else (off if o[0] == off else None, P & o[1], S & o[2] if S != o[2] else S)
            if n != o: st[q] = n; w.append(q)
    return (NVS | 2) & ~bad
def solve(f, FN, dirty=None):   # live registers: semantic (s) and as reads of entry values (u); returns both at every block start
    B = f.blk; n = len(B); S = [0] * n; U = [0] * n; T = [0] * n; out = {}
    if dirty is None:   # may be changed before this point
        D = [0] * n; w = [0]; vis = set()
        while w:
            k = w.pop(); o = D[k] | B[k].may; vis.add(k)
            for q in B[k].succ:
                if o & ~D[q] or q not in vis: D[q] |= o; vis.add(q); w.append(q)
        f.nv = [D[k] | B[k].may for k in range(n)]
    D = f.nv; w = [k for k in range(n) if B[k].term != -1]; inw = set(w); ret = f.ret
    while w:
        k = w.pop(); inw.discard(k); b = B[k]; s = u = v = 0
        for q in b.succ: s |= S[q]; u |= U[q]; v |= T[q]
        t = b.term
        if t: x = f.ins[b.b - 1] if b.b > b.a else None
        if t in (6, 13):
            g = FN.get(x[1]); fl = D[k] & (g.use | g.mod & s); out[k] = s; u = u | g.use | fl; s = s | g.res; v = v | g.res | D[k] & g.mod & out[k]
        elif t == 8: fl = D[k] & (IND_USE | IND_MOD & s); out[k] = s; u |= IND_USE | fl; s |= IND_RES; v |= IND_RES
        elif t in (12, 14): out[k] = s; u |= IND_USE | D[k] & IND_MOD & s; s |= IND_RES; v |= IND_RES
        elif t == 4: s |= ret; u |= D[k] & ret; v |= D[k] & ret
        elif t == 5: s |= ret; u |= D[k] & ret; v |= D[k] & ret
        elif t in (7, 15): g = FN.get(x[1]); s |= ret | g.res; u |= g.use | D[k] & ret; v |= g.res | D[k] & ret; out[k] = ret
        elif t in (9, 10): s |= ret | IND_RES; u |= IND_USE | D[k] & ret; v |= IND_RES | D[k] & ret; out[k] = ret
        s = b.uex | s & ~b.kill; u = b.uexs | u & ~b.kill; v = b.uexs | v & ~b.kill
        if s & ~S[k] or u & ~U[k] or v & ~T[k]:
            S[k] |= s; U[k] |= u; T[k] |= v
            for q in b.pred:
                if q not in inw: inw.add(q); w.append(q)
    return S, U, T, out

def program(files):
    FN = {}; U = {}
    for p in files:
        cur = None; head = []; U[p] = [head]
        for l in open(p, encoding='utf-8'):
            if l.startswith('PPU_FUNC('): cur = [l]
            elif cur is None: head.append(l)
            else:
                cur.append(l)
                if l.startswith('}'): f = parse(cur); FN[f.addr] = f; U[p].append(f); cur = None
    return FN, U
def analyse(FN, log=print):
    ind = ABIRET; odd = analyse.odd = {}   # odd: functions that seem to read more than a result after an indirect call
    for f in FN.values(): toc_pass(f); blocks(f); summarise(f); f.use = f.res = 0; f.mod = 0; f.ret = ABIRET | NV; f.callers = set(); f.pres = NVS | 2
    alld = {}
    for f in FN.values():
        d = 0
        for b in f.blk:
            d |= b.may
            if b.term in (8, 9, 10, 12, 14): d |= IND_MOD
            if b.term in (6, 7, 13, 15): FN[f.ins[b.b - 1][1]].callers.add(f.addr)
        alld[f.addr] = d
    # 1. what may change, what is preserved
    w = list(FN); inw = set(w); n = 0
    while w:
        a = w.pop(); inw.discard(a); f = FN[a]; n += 1; f.pres = preserved(f, FN); m = alld[a]
        for b in f.blk:
            if b.term in (6, 7, 13, 15): m |= FN[f.ins[b.b - 1][1]].mod
        m &= ~f.pres
        if m & ~f.mod:
            f.mod |= m
            for q in f.callers:
                if q not in inw: inw.add(q); w.append(q)
    log('changes: %d steps' % n); n = 0
    # 2. what is read, what is read after return
    w = list(FN); inw = set(w)
    while w:
        a = w.pop(); inw.discard(a); f = FN[a]; n += 1; S, U, T, out = solve(f, FN); sv = f.saves & ~(f.pres & alld[a]); use = U[0] | sv; res = T[0] | sv; nind = 0
        if use & ~f.use or res & ~f.res:
            f.use |= use; f.res |= res
            for q in f.callers:
                if q not in inw: inw.add(q); w.append(q)
        for k, s in out.items():
            b = f.blk[k]
            if b.term in (6, 7, 13, 15):
                g = FN[f.ins[b.b - 1][1]]
                if s & ~g.ret:
                    g.ret |= s
                    if g.addr not in inw: inw.add(g.addr); w.append(g.addr)
            elif b.term == 8: nind |= s & IND_MOD
        if nind & ~ABIRET: odd[a] = nind & ~ABIRET
    log('uses: %d steps' % n); return ind
def names(m):
    r = []
    for i in range(111):
        if m >> i & 1: r.append('%s%d' % ('rfv'[i // 32], i % 32) if i < 96 else 'cr%d' % (i - 96) if i < 104 else ('ctr', 'lr', 'so', 'ov', 'ca', 'fpscr', 'vrsave')[i - 104])
    return ' '.join(r)
_mv = {}
def move(m, a, b):   # copies the registers in m from context b to context a
    k = (m, a)
    if k not in _mv:
        o = []
        for i in range(111):
            if m >> i & 1:
                if i < 96: x = '%s[%d]' % ('rfv'[i // 32], i % 32); o.append('%s.%s = %s.%s;' % (a, x, b, x))
                elif i < 104: o.append('ppu_crcopy(%s, %s, %d);' % (a, b, i - 96))
                else: x = ('ctr', 'lr', 'xer_so', 'xer_ov', 'xer_ca', 'fpscr', 'vrsave')[i - 104]; o.append('%s.%s = %s.%s;' % (a, x, b, x))
        _mv[k] = ' '.join(o)
    return _mv[k]
STAT = collections.Counter()
def emit(f, FN):
    if not f.conv: return ''.join(f.raw)
    B = f.blk; n = len(B); ins = f.ins; ret0 = f.ret
    # registers whose value in the context differs from the local one, before each block
    D = [0] * n; vis = {0}; w = [0]; FL = {}; leak = 0
    def after(k, d):
        b = B[k]; t = b.term; d |= b.may
        if t in (6, 13): g = FN[ins[b.b - 1][1]]; fl = d & (g.use | g.mod & OUT[k]); FL[k] = fl; return d & ~fl & ~g.mod
        if t == 8: fl = d & (IND_USE | IND_MOD & OUT[k]); FL[k] = fl; return d & ~fl & ~IND_MOD
        if t in (12, 14): fl = d & (IND_USE | NV | IND_MOD & OUT[k]); FL[k] = fl; return d & ~fl & ~IND_MOD
        return d
    S, U, T, OUT = solve(f, FN)
    while w:
        k = w.pop(); o = after(k, D[k])
        for q in B[k].succ:
            if o & ~D[q] or q not in vis: D[q] |= o; vis.add(q); w.append(q)
    for k in vis: after(k, D[k])
    for v in FL.values(): leak |= v
    exitm = ret0 & ~(f.pres & ~leak)
    # local values needed
    L = [0] * n; w = list(vis); inw = set(w); LA = [0] * n
    def term_live(k, l):
        b = B[k]; t = b.term; x = ins[b.b - 1] if b.b > b.a else None; d = D[k] | b.may
        if t in (6, 13): return l & ~FN[x[1]].mod | FL[k]
        if t == 8: return l & ~IND_MOD | FL[k]
        if t in (12, 14): return l & ~IND_MOD | FL[k]
        if t in (4, 5): return l | d & exitm
        if t in (7, 15): return l | d & (FN[x[1]].use | exitm)
        if t in (9, 10): return l | d & (IND_USE | exitm)
        return l
    while w:
        k = w.pop(); inw.discard(k); b = B[k]; l = 0
        for q in b.succ: l |= L[q]
        LA[k] = l; l = b.uex | term_live(k, l) & ~b.kill
        if l & ~L[k]:
            L[k] |= l
            for q in b.pred:
                if q not in inw: inw.add(q); w.append(q)
    load = L[0]
    assert not load & ~(f.use | f.saves), 'function %08X reads %s, callers do not know' % (f.addr, names(load & ~(f.use | f.saves)))
    o = ['PPU_FUNC(%08X) { PPU_TRACE(%08X); PPUContext& C = c; { PPUContext c; %s\n' % (f.addr, f.addr, move(load, 'c', 'C'))]; A = o.append
    STAT['functions'] += 1; STAT['loads at entry'] += bin(load).count('1')
    for k in range(n):
        b = B[k]
        if b.a < 0: continue
        d = D[k] | b.may; l = LA[k]
        for i in range(b.a, b.b):
            x = ins[i]; t = x[0]
            if t == 0:
                z = x[2]
                if 'ppu_lwarx(c' in z or 'ppu_ldarx(c' in z: z = z.replace('arx(c,', 'arx(C,')
                elif 'cx(c, m' in z: z = z.replace('cx(c, m', 'cx_l(C, c, m')
                A('  ' + z + '\n')
            elif t == 1: A(x[2] + '\n')
            elif t == 2: A('  ' + x[2] + '\n')
            elif t == 3: A('  %s goto L_%08X; }\n' % (x[2], x[1]))
            elif t == 4: A('  %s return;\n' % move(d & exitm, 'C', 'c')); STAT['stores at return'] += bin(d & exitm).count('1'); STAT['returns'] += 1
            elif t == 5:
                if x[2].startswith('{ extern'): A('  ' + x[2] + '\n')
                else: A('  %s %s return; }\n' % (x[2], move(d & exitm, 'C', 'c')))
            elif t in (6, 8, 12, 13, 14):
                m = FN[x[1]].mod if t in (6, 13) else IND_MOD; z = x[2]; z = z.replace('(c, m', '(C, m')
                if t == 13: z = z.replace('{ uint32_t jb_ = (uint32_t)c.r[3];', '{ uint32_t jb_ = (uint32_t)C.r[3];')
                A('  %s %s %s\n' % (move(FL[k], 'C', 'c'), z, move(m & l, 'c', 'C'))); STAT['calls'] += 1; STAT['stores at call'] += bin(FL[k]).count('1'); STAT['loads after call'] += bin(m & l).count('1')
            elif t == 7: A('  %s f_%08X(C, m); return;\n' % (move(d & (FN[x[1]].use | exitm), 'C', 'c'), x[1]))
            elif t == 15: A('  %s %s f_%08X(C, m); return; }\n' % (x[2], move(d & (FN[x[1]].use | exitm), 'C', 'c'), x[1]))
            elif t == 9: A('  %s %s return;\n' % (move(d & (IND_USE | exitm), 'C', 'c'), x[2].replace('(c, m', '(C, m')))
            elif t == 10: A('  ' + x[2].replace('default: ppu_call_indirect(c, m,', 'default: %s ppu_call_indirect(C, m,' % move(d & (IND_USE | exitm), 'C', 'c')) + '\n')
            elif t == 11: A('  ' + x[2].replace('(c, m', '(C, m') + '\n')
        if b.b == b.a or ins[b.b - 1][0] in (0, 1):
            if not b.succ: A('  %s return;\n' % move(d & exitm, 'C', 'c'))
    A('} }\n'); return ''.join(o)
def main():
    global TOC
    if os.path.exists(sys.argv[1] + '/toc.txt'): TOC = int(open(sys.argv[1] + '/toc.txt').read(), 16)
    src, dst = sys.argv[1:3]; files = sorted(glob.glob(src + '/ppu_[0-9]*.cpp')); FN, U = program(files); ind = analyse(FN); os.makedirs(dst, exist_ok=True); ch = 0
    for p in files:
        head = ''.join(U[p][0]); body = ''.join(emit(f, FN) for f in U[p][1:]); t = head + body; q = os.path.join(dst, os.path.basename(p))
        if not os.path.exists(q) or open(q, encoding='utf-8').read() != t: open(q, 'w', encoding='utf-8', newline='\n').write(t); ch += 1
    t = open(src + '/ppu_table.cpp', encoding='utf-8').read(); q = dst + '/ppu_table.cpp'
    if not os.path.exists(q) or open(q, encoding='utf-8').read() != t: open(q, 'w', encoding='utf-8', newline='\n').write(t); ch += 1
    import struct   # what the differential test needs to know: registers a caller may read after the return, registers read
    open(dst + '/regs.bin', 'wb').write(b''.join(struct.pack('<IIQQQQ', a, FN[a].conv, FN[a].ret & (1 << 64) - 1, FN[a].ret >> 64, FN[a].use & (1 << 64) - 1, FN[a].use >> 64) for a in sorted(FN)))
    c = max(1, STAT['calls']); r = max(1, STAT['returns'])
    print('%d functions, %d files changed; per call %.1f stores and %.1f loads, per return %.1f stores, per function %.1f loads; an indirect caller reads: %s' % (STAT['functions'], ch, STAT['stores at call'] / c, STAT['loads after call'] / c, STAT['stores at return'] / r, STAT['loads at entry'] / max(1, STAT['functions']), names(ind)))
if __name__ == '__main__': main()
