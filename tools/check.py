# Renderer regression check: replay every saved capture with the current build, show all of them on one sheet, flag what changed.
#   python tools/check.py          -> screenshots/check.png + per-frame "same" / "CHANGED"
#   python tools/check.py --bless  -> accept the current output as the new baseline
import sys, os, subprocess, time, shutil
from concurrent.futures import ThreadPoolExecutor
from PIL import Image, ImageChops, ImageStat, ImageDraw
caps = ['texdump/frame6022', 'texdump/frame0780', 'texdump/frame1000', 'texdump2/frame0965',
        'racetest/race', 'racetest/cockpit', 'racetest/bad_view']
os.makedirs('screenshots/baseline', exist_ok=True)
def run_dir(d):
    out = {}
    for c in [c for c in caps if c.startswith(d + '/')]:
        n = c.split('/')[1]
        if os.path.exists(d + '/replay_out.bin'): os.remove(d + '/replay_out.bin')
        subprocess.run([os.path.abspath('recomp/build/gt5p.exe'), f'--replay={n}.cap'], cwd=d, capture_output=True, timeout=120)
        try: b = open(d + '/replay_out.bin', 'rb').read()
        except OSError: out[n] = None; continue
        for w, h, pt in ((1280, 720, 0x2000), (1920, 1080, 0x2000), (1920, 1080, 0x1E00), (1280, 1080, 0x1400)):
            if len(b) == pt * h:
                _, r, g, bl = Image.frombytes('RGBA', (w, h), b, 'raw', 'RGBA', pt).split(); out[n] = Image.merge('RGB', (r, g, bl)).resize((640, 360)); break
    return out
t0 = time.time(); res = {}
with ThreadPoolExecutor(3) as ex:
    for o in ex.map(run_dir, sorted({c.split('/')[0] for c in caps})): res.update(o)
S = Image.new('RGB', (3 * 644, (len(caps) + 2) // 3 * 382), (40, 40, 40)); D = ImageDraw.Draw(S)
for i, c in enumerate(caps):
    n = c.split('/')[1]; im = res.get(n); base = f'screenshots/baseline/{n}.png'
    if im is None: st = 'REPLAY FAILED'
    elif '--bless' in sys.argv or not os.path.exists(base): im.save(base); st = 'baseline saved'
    else:
        diff = sum(ImageStat.Stat(ImageChops.difference(im, Image.open(base))).mean) / 3; st = 'same' if diff < 0.5 else f'CHANGED ({diff:.1f})'
    print(f'{n}  {st}'); x, y = i % 3 * 644, i // 3 * 382
    if im: S.paste(im, (x, y + 20))
    D.text((x + 4, y + 4), f'{n}  {st}', fill=(255, 90, 90) if 'CH' in st or 'FAIL' in st else (120, 255, 120))
S.save('screenshots/check.png'); print('%.1f s  -> screenshots/check.png' % (time.time() - t0))
