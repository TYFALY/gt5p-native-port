# map/drive the UI of a live game in work/racetest, one contact-sheet frame per press.
#   python tools/ui.py start           boot (autopress for 14 s), leave the game running, pid in racetest/pid.txt
#   python tools/ui.py O:3 C:5 L:1.5   press key, wait secs, photograph; sheet -> screenshots/ui.png   (N:3 = just wait)
#   X=buttons,lt,rt,lx,ly,rx,ry:secs = hold a virtual XInput state (racetest/xinput.txt), X=off:secs releases it
#   python tools/ui.py stop            kill the game this tool started
import sys, os, time, subprocess, shutil
from PIL import Image, ImageDraw
d = 'racetest'
def grab():
    for _ in range(10):
        try: b = open(d + '/last.bin', 'rb').read()
        except OSError: time.sleep(0.1); continue
        for w, h, pt in ((1280, 720, 0x2000), (1920, 1080, 0x2000), (1920, 1080, 0x1E00), (1280, 1080, 0x1400)):
            if len(b) == pt * h:
                a, r, g, bl = Image.frombytes('RGBA', (w, h), b, 'raw', 'RGBA', pt).split(); return Image.merge('RGB', (r, g, bl))
        time.sleep(0.1)
def press(k, frames=5): open(d + '/remote.txt', 'w').write('%d %s %d\n' % (time.time_ns() // 1000000 % 100000000, k, frames))
if sys.argv[1] == 'start':
    shutil.copy('texdump/autopress.txt', d + '/autopress.txt')
    for f in ('remote.txt', 'xinput.txt'):
        if os.path.exists(d + '/' + f): os.remove(d + '/' + f)
    p = subprocess.Popen([os.path.abspath('recomp/build/gt5p.exe'), '--time=900', '--mute', '--wav'] + os.environ.get('GT5P_ARGS', '').split(), cwd=d, stdout=open(d + '/game.log', 'w'), stderr=subprocess.STDOUT, creationflags=8)
    open(d + '/pid.txt', 'w').write(str(p.pid)); time.sleep(14); os.remove(d + '/autopress.txt'); print('pid', p.pid)
elif sys.argv[1] == 'stop':
    subprocess.run(['taskkill', '/F', '/PID', open(d + '/pid.txt').read()])
else:
    steps = sys.argv[1:]; n = len(steps); C = min(n, 4)
    S = Image.new('RGB', (C * 482, (n + C - 1) // C * 286), (0, 90, 0)); D = ImageDraw.Draw(S)
    for i, s in enumerate(steps):
        k, w = s.rsplit(':', 1)
        if k.startswith('X='):                     # virtual XInput pad: X=buttons,lt,rt,lx,ly,rx,ry (xinput.txt); X=off removes it
            if k == 'X=off':
                if os.path.exists(d + '/xinput.txt'): os.remove(d + '/xinput.txt')
            else: open(d + '/xinput.txt', 'w').write(' '.join(k[2:].split(',')) + '\n')
        elif k != 'N': press(k)
        time.sleep(float(w)); im = grab(); x, y = i % C * 482, i // C * 286
        if im: S.paste(im.resize((480, 270)), (x, y + 14))
        D.text((x + 3, y + 1), f'{i} {s}', fill=(255, 255, 0))
    S.save('screenshots/ui.png')
