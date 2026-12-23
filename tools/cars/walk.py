# walk.py [first_brand_index]: from a running game (or boots one) photograph every dealership car -> screenshots/cars/NNN/{name.png,0..4.jpg}.
# View only: Cross is pressed only on the brand grid / brand page / car list, never in the 3D car view (that leads to buying).
# Honors PERF_LOCK (quits the game, waits, reboots). Progress in screenshots/cars/progress.json; log screenshots/cars/walk.log
import sys, os, time, json, subprocess, glob
sys.path.insert(0, 'tools'); import gt5
from PIL import Image, ImageChops, ImageFilter
import numpy as np
C = 'screenshots/cars'; SPD = 3.0   # game clock during the walk (debug command speed)
import jump
def log(*a):
    s = ' '.join(str(x) for x in a); print(s, flush=True); open(C + '/walk.log', 'a').write(time.strftime('%H:%M:%S ') + s + '\n')
class Locked(Exception): pass
def check():
    if os.path.exists('PERF_LOCK'): raise Locked
def pid(): return int(open('racetest2/pid.txt').read())
def cmd(s): return gt5.cmd(s, pid())
def shot(path=None):
    check(); os.environ['GT5_PID'] = str(pid())
    return Image.open(gt5.shot(path or C + '/_w.png')).convert('RGB')
def small():   # raw picture, no PNG
    check(); f = os.path.abspath(C + '/_w.bmp'); r = cmd('shot "%s"' % f)
    if not r.startswith('saved'): raise RuntimeError(r.strip())
    im = Image.open(f).convert('RGB').resize((1280, 720), Image.BILINEAR); os.remove(f); return im
def press(k, after=1.2):
    check(); os.environ['GT5_PID'] = str(pid()); gt5.press(k, 5, 0.1); time.sleep(after / SPD)
def hp(im, box):
    g = im.crop(box).convert('L'); a = np.array(g, float) - np.array(g.filter(ImageFilter.BoxBlur(3)), float)
    return a - a.mean()
def corr(a, b): d = (a * a).sum() * (b * b).sum(); return float((a * b).sum() / d ** 0.5) if d > 0 else 0
def ref(n): return Image.open(C + '/ref_%s.png' % n).convert('RGB').resize((1280, 720), Image.BILINEAR)
PANEL, PAGE, VIEW, GRID = (100, 222, 270, 246), (515, 628, 625, 650), (103, 80, 372, 120), (103, 80, 362, 120)
R = {'panel': (PANEL, hp(ref('panel'), PANEL)), 'page': (PAGE, hp(ref('page'), PAGE)), 'view': (VIEW, hp(ref('view'), VIEW)), 'grid': (GRID, hp(ref('page'), GRID))}
def pg():
    try: return jump.page(pid()).split('::')[-1]
    except (RuntimeError, OSError, ValueError, IndexError): return ''
ON = {'DealerTopRoot': ('panel', 'page'), 'CarColorSelectRoot': ('view',), 'DealerSelectRoot': ('grid',)}   # the game says which page it is on, the picture which part of it is ready
def state(im):
    for n in ON.get(pg(), ()):
        if corr(hp(im, R[n][0]), R[n][1]) > 0.5: return n
def wait(want, timeout=20, settle=1.5):
    t = time.time()
    while time.time() - t < timeout:
        if state(small()) == want:
            time.sleep(settle / SPD); im = small()
            if state(im) == want: return im
        time.sleep(0.2)
    return None
def go(key, want, tries=3):
    for i in range(tries):
        press(key); im = wait(want, 16)
        if im: return im
        if key == 'cross' and state(small()) in ('grid', 'page'): press('right'); press('left')   # pressed while the page opened
    small().save(C + '/stuck.png'); raise RuntimeError('did not reach %s after %s (state %s)' % (want, key, state(small())))
def same(a, b, box): return np.abs(np.array(a.crop(box).convert('L'), int) - np.array(b.crop(box).convert('L'), int)).mean() < 3 if a else False
def brandcrop(im): return corr_img(im, (480, 572, 800, 622))
def corr_img(im, box): return hp(im, box)
NAME = (80, 436, 590, 466)
def boot():
    while True:
        q = 0
        while q < 12:
            q = 0 if os.path.exists('PERF_LOCK') else q + 1; time.sleep(5)
        r = subprocess.run(['sh', 'tools/cars/boot.sh'], capture_output=True, text=True); log('boot:', (r.stdout + r.stderr).strip().splitlines()[-1][:200])
        if 'game running' in r.stdout: return
