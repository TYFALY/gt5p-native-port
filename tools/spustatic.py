# Static SPU block discovery: finds every SPURS job / Wws job / policy-module image inside EMAIN.elf and writes the
# basic blocks they can enter, in the spublocks.bin format tools/spugen.py consumes. Replaces scene-by-scene
# `--spurec` recording (idea from github.com/MormonFTP-hub/gt5-recomp scripts/spu_jobs_from_eboot.py, MIT).
#
# An image starts with 16 bytes of four `ila $r2` instructions. Load addresses in LS (measured against recorded
# blocks): SPURS job binaries 0x3000, Wws jobs (0xC0DEC0DE at +0x20) 0x4000, the image ending the policy family 0xA00.
# Blocks are verified against LS at dispatch, so a wrong guess only costs build size, never correctness.
#
# usage: python tools/spustatic.py [out.bin]      (default texdump/spustatic.bin), then python tools/spugen.py <out.bin>
import os, re, struct, sys
here = os.path.dirname(os.path.abspath(__file__)); work = os.path.join(here, '..')
elf = open(sys.argv[2] if len(sys.argv) > 2 else os.path.join(work, 'elf', 'EMAIN.elf'), 'rb').read()
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(work, 'texdump', 'spustatic.bin')

# opcode table, same source of truth as spugen.py
src = open(os.path.join(work, 'recomp', 'runtime', 'spu.cpp')).read()
t = src[src.index('void spu_tables_init() {'):]; t = t[:t.index('\n}')]
ops = ['op_illegal'] * 2048
def put(bits, code, name):
    s = 11 - bits
    for i in range(1 << s): ops[(code << s) | i] = name
for b, c, n in re.findall(r'put\((\d+), (0x[0-9A-F]+), (op_\w+)\)', t): put(int(b), int(c, 16), n)
def section(var, bits):
    body = re.search(r'\} ' + var + r'\[\] = \{(.*?)\};', t, re.S)[1]
    for c, n in re.findall(r'\{(0x[0-9A-F]+), (op_\w+)\}', body): put(bits, int(c, 16), n)
section('ri10', 8); section('ri16', 9); section('rr', 11)

TERM = {'op_br', 'op_bra', 'op_brsl', 'op_brasl', 'op_bi', 'op_bisl', 'op_bisled', 'op_iret',
        'op_stop', 'op_stopd', 'op_rdch', 'op_wrch', 'op_rchcnt'}
REL16 = {'op_br', 'op_brsl', 'op_brz', 'op_brnz', 'op_brhz', 'op_brhnz'}
ABS16 = {'op_bra', 'op_brasl'}
MAXN = 160   # spu_record's cap; spu_run re-heads after 160 interpreted instructions

def is_sig(off):
    ws = struct.unpack_from('>4I', elf, off)
    return all((w >> 25) == 0x21 and (w & 0x7F) == 2 for w in ws)
sigs = [o for o in range(0, len(elf) - 64, 16) if is_sig(o)]

def image_base(off):
    if struct.unpack_from('>I', elf, off + 0x20)[0] == 0xC0DEC0DE: return 0x4000
    # policy modules have no job header: their word at +0x30 is not an `ila` pattern match; measured ones load at 0xA00
    return 0x3000

def lift(off, end, base):
    n_ins = (end - off) // 4
    word = lambda i: struct.unpack_from('>I', elf, off + 4 * i)[0]
    starts = {0}
    for i in range(n_ins):
        w = word(i); name = ops[w >> 21]
        if name == 'op_illegal': continue
        if name in REL16 or name in ABS16:
            v = (w >> 7) & 0xFFFF; v -= 0x10000 if v & 0x8000 else 0
            tgt = (base + 4 * i + 4 * v) if name in REL16 else (4 * v) & 0x3FFFC
            j = (tgt - base) // 4
            if 0 <= j < n_ins: starts.add(j)
        if name in TERM or name in REL16: starts.add(i + 1)   # return points, fall-through after conditional exits
        if name in ('op_brhz', 'op_brhnz', 'op_biz', 'op_binz', 'op_bihz', 'op_bihnz'): starts.add(i + 1)
        # jump tables / function pointers: any word that is a plausible in-image LS code address
        if (w & 3) == 0 and base <= w < base + 4 * n_ins: starts.add((w - base) // 4)
    blocks = []; seen = set()
    work_q = sorted(starts)
    while work_q:
        s = work_q.pop()
        if s in seen or s >= n_ins: continue
        seen.add(s); n = 0
        while n < MAXN and s + n < n_ins:
            name = ops[word(s + n) >> 21]
            if name == 'op_illegal': break
            n += 1
            if name in TERM: break
        if not n: continue
        if n == MAXN: work_q.append(s + n)
        pc = base + 4 * s
        if pc + 4 * n > 0x40000: continue
        blocks.append((pc, elf[off + 4 * s: off + 4 * (s + n)]))
    return blocks

# Image sizes: the game keeps {address, size} pairs for its job images (as GT5 does); Wws jobs carry their text size
# in the header at +0x14. Load segments map file offsets to guest addresses.
phoff = struct.unpack_from('>Q', elf, 0x20)[0]; segs = []
for i in range(struct.unpack_from('>H', elf, 0x38)[0]):
    typ, fl, o, va, pa, fs, ms, al = struct.unpack_from('>IIQQQQQQ', elf, phoff + i * 0x38)
    if typ == 1 and fs: segs.append((o, va, fs))
def stated_size(off):
    va = [v + off - o for o, v, f in segs if o <= off < o + f][0]
    key = struct.pack('>I', va); i = elf.find(key)
    while i >= 0:
        if i % 4 == 0:
            n = struct.unpack_from('>I', elf, i + 4)[0]
            if 0x100 <= n <= 0x3D000: return n
        i = elf.find(key, i + 1)
    return None

allb = []
for k, off in enumerate(sigs):
    base = image_base(off)
    size = struct.unpack_from('>I', elf, off + 0x14)[0] if base == 0x4000 else stated_size(off)
    if not size:
        size = (sigs[k + 1] if k + 1 < len(sigs) else len(elf)) - off; print(f'image @{off:08X}: no stated size')
    size = min(size, len(elf) - off) & ~3
    bases = [base]
    # no job entry header (0x12xxxx0A at +0x10): a policy module (seen at 0xA00) or a header-less job (seen at 0x3000)
    if base == 0x3000 and not (elf[off + 0x10] == 0x12 and elf[off + 0x13] == 0x0A): bases.append(0xA00)
    for b in bases:
        bl = lift(off, off + min(size, 0x40000 - b), b); allb += bl
        print(f'image @{off:08X} size {size:6X} base {b:05X}: {len(bl)} blocks')
# Blocks the scan does not reach, by place (tools/spuextra.py): one list per program.
extra = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'recomp', 'spu_%08X.txt' % struct.unpack_from('>Q', elf, 0x18)[0])
if os.path.exists(extra):
    for line in open(extra):
        at, pc, n = (int(x, 16) for x in line.split()); allb.append((pc, elf[at:at + 4 * n]))
# The little-endian word layout spublocks.bin uses: <pc,n> then raw LS bytes (big-endian, as in LS)
with open(out, 'wb') as f:
    for pc, code in allb: f.write(struct.pack('<II', pc, len(code) // 4) + code)
print('total', len(allb), 'blocks ->', out)
