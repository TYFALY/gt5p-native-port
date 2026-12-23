# film.py name [n] [gap]: n full-size shots of the running showroom car, gap s apart -> screenshots/cars/name_K.png, sheet -> screenshots/cars/_film.png
import sys, os, time
sys.path.insert(0, 'tools'); import gt5
from PIL import Image
os.environ.setdefault('GT5_PID', open('racetest2/pid.txt').read().strip())
name, n, gap = sys.argv[1], int(sys.argv[2]), float(sys.argv[3])
S = Image.new('RGB', (3 * 640, (n + 2) // 3 * 360))
for i in range(n):
    if os.path.exists('PERF_LOCK'): gt5.cmd('quit'); sys.exit('PERF_LOCK present: game closed')
    f = gt5.shot('screenshots/cars/%s_%d.png' % (name, i))
    S.paste(Image.open(f).resize((640, 360), Image.LANCZOS), (i % 3 * 640, i // 3 * 360))
    time.sleep(gap)
S.save('screenshots/cars/_film.png'); print('ok')
