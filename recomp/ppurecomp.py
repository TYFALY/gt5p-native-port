"""PS3 PPU static recompiler: EMAIN.elf -> C++ translation units.

Usage: python -I ppurecomp.py <EMAIN.elf> <functions.csv> <outdir> [--only 0xADDR,...] [--units N]

Model
- Every guest function becomes `void f_XXXXXXXX(PPUContext& c, uint8_t* m)`.
- Function extents: sorted entries (from .opd and Ghidra); a body runs to the next entry.
  Falling off the end tail-calls the next function, so a wrong split stays correct.
- blr = return. bl = direct C++ call. bctrl/blrl = ppu_call_indirect. bctr = jump table
  (recovered statically) or indirect tail call.
- Guest memory is big-endian at m + (uint32_t)ea. Helpers live in runtime/ppu.h.
"""
import struct, sys, os, csv, bisect, collections

# where code lies; layout() reads it from the program's own section headers, so more than one version of the game can be translated
TEXT_VA = 0x10200                                    # .init followed by .text
STUB_INIT = STUB_VA = TEXT_END = TOC = SETJMP = LONGJMP = OPD = OPD_SIZE = 0
def layout(path):
    global STUB_INIT, STUB_VA, TEXT_END, TOC, SETJMP, LONGJMP, OPD, OPD_SIZE
    d = open(path, 'rb').read(); shoff = struct.unpack_from('>Q', d, 40)[0]; size, n = struct.unpack_from('>HH', d, 58)
    S = [struct.unpack_from('>IIQQQQ', d, shoff + i * size) for i in range(n)]
    code = [(x[3], x[5]) for x in S if x[2] & 4]; STUB_INIT, STUB_VA = code[2][0], code[3][0]; TEXT_END = STUB_VA + code[3][1]
    entry = struct.unpack_from('>Q', d, 24)[0]
    OPD, OPD_SIZE, off = next((x[3], x[5], x[4]) for x in S if x[2] & 2 and x[3] <= entry < x[3] + x[5])
    TOC = struct.unpack_from('>I', d, off + entry - OPD + 4)[0]
    # setjmp and longjmp of the C library, handled at their call sites; known per version (tools/vermatch.py)
    SETJMP, LONGJMP = {0xF8D168: (0x9FD348, 0x9FD46C), 0x1292000: (0xC10DD0, 0xC10EF4)}[entry]

class Elf:
    def __init__(self, path):
        self.d = open(path, 'rb').read()
        d = self.d
        phoff = struct.unpack_from('>Q', d, 32)[0]; phnum = struct.unpack_from('>H', d, 56)[0]
        self.segs = []
        for i in range(phnum):
            o = phoff + i * 56
            t = struct.unpack_from('>I', d, o)[0]
            off, va, pa, fs, ms = struct.unpack_from('>QQQQQ', d, o + 8)
            if t == 1 and fs: self.segs.append((va, off, fs))
    def off(self, va):
        for sva, off, fs in self.segs:
            if sva <= va < sva + fs: return off + va - sva
        return None
    def u32(self, va):
        o = self.off(va)
        return None if o is None else struct.unpack_from('>I', self.d, o)[0]

def sx16(x): return x - 0x10000 if x & 0x8000 else x
def sx(x, bits): return x - (1 << bits) if x & (1 << (bits - 1)) else x
def h(x): return '0x%X' % (x & 0xffffffffffffffff)

# ---------------------------------------------------------------- jump tables
def branch_source(elf, tlo, thi, lo, hi):
    """Address of a relative b/bc (without link) in [lo, hi) whose target lies in [tlo, thi]; with several,
    the one closest below the target range wins."""
    best = None
    for a in range(lo, hi, 4):
        w = elf.u32(a)
        if w is None: break
        op = w >> 26
        if op == 18 and not w & 3: t = (a + sx(w & 0x3fffffc, 26)) & 0xffffffff
        elif op == 16 and not w & 3: t = (a + sx16(w & 0xfffc)) & 0xffffffff
        else: continue
        if tlo <= t <= thi and (best is None or (a < tlo and (best > tlo or a > best))): best = a
    return best

def reg_value(elf, reg, before, lo, depth=0):
    v = reg_value_scan(elf, reg, before, lo, depth)
    if v is None and 14 <= reg <= 31:
        # callee-saved pointer loaded from the TOC once in the prologue; the backward scan can lose it across many exits
        for a in range(lo, min(before, lo + 256), 4):
            w = elf.u32(a)
            if (w >> 26) == 32 and (w >> 21) & 31 == reg and (w >> 16) & 31 == 2:
                return elf.u32((TOC + sx16(w & 0xffff)) & 0xffffffff)
    return v

def reg_value_scan(elf, reg, before, lo, depth):
    """Constant value of GPR `reg` just before address `before`, by scanning back to its last write
    (handles li/lis/addi/addis/ori and lwz chains rooted at r2 = TOC). None if unknown."""
    if reg == 2: return TOC
    if depth > 6: return None
    for a in range(before - 4, lo - 4, -4):
        w = elf.u32(a); op = w >> 26; rt = (w >> 21) & 31; ra = (w >> 16) & 31; imm = w & 0xffff
        if (op == 18 and not w & 3) or w in (0x4E800020, 0x4E800420):
            # no fall-through into a + 4: follow the nearest branch that targets it instead
            src = branch_source(elf, a + 4, before, lo, before + 0x4000)
            v = None if src is None else reg_value(elf, reg, src, lo, depth + 1)
            if v is not None: return v
        if op in (14, 15, 32, 24) and rt == reg if op != 24 else ra == reg:
            if op == 24:                                                # ori ra, rs, imm
                v = reg_value(elf, rt, a, lo, depth + 1)
                return None if v is None else (v | imm) & 0xffffffff
            if op in (14, 15):                                          # addi / addis
                inc = sx16(imm) << (16 if op == 15 else 0)
                if ra == 0: return inc & 0xffffffff
                v = reg_value(elf, ra, a, lo, depth + 1)
                return None if v is None else (v + inc) & 0xffffffff
            v = reg_value(elf, ra, a, lo, depth + 1)                    # lwz rt, d(ra)
            return None if v is None else elf.u32((v + sx16(imm)) & 0xffffffff)
        if op == 31 and (rt == reg) and ((w >> 1) & 0x3ff) not in (0, 32, 151, 215, 183, 247, 150, 662, 918, 407, 439, 149, 181, 54, 86, 278, 246, 1014, 214):
            return None                                                 # other X-form write to reg (stores excluded)
        if op in (7, 12, 13, 21, 23, 28, 29, 33, 34, 35, 40, 41, 42, 43, 58) and rt == reg:
            return None
        if op in (24, 25, 26, 27, 28, 29) and ra == reg:
            return None
    return None

