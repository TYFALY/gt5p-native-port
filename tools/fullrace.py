"""Whole races without hands: an autopilot drives your car through the gamepad, along the line of a rival, from the start to the finish. One game, track after track.
RACE_EXE=... RACE_DIR=racetest SPAWN_DIR=racetest python -u tools/fullrace.py OUT [track ...]   -> screenshots/OUT_<track>.jpg (a photo every few seconds) and one line of figures per race
GT5P_ARGS (or GAME) = options of the game; the result line says which driving physics really ran. A running game keeps its old options: stop it first.
GRASS=1 also notes which pictures show the game's grass and with which program it is drawn. Do not start it under `timeout`: the game would be killed with it."""
import sys, os, time, re, struct, math; sys.path.insert(0, 'tools'); D = os.environ.setdefault('RACE_DIR', 'racetest'); os.environ.setdefault('SPAWN_DIR', D); import gt5, jump, spawn
from PIL import Image, ImageDraw
W = lambda a: struct.unpack('>I', gt5.read(a, 4))[0]
F = lambda a, n=1: struct.unpack('>%df' % n, gt5.read(a, 4 * n))
LOG = lambda: open(D + '/game.log', 'rb').read().replace(b'\0', b'').decode('utf-8', 'replace')
def grass():   # the block the game hands to its grass job: vertex buffer (address, size)
    j = W(W(0x0101fb40) - 0x7fec); return j, W(j + 0x10) & 0x0fffffff, W(j + 0x14)
