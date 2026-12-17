# drive a running gt5p.exe: python tools/drive.py dir out_name "KEYS[:flips]" wait "KEYS[:flips]" wait ...
# KEYS as in pad.cpp remote_tok (N = no press); wait = seconds after it. Writes screenshots/<out_name>.png at the end.
import sys, time, subprocess, os
d, name, seq = sys.argv[1], sys.argv[2], sys.argv[3:]
p = d + '/remote.txt'
for k, w in zip(seq[::2], seq[1::2]):
    if k != 'N':
        k, _, f = k.partition(':')
        open(p, 'w').write('%d %s %s\n' % (time.time_ns() // 1000000 % 100000000, k, f or '5'))
    time.sleep(float(w))
for _ in range(5):
    if subprocess.run([sys.executable, 'tools/shot2png.py', d + '/last.bin', 'screenshots/%s.png' % name], stdout=subprocess.DEVNULL).returncode == 0: break
    time.sleep(0.3)
