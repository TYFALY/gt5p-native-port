# python tools/cars/car.py BRAND CAR [seconds,seconds..] [game options]: boot, jump to the dealership, open that car's 3D view at normal speed, photograph it after those times -> screenshots/cars/_car.png; the game stays open
import sys, os, time; sys.path.insert(0, 'tools'); import gt5, jump
from PIL import Image
sys.argv, A = [sys.argv[0], '--lib'], sys.argv[1:]
src = open('tools/cars/walk.py', encoding='utf-8').read().split('P = json.load')[0]; exec(compile(src, 'walk.py', 'exec'))
b, c = int(A[0]), int(A[1]); T = [float(x) for x in (A[2] if len(A) > 2 else '3,8,15').split(',')]
q = pid()
try: here = jump.page(q)
except Exception: here = ''
if here.endswith('::TopRoot'): jump.goto('DealerSelectRoot', q)
elif not here.endswith('DealerSelectRoot'):
    q = jump.boot('racetest2', A[3:] or ['--res=1', '--ssx=2'], os.environ.get('CAR_EXE', 'recomp/build/gt5p.exe'))
    if not jump.wait('ArcadeProject::TopRoot', 60, q): sys.exit('no main menu')
    time.sleep(1.5); jump.goto('DealerSelectRoot', q)
os.environ['GT5_PID'] = str(q); SPD = 1.0; wait('grid', 20)
for _ in range(b // 2): move(wait('grid', 16, 1), 'right')
if b % 2: move(wait('grid', 16, 1), 'down')
go('cross', 'page'); go('cross', 'panel')
for _ in range(c): press('right', 1.5)
go('cross', 'view', 2); t = time.time(); I = []
for x in T: time.sleep(max(0, x - (time.time() - t))); I.append(small().resize((960, 540)))
S = Image.new('RGB', (964 * min(2, len(I)), 544 * ((len(I) + 1) // 2)))
for i, im in enumerate(I): S.paste(im, (i % 2 * 964, i // 2 * 544))
S.save('screenshots/cars/_car.png'); print('ok, pid', q, jump.page(q))
