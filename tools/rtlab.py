"""Pictures of one paused scene with different ray tracing settings.   (run from work/, with RACE_DIR and RACE_EXE set)
python rtlab.py OUT PLACE A B ...     PLACE: a track (london, suzuka, highspeedring ...)[:seconds of driving], mypage, or car:<name part>
A setting is a comma list of live options: rtgi=0   dxr=1,rtgi=1   rtview=1 ; every picture goes to OUT_<n>.png, all of them also side by side to OUT.png
KEEP=1 leaves the game open and uses it again. GAME="--ssx=2 ..." = more game options. Each A may start with "tune:" + the 7 values of tune.txt (GT5P_RTDEV)."""
import sys, os, re, time, subprocess
sys.path.insert(0, 'tools'); D = os.environ.setdefault('RACE_DIR', 'racetest3'); os.environ.setdefault('SPAWN_DIR', D); import gt5
from PIL import Image, ImageDraw
OPT = '--res=2 --ssx=2 --ssy=2 --texup --rtgi --fxaa --dxr=1 --speedguard=0'.split() + os.environ.get('GAME', '').split()
def alive():
    try: p = int(open(D + '/pid.txt').read())
    except (OSError, ValueError): return 0
    return p if p in gt5.pids() else 0
def hold():   # the game's own pause menu: it keeps drawing the full scene, nothing moves
    from PIL import ImageChops, ImageStat
    for t in range(4):
        gt5.cmd('pad S 4 128 128'); time.sleep(1)
        for k in range(3):   # the menu fades in: look again before pressing again
            a, b = [(gt5.shot('%s/hold%d.png' % (D, i), width=480), time.sleep(.5))[0] for i in (0, 1)]
            if sum(ImageStat.Stat(ImageChops.difference(Image.open(a), Image.open(b))).mean) < 1.0: return
    print('could not hold the scene')
def boot(place):
    p = alive()
    if p and os.environ.get('KEEP') and os.path.exists(D + '/place.txt') and open(D + '/place.txt').read() == place: os.environ['GT5_PID'] = str(p); return
    if p: os.environ['GT5_PID'] = str(p); gt5.cmd('quit'); time.sleep(2)
    n, _, s = place.partition(':')
    if n in ('mypage', 'car'):
        import spawn, jump
        spawn.menu(tuple(OPT)); time.sleep(3)
        if n == 'mypage': time.sleep(float(s or 6)); gt5.cmd('pause')
        if n == 'car': c = {v: k for k, v in spawn.cars().items()}; spawn.show(c[spawn.pick(c, s)]); time.sleep(4); gt5.cmd('pause')
    else:
        q = D + '/quiet.txt'; os.path.exists(q) and os.remove(q); os.environ['RACE_HUD_TIMEOUT'] = '60'
        r = subprocess.run([sys.executable, 'tools/gt5.py', 'start', 'race', '--track', n, *OPT], capture_output=True, text=True, timeout=280); print(r.stdout.strip()[-200:]); os.environ['GT5_PID'] = open(D + '/pid.txt').read().strip()
        'in the race' in r.stdout or sys.exit('the race did not start'); gt5.cmd('pad C 60000 128 128'); time.sleep(float(s or 7)); [(gt5.press('select', 5, .4)) for _ in range(int(os.environ.get('VIEW', 0)))]; hold() if os.environ.get('HOLD') else gt5.cmd('pause'); time.sleep(.6)
    open(D + '/place.txt', 'w').write(place)
def look(out, sets):
    place_paused = '1' in gt5.cmd('status').split('paused ')[1][:2]
    P = []
    for i, s in enumerate(sets):
        if s.startswith('tune:'): t, _, s = s[5:].partition(','); open(os.environ['GT5P_RTDEV'] + '/tune.txt', 'w').write(t.replace('/', ' '))
        for x in filter(None, s.split(',')): gt5.cmd('set ' + x.replace('=', ' '))
        time.sleep(.6)
        if place_paused: gt5.cmd('step 1')
        time.sleep(.6); f = gt5.shot('%s_%d.png' % (out, i), width=1920); P.append((Image.open(f), sets[i]))
    w = 960; S = Image.new('RGB', (w * min(2, len(P)), (w * 9 // 16) * ((len(P) + 1) // 2))); d = ImageDraw.Draw(S)
    for i, (im, s) in enumerate(P): S.paste(im.resize((w, w * 9 // 16), Image.LANCZOS), (i % 2 * w, i // 2 * (w * 9 // 16))); d.text((i % 2 * w + 8, i // 2 * (w * 9 // 16) + 8), s, fill=(255, 255, 0))
    S.save(out + '.png'); print(out + '.png', P[0][0].size)
if __name__ == '__main__':
    out, place, *sets = sys.argv[1:]
    try:
        boot(place); look(out, sets); L = open(D + '/game.log', errors='replace').read(); print('\n'.join(l[:200] for l in L.splitlines() if re.search(r'CRASH|DXR\]|STALL', l))[-1500:])
    finally:
        if not os.environ.get('KEEP') and alive(): os.environ['GT5_PID'] = str(alive()); gt5.cmd('quit'); time.sleep(1)
