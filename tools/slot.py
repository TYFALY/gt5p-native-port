# Queue for this PC (16 GB memory): python tools/slot.py game|perf|build <command...>
#   game  = the command starts a game or replay: two at a time      perf = speed measurement: alone, nothing else runs      build = compiler: one at a time, not during perf
# Waits for its turn, runs the command, returns its exit code. Locks vanish with the process. The command must close its game before it ends.
import sys, os, time, msvcrt, subprocess
D = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '.slots'); os.makedirs(D, exist_ok=True)
def take(n):
    f = open(os.path.join(D, n), 'a+'); f.seek(0)
    try: msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1); return f
    except OSError: f.close(); return None
kind, cmd = sys.argv[1], sys.argv[2:]; want = {'game': [['g0'], ['g1']], 'perf': [['g0', 'g1', 'b0']], 'build': [['b0']]}[kind]; t = time.time(); held = None; gate = None
while not held:
    if not gate: gate = take('gate')   # first come, first served: a waiting measurement is not overtaken
    if gate:
        for w in want:
            h = [];
            for n in w:
                x = take(n)
                if not x: break
                h.append(x)
            if len(h) == len(w): held = h; break
            for x in h: x.close()
    if held: break
    if time.time() - t > 3000: sys.exit('slot: no turn within 50 minutes')
    if kind == 'game' and gate: pass
    time.sleep(.5)
gate and gate.close()
if time.time() - t > 2: print('slot: waited %.0f s' % (time.time() - t), flush=True)
sys.exit(subprocess.run(cmd).returncode)
