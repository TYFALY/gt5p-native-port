# Pixel history of a capture: which draws change these points of the picture, with blend state and shader.  python tools/pixhist.py file.cap x,y [x,y ...]   (points in 1920x1080 pixels; 4 workers, about a minute)
import sys, os, re, struct
from concurrent.futures import ThreadPoolExecutor
import numpy as np
sys.path.insert(0, 'tools'); import upto
cap = os.path.abspath(sys.argv[1]); PT = [tuple(map(float, a.split(','))) for a in sys.argv[2:]]
f = open(cap, 'rb'); _, _, _, n = struct.unpack('<4I', f.read(16)); f.seek(51900); a = np.frombuffer(f.read(n * 8), '<u4').reshape(-1, 2)
R, D = {}, []; W = (0x210, 0x310, 0x314, 0x318, 0x320, 0x324, 0x304, 0x308, 0x30C, 0x8E4, 0xA6C, 0xA70, 0xA74, 0x1D60, 0x328, 0x1808, 0x1FF4, 0x1D78)
for m, v in a[np.isin(a[:, 0], W)].tolist():
    if m == 0x1808 and v == 0: D.append(dict(R))
    R[m] = v
def one(j):
    w, ks = j; d = 'rp_ph%d' % w; os.makedirs(d, exist_ok=True); c = d + '/ph.cap'
    if os.path.exists(c): os.remove(c)
    os.link(cap, c); out = {}
    for k in ks:
        _, o = upto.run(c, k, []); m = re.search(r'stopped after draw.*', o)
        if not m: continue
        s = m.group(0); sf = int(re.search(r'sfmt (\w+)', s)[1], 16); pitch = int(re.search(r'pitch (\w+)', s)[1], 16); cw, ch = map(int, re.search(r'clip (\d+)x(\d+)', s).groups())
        if (sf >> 8) & 15 == 2 or cw < 1000: continue
        aa = (sf >> 12) & 15; W_, H_ = cw * (2 if 3 <= aa <= 5 else 1), ch * (2 if aa in (4, 5) else 1); raw = np.fromfile(d + '/replay_tgt.bin', 'u1'); r = raw[:len(raw) // pitch * pitch].reshape(-1, pitch)
        px = []
        for x, y in PT:
            X, Y = min(int(x / 1920 * W_), pitch // 4 - 1), min(int(y / 1080 * H_), len(r) - 1); px.append(tuple(int(v) for v in r[Y, X * 4:X * 4 + 4]))
        out[k] = (D[k - 1].get(0x210, 0) & 0x0FFFFFFF, px)
    os.remove(c); return out
N = len(D); step = 8; res = {}
with ThreadPoolExecutor(4) as ex:   # blocks of consecutive draws: only the ends are replayed first, blocks that change something are then replayed whole
    ends = list(range(1, N + 1, step)) + [N]
    for o in ex.map(one, [(w, ends[w::4]) for w in range(4)]): res.update(o)
    todo = []; E = sorted(res)
    for p, q in zip(E, E[1:]):
        if res[p] != res[q]: todo += range(p + 1, q)
    for o in ex.map(one, [(w, todo[w::4]) for w in range(4)]): res.update(o)
print(N, 'draws; colours are ARGB bytes'); last = {}
for k in sorted(res):
    t, px = res[k]; old = last.get(t)
    if old != px:
        r = D[k - 1]; g = lambda m: r.get(m, 0)
        print('%4d target %08x fp %08x blend %d %08x %08x eq %08x mask %08x atest %d %04x %02x z %d %04x stencil %d  ' % (k, t, g(0x8E4), g(0x310), g(0x314), g(0x318), g(0x320), g(0x324), g(0x304), g(0x308), g(0x30C), g(0xA74), g(0xA6C), g(0x328)) + ' '.join(('%02x%02x%02x%02x' % p) + ('*' if old and old[i] != p else ' ') for i, p in enumerate(px)))
    last[t] = px