class Pilot:
    """Drives your car through the gamepad along the line a rival has just driven (trails of all cars are kept; from lap 2 on also your own)."""
    def __init__(p, car, me, n): p.car, p.me, p.n = car, me, n; p.st = [W(car + (i - me) * 0x1e7c + 0xc) for i in range(n)]; p.tr = [[] for i in range(n)]; p.cur = None; p.at = 0; p.u = 0; p.s = [None] * n; p.quiet = 0
    def look(p):
        now = time.time()
        for i in range(p.n):
            b = gt5.read(p.st[i], 0x6dc); f = lambda o: struct.unpack('>f', b[o:o + 4])[0]; x, y, v = f(0x14), f(0x18), f(0x698); p.s[i] = (x, y, v, f(0x6d8), f(0x6cc), b[3]); t = p.tr[i]
            if not t or 1.2 < math.hypot(x - t[-1][0], y - t[-1][1]): t.append((x, y, v, now))
    def choose(p):   # the trail with the most road ahead that passes close by in our direction and was driven at speed
        x, y, v, h = p.s[p.me][:4]; fx, fy = -math.sin(h), math.cos(h); best = None
        for i, t in enumerate(p.tr):
            L = len(t) - (60 if i == p.me else 0); near = [(math.hypot(t[k][0] - x, t[k][1] - y), k) for k in range(0, L - 12, 3)]
            for d, k in sorted(near)[:3]:
                u = t[k + 6]; w = t[min(k + 60, L - 1)]
                if d < 14 and (u[0] - t[k][0]) * fx + (u[1] - t[k][1]) * fy > 0 and min(q[2] for q in t[k:k + 60]) > 7: g = min(L - k, 400) - 6 * d - (40 if i == p.me else 0); best = max(best or (0, 0, 0), (g, i, k))
        if best and best[0] > 0: p.cur, p.at = best[1], best[2]
        elif p.cur is None or p.at > len(p.tr[p.cur]) - 8: p.cur = None
    def drive(p):
        x, y, v, h, wz, c = p.s[p.me]
        if p.cur is None or len(p.tr[p.cur]) - p.at < 45 or p.quiet > 60: p.quiet = 0; p.choose()
        p.quiet += 1
        if p.cur is None: gt5.cmd('pad %s 40 128 128' % ('Q' if v > 8 else '-')); return
        t = p.tr[p.cur]; p.at = min(range(p.at, min(p.at + 25, len(t))), key=lambda k: math.hypot(t[k][0] - x, t[k][1] - y)); ahead = 6 + 0.85 * v; k = p.at; go = 0; want = 99; aim = t[min(k + 3, len(t) - 1)]
        while k + 1 < len(t):
            if go <= ahead: aim = t[k]
            want = min(want, math.sqrt((t[k][2] * 0.95) ** 2 + 2 * 6.0 * max(0, go - 4))); go += math.hypot(t[k + 1][0] - t[k][0], t[k + 1][1] - t[k][1]); k += 1
            if go > 160: break
        if go < 25: want = min(want, 8)
        fx, fy, rx, ry = -math.sin(h), math.cos(h), math.cos(h), math.sin(h)
        for i, q in enumerate(p.s):   # do not drive into the car in front
            if i != p.me: a, b = (q[0] - x) * fx + (q[1] - y) * fy, (q[0] - x) * rx + (q[1] - y) * ry; a > 2 and abs(b) < 1.9 and a < 6 + (v - q[2]) * 1.3 and (want := min(want, max(q[2] - 1, 5)))
        dx, dy = aim[0] - x - fx * v * 0.15, aim[1] - y - fy * v * 0.15; lx, ly = dx * rx + dy * ry, dx * fx + dy * fy; bend = 2 * lx / max(9, lx * lx + ly * ly); rate = -wz   # right turn = positive
        err = bend * max(v, 3) - rate; p.u = max(-0.25, min(0.25, p.u + err * 0.015)); u = max(-1, min(1, bend * max(v, 3) * (0.35 + 0.028 * v) + err * 0.35 + p.u)); p.dbg = (want, bend * v, rate, u, lx); gt5.cmd('pad %s 40 %d 128' % ('C' if v < want else 'Q' if v > want + 2.5 else '-', 128 + round(127 * u)))
    def put_back(p):   # on the trail again, rolling
        if p.cur is None: p.choose()
        i = p.cur if p.cur is not None else max(range(p.n), key=lambda i: len(p.tr[i])); t = p.tr[i]; k = min(range(len(t) - 8), key=lambda k: math.hypot(t[k][0] - p.s[p.me][0], t[k][1] - p.s[p.me][1])) if len(t) > 9 else 0; k = min(k + 6, len(t) - 2); a, b = t[k], t[k + 1]; h = math.atan2(-(b[0] - a[0]), b[1] - a[1]); st = p.st[p.me]
        for o, z in ((0x14, a[0]), (0x18, a[1]), (0x6d8, h), (0x6a0, -math.sin(h) * 12), (0x6a4, math.cos(h) * 12), (0x6cc, 0)): gt5.cmd('write %x %08x' % (st + o, struct.unpack('>I', struct.pack('>f', z))[0]))
        p.cur, p.at, p.u = i, k, 0