def _ic(im): g = im.resize((480, 270)).convert('L').crop((214, 197, 266, 254)); a = np.array(g, float) - np.array(g.filter(ImageFilter.BoxBlur(4)), float); a = a[6:51, 6:46]; return a - a.mean()
ARC = _ic(Image.open('tools/ui_ref/arcade.png').convert('RGB'))
def to_grid():   # the idle menu fades out and the first press only wakes it: line up on Arcade first, then four to the right
    for t in range(4):
        for k in range(16):
            if corr(_ic(small()), ARC) > 0.6: break
            press('left' if t % 2 else 'right', 1.0)
        for k in range(4):   # each press must change the lit icon: on a busy PC presses get lost
            was = _ic(small())
            for r in range(4):
                press('right', 1.3)
                if corr(_ic(small()), was) < 0.6: break
        small().save(C + '/_menu.png'); press('cross', 5); im = wait('grid', 15)
        if im: return im
        small().save(C + '/stuck.png'); log('to_grid: no dealership grid, try', t + 1); press('circle', 4)
    raise RuntimeError('no dealership grid')
BOX = (470, 570, 810, 625)
def move(g, key):
    for i in range(3):
        press(key, 2); n = wait('grid', 16)
        if not same(g, n, BOX): return True
    return False
def walk_brand(b, done):
    go('cross', 'page'); go('cross', 'panel')
    for _ in range(done): press('right', 1.5)
    prev = None; first = None; c = done
    while True:
        time.sleep(0.8 / SPD); p = wait('panel', 10, 0.5)
        name = p.crop(NAME)
        if prev is not None and (same(prev, p, NAME) or same(first, p, NAME)): break
        d = C + '/%02d_%02d' % (b, c); os.makedirs(d, exist_ok=True); p.crop((80, 225, 600, 466)).save(d + '/name.png')
        go('cross', 'view', 2)
        for i in range(6):
            shot(d + '/_t.png').save(d + '/%d.jpg' % i, quality=90); time.sleep(2.8 / SPD)
        os.remove(d + '/_t.png'); log('car', d)
        prev = p; first = first or p
        for i in range(6):   # leave the car view, but never the brand page below it
            if pg() != 'CarColorSelectRoot': break
            press('circle', 2)
            t = time.time()
            while pg() == 'CarColorSelectRoot' and time.time() - t < 3: time.sleep(0.2)
        if not wait('panel', 12):
            if state(small()) == 'page': go('cross', 'panel'); [press('right', 1.5) for _ in range(c)]   # the car list closed: open it again on the same car
            elif not wait('panel', 8): raise RuntimeError('lost after car view, on ' + pg())
        c += 1; P['car'] = c; save()
        press('right', 2)
        if same(p, wait('panel', 10, 1.0), NAME): press('right', 2.5)
    go('circle', 'page'); go('circle', 'grid')
def save(): json.dump(P, open(C + '/progress.json', 'w'))
P = json.load(open(C + '/progress.json')) if os.path.exists(C + '/progress.json') else {'brand': 0, 'car': 0}
if len(sys.argv) > 1: P = {'brand': int(sys.argv[1]), 'car': 0}
errors = 0; fresh = False
while errors < 4:
    try:
        check()
        try: ok = state(small()) == 'grid' and not fresh
        except Exception: ok = False
        if not ok:
            try: cmd('quit')
            except Exception: pass
            time.sleep(2); q = jump.boot('racetest2', os.environ.get('CAR_ARGS', '--res=2 --ssx=2 --ssy=2 --texup --rtgi --fxaa').split(), os.environ.get('CAR_EXE', 'recomp/build/gt5p.exe'))
            if not jump.wait('ArcadeProject::TopRoot', 90, q): raise RuntimeError('no main menu')
            time.sleep(1.5); jump.goto('DealerSelectRoot', q); cmd('speed %d' % (100 * SPD))
            if not wait('grid', 20): raise RuntimeError('no dealership grid')
            log('boot: straight to the dealership, pid', q)
            for _ in range(P['brand'] // 2): move(wait('grid', 16, 2), 'right')
            if P['brand'] % 2: move(wait('grid', 16, 3), 'down')
        fresh = False
        while True:
            b = P['brand']; g = wait('grid', 16); brand = g.crop((470, 570, 810, 625)); brand.save(C + '/brand_%02d.png' % b)
            walk_brand(b, P['car'])
            P = {'brand': b + 1, 'car': 0}; save()
            g = wait('grid', 16, 3)
            moved = move(g, 'down') if b % 2 == 0 else (move(g, 'up') and move(wait('grid', 16), 'right'))
            if not moved: log('ALL DONE, brands', b + 1); cmd('quit'); sys.exit()
    except Locked:
        log('PERF_LOCK: closing game'); fresh = True
        try: cmd('quit')
        except Exception: pass
        while os.path.exists('PERF_LOCK'): time.sleep(5)
    except (RuntimeError, OSError, AttributeError) as e:
        errors += 1; fresh = True; log('error', repr(e), P)
        try: Image.open(C + '/_w.png').resize((640, 360)).save(C + '/stuck.png')
        except Exception: pass
try: cmd('quit')
except Exception: pass
log('GAVE UP')
