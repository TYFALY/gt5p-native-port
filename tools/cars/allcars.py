# python tools/cars/allcars.py [codes] : every car of the game (or these), spawned directly and turned, five angles each -> screenshots/cars/all/<code>_<0..4>.jpg, then tools/cars/allsheet.py
import sys, os, time, json; sys.path.insert(0, 'tools'); import gt5, jump, spawn
from PIL import Image
O = 'screenshots/cars/all'; os.makedirs(O, exist_ok=True); L = open(O + '/log.txt', 'a')
def log(*a): print(*a, flush=True); print(time.strftime('%H:%M:%S'), *a, file=L, flush=True)
def shot(f):
    b = os.path.abspath(O + '/_t.bmp'); r = gt5.cmd('shot "%s"' % b)
    if not r.startswith('saved'): raise RuntimeError(r)
    im = Image.open(b).convert('RGB'); im.save(f, quality=90); os.remove(b); return im
spawn.showroom(); N = spawn.cars(); json.dump(N, open(O + '/names.json', 'w'), ensure_ascii=False); C = sorted(N, key=lambda c: N[c]); log(len(C), 'cars')
ANG = (0, 60, 120, 180, 250); only = [int(x) for x in sys.argv[1:]]; bad = 0
def flips(): return int(gt5.status().split('flips')[1].split()[0])
def loaded(n=150, sec=6, cap=40):   # the game streams parts in per frame: on a busy PC a fixed wait photographs half a car (missing panels, black rims)
    f, t = flips(), time.time()
    while time.time() - t < cap and (time.time() - t < sec or flips() - f < n): time.sleep(0.3)
def ready(c):   # car view on screen, back out of a popup
    for i in range(6):
        p = jump.page()
        if p.endswith('CarColorSelectRoot'): return True
        if 'Popup' in p or 'Dialog' in p: gt5.press('circle', 4, 0.8)
        else: spawn.showroom(); spawn.show(c); time.sleep(1.5)
    return False
for i, c in enumerate(C):
    if (only and c not in only) or (not only and os.path.exists('%s/%d_4.jpg' % (O, c))): continue
    for t in range(3):
        try:
            spawn.showroom(); spawn.show(c); loaded()
            if not ready(c): raise RuntimeError('page ' + jump.page())
            for k, a in enumerate(ANG): spawn.scene('setModelRotation 0 %d 0' % a); time.sleep(0.2); shot('%s/_%d.jpg' % (O, k))
            if not jump.page().endswith('CarColorSelectRoot'): raise RuntimeError('left for ' + jump.page())
            for k in range(5): os.replace('%s/_%d.jpg' % (O, k), '%s/%d_%d.jpg' % (O, c, k))
            log(i, c, N[c]); break
        except (RuntimeError, OSError) as e:
            bad += 1; log('retry', c, N[c], repr(e)[:150]); time.sleep(1)
            if 'made no call' in str(e) or 'does not answer' in str(e):   # the menu script waits for a car load that never ends (NOTES am): a fresh game takes 15 s
                try: os.environ['GT5_PID'] = open(spawn.D + '/pid.txt').read().strip(); log('restarting the game'); gt5.cmd('stop')
                except (Exception, SystemExit): pass
                time.sleep(3); os.environ.pop('GT5_PID', None); os.path.exists(spawn.D + '/showroom.txt') and os.remove(spawn.D + '/showroom.txt')
            if bad > 15: log('GAVE UP'); sys.exit(1)
log('ALL DONE')
