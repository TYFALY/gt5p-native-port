# Draws a timeline recorded with `gt5.py trace <file> <ms>` (runtime/debug.h): python tools/timeline.py trace.bin out.png [first frame] [frames]
# Grey = waiting (label: syscall and object), green = working, red line = flip, blue line = 60 Hz tick.
import sys, struct, collections as C; from PIL import Image, ImageDraw
b = open(sys.argv[1], 'rb').read(); E = [struct.unpack_from('<IIIIQQ', b, i) for i in range(0, len(b) - 31, 32)]; G = 3.7e6   # ticks per ms (Ryzen 5 7500F base clock)
fl = sorted(e[4] for e in E if e[1] == 5); vb = sorted(e[4] for e in E if e[1] == 6)
if len(vb) > 3: G = (vb[-1] - vb[0]) / (len(vb) - 1) / 16.683
print('flips %d, frame ms:' % len(fl), ' '.join('%.1f' % ((y - x) / G) for x, y in zip(fl, fl[1:])))
dq = [e for e in E if e[1] == 10]; print('draws per flip:', ' '.join(str(y[2] - x[2]) for x, y in zip(dq, dq[1:])), '| renderer flips, ms:', ' '.join('%.1f' % ((y[4] - x[4]) / G) for x, y in zip(dq, dq[1:])))
f0 = int(sys.argv[3]) if len(sys.argv) > 3 else 2; nf = int(sys.argv[4]) if len(sys.argv) > 4 else 2; a, z = fl[f0], fl[min(f0 + nf, len(fl) - 1)]
W = C.defaultdict(list); S = C.defaultdict(list); P = C.defaultdict(list)
for who, k, i, _, t0, t1 in E:
    if k in (1, 3, 9, 11): W[who].append((t0, t1, k, i))
    elif k in (7, 8, 10): S[who].append((t0, t1, k, i))
    elif k == 12: P[who].append(t0)
    elif k == 2: S[who].append((t0, t0, k, i))
for who, p in P.items():      # SPU workloads: polls closer than 30 us together = idle, the gaps between = busy
    p.sort(); s = p[0]; q = p[0]
    for t in p[1:]:
        if t - q > 0.03 * G: W[who].append((s, q, 12, 0)); s = t
        q = t
    W[who].append((s, q, 12, 0))
rows = sorted(set(W) | set(S)); busy = {}
for r in rows:
    iv = sorted((max(x[0], a), min(x[1], z)) for x in W[r] if x[1] > a and x[0] < z); busy[r] = 1 - sum(y - x for x, y in iv) / (z - a) if iv else 0
rows = [r for r in rows if any(x[1] > a and x[0] < z for x in W[r] + S[r]) and busy[r] > 0.02 or any(x[2] in (7, 8) and x[1] > a and x[0] < z for x in S[r])]
X = lambda t: 110 + int((t - a) / (z - a) * 1780); im = Image.new('RGB', (1900, 24 * len(rows) + 20), 'white'); d = ImageDraw.Draw(im)
for n, r in enumerate(rows):
    y = 18 + n * 24; w = [x for x in W[r] if x[1] > a and x[0] < z]; d.text((2, y + 4), '%08X %d%%' % (r, busy[r] * 100), fill='black')
    if W[r] and r >> 28 != 0xC: d.rectangle((110, y, 1890, y + 20), fill=(90, 190, 100))
    for t0, t1, k, i in w:
        x0, x1 = X(max(t0, a)), X(min(t1, z)); d.rectangle((x0, y, x1, y + 20), fill=(205, 205, 205) if k != 11 else (240, 190, 90))
        if x1 - x0 > 40 and k == 1: d.text((x0 + 2, y + 4), '%d:%X' % (i >> 24, i & 0xFFFFFF), fill=(90, 90, 90))
    for t0, t1, k, i in S[r]:
        if t1 < a or t0 > z: continue
        if k == 8: d.rectangle((X(max(t0, a)), y, X(min(t1, z)), y + 20), fill=(90, 150, 220))
        if k == 10: d.rectangle((X(max(t0, a)), y + 6, X(min(t1, z)), y + 14), fill=(60, 90, 200))
        if k == 2: d.line((X(t0), y, X(t0), y + 20), fill=(200, 0, 200)); d.text((X(t0) + 2, y + 9), '%X' % (i & 0xFFFFFF), fill=(160, 0, 160))
for t in fl: a <= t <= z and d.line((X(t), 0, X(t), im.height), fill='red')
for t in vb: a <= t <= z and d.line((X(t), 0, X(t), im.height), fill='blue')
for m in range(int((z - a) / G) + 1): d.text((X(a + m * G), 2), str(m), fill='black')
im.save(sys.argv[2]); print('rows', len(rows), 'span %.1f ms' % ((z - a) / G))
