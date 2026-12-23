# A/B renderer options on saved captures, all in parallel, one sheet.
#   python tools/ab.py racetest/race,racetest/cockpit "" "NOFIX=e" "--shadowcmp"     -> screenshots/ab.png (rows = captures, columns = variants)
# A variant is a space-separated list: NAME=value sets GT5P_NAME, --x is passed to gt5p.exe, old= uses recomp/build_old/gt5p.exe.
import sys, os, subprocess, re
from concurrent.futures import ThreadPoolExecutor
from PIL import Image, ImageDraw, ImageStat
caps = sys.argv[1].split(','); vs = sys.argv[2:] or ['']
def run(job):
    i, c, j, v = job; d = os.path.abspath(f'rp_ab_{i}_{j}'); os.makedirs(d, exist_ok=True); o = d + '/replay_out.bin'
    if os.path.exists(o): os.remove(o)
    env = dict(os.environ); args = []; exe = 'recomp/build/gt5p.exe'
    for t in v.split():
        if t.startswith('--'): args.append(t)
        elif t == 'old=': exe = 'recomp/build_old/gt5p.exe'
        else: k, x = t.split('=', 1); env['GT5P_' + k] = x
    r = subprocess.run([os.path.abspath(exe), f'--replay=../{c}.cap', *args], cwd=d, env=env, capture_output=True, timeout=150)
    open(d + '/log.txt', 'wb').write(r.stdout + r.stderr)
    try: b = open(o, 'rb').read()
    except OSError: return i, j, None
    for w, h, pt in ((1280, 720, 0x2000), (1920, 1080, 0x2000), (1920, 1080, 0x1E00), (1280, 1080, 0x1400)):
        if len(b) == pt * h:
            _, r, g, bl = Image.frombytes('RGBA', (w, h), b, 'raw', 'RGBA', pt).split(); im = Image.merge('RGB', (r, g, bl)); im.save(d + '/out.png'); return i, j, im
    return i, j, None
W, H = 800, 450; S = Image.new('RGB', (len(vs) * W, len(caps) * (H + 18)), (40, 40, 40)); D = ImageDraw.Draw(S)
with ThreadPoolExecutor(4) as ex:
    for i, j, im in ex.map(run, [(i, c, j, v) for i, c in enumerate(caps) for j, v in enumerate(vs)]):
        t = f'{caps[i]}  [{vs[j]}]'
        if im: S.paste(im.resize((W, H)), (j * W, i * (H + 18) + 18)); t += '  mean ' + ' '.join('%.0f' % x for x in ImageStat.Stat(im).mean)
        else: t += '  FAILED'
        print(t); D.text((j * W + 4, i * (H + 18) + 3), t, fill=(255, 255, 120))
S.save('screenshots/ab.png')
