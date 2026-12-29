# python tools/spuextra.py ELF SPUSTATIC.bin RECORDING.bin ...  -> recomp/spu_<entry>.txt
# Worker code the static scan (spustatic.py) does not reach, noted as "place-in-ELF  LS-address  instructions" only: no code of
# the game is stored, spustatic.py reads the bytes from the player's own ELF again.
import os, struct, sys
def blocks(p):
    d = open(p, 'rb').read(); o = 0
    while o + 8 <= len(d):
        pc, n = struct.unpack_from('<II', d, o); yield pc, d[o + 8:o + 8 + 4 * n]; o += 8 + 4 * n
elf = open(sys.argv[1], 'rb').read(); have = set(blocks(sys.argv[2])); rows = set(); lost = 0
for p in sys.argv[3:]:
    for pc, c in blocks(p):
        if (pc, c) in have or not c: continue
        at = elf.find(c)
        if at < 0: lost += 1
        else: rows.add((at, pc, len(c) // 4))
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'recomp', 'spu_%08X.txt' % struct.unpack_from('>Q', elf, 0x18)[0])
open(out, 'w', newline='\n').write(''.join('%X %X %X\n' % r for r in sorted(rows)))
print(len(rows), 'blocks ->', out, '|', lost, 'are not in the ELF as they run')
