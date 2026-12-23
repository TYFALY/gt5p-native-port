# Pack a shadercache/ folder of <hash>.<target> files into shadercache.pak (see recomp/gpu/shpack.inc).  python tools/shpack.py out.pak folder [folder...]
import sys, os, struct
from concurrent.futures import ThreadPoolExecutor
out, seen, fs = sys.argv[1], set(), []
if os.path.exists(out):
    d = open(out, 'rb').read(); o = 0
    while o + 16 <= len(d): h, k, n = struct.unpack_from('<QII', d, o); seen.add((h, k)); o += 16 + n
for f in sys.argv[2:]:
    for e in os.scandir(f):
        p = e.name.split('.')
        if len(p) == 2 and len(p[0]) == 16 and p[1][:1] in 'pv':
            k = (int(p[0], 16), ord(p[1][0]))
            if k not in seen: seen.add(k); fs.append((k, e.path))
def rd(x): return x[0], open(x[1], 'rb').read()
with ThreadPoolExecutor(16) as ex, open(out, 'ab') as w:
    for (h, k), b in ex.map(rd, fs):
        if b: w.write(struct.pack('<QII', h, k, len(b)) + b)
print(out, len(seen), 'shaders', os.path.getsize(out) >> 20, 'MB')
