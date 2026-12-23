# grab.py [out.cap] [seconds]: attach to the game in racetest2, wait until a lamp shows pure blue/green/magenta, pause on that view and capture it
import sys, os, glob, shutil, time
src = open('tools/cars/capcar.py', encoding='utf-8').read(); w = open('tools/cars/walk.py', encoding='utf-8').read(); exec(w[:w.index('\nP = json.load')]); i = src.index('def blue(im)'); exec(src[i:src.index('\n', i)])
out = sys.argv[1] if len(sys.argv) > 1 else 'racetest/nsx.cap'; t = time.time(); lim = float(sys.argv[2]) if len(sys.argv) > 2 else 60; old = set(glob.glob('racetest2/frame*.cap')); hit = False
while time.time() - t < lim and not hit:
    n = blue(shot(C + '/_t.png')); print(n, end=' ', flush=True)
    if n > 120:
        cmd('pause'); im = shot(C + '/_t.png'); hit = blue(im) > 120
        if hit: im.save('screenshots/cars/cap_live.png'); print(cmd('capture'), cmd('step 4'))
        else: cmd('resume')
    time.sleep(0.5)
size = -1
while hit and time.time() - t < lim + 40:
    time.sleep(1); new = set(glob.glob('racetest2/frame*.cap')) - old
    if new:
        f = list(new)[0]; s = os.path.getsize(f)
        if s == size and s > 4e8: time.sleep(1); shutil.move(f, out); print('captured', out, s); break
        size = s
cmd('resume')
