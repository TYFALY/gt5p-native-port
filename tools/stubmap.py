# stub address -> import name map for EMAIN.elf. Output: ghidra_export/stubs.txt "stubaddr lib name"
import struct, re
e = open('elf/EMAIN.elf', 'rb').read()
phoff = struct.unpack('>Q', e[0x20:0x28])[0]; phn = struct.unpack('>H', e[0x38:0x3A])[0]
segs = []
for i in range(phn):
    p = e[phoff + i*0x38: phoff + (i+1)*0x38]
    t, fl, off, va, pa, fs, ms, al = struct.unpack('>IIQQQQQQ', p); segs.append((t, off, va, fs))
def rd(va, n):
    for t, off, sva, fs in segs:
        if t == 1 and sva <= va < sva + fs: return e[off + va - sva: off + va - sva + n]
    return b'\0' * n
u32 = lambda va: struct.unpack('>I', rd(va, 4))[0]
names = dict((int(a, 16), b) for a, b in re.findall(r'\{0x([0-9A-Fa-f]+), "([^"]+)"\}', open('recomp/runtime/hle_names.cpp').read()))
prx = [s for s in segs if s[0] == 0x60000002][0]
pp = e[prx[1]: prx[1] + 0x40]
st_b, st_e = struct.unpack('>II', pp[0x18:0x20])
slot2 = {}
s = st_b
while s < st_e:
    sz = rd(s, 1)[0]; nf = struct.unpack('>H', rd(s + 6, 2))[0]
    lib = rd(u32(s + 0x10), 32).split(b'\0')[0].decode(); nids = u32(s + 0x14); slots = u32(s + 0x18)
    for i in range(nf):
        nid = u32(nids + 4*i); slot2[slots + 4*i] = (lib, names.get(nid, 'nid_%08X' % nid))
    s += sz
out = []
for a in range(0xBCB998, 0xBCEFDC, 4):
    w0, w1, w2 = u32(a), u32(a + 4), u32(a + 8)
    if w0 == 0x39800000 and w1 >> 16 == 0x658C and w2 >> 16 == 0x818C:   # li r12,0 ; oris r12,hi ; lwz r12,lo(r12)
        hi = (w1 & 0xFFFF) << 16; lo = w2 & 0xFFFF; lo -= 0x10000 if lo & 0x8000 else 0
        sl = (hi + lo) & 0xFFFFFFFF
        if sl in slot2: out.append('%08x %s %s' % (a, *slot2[sl]))
open('ghidra_export/stubs.txt', 'w').write('\n'.join(out) + '\n'); print(len(out), 'stubs')
