# Boot the game in work/<dir> and drive it to an Arcade single race at Daytona, then press Start on the grid.
#   python tools/torace.py dir [extra gt5p args...]     (game keeps running; log in <dir>/game.log, --time default 420)
import sys, os, time, subprocess, shutil
d = sys.argv[1]
os.makedirs(d, exist_ok=True)
shutil.copy('texdump/autopress.txt', d + '/autopress.txt')
if os.path.exists(d + '/remote.txt'): os.remove(d + '/remote.txt')
extra = sys.argv[2:]
if not any(a.startswith('--time') for a in extra): extra.append('--time=420')
log = open(d + '/game.log', 'w')
p = subprocess.Popen([os.path.abspath('recomp/build/gt5p.exe')] + extra, cwd=d, stdout=log, stderr=log,
                     creationflags=0x00000008)
print('pid', p.pid)
time.sleep(75)
os.remove(d + '/autopress.txt')
def press(k, wait):
    open(d + '/remote.txt', 'w').write('%d %s 5\n' % (time.time_ns() // 1000000 % 100000000, k))
    time.sleep(wait)
def shot(n): subprocess.run([sys.executable, 'tools/shot2png.py', d + '/last.bin', 'screenshots/%s_%s.png' % (d, n)], stdout=subprocess.DEVNULL)
for k, w in [('N', 2), ('O', 2), ('O', 2), ('O', 4), ('O', 6), ('C', 10), ('C', 3),
             ('L', 1.5), ('L', 1.5), ('L', 1.5), ('L', 1.5), ('L', 1.5), ('L', 1.5)]: press(k, w)
shot('menu')
for k, w in [('C', 12), ('R', 4), ('C', 12), ('C', 12), ('C', 25), ('C', 8)]: press(k, w)
shot('grid')
press('C', 25)
shot('start')
