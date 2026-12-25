"""Several races in a row in ONE game: drives each track, photographs it with two settings, writes down memory and speed, goes back to the menu and takes the next one.
RACE_EXE=... python tools/tour.py OUT "texpack=0" "texpack=1" [track ...]     -> screenshots/OUT_<track>.png (whole picture on top, two close-ups below, left = first setting)"""
import sys, os, time, re; sys.path.insert(0, 'tools'); D = os.environ.setdefault('RACE_DIR', 'racetest'); os.environ.setdefault('SPAWN_DIR', D); import gt5, jump, spawn
from PIL import Image
out, sets = sys.argv[1], sys.argv[2:4]; T = sys.argv[4:] or ['highspeedring', 'london', 'suzuka', 'eiger', 'new_fisco', 'daytona', 'highspeedring']
CROP = [(0, 1000), (2500, 900)]; W, H = 1280, 720; t0 = time.time()
def fps(sec):   # flips per second while driving
    f = lambda: int(re.search(r'flips (\d+)', gt5.cmd('status')).group(1)); a, t = f(), time.time(); time.sleep(sec); return (f() - a) / (time.time() - t)
spawn.menu(tuple(os.environ.get('GAME', '--res=2 --ssx=2 --texup --rtgi --fxaa --speedguard=0').split()))
for n, tr in enumerate(T):
    spawn.race(tr); gt5.cmd('pad C 60000 128 128'); time.sleep(8); v = fps(8); gt5.cmd('pause'); S = Image.new('RGB', (W * 2 + 4, H * 3 + 8))
    for i, s in enumerate(sets):
        for x in s.split(','): gt5.cmd('set ' + x.replace('=', ' '))
        time.sleep(0.5)
        for k in range(4): gt5.cmd('step 1'); time.sleep(0.35)
        f = 'screenshots/_tour.png'; gt5.shot(f, width=3840); im = Image.open(f).convert('RGB'); S.paste(im.resize((W, H), Image.LANCZOS), (i * (W + 4), 0))
        for r, (x, y) in enumerate(CROP): S.paste(im.crop((x, y, x + W, y + H)), (i * (W + 4), (r + 1) * (H + 4)))
    open('screenshots/%s_%d_%s.txt' % (out, n, tr), 'w').write(gt5.cmd('textures 64'))   # addresses and keys, to look a wrong texture up later
    S.save('screenshots/%s_%d_%s.png' % (out, n, tr)); st = gt5.cmd('status'); m = re.findall(r'(?:up_mb|texpack|shaders|vram\w*) [^\n]*', st)
    print('%4.0fs %-14s %.1f fps driving  %s' % (time.time() - t0, tr, v, '; '.join(m)), flush=True); gt5.cmd('resume'); gt5.cmd('pad - 1'); time.sleep(0.5)
    if n + 1 < len(T): spawn.leave() or sys.exit('did not get back to the menu, page ' + jump.page())
gt5.cmd('quit')
