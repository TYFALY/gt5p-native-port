"""What held up each slow frame: python tools/slowframes.py trace.bin [min ms]     (trace: `gt5.py trace t.bin 2500` while it happens)
Per frame longer than min ms (20): milliseconds of work of the main thread, the RSX thread and the renderer thread, and the main thread's longest waits (syscall:object)."""
import sys, struct, collections as C
b = open(sys.argv[1], 'rb').read(); E = [struct.unpack_from('<IIIIQQ', b, i) for i in range(0, len(b) - 31, 32)]; lim = float(sys.argv[2]) if len(sys.argv) > 2 else 20
fl = sorted(e[4] for e in E if e[1] == 5); vb = sorted(e[4] for e in E if e[1] == 6); G = (vb[-1] - vb[0]) / (len(vb) - 1) / 16.683 if len(vb) > 3 else 3.7e6
if len(E) >= 1 << 18: print('trace is full: only its first part was recorded')
W = C.defaultdict(list)
for who, k, i, _, t0, t1 in E:
    if k in (1, 3, 4, 9, 11, 13): W[who].append((t0, t1, k, i))
M, X, R = 0x01000015, 0xB0000001, 0xB0000002; X = max((w for w in W if any(e[2] == 3 for e in W[w])), key=lambda w: len(W[w]), default=X)
def cut(w, a, z): return [(max(x[0], a), min(x[1], z), x[2], x[3]) for x in W[w] if x[1] > a and x[0] < z]
def work(ws, a, z):
    iv = sorted(x[:2] for w in ws for x in cut(w, a, z)); t = 0; e = a
    for x, y in iv:
        if y > e: t += y - max(x, e); e = y
    return ((z - a) - t) / G
print('%d frames in %.0f ms, %d longer than %g ms' % (len(fl) - 1, (fl[-1] - fl[0]) / G, sum((y - x) / G > lim for x, y in zip(fl, fl[1:])), lim))
for n, (a, z) in enumerate(zip(fl, fl[1:])):
    if (z - a) / G <= lim: continue
    q = C.Counter()
    for x, y, k, i in cut(M, a, z): q['%d:%X' % (i >> 24, i & 0xFFFFFF)] += (y - x) / G
    print('frame %3d at %5.0f ms: %5.1f ms | main works %5.1f  rsx %5.1f  renderer %5.1f | main waits %s' % (n, (a - fl[0]) / G, (z - a) / G, work([M], a, z), work([X, 0xB0000001], a, z), work([R], a, z), '  '.join('%s %.1f' % x for x in q.most_common(3))))
