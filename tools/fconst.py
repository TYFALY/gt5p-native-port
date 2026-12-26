"""Where the game's data holds a float / double / word constant, and which functions refer to it.  python tools/fconst.py 1/60 59.94 d1/60 w16666"""
import struct, glob, re, sys
E = [p for p in glob.glob('*.elf') + glob.glob('*/*.elf') + glob.glob('../*.elf') + glob.glob('../*.ELF') if b'\x7fELF' == open(p, 'rb').read(4)]; E.sort(key=lambda p: 'EMAIN' not in p.upper()); b = open(E[0], 'rb').read()
ph, n = struct.unpack_from('>Q', b, 32)[0], struct.unpack_from('>H', b, 56)[0]; S = [(v, o, fs) for i in range(n) for t, f, o, v, p, fs, ms, al in [struct.unpack_from('>IIQQQQQQ', b, ph + 56 * i)] if t == 1]
D = open('ghidra_export/datarefs.txt').read().split('\n'); print(E[0].encode('ascii', 'replace').decode())
for a in sys.argv[1:]:
    k = a[0] if a[0] in 'dw' else 'f'; x = eval(a.lstrip('dw')); pat = struct.pack({'f': '>f', 'd': '>d', 'w': '>I'}[k], x)
    r = [v + m.start() - o for v, o, fs in S for m in re.finditer(re.escape(pat), b) if o <= m.start() < o + fs and (m.start() - o + v) % 4 == 0]
    print(a, len(r)); [print('   %08x' % q, ' | '.join(l for l in D if '%08x' % q in l)[:200]) for q in r[:25]]
