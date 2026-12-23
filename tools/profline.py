# python tools/profline.py racetest/prof.txt recomp/build_dev/gt5p.exe [threads...] : hottest functions and source lines per thread.
# The build needs line info: cd recomp; DBG="-g -gcodeview" OUT=build_dev sh devexe.sh gcm spu runtime kernel lv2 boot
import sys, subprocess, collections as C
T = {}; S = []
for l in open(sys.argv[1]):
    p = l.split()
    if p[0] == 'T': T[int(p[1])] = list(map(int, p[2:]))
    else: S.append((int(p[1]), p[2] == '1', int(p[3]), int(p[4])))
A = sorted({s[2] for s in S})
o = subprocess.run([r'C:\Program Files\LLVM\bin\llvm-symbolizer.exe', '--obj=' + sys.argv[2], '--output-style=GNU', '--no-demangle'], input='\n'.join(hex(a) for a in A), capture_output=True, text=True).stdout.split('\n')
N = {}; i = 0
B = {a: [] for a in A}
o2 = subprocess.run([r'C:\Program Files\LLVM\bin\llvm-symbolizer.exe', '--obj=' + sys.argv[2], '--output-style=JSON'], input='\n'.join(hex(a) for a in A), capture_output=True, text=True).stdout
import json
for a, l in zip(A, o2.strip().split('\n')):
    q = json.loads(l).get('Symbol') or [{}]; f = q[-1]; N[a] = (f.get('FunctionName', '?').split('(')[0][-46:] or hex(a), q[0].get('FileName', '').replace('\\', '/').split('/')[-1], q[0].get('Line', 0))
want = [int(x) for x in sys.argv[3:]] or [i for i, t in sorted(T.items(), key=lambda x: -x[1][1])[:4]]
for i in want:
    tid, cpu, ms, n = T[i]; print(f'thread {i}: {cpu*100/ms:.0f}% of a core, {n} samples'); F = C.Counter(); L = C.Counter()
    for t, w, a, k in S:
        if t == i: F[('wait< ' if w else '') + N[a][0]] += k; L[('wait< ' if w else '') + f'{N[a][0]} {N[a][1]}:{N[a][2]}'] += k
    for k, v in F.most_common(14): print(f'   {v*100/n:5.1f}  {k}')
    print('   --'); [print(f'   {v*100/n:5.1f}  {k}') for k, v in L.most_common(22)]