def find_jump_table(elf, site, fstart, fend):
    """Recognise: cmplwi crX,rI,N ; bgt ; <table base into rB> ; lwzx rA,rI,rB ; extsw ; add ; mtctr ; bctr.
    The bound check may sit anywhere earlier in the function (reached by a branch), so candidates are tried
    nearest first; without a usable bound the table is read until an entry stops pointing into the function
    or the table runs into its first target."""
    base = None; bounds = []; idx_src = None; aliases = set()
    for a in range(site - 4, max(fstart, site - 64) - 4, -4):
        w = elf.u32(a)
        if (w >> 26) == 31 and ((w >> 1) & 0x3ff) in (23, 341):   # lwzx (+ extsw) or lwax rD, rX, rY
            rx, ry = (w >> 16) & 31, (w >> 11) & 31
            for r, other in ((ry, rx), (rx, ry)):
                v = reg_value(elf, r, a, fstart)
                if v is not None and elf.u32(v) is not None: base = v; idx = other; break
            if base is not None:
                # the scaled index comes from rldic/rlwinm rIdx, rSrc, 2: the bound compares rSrc
                for b in range(a - 4, max(fstart, a - 32) - 4, -4):
                    x = elf.u32(b)
                    if (x >> 26) in (21, 30) and (x >> 16) & 31 == idx: idx_src = (x >> 21) & 31; break
                aliases = {idx_src} if idx_src is not None else set()
                if idx_src is not None:       # masked copies of the index (rlwinm rA, rIdx, 0, ..) are bound-checked instead
                    for b in range(a - 4, max(fstart, a - 128) - 4, -4):
                        x = elf.u32(b)
                        if (x >> 26) == 21 and (x >> 21) & 31 == idx_src and (x >> 11) & 31 == 0: aliases.add((x >> 16) & 31)
            break
    if base is None: return None
    any_bounds = []
    for a in range(site - 4, fstart - 4, -4):
        w = elf.u32(a)
        if (w >> 26) == 10 and not (w >> 21) & 1:                                   # cmplwi
            any_bounds.append((w & 0xffff) + 1)
            if idx_src is None or (w >> 16) & 31 in aliases: bounds.append((w & 0xffff) + 1)
    if not bounds: bounds = any_bounds
    def read(n):
        targets = []
        for i in range(n):
            e = elf.u32(base + 4 * i)
            if e is None: return None
            t = (base + sx(e, 32)) & 0xffffffff
            if not (fstart <= t < fend) or t & 3: return None
            targets.append(t)
        return targets
    def scan():
        # entries are read until one stops pointing into the function or the table runs into its first forward target
        out = []
        while len(out) < 4096:
            fwd = [t for t in out if t > base]
            if fwd and base + 4 * len(out) >= min(fwd): break
            e = elf.u32(base + 4 * len(out))
            if e is None: break
            t = (base + sx(e, 32)) & 0xffffffff
            if not (fstart <= t < fend) or t & 3: break
            out.append(t)
        return out
    for n in bounds:
        if n <= 4096:
            t = read(n)
            if t:
                longer = scan()      # the nearest cmplwi can belong to something else and cut the table short
                return base, (longer if len(longer) > len(t) else t)
    targets = []
    while len(targets) < 4096:
        if targets and base + 4 * len(targets) >= min(targets): break
        e = elf.u32(base + 4 * len(targets))
        if e is None: break
        t = (base + sx(e, 32)) & 0xffffffff
        if not (fstart <= t < fend) or t & 3: break
        targets.append(t)
    return (base, targets) if targets else None

# ---------------------------------------------------------------- emitter
XO_ARITH = {8: 'subfc', 9: 'mulhdu', 10: 'addc', 11: 'mulhwu', 40: 'subf', 73: 'mulhd', 75: 'mulhw',
            104: 'neg', 136: 'subfe', 138: 'adde', 200: 'subfze', 202: 'addze', 232: 'subfme',
            233: 'mulld', 234: 'addme', 235: 'mullw', 266: 'add', 457: 'divdu', 459: 'divwu',
            489: 'divd', 491: 'divw'}

class Func:
    def __init__(self, rc, start, end):
        self.rc, self.start, self.end = rc, start, end
        self.labels = set(); self.calls = set(); self.jt = {}
        self.unresolved = 0; self.illegal = 0

