# hits.py A.bin [B.bin] [--grep addrfile]: per-function entry counts from gt5p.exe --hits=N.
#  one file: top 60 functions. two files: functions that ran in A but never in B (and the reverse), with a string hint.
import sys, struct, collections, re
def load(p):
    d = open(p, 'rb').read(); n = len(d) // 4; a = struct.unpack('<%dI' % n, d)
    return {0x10000 + 4 * i: v for i, v in enumerate(a) if v}
hint = collections.defaultdict(list)
for line in open('ghidra_export/strrefs.txt', encoding='utf-8', errors='replace'):
    m = re.match(r'([0-9a-f]{8}) \S+ \S+ "(.*)"', line)
    if m and m.group(1) != '00000000' and len(hint[int(m.group(1), 16)]) < 2: hint[int(m.group(1), 16)].append(m.group(2)[:50])
def show(rows, title):
    print('==', title, len(rows))
    for a, v in rows[:80]: print('%08x %9d  %s' % (a, v, ' | '.join(hint.get(a, []))))
A = load(sys.argv[1])
if len(sys.argv) < 3: show(sorted(A.items(), key=lambda x: -x[1]), 'top')
else:
    B = load(sys.argv[2])
    show(sorted(((a, v) for a, v in A.items() if a not in B), key=lambda x: -x[1]), 'only in ' + sys.argv[1])
    show(sorted(((a, v) for a, v in B.items() if a not in A), key=lambda x: -x[1]), 'only in ' + sys.argv[2])
