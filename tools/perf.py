# Race benchmark: boots into High Speed Ring, holds the gas for 25 s and reports fps, GPU load and the busiest threads. Run from work/, nothing else running.
#   python tools/perf.py <name> [gt5p args...]      RACE_EXE=recomp/build_dev/gt5p.exe picks another build. Keeps racetest/perf_<name>.txt
# While it measures, quiet.txt in the run folder stops the debug readback of the picture (as in --play).
import sys, os, re, subprocess, time
name, args = sys.argv[1], sys.argv[2:]; d = os.environ.get('RACE_DIR', 'racetest'); q = d + '/quiet.txt'
if os.path.exists(q): os.remove(q)
env = dict(os.environ, GT5P_ARGS=' '.join(args)); r = subprocess.run([sys.executable, 'tools/race.py'], env=env, capture_output=True, text=True); print(r.stdout.strip().splitlines()[-1] if r.stdout else r.stderr)
if r.returncode: sys.exit(1)
def press(k, n): open(d + '/remote.txt', 'w').write('%d %s %d\n' % (time.time_ns() // 1000000 % 100000000, k, n))
try:
    open(q, 'w').close(); press('C', 3000); time.sleep(4); pos = os.path.getsize(d + '/game.log'); gpu = []
    for _ in range(12):
        o = subprocess.run(['nvidia-smi', '--query-gpu=utilization.gpu,memory.used', '--format=csv,noheader,nounits'], capture_output=True, text=True).stdout.split(','); gpu.append([int(x) for x in o]); time.sleep(1.8)
    log = open(d + '/game.log', 'rb').read()[pos:].decode(errors='replace')
finally: subprocess.run([sys.executable, 'tools/race.py', 'stop']); os.remove(q)
f = sorted(float(x) for x in re.findall(r'\[FPS\] ([0-9.]+)', log)); g = re.findall(r'\[GPROF\] (.*)', log); p = re.findall(r'\[RPROF\] (.*)', log)
s = '%s %s\nfps min %.0f p10 %.0f median %.0f max %.0f (%d s)  gpu %.0f%% %d MB\n%s\n%s' % (name, args, f[0], f[len(f) // 10], f[len(f) // 2], f[-1], len(f), sum(x[0] for x in gpu) / len(gpu), gpu[-1][1], '\n'.join(g[-3:]), '\n'.join(p[-3:]))
print(s); open(d + '/perf_%s.txt' % name, 'w').write(s + '\n')
