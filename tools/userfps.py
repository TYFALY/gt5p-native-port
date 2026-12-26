"""Speed of a race start with the settings of the build folder's own gt5p.ini (what the player really gets), first 30 s after the start, shaders built meanwhile.
   RACE_EXE=folder/gt5p.exe python -u tools/userfps.py TRACK [game options]"""
import sys, os, re, time; sys.path.insert(0, 'tools'); os.environ.setdefault('RACE_DIR', 'racetest'); os.environ.setdefault('SPAWN_DIR', os.environ['RACE_DIR'])
import ctypes as C, threading, subprocess; import gt5, spawn; D = os.environ['RACE_DIR']; exe = os.path.dirname(os.environ['RACE_EXE']); pak = exe + '/shadercache.pak'
if os.popen('tasklist').read().lower().count('gt5p.exe'): sys.exit('NOT VALID: a gt5p.exe is running')
def fps(): return [float(x) for x in re.findall(r'\[FPS\] ([\d.]+)', open(D + '/game.log', errors='ignore').read().replace('\0', ''))]
K = C.windll.kernel32; K.OpenProcess.restype = C.c_void_p
def handle(): return C.c_void_p(K.OpenProcess(0x1600, 0, int(open(D + '/pid.txt').read())))   # query + set information
def busy(h):   # seconds of processor time so far: everything, this game
    i, a, u, x, y, k, m = (C.c_uint64() for _ in range(7)); K.GetSystemTimes(C.byref(i), C.byref(a), C.byref(u)); K.GetProcessTimes(h, C.byref(x), C.byref(y), C.byref(k), C.byref(m)); return (a.value + u.value - i.value) / 1e7, (k.value + m.value) / 1e7
def load(n):
    h = handle(); o = []; p = busy(h)
    if os.environ.get('PRIO'): assert K.SetPriorityClass(h, int(os.environ['PRIO'], 16))
    if os.environ.get('TRACE'): threading.Timer(6, lambda: gt5.cmd('trace ut.bin 2500')).start()
    W = [subprocess.Popen([sys.executable, '-c', 'import time\ne=time.time()+%d\nwhile time.time()<e: pass' % n]) for _ in range(int(os.environ.get('LOAD', 0)))]   # LOAD=8: eight busy programs beside the game; they end by themselves
    for _ in range(n): time.sleep(1); q = busy(h); g = q[1] - p[1]; o.append((g, q[0] - p[0] - g)); p = q
    return o
def card():   # what other programs make the graphics card do before the game starts
    v = [int(os.popen('nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits').read()) for _ in range(6) if not time.sleep(.3)]; return sum(v) / 6
print('graphics card before the start: %.0f %% busy' % card(), ' '.join(sys.argv[2:]), flush=True)
spawn.menu(tuple(sys.argv[2:])); a = os.path.getsize(pak); spawn.race(sys.argv[1]); gt5.cmd('pad C 60000 128 128'); n = len(fps()); L = load(30); v = sorted(fps()[n:]); r = fps()[n:]
print('%-9s %-13s mean %.1f  worst 5 s %.1f  under 50: %d of %d s  shaders built %.0f MB  game %.1f cores, others %.1f (worst %.1f)  | %s' % (os.path.basename(exe), sys.argv[1], sum(r) / len(r), sum(v[:5]) / 5, sum(x < 50 for x in r), len(r), (os.path.getsize(pak) - a) / 1e6, sum(x[0] for x in L) / len(L), sum(x[1] for x in L) / len(L), max(x[1] for x in L), ' '.join('%d' % x for x in r)), flush=True); print('   others: ' + ' '.join('%.1f' % x[1] for x in L), flush=True); gt5.cmd('quit')
for i in range(20):
    if 'gt5p.exe' not in os.popen('tasklist').read().lower(): break
    time.sleep(.5)
