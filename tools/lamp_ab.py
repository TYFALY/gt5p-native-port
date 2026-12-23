# lamp_ab.py exeA exeB cap...: full-size replays with two builds, prints where strongly coloured lamp pixels (saturated blue/green/magenta) are and saves crops -> screenshots/lamp_ab.png
import sys, os, subprocess
from concurrent.futures import ThreadPoolExecutor
from PIL import Image
import numpy as np
A, B, caps = sys.argv[1], sys.argv[2], sys.argv[3:]
def run(j):
    exe, cap, tag = j; n = os.path.splitext(os.path.basename(cap))[0]; d = os.path.abspath('rp_lamp_%s_%s' % (tag, n)); os.makedirs(d, exist_ok=True)
    f = d + '/full.bmp'
    if os.path.exists(f): os.remove(f)
    subprocess.run([os.path.abspath(exe), '--replay=' + os.path.relpath(cap, d), '--res=2', '--ssx=2', '--ssy=4'], cwd=d, capture_output=True, timeout=110, env=dict(os.environ, GT5P_FULLDUMP=f))
    return Image.open(f).convert('RGB') if os.path.exists(f) else None
jobs = [(e, c, t) for c in caps for e, t in ((A, 'a'), (B, 'b'))]
with ThreadPoolExecutor(2) as ex: im = list(ex.map(run, jobs))
def odd(i): a = np.array(i, int); r, g, b = a[..., 0], a[..., 1], a[..., 2]; return ((b > 150) & (r < 70) & (g < 70)) | ((g > 150) & (r < 90) & (b < 90)) | ((r > 150) & (b > 150) & (g < 70))
rows = []
for k, c in enumerate(caps):
    x, y = im[2 * k], im[2 * k + 1]
    if not x or not y: print(c, 'replay failed', bool(x), bool(y)); continue
    m, n = odd(x), odd(y); print(c, x.size, 'odd pixels', int(m.sum()), '->', int(n.sum()))
    df = np.abs(np.array(x, int) - np.array(y, int)).max(2); ys, xs = np.nonzero(df > 25); print('   changed pixels', len(xs))
    if len(xs):
        h = np.add.reduceat(np.add.reduceat((df > 25).astype(int), np.arange(0, df.shape[0], 120), 0), np.arange(0, df.shape[1], 120), 1)
        by, bx = np.unravel_index(h.argmax(), h.shape); cx, cy = min(max(bx * 120 + 60, 240), x.width - 240), min(max(by * 120 + 60, 180), x.height - 180); bo = (cx - 240, cy - 180, cx + 240, cy + 180)
        rows.append((x.crop(bo).resize((960, 720)), y.crop(bo).resize((960, 720))))
if rows:
    S = Image.new('RGB', (1930, 725 * len(rows)))
    for i, (p, q) in enumerate(rows): S.paste(p, (0, i * 725)); S.paste(q, (970, i * 725))
    S.save('screenshots/lamp_ab.png')
