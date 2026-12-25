"""DLSS pictures from one running race: python tools/dlsslab.py OUT [track] "dlss=0" "dlss=2" ...   -> OUT_0.png ... at full size, fps of each. Same car, a few seconds apart. KEEP=1 leaves the game open.
RACE_EXE, OPTS (start options) and GT5P_DLSSDIR (NVIDIA's files, default thirdparty/streamline/bin/x64) from the environment."""
import sys, os, re, time
W = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(W); sys.path.insert(0, 'tools'); D = os.environ.setdefault('RACE_DIR', 'racetest'); os.environ['SPAWN_DIR'] = D
if not os.path.exists(os.path.join(os.path.dirname(os.environ.get('RACE_EXE', 'recomp/build/gt5p.exe')), 'dlss')): os.environ.setdefault('GT5P_DLSSDIR', os.path.join(W, 'thirdparty', 'streamline', 'bin', 'x64'))
import gt5, spawn
out = sys.argv[1]; a = sys.argv[2:]; track = a.pop(0) if a and '=' not in a[0] else 'london'; t0 = time.time()
if not gt5.pids():
    spawn.menu(tuple(os.environ.get('OPTS', '--res=1440 --ssx=1 --ssy=2 --rtgi --grade=1 --carpaint=1 --speedguard=0 --shadowres=2 --cuberes=2 --texup=0 --texpack=0 --dlss=2').split() + ['--noini'])); spawn.race(track); time.sleep(4)
gt5.cmd('pad C 60000 128 128'); print('%.0f s: driving' % (time.time() - t0), flush=True)
for i, v in enumerate(a):
    for o in v.split(','): gt5.cmd(('knob ' + o[4:] if o[:4] == 'knob' else 'set ' + o).replace('=', ' '))
    time.sleep(2.5); f = [float(re.search(r'fps ([\d.]+)', gt5.cmd('status')).group(1)) for _ in range(4) if not time.sleep(.5)]
    gt5.shot('%s_%d.png' % (out, i)); print('%-28s %.0f fps' % (v, sum(f) / 4), flush=True)
if not os.environ.get('KEEP'): gt5.cmd('quit')
