# capcar.py [brand index] [car index] [out.cap]: boot to a dealership car's 3D view and capture one frame (default: NSX, when its broken blue lamps are in view).
# Offline renderer work on a car then uses tools/rp.py. Uses the navigation helpers of walk.py (everything above its main part).
import sys, os, glob, shutil, time
src = open('tools/cars/walk.py', encoding='utf-8').read(); exec(src[:src.index('\nP = json.load')])
b, c, out = (int(sys.argv[1]) if len(sys.argv) > 1 else 0), (int(sys.argv[2]) if len(sys.argv) > 2 else 0), (sys.argv[3] if len(sys.argv) > 3 else 'racetest/nsx.cap')
def blue(im): a = np.array(im, int); r, g, b = a[..., 0], a[..., 1], a[..., 2]; return int((((b > 180) & (r < 60) & (g < 60)) | ((g > 150) & (r < 70) & (b < 70)) | ((r > 160) & (b > 160) & (g < 60))).sum())   # pure blue / green / magenta: a lamp showing its normal map
r = subprocess.run(['sh', 'tools/cars/boot.sh'], capture_output=True, text=True); print((r.stdout + r.stderr).strip().splitlines()[-1][:200], flush=True)
if 'game running' not in r.stdout: sys.exit(1)
try:
    to_grid()
    want = C + '/brand_%02d.png' % b   # picture of the brand's name on the grid, saved by walk.py
    if os.environ.get('ANY'): pass   # ANY=1: whatever brand is lit first
    elif os.path.exists(want):
        w = Image.open(want).convert('RGB'); f = lambda im: np.abs(np.array(im.crop(BOX).convert('L'), int) - np.array(w.convert('L'), int)).mean()
        for k in ['', 'left', 'left', 'left', 'up', 'left', 'left', 'right', 'right', 'right', 'down', 'left', 'left']:
            if k: move(wait('grid', 16), k)
            v = f(wait('grid', 16, 1)); print('brand match', round(v, 1), flush=True)
            if v < 8: break
        else: raise RuntimeError('brand not found')
    else:
        for _ in range(b // 2): move(wait('grid', 16, 2), 'right')
        if b % 2: move(wait('grid', 16, 3), 'down')
    go('cross', 'page')
    if len(sys.argv) > 1 or os.environ.get('FILM') and not os.environ.get('PAGE'): go('cross', 'panel')
    for _ in range(c): press('right', 2.5)
    if len(sys.argv) > 1 or os.environ.get('FILM') and not os.environ.get('PAGE'): go('cross', 'view', 2)
    best = 0
    if os.environ.get('FILM'):   # FILM=n: only take n pictures 1.5 s apart -> screenshots/cars/film.png
        n = int(os.environ['FILM']); S = Image.new('RGB', (4 * 960, (n + 3) // 4 * 540))
        for i in range(n): im = shot(C + '/film_%02d.png' % i); print(i, 'odd', blue(im), flush=True); S.paste(im.resize((960, 540)), (i % 4 * 960, i // 4 * 540)); time.sleep(1.5)
        S.save('screenshots/cars/film.png'); sys.exit()
    old = set(glob.glob('racetest2/frame*.cap'))
    prev = 0
    for i in range(80):
        im = shot(C + '/_t.png'); n, last = blue(im), prev; prev = n; print(n, end=' ', flush=True)
        if min(n, last) > 120 or (len(sys.argv) > 1 and i == 1):   # stop the game on this view, look again (the camera may just have cut), capture the next frame
            cmd('pause'); im = shot(C + '/_t.png'); n = blue(im); print('paused: blue', n, flush=True)
            if n > 120 or len(sys.argv) > 1:
                im.save('screenshots/cars/cap_live.png'); print(cmd('capture'))
                for k in range(5): cmd('step 1'); time.sleep(0.3); shot(C + '/step_%d.png' % k)   # what the live game showed for the captured frame
                break
            cmd('resume')
        time.sleep(0.4)
    size = -1
    for i in range(60):
        time.sleep(1.5); new = set(glob.glob('racetest2/frame*.cap')) - old
        if new:
            f = new.copy().pop(); s = os.path.getsize(f)
            if s == size and s > 4e8: shutil.move(f, out); print('captured', out, s); break
            size = s
finally:
    try: small().save(C + '/_last.png')
    except Exception as e: print(e)
    print(cmd('quit'))
