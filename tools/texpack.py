"""Makes texpack.pak: sharper versions of the game's own textures (pictures, baked shadows, bumps).   (run from work/)
python tools/texpack.py export TRACK [SECONDS]    drives a race and writes the textures in use to texsrc/TRACK (RACE_DIR, RACE_EXE as for the other tools)
python tools/texpack.py prep FOLDER...            FOLDER = written by `gt5.py texexport FOLDER` during a race; pictures for the upscaler go to texsrc/_in
python tools/texpack.py up [N]                    runs the upscaler on what is still missing (at most N pictures), results in texsrc/_out
python tools/texpack.py pack OUT.pak FOLDER...    builds the pack
Nothing is made larger than TOPSIZE (default 1024; baked shadows twice that): small textures gain the most and the file stays about a third of the size.
The upscaler is Real-ESRGAN (github.com/xinntao/Real-ESRGAN, BSD-3), realesrgan-ncnn-vulkan.exe, in thirdparty/realesrgan or $ESRGAN. The results are made from the game's files: never publish them.
A texture with a file texsrc/skip.txt line (first letters of its key) keeps the game's version; "KEY 0.4" there = only 40 % of the new detail."""
import sys, os, subprocess, shutil, struct, tempfile
from concurrent.futures import ThreadPoolExecutor
import numpy as np
from PIL import Image
IN, OUT, RAW, PAD, TOP, GRAIN = 'texsrc/_in', 'texsrc/_out', tempfile.gettempdir().replace('\\', '/') + '/gt5p_texraw', 16, int(os.environ.get('TOPSIZE', '1024')), float(os.environ.get('GRAIN', '0.6'))
EXE = os.environ.get('ESRGAN', 'thirdparty/realesrgan/realesrgan-ncnn-vulkan.exe')
def index(folders):
    T = {}
    for f in folders:
        for l in open(f + '/index.txt'):
            p = l.split()
            if min(int(p[1]), int(p[2])) >= 64 and max(int(p[1]), int(p[2])) <= 2048 and (p[7] == '7' or p[3] in ('85', '86', '87', '88')): T[p[0]] = dict(gamma=p[7] == '7', w=int(p[1]), h=int(p[2]), wrap=int(p[9], 16), src='%s/%s_%sx%s.rgba' % (f, p[0], p[1], p[2]))
    return T
def load(t): return np.fromfile(t['src'], np.uint8).reshape(t['h'], t['w'], 4)
def pad(a, wrap, n):   # repeating textures continue at the other side, so their seams stay invisible
    m = {1: 'wrap', 2: 'symmetric'}; e = [(0, 0)] * (a.ndim - 2)
    a = np.pad(a, [(0, 0), (n, n)] + e, m.get(wrap & 15, 'edge')); return np.pad(a, [(n, n), (0, 0)] + e, m.get(wrap >> 8 & 15, 'edge'))
def kind(t, a):
    """What the channels mean. C = colour picture (alpha apart when it carries a shape). Data is enlarged channel by channel: S = baked shadows and masks, N = bumps as x y z, G = bumps as x in rgb, y in alpha."""
    c = a.reshape(-1, 4).astype(np.float32); sd = c.std(0); mn = c.mean(0)
    if t['gamma']: return 'C', [3] if sd[3] > 12 else []
    grey = np.abs(c[:, 0] - c[:, 1]).mean() < 4 and np.abs(c[:, 1] - c[:, 2]).mean() < 4; al = [3] if sd[3] > 1.5 else []
    v = c[:, :3] / 127.5 - 1
    if mn[2] > 160 and abs(np.sqrt((v ** 2).sum(1)).mean() - 1) < .12: return 'N', [0, 1]
    if grey and abs(mn[0] - 128) < 12 and abs(mn[3] - 128) < 12 and al: return 'G', [0, 3]
    if ((c[:, :3] < 24) | (c[:, :3] > 231)).mean() > .7: return 'S', ([0] if grey else [0, 1, 2]) + al
    return '', []
