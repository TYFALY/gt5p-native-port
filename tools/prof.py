# usage: python tools/prof.py texdump/prof.txt  -- per-thread CPU % and top symbols (needs recomp/build/gt5p.map)
import sys, re, bisect, os, collections as C
m = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'recomp', os.environ.get('MAPDIR', 'build'), 'gt5p.map')
syms = []
for l in open(m):
    g = re.match(r'^\s*0001:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})', l)
    if g: syms.append((int(g[2], 16), g[1]))
syms.sort(); addr = [s[0] for s in syms]
def name(a):
    i = bisect.bisect_right(addr, a) - 1
    return syms[i][1][:90] if i >= 0 else hex(a)
T = {}; S = C.defaultdict(C.Counter)
for l in open(sys.argv[1]):
    p = l.split()
    if p[0] == 'T': T[int(p[1])] = list(map(int, p[2:]))
    else: S[int(p[1])][('wait< ' if p[2] == '1' else '') + name(int(p[3]))] += int(p[4])
tot = 0
for i, (tid, cpu, ms, n) in sorted(T.items(), key=lambda x: -x[1][1]):
    tot += cpu
    if cpu * 100 < ms * 3 and "-a" not in sys.argv: continue
    print(f'thread {i} tid {tid}: {cpu*100/ms:.0f}% of a core')
    for k, v in S[i].most_common(12): print(f'    {v*100/max(n,1):5.1f}  {k}')
print(f'total {tot*100/ms:.0f}% of a core')
