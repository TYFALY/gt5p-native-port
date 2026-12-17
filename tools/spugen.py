# Generates recomp/gen_spu/*.cpp: native C++ for the SPU basic blocks recorded with `gt5p.exe --spurec`.
# usage: python tools/spugen.py [spublocks.bin ...]   recordings are merged into recomp/data/spublocks.bin first
import os, re, struct, sys, glob
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'recomp')
store = os.path.join(root, 'data', 'spublocks.bin')
blocks = {}
for path in [store] + sys.argv[1:]:
    if not os.path.exists(path): continue
    d = open(path, 'rb').read(); o = 0
    while o + 8 <= len(d):
        pc, n = struct.unpack_from('<II', d, o)
        blocks[(pc, d[o + 8:o + 8 + 4 * n])] = 1; o += 8 + 4 * n
os.makedirs(os.path.dirname(store), exist_ok=True)
with open(store, 'wb') as f:
    for pc, code in sorted(blocks): f.write(struct.pack('<II', pc, len(code) // 4) + code)

src = open(os.path.join(root, 'runtime', 'spu.cpp')).read()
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

COND = {'op_brz', 'op_brnz', 'op_brhz', 'op_brhnz', 'op_biz', 'op_binz', 'op_bihz', 'op_bihnz'}
UNCOND = {'op_br', 'op_bra', 'op_brsl', 'op_brasl', 'op_bi', 'op_bisl', 'op_bisled', 'op_iret'}
EXT = {'op_stop', 'op_stopd', 'op_rdch', 'op_wrch', 'op_rchcnt'}
HALT = {'op_heq', 'op_hgt', 'op_hlgt', 'op_heqi', 'op_hgti', 'op_hlgti'}
PCREL = {'op_lqr', 'op_stqr'}
def emit(k, pc, code):
    ws = struct.unpack('>%dI' % (len(code) // 4), code)
    out = [f'static uint32_t b{k}(SPUThread& t) {{', '    uint32_t n = 0;', 'top:']
    ended = False
    for i, w in enumerate(ws):
        a = pc + 4 * i; nx = (a + 4) & 0x3FFFC; name = ops[w >> 21]; W = f'0x{w:08X}u'
        if name in COND or name in UNCOND or name in EXT:
            call = f'g_ops[{w >> 21}](t, {W});' if name in EXT else f'{name}(t, {W});'
            out.append(f'    t.pc = 0x{a:X}; t.npc = 0x{a + 4:X}; {call}')
            rel = None
            if name in ('op_br', 'op_brz', 'op_brnz', 'op_brhz', 'op_brhnz'):
                v = (w >> 7) & 0xFFFF; v -= 0x10000 if v & 0x8000 else 0; rel = (a + 4 * v) & 0x3FFFC
            loop = f'if (t.npc == 0x{pc:X} && n < 200000 && !t.stop_request && !t.ie) goto top; ' if rel == pc else ''
            if name in COND:
                out.append(f'    if (t.npc != 0x{a + 4:X}) {{ n += {i + 1}; {loop}t.pc = t.npc & 0x3FFFC; return n; }}')
            else:
                out.append(f'    n += {i + 1}; {loop}t.pc = t.npc & 0x3FFFC; return n;'); ended = True
        elif name in PCREL:
            out.append(f'    t.pc = 0x{a:X}; {name}(t, {W});')
        elif name in HALT:
            out.append(f'    t.pc = 0x{a:X}; {name}(t, {W}); if (t.stop_request) {{ t.pc = 0x{nx:X}; return n + {i + 1}; }}')
        else:
            out.append(f'    {name}(t, {W});')
    if not ended: out.append(f'    t.pc = 0x{(pc + len(code)) & 0x3FFFC:X}; return n + {len(ws)};')
    out.append('}')
    le = struct.unpack('<%dI' % len(ws), code)
    out.append(f'static const uint32_t c{k}[] = {{' + ','.join(f'0x{x:X}u' for x in le) + '};')
    return '\n'.join(out)

gd = os.path.join(root, 'gen_spu'); os.makedirs(gd, exist_ok=True)
NF = 48
parts = [[] for _ in range(NF)]
for pc, code in sorted(blocks):
    parts[(pc >> 6) % NF].append((pc, code))      # stable assignment: new recordings touch few files
def write(path, text):
    if os.path.exists(path) and open(path).read() == text: return
    open(path, 'w').write(text)
for f, p in enumerate(parts):
    o = ['#include "spu.h"', '#include "runtime.h"', '#include <immintrin.h>',
         'typedef void (*SpuOp)(SPUThread& t, uint32_t w);', 'extern SpuOp g_ops[2048];', '#include "spu_ops.inc"']
    for k, (pc, code) in enumerate(p): o.append(emit(k, pc, code))
    o.append(f'extern "C" const SpuBlockDef spu_blocks_{f}[] = {{')
    o += [f'    {{0x{pc:X}, {len(code) // 4}, c{k}, b{k}}},' for k, (pc, code) in enumerate(p)] or ['    {0, 0, nullptr, nullptr},']
    o.append('};')
    write(os.path.join(gd, f'blocks_{f:02}.cpp'), '\n'.join(o) + '\n')
tb = ['#include "spu.h"', 'extern "C" {']
tb += [f'extern const SpuBlockDef spu_blocks_{f}[];' for f in range(NF)]
tb += ['extern const SpuBlockDef* const g_spu_block_tables[] = {' + ','.join(f'spu_blocks_{f}' for f in range(NF)) + '};',
       'extern const uint32_t g_spu_block_counts[] = {' + ','.join(str(len(p)) for p in parts) + '};',
       f'extern const uint32_t g_spu_table_count = {NF};', '}']
write(os.path.join(gd, 'table.cpp'), '\n'.join(tb) + '\n')
print(f'{len(blocks)} blocks, {sum(len(c) // 4 for _, c in blocks)} instructions')