def span(x): lo, hi = np.percentile(x, (.2, 99.8)); return float(lo), max(float(hi - lo), 8.)
def flat(a): return a[..., :3].reshape(-1, 3).std(0).max() < 1.5
def prep(folders):
    os.makedirs(IN, exist_ok=True); from collections import Counter; C = Counter()
    for key, t in index(folders).items():
        if max(t['w'], t['h']) * 2 > TOP * 2: C['large already'] += 1; continue
        a = load(t); k, ch = kind(t, a); C[k or 'left out'] += 1
        if k == 'C' and not flat(a): save(IN + '/%s.png' % key, pad(a[..., :3], t['wrap'], PAD))
        for c in ch:   # one channel as a grey picture with full contrast
            x = a[..., c].astype(np.float32); lo, d = span(x); save(IN + '/%s_%d.png' % (key, c), pad(np.repeat(np.clip((x - lo) * 255 / d, 0, 255).astype(np.uint8)[..., None], 3, 2), t['wrap'], PAD))
    print(dict(C), len(os.listdir(IN)), 'pictures')
def save(f, a): os.path.exists(f) or Image.fromarray(a).save(f)
def collect(B, R):   # moves finished results; a half-written one is thrown away
    ok = 0
    for f in os.listdir(R) if os.path.isdir(R) else []:
        try:
            with Image.open(B + '/' + f) as a, Image.open(R + '/' + f) as b: b.load(); good = (b.width, b.height) == (a.width * 4, a.height * 4)
        except OSError: good = False
        if good: os.replace(R + '/' + f, OUT + '/' + f); ok += 1
    return ok
def up(limit=10**9):
    os.makedirs(OUT, exist_ok=True); B, R = 'texsrc/_batch', 'texsrc/_res'; collect(B, R)
    todo = [f for f in sorted(os.listdir(IN)) if not os.path.exists(OUT + '/' + f)][:limit]; print(len(todo), 'to do', flush=True)
    for i in range(0, len(todo), 40):
        for d in (B, R): shutil.rmtree(d, ignore_errors=True); os.makedirs(d)
        for f in todo[i:i + 40]: shutil.copy(IN + '/' + f, B)
        r = subprocess.run([os.path.abspath(EXE), '-i', os.path.abspath(B), '-o', os.path.abspath(R), '-n', 'realesrgan-x4plus', '-s', '4', '-f', 'png'], capture_output=True, text=True)
        n = collect(B, R); print(i + n, 'done', '' if n == len(os.listdir(B)) else r.stderr[-300:], flush=True)
def rs(a, w, h, how):   # float resize per channel
    return np.stack([np.asarray(Image.fromarray(a[..., c].astype(np.float32), 'F').resize((w, h), how)) for c in range(a.shape[2])], 2)
def big(f, W, H, k):
    ai = np.asarray(Image.open('%s/%s.png' % (OUT, f)).convert('RGB')).astype(np.float32); return rs(ai, W * k, H * k, Image.BOX) if k != 4 else ai
def make(key, t, part):
    a = load(t); K, ch = kind(t, a); top = TOP * 2 if K == 'S' else TOP; m = max(t['w'], t['h']); k = 4 if m * 4 <= top else 2
    if m * k > top: return ''   # large enough already: the pack stays small
    w, h = t['w'], t['h']; P = pad(a, t['wrap'], PAD).astype(np.float32); W, H = P.shape[1], P.shape[0]
    base = rs(P, W * k, H * k, Image.BICUBIC); o = base.copy()
    def back(ai, src): return ai + rs(src - rs(ai, W, H, Image.BOX), W * k, H * k, Image.BICUBIC)   # same values as the original when looked at from a distance
    if K == 'C' and os.path.exists('%s/%s.png' % (OUT, key)): o[..., :3] = back(big(key, W, H, k), P[..., :3])
    for c in ch:
        lo, d = span(a[..., c].astype(np.float32)); o[..., c] = back(big('%s_%d' % (key, c), W, H, k)[..., :1] * d / 255 + lo, P[..., c:c + 1])[..., 0]
    o = np.clip(base * (1 - part) + o * part, 0, 255)[PAD * k:-PAD * k, PAD * k:-PAD * k]
    if K == 'S' and 0 in ch and 1 not in ch: o[..., 1] = o[..., 2] = o[..., 0]
    if K == 'G': o[..., 1] = o[..., 2] = o[..., 0]
    if K == 'N':
        n = o[..., :2] / 127.5 - 1
        if t['wrap'] & 15 == 1 and t['wrap'] >> 8 & 15 == 1 and a[..., :2].reshape(-1, 2).std(0).max() < 32: s = P[PAD:-PAD, PAD:-PAD, :2] / 127.5 - 1; s = s - s.mean((0, 1)); n = n + GRAIN * np.tile(s, (k, k, 1))   # tiling ground: its own grain once more, k times finer
        z = np.sqrt(np.clip(1 - (n ** 2).sum(2), .05, 1)); l = np.sqrt((n ** 2).sum(2) + z ** 2); o[..., 0] = (n[..., 0] / l + 1) * 127.5; o[..., 1] = (n[..., 1] / l + 1) * 127.5; o[..., 2] = (z / l + 1) * 127.5
    f = '%s/%s.raw' % (RAW, key); np.clip(o + .5, 0, 255).astype(np.uint8).tofile(f); return '%s %d %d %s\n' % (key, w * k, h * k, f)
