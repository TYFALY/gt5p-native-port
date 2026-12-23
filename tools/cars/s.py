# s.py [keys] [wait]: press keys (names, comma separated; '-' none), wait, small screenshot -> screenshots/cars/_s.png. Refuses while PERF_LOCK exists.
import sys, os, time
sys.path.insert(0, 'tools'); import gt5
os.environ.setdefault('GT5_PID', open('racetest2/pid.txt').read().strip())
if os.path.exists('PERF_LOCK'): gt5.cmd('quit'); sys.exit('PERF_LOCK present: game closed')
if len(sys.argv) > 1 and sys.argv[1] != '-':
    for k in sys.argv[1].split(','): gt5.press(k, 5, 1.2)
time.sleep(float(sys.argv[2]) if len(sys.argv) > 2 else 2)
gt5.shot('screenshots/cars/_s.png', False, 1280); print('ok')
