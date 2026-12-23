# Frame rate over the first seconds of a race (the hardest part: full grid of cars), nothing else running.  python tools/startfps.py <seconds> [options...]
# RACE_EXE picks the build. Prints fps per second and the renderer's waits; closes the game.
import sys, os, re, subprocess, time
n = int(sys.argv[1]); d = 'racetest'; os.path.exists(d + '/quiet.txt') and os.remove(d + '/quiet.txt'); e = dict(os.environ, RACE_HUD_TIMEOUT='60'); g = [sys.executable, 'tools/gt5.py']
r = subprocess.run(g + ['start', 'race'] + sys.argv[2:], capture_output=True, text=True, env=e); print(r.stdout.strip().splitlines()[-1])
if r.returncode or 'FAIL' in r.stdout: sys.exit('race not reached')
open(d + '/quiet.txt', 'w').close()   # as in --play: no copy of every picture for debug screenshots
import threading; load, others = [], set(); mine = open(d + '/pid.txt').read().strip(); on = [1]
def watch():   # graphics card load, and other copies of the game that would spoil the numbers
    while on:
        u = subprocess.run('nvidia-smi --query-gpu=utilization.gpu,memory.used --format=csv,noheader,nounits', capture_output=True, text=True).stdout.split(','); load.append((int(u[0]), int(u[1])))
        for l in subprocess.run('tasklist /fi "imagename eq gt5p.exe" /fo csv /nh', capture_output=True, text=True).stdout.splitlines():
            q = l.split('","'); len(q) > 1 and q[1] != mine and others.add(q[1])
        time.sleep(1.5)
threading.Thread(target=watch, daemon=True).start()
pos = os.path.getsize(d + '/game.log'); subprocess.run(g + ['steer', '0', '1', '2400'], capture_output=True); time.sleep(n * 0.3); w = subprocess.run([sys.executable, 'tools/waits.py', '80', '0.03'], capture_output=True, text=True).stdout if os.environ.get('WAITS') else ''; time.sleep(n * 0.4 if w else n * 0.7)
on.clear(); sys.path.insert(0, 'tools'); import gpufree; oth = gpufree.others()
log = open(d + '/game.log', 'rb').read()[pos:].decode(errors='replace'); subprocess.run(g + ['quit'], capture_output=True); os.remove(d + '/quiet.txt')
f = [float(x) for x in re.findall(r'\[FPS\] ([0-9.]+)', log)]; print('fps', ' '.join('%.0f' % x for x in f)); print('mean %.1f  seconds under 50: %d of %d' % (sum(f) / len(f), sum(x < 50 for x in f), len(f)))
for x in re.findall(r'\[GPROF\] (.*)', log)[::3]: print(x[:150])
for x in re.findall(r'\[RPROF\] (.*)', log)[::3]: print(x[:150])
print(w)
print('gpu load %', ' '.join(str(x[0]) for x in load), '| video memory MB', max(x[1] for x in load)); others and print('NOT VALID: other games were running:', *others)
oth and print('NOT VALID: other programs were using the graphics card:', oth)
