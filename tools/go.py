"""One command from changed source to an answer, about 2 minutes on a free PC:
  python tools/go.py [track] [--quick] [--nobuild] [--sec 20] [-- game options]
builds the renderer dll and replays the saved frames, then boots straight into a race, photographs it while driving, prints the real fps together with what other programs used, looks for errors in the log.
--quick = no replays. --live only the race, --nobuild uses what is there. BUILD=folder (recomp/build_new), RACE_DIR=racetest. Exit code 1 = something failed. Pictures: screenshots/go.png, screenshots/check.png.
With another program on the graphics card it says so, and uses light picture settings if less than 4 GB of video memory are free: then the fps mean nothing."""
import sys, os, re, time, subprocess as sp
W = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(W); sys.path.insert(0, 'tools')
a = sys.argv[1:]; opts = a[a.index('--') + 1:] if '--' in a else []; a = a[:a.index('--')] if '--' in a else a
sec = int(a[a.index('--sec') + 1]) if '--sec' in a else 20; track = next((x for i, x in enumerate(a) if x[0] != '-' and a[i - 1] != '--sec'), 'london')
B = os.environ.get('BUILD', 'build_new'); D = os.environ.setdefault('RACE_DIR', 'racetest'); os.environ['SPAWN_DIR'] = D; exe = 'recomp/%s/gt5p.exe' % B; os.environ['RACE_EXE'] = exe; os.environ.pop('GT5_PID', None)
t0 = time.time(); bad = []
def say(*x): print('%4.0fs' % (time.time() - t0), *x, flush=True)
def fail(x): bad.append(x); say('FAILED:', x)
if '--nobuild' not in a:
    r = sp.run(['sh', 'devdll.sh'], cwd='recomp', env=dict(os.environ, OUT=B), capture_output=True, text=True); o = r.stdout + r.stderr
    if 'dev dll ok' not in o: fail('build'); print('\n'.join(l for l in o.splitlines() if 'error' in l)[:1500]); sys.exit(1)
    say('built')
if '--quick' not in a and '--live' not in a:
    r = sp.run([sys.executable, 'tools/check.py'], capture_output=True, text=True); L = r.stdout.splitlines(); same = sum(l.rstrip().endswith('same') for l in L)
    say('saved frames: %d same' % same); [fail(l) for l in L if 'CHANGED' in l or 'fail' in l.lower()]
    if not same: fail('no frame could be compared')
import gt5, spawn
if gt5.pids(): say('a game is already open, not started another'); sys.exit(1)
load, used, tot = (int(v) for v in sp.run('nvidia-smi --query-gpu=utilization.gpu,memory.used,memory.total --format=csv,noheader,nounits', capture_output=True, text=True).stdout.split(','))
light = tot - used < 4000; busy = load > 25 or sp.run([sys.executable, 'tools/freepc.py'], capture_output=True).returncode
base = '--res=1 --ssx=1 --texup=0 --texpack=0 --shadowres=2 --cuberes=2' if light else '--res=2 --ssx=2 --ssy=2 --texup --texpack=1 --shadowres=4 --cuberes=4'
say('graphics card %d %% busy, %d MB free%s' % (load, tot - used, ': LIGHT SETTINGS' if light else ''))
spawn.menu(tuple((base + ' --rtgi --fxaa --dxr=1 --grade=1 --carpaint=1 --speedguard=0 --noini').split() + opts)); say('menu')
spawn.race(track); say('driving in', track); gt5.cmd('pad C 60000 128 128'); F = []
for i in range(sec): time.sleep(1); F.append(float(re.search(r'fps ([\d.]+)', gt5.cmd('status')).group(1)))
gt5.shot('screenshots/go.png'); S = sorted(F); say('fps mean %.1f lowest %.1f%s' % (sum(F) / len(F), S[0], '  NOT VALID, other programs were using the PC' if busy or light else ''))
gt5.cmd('quit'); log = open(D + '/game.log', 'rb').read().decode('latin1'); e = [l for l in log.splitlines() if re.search(r'\[CRASH|FPOP|compile failed|DEVICE_REMOVED|table is full', l)]
[fail(l[:200]) for l in e[:5]]; say('OK' if not bad else '%d problem(s)' % len(bad)); sys.exit(bool(bad))
