"""Clean photos for the README, without instruments: python tools/photo.py OUT "track|car" ...  Env RACE_EXE, RACE_DIR, SPAWN_DIR; RES=2 (4K), N = photos of the intro, M = photos while driving.
OUT/<track>_g#.jpg = cars on the grid, _i# = race intro, _d# = driving in the chase view; OUT/sheet.jpg shows them all."""
import os, sys, time; sys.path.insert(0, 'tools'); import gt5, jump, spawn
from PIL import Image, ImageDraw
D = os.environ['RACE_DIR']; O = sys.argv[1]; os.makedirs(O, exist_ok=True); L = []; F = D + '/fg_b.bmp'
def shot(n):
    if os.path.exists(F): os.remove(F)
    gt5.cmd('fgshot'); e = time.time() + 6; z = -1
    while time.time() < e:
        time.sleep(0.05); y = os.path.getsize(F) if os.path.exists(F) else -1
        if y > 54 and y == z: break
        z = y
    else: print('no photo', n); return None
    im = Image.open(F).convert('RGB'); f = '%s/%s.png' % (O, n); im.save(f, compress_level=1); L.append((n, im.resize((640, 360), Image.LANCZOS))); return im
def mean(im, b): return im.crop([int(v * im.width / 1920) for v in b]).resize((1, 1), 4).getpixel((0, 0))
spawn.menu(('--mute', '--nofps', '--res=' + os.environ.get('RES', '2'), '--framegen=1')); gt5.cmd('knob 9 5'); N, M = int(os.environ.get('N', 6)), int(os.environ.get('M', 5))
try:
    for k, a in enumerate(sys.argv[2:]):
        t, c = (a.split('|') + [None])[:2]; t0 = time.time()
        if k: gt5.cmd('pad N 1 128 128'); time.sleep(1); spawn.leave()
        spawn.race(t, c or None); n = t[:4] + str(k)
        for i in range(N): shot('%s_i%d' % (n, i)); time.sleep(float(os.environ.get('GAP', 0.05)))
        time.sleep(1.5); gt5.cmd('pad C 60000 128 128'); time.sleep(3)
        for v in range(int(os.environ.get('V', 4))):   # the views, one after another
            shot('%s_v%d' % (n, v)); gt5.cmd('pad CE 6 128 128'); time.sleep(0.5); gt5.cmd('pad C 60000 128 128'); time.sleep(0.3)
        for v in range(int(os.environ.get('CHASE', 0))): gt5.cmd('pad CE 6 128 128'); time.sleep(0.5); gt5.cmd('pad C 60000 128 128'); time.sleep(0.3)
        for i in range(M): shot('%s_d%d' % (n, i)); time.sleep(0.6)
        print(a, '%.0f s' % (time.time() - t0), flush=True)
finally:
    gt5.cmd('quit'); S = Image.new('RGB', (4 * 480, (len(L) + 3) // 4 * 270))
    for i, (n, im) in enumerate(L): im = im.resize((480, 270)); ImageDraw.Draw(im).text((4, 4), n, fill=(0, 255, 0)); S.paste(im, (i % 4 * 480, i // 4 * 270))
    S.save(O + '/sheet.jpg', quality=90)