def ready(key, t): K, ch = kind(t, load(t)); return K and (ch or os.path.exists('%s/%s.png' % (OUT, key))) and all(os.path.exists('%s/%s_%d.png' % (OUT, key, c)) for c in ch)
def pack(out, folders):
    S = [l.split() for l in open('texsrc/skip.txt')] if os.path.exists('texsrc/skip.txt') else []; shutil.rmtree(RAW, ignore_errors=True); os.makedirs(RAW)
    def one(kt):
        key, t = kt; p = next((float(s[1]) if len(s) > 1 else 0. for s in S if key.startswith(s[0])), 1.); return make(key, t, p) if p > 0 and ready(key, t) else ''
    T = list(index(folders).items()); E = []; N = 48; part = RAW + '/part.pak'; at = 0
    with open(out + '.data', 'wb') as D, ThreadPoolExecutor(6) as X:   # in portions: the unpacked pictures of one track are 3 GB
        for i in range(0, len(T), N):
            L = [l for l in X.map(one, T[i:i + N]) if l]; open(RAW + '/list.txt', 'w').writelines(L)
            if not L: continue
            r = subprocess.run([os.path.abspath('tools/texpackc.exe'), RAW + '/list.txt', part], capture_output=True, text=True); r.returncode and sys.exit(r.stdout + r.stderr)
            with open(part, 'rb') as f:
                n = struct.unpack('<8sII', f.read(16))[1]; e = [struct.unpack('<QQIHHHHI', f.read(32)) for _ in range(n)]; base = 16 + 32 * n; E += [(x[0], x[1] - base + at) + x[2:] for x in e]; shutil.copyfileobj(f, D, 1 << 24); at = D.tell()
            for l in L: os.remove(l.split(None, 3)[3].strip())
            print(i + len(T[i:i + N]), 'of', len(T), r.stdout.strip(), flush=True)
    with open(out + '.new', 'wb') as f, open(out + '.data', 'rb') as D:
        f.write(struct.pack('<8sII', b'GT5PTEX1', len(E), 0)); [f.write(struct.pack('<QQIHHHHI', x[0], x[1] + 16 + 32 * len(E), *x[2:])) for x in E]; shutil.copyfileobj(D, f, 1 << 24)
    os.remove(out + '.data'); os.replace(out + '.new', out); shutil.rmtree(RAW); print(len(E), 'textures,', os.path.getsize(out) >> 20, 'MB')
def export(track, secs=40):
    import time; sys.path.insert(0, 'tools'); D = os.environ.setdefault('RACE_DIR', 'racetest3'); os.environ.setdefault('SPAWN_DIR', D); os.environ['RACE_HUD_TIMEOUT'] = '60'; import gt5
    r = subprocess.run([sys.executable, 'tools/gt5.py', 'start', 'race', '--track', track, '--res=1', '--ssx=1', '--dxr=0', '--speedguard=0'], capture_output=True, text=True)
    if 'in the race' not in r.stdout: sys.exit('the race did not start: ' + r.stdout[-200:])
    os.environ['GT5_PID'] = open(D + '/pid.txt').read().strip(); f = os.path.abspath('texsrc/' + track); os.makedirs(f, exist_ok=True); gt5.cmd('texexport ' + f); gt5.cmd('pad C 60000 128 128'); time.sleep(float(secs)); gt5.cmd('quit')
    print(track, sum(1 for _ in open(f + '/index.txt')), 'textures')
if __name__ == '__main__':
    c, *a = sys.argv[1:] or ['']
    if c == 'prep': prep(a)
    elif c == 'export': export(*a)
    elif c == 'up': up(*map(int, a))
    elif c == 'pack': pack(a[0], a[1:])
    else: print(__doc__)
