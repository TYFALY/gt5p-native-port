# Print decompiled functions: python tools/dec.py 9614c8 [...]   (any address inside the function works); -c = also list callers
import sys, re, bisect
A = [a for a in sys.argv[1:] if a != '-c']; calls = [l.split() for l in open('ghidra_export/calls.txt')]
def h(x):
    try: return int(x, 16)
    except ValueError: return -1
S = sorted({h(p[0]) for p in calls} | {h(p[-1]) for p in calls} - {-1})
for a in A:
    a = int(a, 16); b = S[bisect.bisect_right(S, a) - 1]; f = 'ghidra_export/decomp/decomp_%04x.c' % (b >> 16); t = open(f, encoding='latin1').read()
    m = re.search(r'// == \S+ @ 0*%x\b' % b, t); print('######', hex(a), 'in', hex(b))
    if m: j = t.find('// ==', m.end()); print(re.sub(r'\n\s*\n+', '\n', t[m.end():j if j > 0 else None])[:4000])
    if '-c' in sys.argv: print('callers:', ' '.join(sorted({p[0] + '@' + p[1] for p in calls if len(p) > 2 and h(p[-1]) == b})[:30]))
