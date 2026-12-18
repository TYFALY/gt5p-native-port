import re
# Boot the game and get into an Arcade race (High Speed Ring), hands-off. Looks at the screen (last.bin) and moves on as soon
# as each screen appears; references are in tools/ui_ref/. Run from work/.
#   python tools/race.py             boot -> race, game left running (Cross = gas; drive with tools/drive.py racetest ...)
#   python tools/race.py --cap 15    ...then drive 15 s, capture a frame for --replay, save screenshots/race.png, kill the game
#   --sound plays through the speakers (muted otherwise; audio always goes to racetest/audio.wav), --rec records SPU blocks
#   python tools/race.py --menu      stop on the main menu with Arcade lit (then ui.py R:2 C:3 ... to reach other modes)
#   python tools/race.py stop        kill the game this tool started
import sys, os, time, subprocess, shutil, glob
from PIL import Image, ImageChops
d = os.environ.get('RACE_DIR', 'racetest')   # RACE_DIR=racetest2 runs a second game alongside
tag = '' if d == 'racetest' else d + '_'
def stop():
    subprocess.run(['taskkill', '/F', '/PID', open(d + '/pid.txt').read()], capture_output=True)
if sys.argv[1:2] == ['stop']: stop(); sys.exit()
def grab():
    try: b = open(d + '/last.bin', 'rb').read()
    except OSError: return None
    for w, h, pt in ((1280, 720, 0x2000), (1920, 1080, 0x2000), (1920, 1080, 0x1E00), (1280, 1080, 0x1400)):
        if len(b) == pt * h:
            a, r, g, bl = Image.frombytes('RGBA', (w, h), b, 'raw', 'RGBA', pt).split(); return Image.merge('RGB', (r, g, bl)).resize((480, 270))
    return None
S = {  # screen -> (crop of a label in 480x270, brightness threshold)
    'tip': ((212, 65, 268, 79), 110), 'arcade': ((222, 230, 258, 248), 115), 'track': ((383, 38, 436, 56), 130),
    'mode': ((246, 234, 302, 249), 140), 'options': ((208, 26, 274, 39), 115), 'hud': ((18, 11, 53, 24), 200),
    'hsr': ((165, 212, 330, 230), 80)}   # track screen with High Speed Ring highlighted (name under the tiles)
def mask(im, box, t): return im.crop(box).convert('L').point(lambda v: 255 if v > t else 0).convert('1')
ref = {n: mask(Image.open('tools/ui_ref/%s.png' % ('track' if n == 'hsr' else n)).convert('RGB'), *S[n]) for n in S}
icon = lambda im: list(im.convert('L').crop((220, 203, 260, 248)).tobytes())
iref = icon(Image.open('tools/ui_ref/arcade.png'))
def on(n, im):
    if im is None: return False
    if n == 'arcade':                                                # the label pulses: match the icon by correlation instead
        a, b = icon(im), iref; k = len(a); ma, mb = sum(a) / k, sum(b) / k
        va, vb = sum((x - ma) ** 2 for x in a), sum((y - mb) ** 2 for y in b)
        return va > 0 and sum((x - ma) * (y - mb) for x, y in zip(a, b)) / (va * vb) ** 0.5 > 0.6
    m, r = mask(im, *S[n]), ref[n]
    i = ImageChops.logical_and(m, r).histogram()[-1]; u = ImageChops.logical_or(m, r).histogram()[-1]
    return u > 0 and i / u > (0.4 if n == 'hsr' else 0.55)   # the track name pulses
