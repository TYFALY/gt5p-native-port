import re
# Boot the game and get into an Arcade race (High Speed Ring), hands-off. Looks at the screen (last.bin) and moves on as soon
# as each screen appears; references are in tools/ui_ref/. Run from work/.
#   python tools/race.py             boot -> race, game left running (Cross = gas; drive with tools/drive.py racetest ...)
#   python tools/race.py --cap 15    ...then drive 15 s, capture a frame for --replay, save screenshots/race.png, kill the game
#   --sound plays through the speakers (muted otherwise; audio always goes to racetest/audio.wav), --rec records SPU blocks
#   python tools/race.py --menu      stop on the main menu with Arcade lit (then ui.py R:2 C:3 ... to reach other modes)
#   python tools/race.py stop        kill the game this tool started
import sys, os, time, subprocess, shutil, glob
from PIL import Image, ImageChops, ImageFilter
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
def uiref(p): return Image.open(p) if os.path.exists(p) else Image.new('RGB', (480, 270))   # menu pictures are game content and not in the repo: only the old picture-guided path (--menu, RACE_NODEBUG) needs them
S = {  # screen -> (crop of a label in 480x270, brightness threshold)
    'tip': ((212, 65, 268, 79), 110), 'arcade': ((222, 230, 258, 248), 115), 'track': ((383, 38, 436, 56), 130),
    'mode': ((246, 234, 302, 249), 140), 'options': ((208, 26, 274, 39), 115), 'hud': ((18, 11, 53, 24), 200),
    'notrack': ((400, 38, 460, 56), 60),   # Track Select opened without a track (Cross pressed while it opened): placeholder "Eiger Nordwand / City", Cross does nothing until the cursor moves
    'hsr': ((165, 212, 330, 230), 80)}   # track screen with High Speed Ring highlighted (name under the tiles)
def mask(im, box, t): return im.crop(box).convert('L').point(lambda v: 255 if v > t else 0).convert('1')
ref = {n: mask(uiref('tools/ui_ref/%s.png' % ('track' if n == 'hsr' else n)).convert('RGB'), *S[n]) for n in S}
def icon(im):   # local contrast only: the 3D scene behind the icons changes with the camera and the renderer
    g = im.convert('L').crop((214, 197, 266, 254)); return list(ImageChops.subtract(g, g.filter(ImageFilter.BoxBlur(4))).crop((6, 6, 46, 51)).tobytes())
iref = icon(uiref('tools/ui_ref/arcade.png'))
def shape(im):                                                    # "Position  Lap" by local contrast: works over sky, trees and road alike
    g = im.convert('L').crop((12, 5, 116, 30)); return list(a - b for a, b in zip(g.crop((4, 4, 100, 21)).tobytes(), g.filter(ImageFilter.BoxBlur(3)).crop((4, 4, 100, 21)).tobytes()))
href = shape(uiref('tools/ui_ref/hud.png').convert('RGB'))
def racing(im):                                                   # measured: race 0.26 .. 1.0, replay and menus up to 0.13
    a, b = shape(im), href; k = len(a); ma, mb = sum(a) / k, sum(b) / k; va, vb = sum((x - ma) ** 2 for x in a), sum((y - mb) ** 2 for y in b)
    return va > 0 and sum((x - ma) * (y - mb) for x, y in zip(a, b)) / (va * vb) ** 0.5 > 0.2
def on(n, im):
    if im is None: return False
    if n == 'hud': return racing(im)
    if n == 'arcade':                                                # the label pulses: match the icon by correlation instead
        a, b = icon(im), iref; k = len(a); ma, mb = sum(a) / k, sum(b) / k
        va, vb = sum((x - ma) ** 2 for x in a), sum((y - mb) ** 2 for y in b)
        r = sum((x - ma) * (y - mb) for x, y in zip(a, b)) / (va * vb) ** 0.5 if va > 0 else 0
        if os.environ.get('RACE_DBG'): print('arcade match %.2f' % r)
        return r > 0.6
    m, r = mask(im, *S[n]), ref[n]
    i = ImageChops.logical_and(m, r).histogram()[-1]; u = ImageChops.logical_or(m, r).histogram()[-1]
    return u > 0 and i / u > (0.4 if n == 'hsr' else 0.55)   # the track name pulses
