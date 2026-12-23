# Compact timeline of a game.log: file-load runs (R first last), new threads (T), joins (J), with the flip they happened at.
#   python tools/loadseq.py a.log [b.log ...]   one log: whole timeline; several: which load runs are not in all of them
import re, sys
def seq(f):
    o = []; fl = 0; last = None
    for m in re.finditer(r'flip (\d+) colA|read fd \w+ pos ([0-9A-F]{8}) nfull \w+ n ([0-9A-F]{6})|\[KERNEL\] thread (\w+) "([^"]+)"|\[JOIN\] tid (\w+)', open(f, 'rb').read().decode('latin1')):
        if m[1]: fl = int(m[1])
        elif m[2]:
            if m[3] == '000900': continue
            p = int(m[2], 16)
            if last is not None and 0 <= p - last <= 0x40000 and o[-1][1][0] == 'R': o[-1][2] = m[2]
            else: o.append([fl, 'R ' + m[2], m[2]])
            last = p
        elif m[4]: o.append([fl, 'T ' + ':'.join(m[5].split(':')[:2]), ''])
        else: o.append([fl, 'J ' + m[6], ''])
    return o
L = {f: seq(f) for f in sys.argv[1:]}
if len(L) == 1:
    for r in L[sys.argv[1]]: print(*r)
else:
    S = {f: {r[1] for r in s if r[1][0] == 'R'} for f, s in L.items()}; al = set.intersection(*S.values())
    for f, s in L.items(): print('==', f, len(s), 'last flip', s[-1][0]); print('  ', [(r[0], r[1][2:]) for r in s if r[1][0] == 'R' and r[1] not in al][:60])