def run(tr, out, limit=640):
    spawn.race(tr); n0 = len(LOG()); t0 = time.time(); m = re.findall(r'\[PHYS\] car (\d+) at (\w{8})', LOG())[-1]; me = int(m[0]); car = int(m[1], 16); n = 16; pics = []; fps = []; fixes = back = 0; far = top = 0; f0 = None; keys = {}; tp = tf = tg = 0; still = None
    for i in range(16):   # how many cars: the slots are in one row
        a = car + (i - me) * 0x1e7c
        try: ok = 0x40000000 < W(a + 0xc) < 0x60000000 and W(a + 0x14) == W(car + 0x14)
        except Exception: ok = False
        if not ok: n = i; break
    p = Pilot(car, me, n); p.look(); last = p.s[me]; done = 0; gone = [0.0] * n; stood = [0.0] * n; prev = list(p.s); pa = time.time()
    while time.time() - t0 < limit:
        a = time.time(); p.look(); s = p.s[me]; far += min(20, math.hypot(s[0] - last[0], s[1] - last[1])); last = s; top = max(top, s[2])
        for i, q in enumerate(p.s): gone[i] += min(20, math.hypot(q[0] - prev[i][0], q[1] - prev[i][1])); stood[i] = 0 if q[2] > 3 else stood[i] + a - pa
        prev = list(p.s); pa = a
        if gt5.read(p.st[me] + 3, 2) == b'\0\0': p.drive(); still = (still or a) if s[2] < 2 else None
        if a - tf > 0.5:
            tf = a; q = re.search(r'flips (\d+)', gt5.cmd('status')); q = (int(q.group(1)), a); f0 and fps.append((q[0] - f0[0]) / (q[1] - f0[1])); f0 = q; done = done + 1 if not jump.page().endswith('OnboardMeterRoot') else 0
            if done > 3: break
            bad = re.findall(r'car %d (has a flat tyre|loses a wheel|blows a tyre|breaks down|has a broken radiator)' % me, LOG()[n0:])
            if len(bad) > fixes: fixes = len(bad); gt5.cmd('knob 12 %d' % (700 + me))   # mend our own car: the race has to go on
        if still and a - still > 4: back += 1; still = None; p.put_back(); gt5.cmd('knob 12 %d' % (700 + me))
        if a - tp > float(os.environ.get('EVERY', 6)):
            tp = a; f = '%s/_full.png' % D; gt5.shot(f, width=960); im = Image.open(f).convert('RGB').resize((480, 270)); ImageDraw.Draw(im).text((4, 256), '%d s  %d m/s  gone %d m' % (tp - t0, s[2], far), fill=(255, 255, 0)); pics.append(im)
            if os.environ.get('GRASS'):
                m = re.search(r'fp 0FD7EC63 tris (\d+)', gt5.cmd('draws 0 4000'))   # gpu/grass.inc
                if m: keys.append((len(pics) - 1, int(m.group(1)))); gt5.shot('%s/%s_grass%02d.png' % (os.environ['GRASS'], tr, len(pics) - 1))
        time.sleep(max(0, 0.04 - (time.time() - a)))
    gt5.cmd('pad - 1'); L = LOG()[n0:]; ev = re.findall(r'\[CRASH2\] car (\d+) ([a-z ]+?) (?:m/s )?(\d+)', L); C = {}
    for c, w, x in ev: C[w] = C.get(w, 0) + 1
    fps.sort(); S = Image.new('RGB', (5 * 480, 270 * max(1, -(-len(pics) // 5))))
    for i, im in enumerate(pics): S.paste(im, (i % 5 * 480, i // 5 * 270))
    S.save('screenshots/%s_%s.jpg' % (out, tr), quality=88)
    print('%-14s %s after %d s, %d cars, %.1f km, top %d m/s, fps middle %d slowest tenth %d, own car mended %d, put back %d, page %s' % (tr, 'finished' if done > 3 else 'NOT FINISHED', time.time() - t0, n, far / 1000, top, fps[len(fps) // 2], fps[len(fps) // 10], fixes, back, jump.page()), 'physics %s' % (re.findall(r'\[PHYS\] car \d+ at \w+ level (\d)', LOG()) or '?')[-1], C, 'FPOP %d CRASH %d' % (L.count('[FPOP]'), len(re.findall(r'\[CRASH\]', L))), flush=True)
    R = [i for i in range(n) if i != me]; print('   rivals: km %s; standing at the end %d of %d' % (' '.join('%.1f' % (g / 1000) for g in sorted((gone[i] for i in R), reverse=True)), sum(stood[i] > 5 for i in R), len(R)), flush=True)
    if keys: print('   3D grass in %d of %d pictures, up to %d triangles' % (len(keys), len(pics), max(k[1] for k in keys)), flush=True)
if __name__ == '__main__':
    out = sys.argv[1]; T = sys.argv[2:] or ['highspeedring', 'london', 'suzuka', 'eiger', 'new_fisco', 'daytona']; spawn.menu(tuple((os.environ.get('GAME') or os.environ.get('GT5P_ARGS') or '--res=1').split()))
    for n, tr in enumerate(T):
        run(tr, out)
        if n + 1 < len(T):
            for i in range(20):
                if spawn.jump.page().endswith('CourseSelectRoot') or jump.page().endswith('::TopRoot'): break
                gt5.press('cross' if i % 3 == 0 else 'circle', 5, 1.5)
