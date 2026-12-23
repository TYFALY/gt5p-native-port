# usage: python tools/stall.py [seconds=120] [run folder] -- watches a running game; when no frame arrives for 3 s it saves threads + log tail to <folder>/stall_N.txt (several samples)
import sys, time, os, re; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gt5
end = time.time() + float(sys.argv[1] if len(sys.argv) > 1 else 120); d = sys.argv[2] if len(sys.argv) > 2 else 'racetest'; last = None; since = time.time(); n = 0
while time.time() < end:
    try:
        pid = int(open(d + '/pid.txt').read()); f = int(re.search(r'flips (\d+)', gt5.cmd('status', pid, 3))[1])
        if f != last: last, since = f, time.time()
        elif time.time() - since > 3 and n < 8:
            open(d + '/stall_%d.txt' % n, 'w').write('flip %d, standing for %.0f s\n%s\n%s' % (f, time.time() - since, gt5.cmd('threads', pid, 3), gt5.log(30, None, pid))); print('stall at flip %d, %.0f s -> stall_%d.txt' % (f, time.time() - since, n), flush=True); n += 1; time.sleep(3)
    except (RuntimeError, OSError, ValueError, TypeError): last = None; since = time.time()
    time.sleep(0.5)
print('done,', n, 'samples')