def press(k, frames=3): open(d + '/remote.txt', 'w').write('%d %s %d\n' % (time.time_ns() // 1000000 % 100000000, k, frames))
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
            if key == 'C' and on('notrack', im): press('R'); time.sleep(0.8); press('L'); time.sleep(0.8)
            press(key); nxt = time.time() + every
        time.sleep(0.15)
    im = grab(); im and im.save('screenshots/' + tag + 'race_stuck.png'); os.environ.get('RACE_KEEP') or stop()   # RACE_KEEP=1 leaves the stuck game running to look at
    sys.exit(f'FAIL: never reached {n}; what it was showing: screenshots/race_stuck.png')
for f in ('remote.txt', 'last.bin', 'capture.txt', 'xinput.txt'):
    if os.path.exists(f'{d}/{f}'): os.remove(f'{d}/{f}')
if os.path.exists(d + '/autopress.txt'): os.remove(d + '/autopress.txt')   # blind presses are what opened News -> the PSN dialog loop
soak = float(sys.argv[sys.argv.index('--soak') + 1]) if '--soak' in sys.argv else 0   # --soak S: hold gas S seconds, then check the log
if '--debug' not in os.environ.get('GT5P_ARGS', '') and not os.environ.get('RACE_NODEBUG'): os.environ['GT5P_ARGS'] = (os.environ.get('GT5P_ARGS', '') + ' --debug').strip()   # the direct route needs the debug channel
p = subprocess.Popen([os.path.abspath(os.environ.get('RACE_EXE', 'recomp/build/gt5p.exe')), '--time=%d' % (soak + 400 if soak else 900), '--wav'] + ([] if os.environ.get('GT5P_SHOW') or '--show' in sys.argv else ['--bg=1']) + ([] if '--sound' in sys.argv else ['--mute']) + (['--spurec'] if '--rec' in sys.argv else []) + os.environ.get('GT5P_ARGS', '').split(), cwd=d, stdout=open(d + '/game.log', 'w'), stderr=subprocess.STDOUT, creationflags=8)
open(d + '/pid.txt', 'w').write(str(p.pid))
if '--boot' in sys.argv: print('started, pid %d' % p.pid); sys.exit()   # --boot: just start the game
if '--explore' in sys.argv: print('booting, pid', p.pid); sys.exit()
sys.path.insert(0, 'tools'); import jump                              # page names straight from the game (needs --debug), no picture guessing
def page():
    try: return jump.page(p.pid)
    except Exception: return ''
if '--debug' in os.environ.get('GT5P_ARGS', '') and '--boot' not in sys.argv and jump.wait('ArcadeProject::TopRoot', 60, p.pid): print('%6.1fs  main menu page' % (time.time() - t0), flush=True); PG = True
else: PG = False
TR = ('highspeedring', 'daytona', 'new_fisco', 'eiger_short', 'suzuka', 'london')
direct = PG and not any(x in sys.argv for x in ('--menu', '--list'))
if direct:                                                           # straight into the race through the game's own scripts (tools/spawn.py); --track takes a number or any name from "gt5.py tracks", --car a code or part of a name
    os.environ.update(SPAWN_DIR=d, GT5_PID=str(p.pid)); import spawn; w = sys.argv[sys.argv.index('--track') + 1] if '--track' in sys.argv else '0'
    try: got = spawn.race(TR[int(w)] if w.isdigit() and int(w) < 6 else w, sys.argv[sys.argv.index('--car') + 1] if '--car' in sys.argv else None)
    except (RuntimeError, SystemExit) as e: im = grab(); im and im.save('screenshots/' + tag + 'race_stuck.png'); stop(); sys.exit('FAIL: never reached the race: %s' % e)
    print('%6.1fs  %s, driving' % (time.time() - t0, got), flush=True)
if not direct:                                                       # fallback without the debug channel: recognise the screens from pictures
    tip = False; lim = time.time() + (2 if PG else 32)                                  # a new game shows a tip dialog; a saved game boots to the attract screen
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
    lim = time.time() + 120; n = 0
    if not on('arcade', grab()): press('R'); time.sleep(0.8)   # the idle menu fades out: the first press only wakes it
    while True:                                                          # walk right until Arcade is lit; rewind if we overshot
        for _ in range(7):
            im = grab()
            if on('arcade', im): break
            time.sleep(0.15)
        if on('arcade', im):                                             # last.bin lags a little: only trust it once the menu has settled
            time.sleep(1.2)
            if on('arcade', grab()): print('%6.1fs  arcade' % (time.time() - t0), flush=True); break
            press('L'); time.sleep(1.0); continue
        fl = [l for l in open(d + '/game.log', errors='replace').read()[-6000:].splitlines() if l.startswith('[FPS]')][-3:]
        if fl and all(float((l.split() + ['0'])[1]) < 12 for l in fl if len(l.split()) > 1 and l.split()[1].replace('.', '').isdigit()): lim = min(max(lim, time.time() + 30), t0 + 420)   # crawling PC: more time, still bounded
        if time.time() > lim: im and im.save('screenshots/' + tag + 'race_stuck.png'); stop(); sys.exit('FAIL: could not select Arcade; see screenshots/race_stuck.png')
        if on('tip', im): press('O'); time.sleep(0.8); continue
        n += 1
        if PG:
            g = page()
            if g and not g.endswith('::TopRoot'): press('O'); time.sleep(1.5); continue   # a dialog or a sub page: circle leaves it (on the main menu itself circle asks to start the demo)
        elif n % 4 == 0: press('O'); time.sleep(1.0); press('S' if n % 8 == 0 else 'O'); time.sleep(1.5)   # not on the main menu: a sub page (circle leaves it) or the idle demo race (circle / start end it)
        if n % 9: press('R')
        else:
            for _ in range(10): press('L'); time.sleep(0.45)
    if '--menu' in sys.argv: print('on the main menu (Arcade lit); game running, pid %d' % p.pid); sys.exit()   # explore from here with ui.py
    if '--track' in sys.argv:                                            # --track N: Nth track from the left (0 HSR, 1 Daytona, 2 Fuji, 3 Eiger, 4 Suzuka, 5 London, ...)
        for _ in range(5):                                                # Arcade -> Track Select; the cursor starts on the last track used
            press('C')
            if PG:
                if jump.wait('CourseSelectRoot', 8, p.pid): time.sleep(2.0); break
                continue
            time.sleep(6.0)
            if not on('arcade', grab()): break                            # still on the main menu: the press was lost
        shots = [grab()]
        want = int(sys.argv[sys.argv.index('--track') + 1]); B = (25, 245, 455, 257)   # the information line at the bottom names the track and does not pulse
        tref = [mask(uiref('tools/ui_ref/trk%d.png' % i).convert('RGB'), B, 85) for i in range(6)]
        def which():                                                      # track the cursor is on, None while the page is moving
            im = grab(); m = im and mask(im, B, 85); v = [ImageChops.logical_and(m, r).histogram()[-1] / max(1, ImageChops.logical_or(m, r).histogram()[-1]) for r in tref] if im else [0]
            return v.index(max(v)) if max(v) > 0.65 else None
        if '--list' in sys.argv or want > 5:
            for _ in range(12): press('L'); time.sleep(1.2)               # start from High Speed Ring
            shots = [grab()]
            for _ in range(want): press('R'); time.sleep(2.5); shots.append(grab())
        else:                                                             # a press now and then gets lost: look after each one
            blank = 0
            for _ in range(40):
                at = which()
                if at == want: time.sleep(0.6); at = which()
                if at == want: break
                blank = 0 if at is not None else blank + 1
                if at is not None: press('R' if at < want else 'L')
                elif blank % 4 == 3: press('R')                            # no track highlighted (see notrack), or one past London
                time.sleep(1.5)
            else: im = grab(); im and im.save('screenshots/' + tag + 'race_stuck.png'); stop(); sys.exit('FAIL: could not reach track %d on Track Select' % want)
            print('%6.1fs  track %d selected: %s' % (time.time() - t0, want, ('High Speed Ring', 'Daytona', 'Fuji', 'Eiger', 'Suzuka', 'London')[want]), flush=True)
        if '--list' in sys.argv:                                          # --track 9 --list: photograph every tile passed -> screenshots/tracklist.png, then stop
            S = Image.new('RGB', (4 * 480, (len(shots) + 3) // 4 * 270))
            for i, s in enumerate(shots): s and S.paste(s, (i % 4 * 480, i // 4 * 270))
            S.save('screenshots/tracklist.png'); stop(); sys.exit()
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
    end = time.time() + soak; last = None; changed = time.time(); turn = 0; freed = 0
    def view():                                                       # the road ahead without HUD numbers, small
        im = grab(); return im and racing(im) and im.crop((100, 85, 380, 190)).convert('L').resize((56, 21))
    def standing():                                                   # in the race (HUD on) and the view does not move: against a wall
        a = view(); time.sleep(1.5); b = view()
        return bool(a and b) and sum(abs(x - y) for x, y in zip(a.tobytes(), b.tobytes())) / (56 * 21) < 5   # stuck ~2, driving 12 and up
    for f in glob.glob('screenshots/' + tag + 'soak_*.png'): os.remove(f)
    while time.time() < end:
        if p.poll() is not None: sys.exit(f'FAIL: game exited (code {p.returncode}) during the soak, see {d}/game.log')
        press('C', 60 * 35); time.sleep(8)
        if standing(): press('T' + '<>'[turn & 1], 150); time.sleep(3); press('C' + '<>'[turn >> 1 & 1], 50); time.sleep(1.2); turn += 1; freed += 1   # Triangle = reverse
        im = grab(); b = im.tobytes() if im else None
        if b != last: changed = time.time()
        last = b
        k = int((soak - (end - time.time())) // 150); im and not os.path.exists('screenshots/' + tag + 'soak_%02d.png' % k) and im.save('screenshots/' + tag + 'soak_%02d.png' % k)
        if im and time.time() - changed > 120: im.save('screenshots/' + tag + 'race_hang.png'); stop(); sys.exit('FAIL: picture frozen for 2 min (screenshots/race_hang.png)')
    im = grab(); im and im.save('screenshots/' + tag + 'race_soak.png'); stop(); time.sleep(1)
    log = open(d + '/game.log', errors='replace').read()
    bad = [l for l in log.splitlines() if any(t in l for t in ('[CRASH]', 'FIFO', 'desync', 'outside the IO', 'acquire timeout')) and 'parked jump' not in l][:5]
    fps = [float(x) for x in re.findall(r'\[FPS\] ([0-9.]+)', log)]
    print('%6.1fs  soak %.0f s done: %d bad lines, fps min %.1f median %.1f backed out of a wall %d times (screenshots/race_soak.png)' % (time.time() - t0, soak, len(bad), min(fps) if fps else -1, sorted(fps)[len(fps) // 2] if fps else -1, freed))
    for l in bad: print('   ', l[:200])
