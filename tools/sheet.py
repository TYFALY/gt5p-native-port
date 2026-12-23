# usage: python tools/sheet.py [pictures=24] [seconds between=12] [out.png] -- contact sheet of a running game over the debug channel (does not disturb a soak)
import sys, time, os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gt5; from PIL import Image
n, gap, out = int((sys.argv + ['24'])[1]) if len(sys.argv) > 1 else 24, float(sys.argv[2]) if len(sys.argv) > 2 else 12, sys.argv[3] if len(sys.argv) > 3 else 'screenshots/live_sheet.png'
S = Image.new('RGB', (6 * 322, (n + 5) // 6 * 182)); t = 'screenshots/_film%d.png' % os.getpid()
for i in range(n):
    try: S.paste(Image.open(gt5.shot(t, False, 960)).convert('RGB').resize((320, 180), Image.LANCZOS), (i % 6 * 322, i // 6 * 182)); S.save(out)
    except (RuntimeError, OSError) as e: print(i, e)
    time.sleep(gap)
os.path.exists(t) and os.remove(t)
