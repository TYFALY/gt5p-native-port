# bisect.py: wait for a view where pure-blue lamp pixels show, pause, bisect which draw paints them (skip draw + step). Writes screenshots/cars/bisect_*.png
import sys, os, time, re
sys.path.insert(0, 'tools'); import gt5
from PIL import Image
import numpy as np
os.environ.setdefault('GT5_PID', open('racetest2/pid.txt').read().strip())
def check():
    if os.path.exists('PERF_LOCK'): gt5.cmd('quit'); sys.exit('PERF_LOCK present: game closed')
def shot(n='_b'):
    a = np.array(Image.open(gt5.shot('screenshots/cars/%s.png' % n))).astype(int)[200:1900]
    r, g, b = a[..., 0], a[..., 1], a[..., 2]; return int(((b > 150) & (r < 90) & (g < 90)).sum())
def step(): gt5.cmd('step 1'); time.sleep(0.4)
for i in range(90):
    check()
    if shot() > 8000:
        gt5.cmd('pause'); gt5.cmd('skip clear'); step(); base = shot('bisect_base'); print('paused', base)
        if base > 8000: break
        gt5.cmd('resume')
    time.sleep(0.5)
else: sys.exit('no rear view')
def count(lo, hi):
    check(); gt5.cmd('skip draw %d %d' % (lo, hi)); step(); return shot()
nd = int(re.search(r'draws (\d+)', gt5.cmd('status'))[1])
lo, hi = 0, nd
print('base', base, 'draws', nd)
while hi - lo > 1:
    m = (lo + hi) // 2; a = count(lo, m - 1); b = count(m, hi - 1); print(lo, m, hi, a, b)
    if a < b: hi = m
    else: lo = m
    if min(a, b) > base * 0.7: break
print('range', lo, hi - 1, 'count', count(lo, hi - 1)); shot('bisect_skipped')
gt5.cmd('skip clear'); gt5.cmd('resume')
o = gt5.cmd('draws %d %d' % (max(0, lo - 2), hi - lo + 4)); open('screenshots/cars/bisect_draws.txt', 'w').write(o); print(o[:2500])