class Recomp:
    def __init__(self, elf, entries):
        self.elf = elf
        self.entries = sorted(entries)
        self.entry_set = set(self.entries)
        self.stats = collections.Counter()

    def fend(self, start):
        i = bisect.bisect_right(self.entries, start)
        return self.entries[i] if i < len(self.entries) else TEXT_END

    # -- pass 1: labels, jump tables
    def analyse(self, f):
        for a in range(f.start, f.end, 4):
            w = self.elf.u32(a); op = w >> 26
            if op == 18:
                t = (w & 0x3fffffc); t = sx(t, 26) + (0 if w & 2 else a); t &= 0xffffffff
                if f.start <= t < f.end and not (w & 1): f.labels.add(t)
            elif op == 16:
                t = sx(w & 0xfffc, 16) + (0 if w & 2 else a); t &= 0xffffffff
                if f.start <= t < f.end and not (w & 1): f.labels.add(t)
            elif op == 19 and ((w >> 1) & 0x3ff) == 528 and not (w & 1):
                jt = find_jump_table(self.elf, a, f.start, f.end)
                if jt:
                    f.jt[a] = jt[1]; f.labels.update(jt[1]); self.stats['jumptables'] += 1
                else:
                    self.stats['bctr_unresolved'] += 1

    # -- branch helpers
    def bo_cond(self, bo, bi):
        parts = []; pre = ''
        if not bo & 4:
            pre = 'c.ctr--; '
            parts.append('(c.ctr == 0)' if bo & 2 else '(c.ctr != 0)')
        if not bo & 16:
            parts.append('(c.cr[%d] %s 0)' % (bi, '!=' if bo & 8 else '=='))
        return pre, (' && '.join(parts) if parts else 'true')

    def jump(self, f, a, t):
        """Code for an unconditional transfer from a to t (no link)."""
        if f.start <= t < f.end: return 'goto L_%08X;' % t
        if t in self.entry_set:
            f.calls.add(t); return 'f_%08X(c, m); return;' % t
        f.unresolved += 1; self.stats['jump_unresolved'] += 1
        return 'ppu_call_indirect(c, m, 0x%08X); return;' % t

    def call(self, f, a, t):
        nxt = a + 4
        if t == nxt: return 'c.lr = 0x%08X;' % nxt
        if t == SETJMP:
            # guest setjmp saves the guest registers; the host frame of this function is captured too, so a
            # later guest longjmp can unwind the host stack back here (see ppu_longjmp_host in runtime.cpp)
            f.calls.add(t)
            return ('{ uint32_t jb_ = (uint32_t)c.r[3]; c.lr = 0x%08X; f_%08X(c, m); '
                    'host_setjmp(ppu_host_jmpbuf(jb_, true)); }' % (nxt, t))
        if t == LONGJMP:
            f.calls.add(t)
            return '{ uint32_t jb_ = (uint32_t)c.r[3]; c.lr = 0x%08X; f_%08X(c, m); ppu_longjmp_host(jb_); }' % (nxt, t)
        if t in self.entry_set:
            f.calls.add(t); return 'c.lr = 0x%08X; f_%08X(c, m);' % (nxt, t)
        f.unresolved += 1; self.stats['call_unresolved'] += 1
        return 'c.lr = 0x%08X; ppu_call_indirect(c, m, 0x%08X);' % (nxt, t)

    # -- one instruction
    def insn(self, f, a, w):
        op = w >> 26
        rt = (w >> 21) & 31; ra = (w >> 16) & 31; rb = (w >> 11) & 31; rc = w & 1
        simm = sx16(w & 0xffff); uimm = w & 0xffff
        R = lambda n: 'c.r[%d]' % n
        RA0 = lambda n: '0' if n == 0 else 'c.r[%d]' % n
        F = lambda n: 'c.f[%d]' % n
        cr0 = (' ppu_cr0(c, (int64_t)c.r[%d]);' % ra) if rc else ''
        cr0t = (' ppu_cr0(c, (int64_t)c.r[%d]);' % rt) if rc else ''
        ea_d = '(uint32_t)(%s + %s)' % (RA0(ra), h(simm))
        ea_du = '(uint32_t)(c.r[%d] + %s)' % (ra, h(simm))
        ea_x = '(uint32_t)(%s + c.r[%d])' % (RA0(ra), rb)
        ea_xu = '(uint32_t)(c.r[%d] + c.r[%d])' % (ra, rb)

        # ---- D-form loads/stores
        LD = {32: ('ld32', 'u'), 34: ('ld8', 'u'), 40: ('ld16', 'u'), 42: ('ld16', 's16')}
        ST = {36: 'st32', 38: 'st8', 44: 'st16'}
        def ldval(fn, kind, ea):
            v = '%s(m, %s)' % (fn, ea)
            return '(uint64_t)(int64_t)(int16_t)%s' % v if kind == 's16' else '(uint64_t)%s' % v
        if op in LD:
            fn, k = LD[op]; return '%s = %s;' % (R(rt), ldval(fn, k, ea_d))
        if op in (33, 35, 41, 43):
            fn, k = LD[op - 1]
            return '{ uint32_t ea = %s; %s = %s; c.r[%d] = ea; }' % (ea_du, R(rt), ldval(fn, k, 'ea'), ra)
        if op in ST: return '%s(m, %s, (uint32_t)%s);' % (ST[op], ea_d, R(rt))
        if op in (37, 39, 45):
            return '{ uint32_t ea = %s; %s(m, ea, (uint32_t)%s); c.r[%d] = ea; }' % (ea_du, ST[op - 1], R(rt), ra)
        if op == 46: return 'for (int i = %d; i < 32; i++) c.r[i] = ld32(m, %s + 4 * (i - %d));' % (rt, ea_d, rt)
        if op == 47: return 'for (int i = %d; i < 32; i++) st32(m, %s + 4 * (i - %d), (uint32_t)c.r[i]);' % (rt, ea_d, rt)
        if op == 48: return '%s = ldf32(m, %s);' % (F(rt), ea_d)
        if op == 49: return '{ uint32_t ea = %s; %s = ldf32(m, ea); c.r[%d] = ea; }' % (ea_du, F(rt), ra)
        if op == 50: return '%s = ldf64(m, %s);' % (F(rt), ea_d)
        if op == 51: return '{ uint32_t ea = %s; %s = ldf64(m, ea); c.r[%d] = ea; }' % (ea_du, F(rt), ra)
        if op == 52: return 'stf32(m, %s, %s);' % (ea_d, F(rt))
        if op == 53: return '{ uint32_t ea = %s; stf32(m, ea, %s); c.r[%d] = ea; }' % (ea_du, F(rt), ra)
        if op == 54: return 'stf64(m, %s, %s);' % (ea_d, F(rt))
        if op == 55: return '{ uint32_t ea = %s; stf64(m, ea, %s); c.r[%d] = ea; }' % (ea_du, F(rt), ra)
        if op in (58, 62):
            ds = sx16(w & 0xfffc); sub = w & 3
            ea = '(uint32_t)(%s + %s)' % (RA0(ra), h(ds)); eau = '(uint32_t)(c.r[%d] + %s)' % (ra, h(ds))
            if op == 58:
                if sub == 0: return '%s = ld64(m, %s);' % (R(rt), ea)
                if sub == 1: return '{ uint32_t ea = %s; %s = ld64(m, ea); c.r[%d] = ea; }' % (eau, R(rt), ra)
                if sub == 2: return '%s = (uint64_t)(int64_t)(int32_t)ld32(m, %s);' % (R(rt), ea)
            else:
                if sub == 0: return 'st64(m, %s, %s);' % (ea, R(rt))
                if sub == 1: return '{ uint32_t ea = %s; st64(m, ea, %s); c.r[%d] = ea; }' % (eau, R(rt), ra)
            return None

        # ---- immediate arithmetic / logical
        if op == 14: return '%s = %s + %s;' % (R(rt), RA0(ra), h(simm))
        if op == 15: return '%s = %s + %s;' % (R(rt), RA0(ra), h(simm << 16))
        if op == 12 or op == 13:
            s = '%s = ppu_addc(c, c.r[%d], %s, 0);' % (R(rt), ra, h(simm))
            return s + ((' ppu_cr0(c, (int64_t)c.r[%d]);' % rt) if op == 13 else '')
        if op == 8: return '%s = ppu_addc(c, ~c.r[%d], %s, 1);' % (R(rt), ra, h(simm))
        if op == 7: return '%s = (uint64_t)((int64_t)c.r[%d] * %d);' % (R(rt), ra, simm)
        if op == 24: return '%s = %s | 0x%X;' % (R(ra), R(rt), uimm)
        if op == 25: return '%s = %s | 0x%X;' % (R(ra), R(rt), uimm << 16)
        if op == 26: return '%s = %s ^ 0x%X;' % (R(ra), R(rt), uimm)
        if op == 27: return '%s = %s ^ 0x%X;' % (R(ra), R(rt), uimm << 16)
        if op == 28: return '%s = %s & 0x%X; ppu_cr0(c, (int64_t)c.r[%d]);' % (R(ra), R(rt), uimm, ra)
        if op == 29: return '%s = %s & 0x%X; ppu_cr0(c, (int64_t)c.r[%d]);' % (R(ra), R(rt), uimm << 16, ra)
        if op in (10, 11):
            bf = rt >> 2; l = rt & 1
            if op == 11:
                a_ = '(int64_t)c.r[%d]' % ra if l else '(int64_t)(int32_t)c.r[%d]' % ra
                return 'ppu_cmp_s(c, %d, %s, %d);' % (bf, a_, simm)
            a_ = 'c.r[%d]' % ra if l else '(uint64_t)(uint32_t)c.r[%d]' % ra
            return 'ppu_cmp_u(c, %d, %s, 0x%X);' % (bf, a_, uimm)
        if op in (2, 3):  # tdi / twi
            v = 'c.r[%d]' % ra if op == 2 else '(uint64_t)(int64_t)(int32_t)c.r[%d]' % ra
            return 'if (ppu_trap_cond(%d, %s, (uint64_t)%s)) ppu_trap(c, m, 0x%08X);' % (rt, v, h(simm), a)

        # ---- rotates
        if op in (20, 21, 23):
            sh = rb; mb = (w >> 6) & 31; me = (w >> 1) & 31
            mask = ppc_mask64(mb + 32, me + 32)
            rot = ('ppu_rotl32(c.r[%d], %d)' % (rt, sh)) if op != 23 else ('ppu_rotl32(c.r[%d], (int)(c.r[%d] & 31))' % (rt, rb))
            if op == 20:
                return '%s = (%s & %s) | (%s & %s);%s' % (R(ra), rot, h(mask), R(ra), h(~mask), cr0)
            return '%s = %s & %s;%s' % (R(ra), rot, h(mask), cr0)
        if op == 30:
            sub = (w >> 1) & 0xf
            raw = (w >> 5) & 0x3f; mbe = ((raw & 1) << 5) | (raw >> 1)
            sh = ((w >> 11) & 31) | (((w >> 1) & 1) << 5)
            k = (w >> 2) & 7
            if k < 4:
                rot = 'ppu_rotl64(c.r[%d], %d)' % (rt, sh)
                if k == 0: mask = ppc_mask64(mbe, 63)
                elif k == 1: mask = ppc_mask64(0, mbe)
                elif k == 2: mask = ppc_mask64(mbe, 63 - sh)
                else:
                    mask = ppc_mask64(mbe, 63 - sh)
                    return '%s = (%s & %s) | (%s & %s);%s' % (R(ra), rot, h(mask), R(ra), h(~mask), cr0)
                return '%s = %s & %s;%s' % (R(ra), rot, h(mask), cr0)
            k4 = (w >> 1) & 0xf
            rot = 'ppu_rotl64(c.r[%d], (int)(c.r[%d] & 63))' % (rt, rb)
            if k4 == 8: return '%s = %s & %s;%s' % (R(ra), rot, h(ppc_mask64(mbe, 63)), cr0)
            if k4 == 9: return '%s = %s & %s;%s' % (R(ra), rot, h(ppc_mask64(0, mbe)), cr0)
            return None

        # ---- branches
        if op == 18:
            t = (sx(w & 0x3fffffc, 26) + (0 if w & 2 else a)) & 0xffffffff
            return self.call(f, a, t) if w & 1 else self.jump(f, a, t)
        if op == 16:
            bo, bi = rt, ra
            t = (sx(w & 0xfffc, 16) + (0 if w & 2 else a)) & 0xffffffff
            pre, cond = self.bo_cond(bo, bi)
            body = self.call(f, a, t) if w & 1 else self.jump(f, a, t)
            return '%sif (%s) { %s }' % (pre, cond, body)
        if op == 17: return 'ppu_syscall(c, m);'
        if op == 19:
            xo = (w >> 1) & 0x3ff
            if xo == 16:  # bclr
                pre, cond = self.bo_cond(rt, ra)
                body = 'return;' if not rc else '{ uint64_t t = c.lr; c.lr = 0x%08X; ppu_call_indirect(c, m, (uint32_t)t); }' % (a + 4)
                return '%sif (%s) { %s }' % (pre, cond, body) if cond != 'true' else pre + body
            if xo == 528:  # bcctr
                pre, cond = self.bo_cond(rt | 4, ra)
                if rc:
                    body = 'c.lr = 0x%08X; ppu_call_indirect(c, m, (uint32_t)c.ctr);' % (a + 4)
                elif a in f.jt:
                    cases = ' '.join('case 0x%08X: goto L_%08X;' % (t, t) for t in sorted(set(f.jt[a])))
                    body = 'switch ((uint32_t)c.ctr) { %s default: ppu_call_indirect(c, m, (uint32_t)c.ctr); return; }' % cases
                else:
                    body = 'ppu_call_indirect(c, m, (uint32_t)c.ctr); return;'
                return 'if (%s) { %s }' % (cond, body) if cond != 'true' else body
            if xo == 0: return 'for (int i = 0; i < 4; i++) c.cr[%d * 4 + i] = c.cr[%d * 4 + i];' % (rt >> 2, ra >> 2)
            CROPS = {257: '%s & %s', 449: '%s | %s', 193: '%s ^ %s', 225: '!(%s & %s)', 33: '!(%s | %s)',
                     289: '!(%s ^ %s)', 129: '%s & !%s', 417: '%s | !%s'}
            if xo in CROPS:
                return 'c.cr[%d] = (uint8_t)(%s);' % (rt, CROPS[xo] % ('c.cr[%d]' % ra, 'c.cr[%d]' % rb))
            if xo == 150: return ';'  # isync
            return None

        # ---- X / XO forms
        if op == 31:
            if ((w >> 2) & 0x1ff) == 413:  # sradi
                sh = rb | (((w >> 1) & 1) << 5)
                return '%s = ppu_srad(c, c.r[%d], %d);%s' % (R(ra), rt, sh, cr0)
            xo9 = (w >> 1) & 0x1ff
            if xo9 in XO_ARITH:
                return self.xo(XO_ARITH[xo9], rt, ra, rb, rc, (w >> 10) & 1)
            xo = (w >> 1) & 0x3ff
            return self.x31(f, a, w, xo, rt, ra, rb, rc, cr0, ea_x, ea_xu)

        # ---- floating point
        if op in (59, 63): return self.fp(op, w, rt, ra, rb, rc)
        if op == 4: return self.vmx(w, rt, ra, rb)
        return None

    def xo(self, name, rt, ra, rb, rc, oe):
        A, B, D = 'c.r[%d]' % ra, 'c.r[%d]' % rb, 'c.r[%d]' % rt
        E = {
            'add': '%s = %s + %s;' % (D, A, B),
            'addc': '%s = ppu_addc(c, %s, %s, 0);' % (D, A, B),
            'adde': '%s = ppu_addc(c, %s, %s, c.xer_ca);' % (D, A, B),
            'addze': '%s = ppu_addc(c, %s, 0, c.xer_ca);' % (D, A),
            'addme': '%s = ppu_addc(c, %s, ~0ull, c.xer_ca);' % (D, A),
            'subf': '%s = %s - %s;' % (D, B, A),
            'subfc': '%s = ppu_addc(c, ~%s, %s, 1);' % (D, A, B),
            'subfe': '%s = ppu_addc(c, ~%s, %s, c.xer_ca);' % (D, A, B),
            'subfze': '%s = ppu_addc(c, ~%s, 0, c.xer_ca);' % (D, A),
            'subfme': '%s = ppu_addc(c, ~%s, ~0ull, c.xer_ca);' % (D, A),
            'neg': '%s = 0 - %s;' % (D, A),
            'mullw': '%s = (uint64_t)((int64_t)(int32_t)%s * (int64_t)(int32_t)%s);' % (D, A, B),
            'mulld': '%s = %s * %s;' % (D, A, B),
            'mulhw': '%s = (uint64_t)(int64_t)(int32_t)(((int64_t)(int32_t)%s * (int64_t)(int32_t)%s) >> 32);' % (D, A, B),
            'mulhwu': '%s = (uint64_t)(uint32_t)(((uint64_t)(uint32_t)%s * (uint64_t)(uint32_t)%s) >> 32);' % (D, A, B),
            'mulhd': '%s = ppu_mulhd(%s, %s);' % (D, A, B),
            'mulhdu': '%s = ppu_mulhdu(%s, %s);' % (D, A, B),
            'divw': '%s = ppu_divw(%s, %s);' % (D, A, B),
            'divwu': '%s = ppu_divwu(%s, %s);' % (D, A, B),
            'divd': '%s = ppu_divd(%s, %s);' % (D, A, B),
            'divdu': '%s = ppu_divdu(%s, %s);' % (D, A, B),
        }[name]
        if oe: self.stats['oe_ignored'] += 1
        return E + ((' ppu_cr0(c, (int64_t)c.r[%d]);' % rt) if rc else '')

    def x31(self, f, a, w, xo, rt, ra, rb, rc, cr0, ea_x, ea_xu):
        S, A, B = 'c.r[%d]' % rt, 'c.r[%d]' % ra, 'c.r[%d]' % rb
        LOGIC = {28: '%s & %s', 60: '%s & ~%s', 444: '%s | %s', 412: '%s | ~%s', 316: '%s ^ %s',
                 124: '~(%s | %s)', 476: '~(%s & %s)', 284: '~(%s ^ %s)'}
        if xo in LOGIC: return '%s = %s;%s' % (A, LOGIC[xo] % (S, B), cr0)
        if xo == 954: return '%s = (uint64_t)(int64_t)(int8_t)%s;%s' % (A, S, cr0)
        if xo == 922: return '%s = (uint64_t)(int64_t)(int16_t)%s;%s' % (A, S, cr0)
        if xo == 986: return '%s = (uint64_t)(int64_t)(int32_t)%s;%s' % (A, S, cr0)
        if xo == 26: return '%s = ppu_cntlzw(%s);%s' % (A, S, cr0)
        if xo == 58: return '%s = ppu_cntlzd(%s);%s' % (A, S, cr0)
        if xo == 24: return '%s = ppu_slw(%s, %s);%s' % (A, S, B, cr0)
        if xo == 536: return '%s = ppu_srw(%s, %s);%s' % (A, S, B, cr0)
        if xo == 27: return '%s = ppu_sld(%s, %s);%s' % (A, S, B, cr0)
        if xo == 539: return '%s = ppu_srd(%s, %s);%s' % (A, S, B, cr0)
        if xo == 792: return '%s = ppu_sraw(c, %s, (int)(%s & 63));%s' % (A, S, B, cr0)
        if xo == 824: return '%s = ppu_sraw(c, %s, %d);%s' % (A, S, rb, cr0)
        if xo == 794: return '%s = ppu_srad(c, %s, (int)(%s & 127));%s' % (A, S, B, cr0)
        if xo in (0, 32):
            bf = rt >> 2; l = rt & 1
            if xo == 0:
                cv = lambda r: ('(int64_t)c.r[%d]' if l else '(int64_t)(int32_t)c.r[%d]') % r
                return 'ppu_cmp_s(c, %d, %s, %s);' % (bf, cv(ra), cv(rb))
            cv = lambda r: ('c.r[%d]' if l else '(uint64_t)(uint32_t)c.r[%d]') % r
            return 'ppu_cmp_u(c, %d, %s, %s);' % (bf, cv(ra), cv(rb))
        # loads / stores, indexed
        XL = {23: ('ld32', ''), 87: ('ld8', ''), 279: ('ld16', ''), 343: ('ld16', 's16'), 341: ('ld32', 's32'), 21: ('ld64', '')}
        XLU = {55: 23, 119: 87, 311: 279, 375: 343, 373: 341, 53: 21}
        def conv(fn, k, ea):
            v = '%s(m, %s)' % (fn, ea)
            if k == 's16': return '(uint64_t)(int64_t)(int16_t)' + v
            if k == 's32': return '(uint64_t)(int64_t)(int32_t)' + v
            return '(uint64_t)' + v
        if xo in XL: return '%s = %s;' % (S, conv(*XL[xo], ea_x))
        if xo in XLU: return '{ uint32_t ea = %s; %s = %s; %s = ea; }' % (ea_xu, S, conv(*XL[XLU[xo]], 'ea'), A)
        XS = {151: 'st32', 215: 'st8', 407: 'st16', 149: 'st64'}
        XSU = {183: 151, 247: 215, 439: 407, 181: 149}
        if xo in XS: return '%s(m, %s, %s);' % (XS[xo], ea_x, S)
        if xo in XSU: return '{ uint32_t ea = %s; %s(m, ea, %s); %s = ea; }' % (ea_xu, XS[XSU[xo]], S, A)
        if xo == 534: return '%s = (uint64_t)ld32le(m, %s);' % (S, ea_x)
        if xo == 790: return '%s = (uint64_t)ld16le(m, %s);' % (S, ea_x)
        if xo == 662: return 'st32le(m, %s, (uint32_t)%s);' % (ea_x, S)
        if xo == 918: return 'st16le(m, %s, (uint16_t)%s);' % (ea_x, S)
        if xo == 535: return 'c.f[%d] = ldf32(m, %s);' % (rt, ea_x)
        if xo == 567: return '{ uint32_t ea = %s; c.f[%d] = ldf32(m, ea); %s = ea; }' % (ea_xu, rt, A)
        if xo == 599: return 'c.f[%d] = ldf64(m, %s);' % (rt, ea_x)
        if xo == 631: return '{ uint32_t ea = %s; c.f[%d] = ldf64(m, ea); %s = ea; }' % (ea_xu, rt, A)
        if xo == 663: return 'stf32(m, %s, c.f[%d]);' % (ea_x, rt)
        if xo == 695: return '{ uint32_t ea = %s; stf32(m, ea, c.f[%d]); %s = ea; }' % (ea_xu, rt, A)
        if xo == 727: return 'stf64(m, %s, c.f[%d]);' % (ea_x, rt)
        if xo == 759: return '{ uint32_t ea = %s; stf64(m, ea, c.f[%d]); %s = ea; }' % (ea_xu, rt, A)
        if xo == 983: return 'st32(m, %s, (uint32_t)ppu_f2u(c.f[%d]));' % (ea_x, rt)
        if xo == 20: return '%s = ppu_lwarx(c, m, %s);' % (S, ea_x)
        if xo == 84: return '%s = ppu_ldarx(c, m, %s);' % (S, ea_x)
        if xo == 150: return 'ppu_stwcx(c, m, %s, (uint32_t)%s);' % (ea_x, S)
        if xo == 214: return 'ppu_stdcx(c, m, %s, %s);' % (ea_x, S)
        if xo == 597: return 'ppu_lswi(c, m, %d, (uint32_t)%s, %d);' % (rt, '0' if ra == 0 else A, rb or 32)
        if xo == 725: return 'ppu_stswi(c, m, %d, (uint32_t)%s, %d);' % (rt, '0' if ra == 0 else A, rb or 32)
        if xo in (533, 661): return 'ppu_trap(c, m, 0x%08X); /* lswx/stswx */' % a
        # vector loads/stores
        VX = {103: 'lvx', 359: 'lvx', 231: 'stvx', 487: 'stvx', 519: 'lvlx', 551: 'lvrx', 647: 'stvlx', 679: 'stvrx',
              6: 'lvsl', 38: 'lvsr', 7: 'lvebx', 39: 'lvehx', 71: 'lvewx', 135: 'stvebx', 167: 'stvehx', 199: 'stvewx'}
        if xo in VX: return 'ppu_%s(c, m, %d, %s);' % (VX[xo], rt, ea_x)
        # SPR / CR
        if xo in (339, 467, 371):
            spr = ((w >> 16) & 31) | (((w >> 11) & 31) << 5)
            if xo == 371: return '%s = ppu_mftb();' % S
            names = {1: 'xer', 8: 'lr', 9: 'ctr', 256: 'vrsave', 268: 'tb', 269: 'tbu'}
            n = names.get(spr)
            if n is None: return None
            if xo == 339:
                if n == 'xer': return '%s = ppu_get_xer(c);' % S
                if n == 'tb': return '%s = ppu_mftb();' % S
                if n == 'tbu': return '%s = ppu_mftb() >> 32;' % S
                return '%s = c.%s;' % (S, n)
            if n == 'xer': return 'ppu_set_xer(c, %s);' % S
            if n in ('tb', 'tbu'): return None
            return 'c.%s = %s;' % (n, S)
        if xo == 19: return '%s = ppu_get_cr(c);' % S
        if xo == 144:
            fxm = (w >> 12) & 0xff
            return 'ppu_set_cr(c, (uint32_t)%s, 0x%02X);' % (S, fxm)
        if xo == 83: return '%s = 0x8000000000000000ull;' % S  # mfmsr (64-bit mode)
        # traps
        if xo == 4: return 'if (ppu_trap_cond(%d, (uint64_t)(int64_t)(int32_t)%s, (uint64_t)(int64_t)(int32_t)%s)) ppu_trap(c, m, 0x%08X);' % (rt, A, B, a)
        if xo == 68: return 'if (ppu_trap_cond(%d, %s, %s)) ppu_trap(c, m, 0x%08X);' % (rt, A, B, a)
        # cache / sync
        if xo == 1014: return 'ppu_dcbz(m, %s);' % ea_x
        if xo in (54, 86, 246, 278, 982): return ';'
        if xo in (598, 854): return 'ppu_fence();'
        return None

    def fp(self, op, w, d, a, b, rc):
        cfield = (w >> 6) & 31
        single = op == 59
        D, A, B, C = 'c.f[%d]' % d, 'c.f[%d]' % a, 'c.f[%d]' % b, 'c.f[%d]' % cfield
        rnd = (lambda e: 'ppu_round_s(%s)' % e) if single else (lambda e: e)
        xo5 = (w >> 1) & 31
        A5 = {21: '%s + %s' % (A, B), 20: '%s - %s' % (A, B), 25: '%s * %s' % (A, C), 18: '%s / %s' % (A, B),
              29: '__builtin_fma(%s, %s, %s)' % (A, C, B), 28: '__builtin_fma(%s, %s, -%s)' % (A, C, B),
              31: '-__builtin_fma(%s, %s, %s)' % (A, C, B), 30: '-__builtin_fma(%s, %s, -%s)' % (A, C, B),
              22: '__builtin_sqrt(%s)' % B, 24: '1.0 / %s' % B, 26: '1.0 / __builtin_sqrt(%s)' % B}
        out = None
        if xo5 in A5: out = '%s = %s;' % (D, rnd(A5[xo5]))
        elif xo5 == 23 and not single: out = '%s = (%s >= 0.0) ? %s : %s;' % (D, A, C, B)
        if out is None and not single:
            xo = (w >> 1) & 0x3ff
            M = {72: '%s = %s;' % (D, B), 40: '%s = -%s;' % (D, B), 264: '%s = __builtin_fabs(%s);' % (D, B),
                 136: '%s = -__builtin_fabs(%s);' % (D, B), 12: '%s = ppu_round_s(%s);' % (D, B),
                 15: '%s = ppu_u2f((uint64_t)(uint32_t)ppu_fctiwz(%s));' % (D, B),
                 14: '%s = ppu_u2f((uint64_t)(uint32_t)ppu_fctiw(%s));' % (D, B),
                 815: '%s = ppu_u2f((uint64_t)ppu_fctidz(%s));' % (D, B),
                 814: '%s = ppu_u2f((uint64_t)ppu_fctid(%s));' % (D, B),
                 846: '%s = (double)(int64_t)ppu_f2u(%s);' % (D, B),
                 583: '%s = ppu_u2f((uint64_t)c.fpscr);' % D,
                 711: 'c.fpscr = (uint32_t)ppu_f2u(%s);' % B,
                 38: 'c.fpscr |= 0x80000000u >> %d;' % d, 70: 'c.fpscr &= ~(0x80000000u >> %d);' % d,
                 134: ';', 64: ';'}
            if xo in (0, 32): return 'ppu_fcmp(c, %d, %s, %s);' % (d >> 2, A, B)
            out = M.get(xo)
        if out is None: return None
        if rc: out += ' ppu_cr1(c);'
        return out

    def vmx(self, w, d, a, b):
        xo6 = w & 0x3f; xo = w & 0x7ff; cv = (w >> 6) & 31
        if xo6 == 46: return 'ppu_vmaddfp(c, %d, %d, %d, %d);' % (d, a, cv, b)
        if xo6 == 47: return 'ppu_vnmsubfp(c, %d, %d, %d, %d);' % (d, a, cv, b)
        if xo6 == 43: return 'ppu_vperm(c, %d, %d, %d, %d);' % (d, a, b, cv)
        if xo6 == 42: return 'ppu_vsel(c, %d, %d, %d, %d);' % (d, a, b, cv)
        if xo6 == 44: return 'ppu_vsldoi(c, %d, %d, %d, %d);' % (d, a, b, (w >> 6) & 15)
        V = {10: 'vaddfp', 74: 'vsubfp', 1034: 'vmaxfp', 1098: 'vminfp', 1028: 'vand', 1092: 'vandc', 1156: 'vor',
             1220: 'vxor', 1284: 'vnor', 140: 'vmrghw', 396: 'vmrglw', 388: 'vslw', 644: 'vsrw', 900: 'vsraw',
             128: 'vadduwm', 1152: 'vsubuwm', 1800: 'vsum4sbs', 1928: 'vsumsws', 518: 'vcmpgtub',
             198: 'vcmpeqfp', 454: 'vcmpgefp', 710: 'vcmpgtfp', 966: 'vcmpbfp', 134: 'vcmpequw', 902: 'vcmpgtsw'}
        V1 = {266: 'vrefp', 330: 'vrsqrtefp', 586: 'vrfiz', 522: 'vrfin'}
        VI = {652: 'vspltw', 588: 'vsplth', 524: 'vspltb', 842: 'vcfsx', 778: 'vcfux', 970: 'vctsxs', 906: 'vctuxs'}
        VS = {780: 'vspltisb', 844: 'vspltish', 908: 'vspltisw'}
        if xo in V: return 'ppu_%s(c, %d, %d, %d, false);' % (V[xo], d, a, b) if V[xo].startswith('vcmp') else 'ppu_%s(c, %d, %d, %d);' % (V[xo], d, a, b)
        if (xo & ~0x400) in V and V[xo & ~0x400].startswith('vcmp'):
            return 'ppu_%s(c, %d, %d, %d, true);' % (V[xo & ~0x400], d, a, b)
        if xo in V1: return 'ppu_%s(c, %d, %d);' % (V1[xo], d, b)
        if xo in VI: return 'ppu_%s(c, %d, %d, %d);' % (VI[xo], d, b, a)
        if xo in VS: return 'ppu_%s(c, %d, %d);' % (VS[xo], d, sx(a, 5))
        if xo == 1540: return 'ppu_mfvscr(c, %d);' % d
        if xo == 1604: return ';  /* mtvscr */'
        return None

    # -- whole function
    def emit(self, f):
        self.analyse(f)
        lines = ['PPU_FUNC(%08X) { PPU_TRACE(%08X);' % (f.start, f.start)]
        for a in range(f.start, f.end, 4):
            w = self.elf.u32(a)
            if a in f.labels: lines.append('L_%08X:' % a)
            s = self.insn(f, a, w)
            if s is None:
                f.illegal += 1; self.stats['illegal'] += 1
                s = 'ppu_illegal(c, m, 0x%08X, 0x%08X); return;' % (a, w)
            lines.append('  ' + s)
        # falling off the end: continue in the next function
        nxt = f.end
        if nxt in self.entry_set:
            f.calls.add(nxt); lines.append('  f_%08X(c, m);' % nxt)
        lines.append('}')
        return '\n'.join(lines)

