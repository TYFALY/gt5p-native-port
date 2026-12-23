# python tools/spinwait.py <trace> : the main thread's waits for SPU jobs (trace kind 14) and how many workers of each set were busy meanwhile
import struct, sys, bisect, collections as C
b = open(sys.argv[1], 'rb').read(); E = [struct.unpack_from('<IIIIQQ', b, i) for i in range(0, len(b) - 31, 32)]
vb = sorted(e[4] for e in E if e[1] == 6); G = (vb[-1] - vb[0]) / (len(vb) - 1) / 16.683; fl = sorted(e[4] for e in E if e[1] == 5); n = len(fl) - 1
W = sorted((e[4], e[5]) for e in E if e[1] == 14 and fl[0] < e[4] < fl[-1]); P = C.defaultdict(list)
for e in E:
    if e[1] == 12: P[e[0] & 0xFFFF].append(e[4])
for v in P.values(): v.sort()
print(f'{n} frames, {len(W)/n:.1f} waits per frame, {sum(y-x for x,y in W)/G/n:.2f} ms per frame')
K = C.defaultdict(list); [K[e[0] & 0xFFFF].append((e[4], e[5], e[2])) for e in E if e[1] == 15]
for v in K.values(): v.sort()
def state(w, t):   # P parked, . polling, B busy
    v = K[w]; i = bisect.bisect_right(v, (t, 1 << 63, 0)) - 1
    if i >= 0 and v[i][0] <= t < v[i][1]: return 'P'
    v = P[w]; i = bisect.bisect_left(v, t); return '.' if (i < len(v) and v[i] - t < 0.04 * G) or (i and t - v[i - 1] < 0.003 * G) else 'B'
ids = sorted(P); print('workers', ' '.join('%03X' % w for w in ids)); BZ = C.Counter(); none = 0
for x, y in W:
    for k in range(1, 20):
        r = [state(w, x + (y - x) * k // 20) for w in ids]; d = (y - x) / 19 / G / n; hit = [ids[i] for i in range(len(ids)) if r[i] == 'B' and ids[i] >= 0x100]; none += d * (not hit)
        for w in hit: BZ[w] += d
print('ms per frame a worker was busy during the waits:', {'%03X' % w: round(v, 2) for w, v in sorted(BZ.items())}, '| nobody busy: %.2f' % none)
pk = [(e[5] - e[4]) / G for e in E if e[1] == 15]; to = [d for d, e in zip(pk, [e for e in E if e[1] == 15]) if not e[2]]
print(f'{len(pk)/n:.0f} sleeps per frame, {len(to)/n:.0f} of them ended by the timeout')
for x, y in sorted(W, key=lambda q: q[0] - q[1])[:14]: print('  %.2f ms at %4.1f ms: ' % ((y - x) / G, (x - max(f for f in fl if f <= x)) / G) + ' '.join(''.join(state(w, x + (y - x) * k // 12) for k in range(1, 12)) for w in ids))
