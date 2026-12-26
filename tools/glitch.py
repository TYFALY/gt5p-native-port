"""Automatic glitch finder. Drives the tracks in ONE game, films pictures in a row and flags whatever is in one picture but not near that place in the picture before and after
(specks, flashes, torn or missing pieces). Ordinary movement stays inside the range of colours around the same place and is not flagged.
  RACE_EXE=... python -u tools/glitch.py OUT [track ...]     -> screenshots/glitch_OUT_<track>.png: worst places, each as before | picture | after; red bar = made by frame generation
  python tools/glitch.py --film FOLDER OUT                    -> check a film taken with tools/film.py
  SET="dlss=0,framegen=0" = settings for the whole run, VIEWS=n camera views per track (default 4)"""
import sys, os, time; sys.path.insert(0, 'tools'); D = os.environ.setdefault('RACE_DIR', 'racetest'); os.environ.setdefault('SPAWN_DIR', D)
import numpy as np; from scipy import ndimage as nd; from PIL import Image, ImageDraw; import film
R, TOL, MINPX = 14, 34, 5   # reach of ordinary movement (half-size pixels), how far outside the range, smallest spot
def load(d):
    out = []
    for e in film.index(d):
        im = film.pic(d, e); out.append((e, im, np.asarray(im.resize((e[3] // 2, e[4] // 2), Image.BOX), np.int16)))
    return out
def rng(a): return (nd.minimum_filter(a, (2 * R + 1, 2 * R + 1, 1)), nd.maximum_filter(a, (2 * R + 1, 2 * R + 1, 1)))
def outside(p, r): return np.maximum(r[0] - p, p - r[1]).max(2)
def scan(d):   # -> [(score, kind, i, x, y, w, h)], pictures
    P = load(d); G = [rng(p[2]) for p in P]; hits = []
    for i in range(1, len(P) - 1):
        b = P[i][2]; new = np.minimum(outside(b, G[i - 1]), outside(b, G[i + 1])); gone = np.minimum(outside(P[i - 1][2], G[i]), outside(P[i + 1][2], G[i]))
        for kind, m in (('new', new), ('gone', gone)):
            m[:60, :90] = 0   # speed counter
            lab, n = nd.label(nd.binary_dilation(m > TOL, iterations=3))
            for k, s in enumerate(nd.find_objects(lab)):
                q = (m[s] > TOL) & (lab[s] == k + 1); c = int(q.sum())
                if c >= MINPX: hits.append((float(m[s][q].sum()), kind, i, s[1].start, s[0].start, s[1].stop - s[1].start, s[0].stop - s[0].start))
    return sorted(hits, reverse=True), P
def sheet(rows, out):   # rows = [(text, [3 pictures], x, y, w, h, gen)]
    H, W = 216, 384; S = Image.new('RGB', (W * 3 * 2 + 12, H * ((len(rows) + 1) // 2) or H))
    for j, (t, ims, x, y, w, h, gen) in enumerate(rows):
        s = max(192, 2 * w + 60, (2 * h + 60) * 16 // 9); s = min(s, ims[0].width); hh = s * 9 // 16; cx, cy = 2 * x + w, 2 * y + h
        x0 = min(max(cx - s // 2, 0), ims[0].width - s); y0 = min(max(cy - hh // 2, 0), ims[0].height - hh)
        for k, im in enumerate(ims):
            c = im.crop((x0, y0, x0 + s, y0 + hh)).resize((W, H), Image.LANCZOS); g = ImageDraw.Draw(c)
            if k == 1: g.rectangle((0, 0, W, 4), fill=(220, 0, 0) if gen else (0, 160, 0))
            if k == 0: g.text((4, 4), t, fill=(255, 255, 0), stroke_width=1, stroke_fill=(0, 0, 0))
            S.paste(c, (j % 2 * (W * 3 + 12) + k * W, j // 2 * H))
    S.save(out)
def rows(tag, d, most=4):
    hits, P = scan(d); use = []
    for h in hits:   # one entry per place
        if all(abs(h[3] - u[3]) + abs(h[4] - u[4]) > 60 for u in use): use.append(h)
        if len(use) == most: break
    n = len(hits); gen = sum(P[h[2]][0][1] for h in hits)
    return n, gen, [('%s %s #%d %d,%d' % (tag, k, i, 2 * x, 2 * y), [P[i - 1][1], P[i][1], P[i + 1][1]], x, y, w, h, P[i][0][1]) for _, k, i, x, y, w, h in use]
if __name__ == '__main__':
    a = sys.argv[1:]
    if a[0] == '--film': n, g, r = rows('', a[1], 16); print(n, 'places,', g, 'in generated pictures'); sheet(r, 'screenshots/glitch_%s.png' % a[2]); sys.exit()
    import gt5, spawn
    from concurrent.futures import ProcessPoolExecutor as Pool; import collections
    out, T = a[0], a[1:] or ['highspeedring', 'london', 'suzuka', 'eiger_short', 'new_fisco', 'daytona']; F = os.path.join(os.environ.get('TEMP', '.'), 'slp', 'glf'); t0 = time.time()
    spawn.menu(tuple(os.environ.get('GAME', '--speedguard=0').split()))
    for s in filter(None, os.environ.get('SET', '').split(',')): gt5.cmd('set ' + s.replace('=', ' '))
    jobs = collections.OrderedDict(); N = int(os.environ.get('VIEWS', 4))
    def report(k, tr):
        r = [j.result() for j in jobs[tr]]; sheet([x for q in r for x in q[2]], 'screenshots/glitch_%s_%s.png' % (out, tr))
        print('%4.0fs %-14s %4d places, %d in generated pictures  per view %s' % (time.time() - t0, tr, sum(q[0] for q in r), sum(q[1] for q in r), ' '.join('%d/%d' % q[:2] for q in r)), flush=True)
    with Pool(3) as pool:   # the pictures are checked in other processes while the game drives on
        for k, tr in enumerate(T):
            spawn.race(tr); jobs[tr] = []; gt5.cmd('pad C 60000 128 128'); time.sleep(float(os.environ.get('AT', 12))); see = []   # the intro camera flies around first
            for v in range(N):
                d = '%s%d_%d' % (F, k % 2, v); os.makedirs(d, exist_ok=True); gt5.cmd('pad C 60000 128 128'); time.sleep(1.5); film.take(10, d); see.append(d); jobs[tr].append(pool.submit(rows, 'view %d' % v, d, 3))
                gt5.cmd('pad CE 6 128 128'); time.sleep(0.4)
            gt5.cmd('pad - 1'); time.sleep(0.3); O = Image.new('RGB', (480 * N, 270)); [O.paste(film.pic(d, film.index(d)[5]).convert('RGB').resize((480, 270)), (480 * v, 0)) for v, d in enumerate(see)]; O.save('screenshots/glitch_%s_%s_seen.png' % (out, tr))   # what was filmed: look at it, 0 places in the wrong scene mean nothing
            if k: report(k - 1, T[k - 1])
            if k + 1 < len(T): spawn.leave() or sys.exit('did not get back to the menu')
        gt5.cmd('quit'); report(len(T) - 1, T[-1])
