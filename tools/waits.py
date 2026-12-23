# What the busy guest threads wait for: samples `threads` of a running game n times and adds up states.   python tools/waits.py [samples] [gap s]
import sys, time, collections as C; sys.path.insert(0, 'tools'); import gt5
n = int(sys.argv[1]) if len(sys.argv) > 1 else 80; gap = float(sys.argv[2]) if len(sys.argv) > 2 else 0.04
T = C.defaultdict(C.Counter); long = C.Counter()
for _ in range(n):
    for l in gt5.cmd('threads').splitlines():
        p = l.split()
        if len(p) < 3: continue
        if p[1] == 'running': ch = l.split('chain')[-1].split(); k = 'RUN ' + ' '.join(ch[-5:-1][::-1][:3])
        else:
            ms = int(p[p.index('for') + 1]) if 'for' in p else 0
            if ms > 200: long[p[0]] += 1
            ch = l.split('chain')[-1].split(); k = p[1] + ' ' + (l.split('args')[1].split()[0] if 'args' in l else '') + ' < ' + ' '.join(ch[:5])
        T[p[0]][k] += 1
    time.sleep(gap)
for t, c in sorted(T.items()):
    if long[t] > n * 0.8: continue
    print(t, ' | '.join('%d%% %s' % (v * 100 // n, k) for k, v in c.most_common(5)))
