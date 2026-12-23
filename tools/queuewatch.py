# Samples the two geometry job queues of a running game and reports empty slots with filled slots behind them (NOTES am).
# SPAWN_DIR=racetest2 python tools/queuewatch.py 40
import sys, time, struct, collections; sys.path.insert(0, 'tools'); import gt5
secs = float(sys.argv[1]); t = time.time(); n = 0; holes = collections.Counter(); last = {}; mx = 0
while time.time() - t < secs:
    for b in (0x40017b00, 0x4001fb80):
        d = gt5.read(b + 0x80, 0xC00); e = struct.unpack('>%dQ' % (len(d) // 8), d); n += 1
        full = [i for i, x in enumerate(e) if x]
        if not full: continue
        mx = max(mx, full[-1] + 1)
        for i in range(full[-1]):
            if not e[i]: holes[(b, i)] += 1; last[(b, i)] = ('%016x' % e[i - 1], '%016x' % e[i + 1], full[-1] + 1)
print(n, 'samples, longest queue %x' % mx, '| holes:', [('%08x' % b, '%x' % i, c, last[(b, i)]) for (b, i), c in holes.most_common(12)])
