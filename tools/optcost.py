# What each picture option costs in a live race: drives, switches one option at a time, compares with the settings before and after it.
#   python tools/optcost.py <track> [car]     (RACE_EXE picks the build; release settings; closes the game)
# OPTS=none = only the frame rate, 20 s
import sys, os, re, subprocess, time
sys.path.insert(0, 'tools'); d = 'racetest'; os.path.exists(d + '/quiet.txt') and os.remove(d + '/quiet.txt'); g = [sys.executable, 'tools/gt5.py']
A = '--res=2 --ssx=2 --ssy=2 --texup --rtgi --fxaa --framegen=1 --shadowcmp=1 --speedguard=0'.split()
r = subprocess.run(g + ['start', 'race', '--track', sys.argv[1]] + (['--car', sys.argv[2]] if len(sys.argv) > 2 else []) + A, capture_output=True, text=True, env=dict(os.environ, RACE_HUD_TIMEOUT='60')); print(r.stdout.strip()[-300:])
if r.returncode or 'FAIL' in r.stdout: sys.exit('race not reached')
open(d + '/quiet.txt', 'w').close(); os.environ['GT5_PID'] = open(d + '/pid.txt').read().strip(); import gt5
def lg(): return open(d + '/game.log', 'rb').read().decode(errors='replace')
def span(s):
    n = len(lg()); u = []; e = time.time() + s
    while time.time() < e: u.append(int(subprocess.run('nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits', capture_output=True, text=True).stdout.split()[0])); time.sleep(.4)
    f = [float(x) for x in re.findall(r'\[FPS\] ([0-9.]+)', lg()[n:])][1:]; return f, sum(u) / len(u)
short = os.environ.get('OPTS') == 'none'; print(gt5.cmd('page') if 0 else '', end=''); gt5.cmd('pad C 6000 128 128'); time.sleep(1 if short else 16)
if short:
    f, u = span(21); print('fps', ' '.join('%.0f' % x for x in f)); print('mean %.1f min %.0f gpu %.0f%%' % (sum(f) / len(f), min(f), u))
    for l in [l for l in lg().splitlines() if 'GPROF]' in l][-9:]:
        m = re.search(r'frames (\d+) draws (\d+) \| draw (\d+)ms', l); a, b, c = map(int, m.groups()); print('  %4d draws per frame, %5.2f ms per frame, %.2f us per draw' % (b / a, c / a, 1000 * c / b))
    for l in [l for l in lg().splitlines() if 'RPROF]' in l][-3:]: print(l[:200])
    gt5.shot('screenshots/optcost.png', True); gt5.cmd('quit'); sys.exit()
for o, v in (('', 0), ('framegen', 0), ('rtgi', 0), ('ssx', 1), ('res', 1), ('texup', 0), ('shadows', 0), ('', 0)):
    old = re.search(o + r' ([0-9.]+)', gt5.cmd('get ' + o))[1] if o else None
    if o: gt5.cmd(f'set {o} {v}')
    f, u = span(5.5); print('%-10s fps %-34s mean %.1f  gpu %.0f%%' % (f'{o}={v}' if o else 'all on', ' '.join('%.0f' % x for x in f), sum(f) / max(1, len(f)), u), flush=True)
    if o: gt5.cmd(f'set {o} {old}')
print(re.sub(r'\n(?=\[)', '\n', '\n'.join([l[:230] for l in lg().splitlines() if 'PROF]' in l][-4:])))
gt5.cmd('trace "' + os.path.abspath(d + '/lon.bin') + '"') if '--trace' in sys.argv else None
w = subprocess.run([sys.executable, 'tools/waits.py', '60', '0.03'], capture_output=True, text=True).stdout; print(w[:1800]); gt5.cmd('quit')