def press(k, frames=5): open(d + '/remote.txt', 'w').write('%d %s %d\n' % (time.time_ns() // 1000000 % 100000000, k, frames))
t0 = time.time()
film = [0] if '--film' in sys.argv else None
def until(n, key=None, every=4.0, timeout=90, first=0.0):
    start = time.time(); nxt = start + first
    while time.time() - start < timeout:
        if p.poll() is not None: sys.exit(f'FAIL: game exited (code {p.returncode}) waiting for {n}, see {d}/game.log')
        im = grab()
        if film and im is not None and time.time() >= film[0]:   # --film: a frame every 3 s while waiting -> screenshots/film_NNN.png
            im.save('screenshots/%sfilm_%03d.png' % (tag, int(time.time() - t0))); film[0] = time.time() + 3
        if on(n, im): print('%6.1fs  %s' % (time.time() - t0, n), flush=True); return
        if key and time.time() >= nxt and im is not None and (im.convert('L').getextrema()[1] > 60 or os.environ.get('RACE_PRESS_BLACK')):   # not on a black loading frame
            press(key); nxt = time.time() + every
        time.sleep(0.15)
    im = grab(); im and im.save('screenshots/' + tag + 'race_stuck.png'); stop()
    sys.exit(f'FAIL: never reached {n}; what it was showing: screenshots/race_stuck.png')
for f in ('remote.txt', 'last.bin', 'capture.txt', 'xinput.txt'):
    if os.path.exists(f'{d}/{f}'): os.remove(f'{d}/{f}')
if os.path.exists(d + '/autopress.txt'): os.remove(d + '/autopress.txt')   # blind presses are what opened News -> the PSN dialog loop
soak = float(sys.argv[sys.argv.index('--soak') + 1]) if '--soak' in sys.argv else 0   # --soak S: hold gas S seconds, then check the log
p = subprocess.Popen([os.path.abspath('recomp/build/gt5p.exe'), '--time=%d' % (soak + 400 if soak else 900), '--wav'] + ([] if '--sound' in sys.argv else ['--mute']) + (['--spurec'] if '--rec' in sys.argv else []) + os.environ.get('GT5P_ARGS', '').split(), cwd=d, stdout=open(d + '/game.log', 'w'), stderr=subprocess.STDOUT, creationflags=8)
open(d + '/pid.txt', 'w').write(str(p.pid))
if '--explore' in sys.argv: print('booting, pid', p.pid); sys.exit()
tip = False; lim = time.time() + 55                                  # a new game shows a tip dialog; a saved game boots to the attract screen
while time.time() < lim and not tip:
    if p.poll() is not None: sys.exit(f'FAIL: game exited (code {p.returncode}) at boot, see {d}/game.log')
    tip = on('tip', grab()); time.sleep(0.2)
print('%6.1fs  %s' % (time.time() - t0, 'tip' if tip else 'no tip (saved game: attract screen, R leaves it)'), flush=True)
gone = None if tip else 0; nxt = time.time() + 0.6; lim = time.time() + 30      # the first press can be dropped: press O until the tip stays gone
while tip and (gone is None or time.time() - gone < 1.2):
    if time.time() > lim: stop(); sys.exit('FAIL: the tip dialog would not close')
    if on('tip', grab()):
        gone = None
        if time.time() >= nxt: press('O'); nxt = time.time() + 1.5
    elif gone is None: gone = time.time()
    time.sleep(0.15)
lim = time.time() + 60; n = 0
while True:                                                          # walk right until Arcade is lit; rewind if we overshot
    for _ in range(7):
        im = grab()
        if on('arcade', im): break
        time.sleep(0.15)
    if on('arcade', im):                                             # last.bin lags a little: only trust it once the menu has settled
        time.sleep(1.2)
        if on('arcade', grab()): print('%6.1fs  arcade' % (time.time() - t0), flush=True); break
        press('L'); time.sleep(1.0); continue
    if time.time() > lim: im and im.save('screenshots/' + tag + 'race_stuck.png'); stop(); sys.exit('FAIL: could not select Arcade; see screenshots/race_stuck.png')
    if on('tip', im): press('O'); time.sleep(0.8); continue
    n += 1
    if n % 9: press('R')
    else:
        for _ in range(10): press('L'); time.sleep(0.45)
if '--menu' in sys.argv: print('on the main menu (Arcade lit); game running, pid %d' % p.pid); sys.exit()   # explore from here with ui.py
if '--track' in sys.argv:                                            # --track N: Nth track from the left (0 HSR, 1 Daytona, 2 Fuji, 3 Suzuka, 4 Eiger, ...)
    press('C'); time.sleep(6.0)                                       # Arcade -> Track Select; the cursor starts on the last track used
    def seen():                                                       # the label pulses and last.bin lags: look at a few frames
        for _ in range(10):
            if on('hsr', grab()): return True
            time.sleep(0.2)
        return False
    for _ in range(9):
        if seen(): break
        press('L'); time.sleep(2.5)
    else: im = grab(); im and im.save('screenshots/' + tag + 'race_stuck.png'); stop(); sys.exit('FAIL: could not move to High Speed Ring on Track Select')
    print('%6.1fs  track select, HSR' % (time.time() - t0), flush=True)
    for _ in range(int(sys.argv[sys.argv.index('--track') + 1])): press('R'); time.sleep(2.5)
    time.sleep(1.0); im = grab(); im and im.save('screenshots/' + tag + 'race_track.png')
until('hud', 'C', every=1.3, timeout=float(os.environ.get('RACE_HUD_TIMEOUT', 150)))   # slow loads with --cores=4                                # every default from here on is what we want
if '--cap' in sys.argv:
    secs = float(sys.argv[sys.argv.index('--cap') + 1])
    press('C', int(secs * 60)); time.sleep(secs)
    before = set(glob.glob(d + '/frame*.cap')); open(d + '/capture.txt', 'w').close()
    for _ in range(120):
        new = set(glob.glob(d + '/frame*.cap')) - before
        if new: break
        time.sleep(0.5)
    time.sleep(3); im = grab(); im and im.save('screenshots/race.png'); stop(); time.sleep(1)
    if new: os.replace(new.pop(), d + '/race.cap'); new = {d + '/race.cap'}   # one capture, overwritten each run (~500 MB)
    print('%6.1fs  captured %s  (screenshots/race.png)' % (time.time() - t0, ', '.join(new) or 'NOTHING'))
else: print('in the race after %.0f s; game running, pid %d' % (time.time() - t0, p.pid))
if soak:
    end = time.time() + soak; last = None; same = 0
    for f in glob.glob('screenshots/' + tag + 'soak_*.png'): os.remove(f)
    while time.time() < end:
        if p.poll() is not None: sys.exit(f'FAIL: game exited (code {p.returncode}) during the soak, see {d}/game.log')
        press('C', 60 * 35); time.sleep(30)
        im = grab(); b = im.tobytes() if im else None
        same = same + 1 if b == last else 0; last = b
        k = int((soak - (end - time.time())) // 150); im and not os.path.exists('screenshots/' + tag + 'soak_%02d.png' % k) and im.save('screenshots/' + tag + 'soak_%02d.png' % k)
        if same >= 4: im.save('screenshots/' + tag + 'race_hang.png'); stop(); sys.exit('FAIL: picture frozen for 2 min (screenshots/race_hang.png)')
    im = grab(); im and im.save('screenshots/' + tag + 'race_soak.png'); stop(); time.sleep(1)
    log = open(d + '/game.log', errors='replace').read()
    bad = [l for l in log.splitlines() if any(t in l for t in ('[CRASH]', 'FIFO', 'desync', 'outside the IO'))][:5]
    fps = [float(x) for x in re.findall(r'\[FPS\] ([0-9.]+)', log)]
    print('%6.1fs  soak %.0f s done: %d bad lines, fps min %.1f median %.1f (screenshots/race_soak.png)' % (time.time() - t0, soak, len(bad), min(fps) if fps else -1, sorted(fps)[len(fps) // 2] if fps else -1))
    for l in bad: print('   ', l[:200])