def ppc_mask64(mb, me):
    """PPC bit numbering mask: bit 0 = MSB. Wraps when mb > me."""
    def m_from(b): return (1 << (64 - b)) - 1 if b < 64 else 0
    if mb <= me: return m_from(mb) & ~m_from(me + 1) & 0xffffffffffffffff
    return (m_from(mb) | (~m_from(me + 1))) & 0xffffffffffffffff

# ---------------------------------------------------------------- driver
def load_entries(elf, csv_path=None):
    ent = set()
    for i in range(OPD_SIZE // 8):
        fa = elf.u32(OPD + 8 * i)
        if TEXT_VA <= fa < TEXT_END: ent.add(fa)
    # with every target of a call (bl) this is the same list as Ghidra's; a function list (.csv) can still be added
    for a in range(TEXT_VA, STUB_VA, 4):
        w = elf.u32(a)
        if w >> 26 == 18 and w & 1:
            t = (sx(w & 0x3fffffc, 26) + (0 if w & 2 else a)) & 0xffffffff
            if TEXT_VA <= t < TEXT_END: ent.add(t)
    for r in csv.DictReader(open(csv_path)) if csv_path and csv_path != '-' else ():
        e = int(r['entry'], 16)
        if TEXT_VA <= e < TEXT_END and not e & 3: ent.add(e)
    ent.add(TEXT_VA); ent.add(0x10230)
    ent.add(STUB_INIT)                                   # small init function before the stubs
    ent.update(range(STUB_VA, TEXT_END, 0x20))           # one 0x20-byte import stub per imported function
    return ent

def main():
    elf_path, csv_path, out = sys.argv[1:4]   # csv_path: - = none
    only = None; units = 256
    args = sys.argv[4:]
    if '--only' in args: only = [int(x, 16) for x in args[args.index('--only') + 1].split(',')]
    if '--units' in args: units = int(args[args.index('--units') + 1])
    layout(elf_path); elf = Elf(elf_path)
    rc = Recomp(elf, load_entries(elf, csv_path))
    todo = only or rc.entries
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, 'toc.txt'), 'w') as fo: fo.write('%X' % TOC)
    per = max(1, (len(todo) + units - 1) // units)
    for u in range(0, len(todo), per):
        chunk = todo[u:u + per]
        bodies = []; calls = set(); defined = set(chunk)
        for e in chunk:
            fn = Func(rc, e, rc.fend(e))
            bodies.append(rc.emit(fn)); calls |= fn.calls
        with open(os.path.join(out, 'ppu_%03d.cpp' % (u // per)), 'w') as fo:
            fo.write('// generated by ppurecomp.py, do not edit\n#include "ppu.h"\n')
            for t in sorted(calls - defined): fo.write('PPU_DECL(%08X);\n' % t)
            for t in sorted(defined): fo.write('PPU_DECL(%08X);\n' % t)
            fo.write('\n'.join(bodies)); fo.write('\n')
    # function table for indirect calls
    with open(os.path.join(out, 'ppu_table.cpp'), 'w') as fo:
        fo.write('// generated\n#include "ppu.h"\n')
        for e in todo: fo.write('PPU_DECL(%08X);\n' % e)
        fo.write('const PPUFuncEntry g_ppu_funcs[] = {\n')
        for e in todo: fo.write('  {0x%08X, f_%08X},\n' % (e, e))
        fo.write('};\nconst size_t g_ppu_func_count = %d;\n' % len(todo))
    print('functions', len(todo), 'units', (len(todo) + per - 1) // per)
    for k, v in sorted(rc.stats.items()): print(' ', k, v)

if __name__ == '__main__':
    main()
