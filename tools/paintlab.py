"""Car paint in seconds: replays captures with a shader text that is not compiled into the game.  (run from work/)
python tools/paintlab.py OUT paint.hlsl[,other.hlsl|-] [cap ...] [-- game options]     '-' = without, '+' = as built in; one row per capture, one column per text; CROP=x0,y0,x1,y1 (fractions) zooms"""
import sys, os, subprocess
from concurrent.futures import ThreadPoolExecutor
from PIL import Image
a = sys.argv[1:]; opt = ['--res=2', '--ssx=2', '--ssy=2']
if '--' in a: i = a.index('--'); opt += a[i + 1:]; a = a[:i]
out, texts, caps = a[0], a[1].split(','), a[2:] or ['racetest/nsx.cap']; exe = os.path.abspath(os.environ.get('RACE_EXE', 'recomp/build_new/gt5p.exe'))
def one(j):
    n, cap, t = j; d = os.path.abspath('rp_check_paint%d' % n); os.makedirs(d, exist_ok=True); e = dict(os.environ); x = ['--carpaint=0'] if t == '-' else ['--carpaint=1']; t in '-+' or e.update(GT5P_PAINT=os.path.abspath(t)); o = d + '/replay_out.bin'; os.path.exists(o) and os.remove(o)
    r = subprocess.run([exe, '--replay=../' + cap, *x, *opt], cwd=d, capture_output=True, env=e, timeout=110); bad = [l for l in r.stdout.decode(errors='replace').splitlines() if 'error' in l.lower()]; bad and print(cap, t, *bad[:4], sep='\n')
    b = open(o, 'rb').read(); pt = 0x2000
    for w, h in ((1280, 720), (1920, 1080)):
        if len(b) == pt * h: _, R, G, B = Image.frombytes('RGBA', (w, h), b, 'raw', 'RGBA', pt).split(); return Image.merge('RGB', (R, G, B))
J = [(i * len(texts) + k, c, t) for i, c in enumerate(caps) for k, t in enumerate(texts)]
with ThreadPoolExecutor(int(os.environ.get('WORKERS', 3))) as ex: P = list(ex.map(one, J))
c = os.environ.get('CROP'); P = [p.crop([int(float(v) * p.size[i & 1]) for i, v in enumerate(c.split(','))]) if c else p for p in P]
w = 1900 // len(texts); hs = w * P[0].size[1] // P[0].size[0]; S = Image.new('RGB', (w * len(texts), hs * len(caps)))
for i, p in enumerate(P): S.paste(p.resize((w - 4, hs - 4), Image.LANCZOS), (i % len(texts) * w, i // len(texts) * hs))
S.save(out); print(out)
