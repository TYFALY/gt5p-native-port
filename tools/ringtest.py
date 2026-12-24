# Proof of the geometry ring fix (NOTES am): showroom cars with SPU thread 3 held back.  SPAWN_DIR=racetest3 python tools/ringtest.py 45 [game options, e.g. --ringold=1 --starve=1]
import sys, os, re, time; sys.path.insert(0, 'tools'); import gt5, jump, spawn
secs = float(sys.argv[1]); D = spawn.D; f = D + '/showroom.txt'
if os.path.exists(f): os.remove(f)
q = spawn.menu(('--res=1', '--ssx=2') + tuple(sys.argv[2:])); n = 0; t = 0
def log(): return open(D + '/game.log', 'rb').read()
def froze():   # a stall that recovers is a slow load, not a freeze: no picture for 12 s after the message
    if b'[STALL] flip' not in log(): return False
    e = time.time() + 12
    while time.time() < e:
        f = re.findall(rb'\[FPS\] ([0-9.]+)', log()[log().rfind(b'[STALL] flip'):])
        if any(float(x) > 0 for x in f): return False
        time.sleep(1)
    return True
try:
    spawn.showroom(); t = time.time()
    while time.time() - t < secs and not froze():
        for c in (1378, 1298, 1434, 1409, 1377, 1430):
            if time.time() - t > secs or froze(): break
            spawn.show(c); n += 1; time.sleep(4)
except (Exception, SystemExit) as e: print('stopped:', repr(e)[:120])
time.sleep(6 if not froze() and n < 3 else 0); L = log()
R = gt5.read(0x0119CA00, 80) if q in gt5.pids() else b''; import struct
u = [(struct.unpack('>4I', R[i:i + 16])) for i in range(0, len(R), 16)]
print(' '.join(sys.argv[2:]), '| cars', n, '| %.0f s' % (time.time() - t), '|', 'FROZE' if froze() else 'ran', '| rings enlarged', b'[RING]' in L, '| KB used now', [(x[2] - x[0]) // 1024 for x in u], 'of', [(x[1] - x[0]) // 1024 for x in u])
os.environ['GT5_PID'] = str(q); gt5.cmd('stop')
