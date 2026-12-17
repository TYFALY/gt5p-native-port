"""Replay a capture up to draw K and save that draw's colour target as PNG.

usage: python tools/upto.py racetest/race.cap K [K2 ...] [--soft]
   K may be negative: -1 = last draw of the frame, -2 = the one before...
Writes screenshots/upto_K.png (RGB) and upto_K_a.png (alpha); prints the [REPLAY] line.
Handles linear and swizzled (SURFACE_FORMAT type 2) ARGB8 targets.
"""
import os, re, subprocess, sys
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__)); WORK = os.path.dirname(HERE)
EXE = os.path.join(WORK, 'recomp', 'build', 'gt5p.exe')


def run(cap, k, extra):
    d = os.path.dirname(os.path.abspath(cap))
    r = subprocess.run([EXE, '--replay=' + os.path.basename(cap), '--upto=%d' % k] + extra, cwd=d,
                       capture_output=True, text=True, errors='replace', timeout=300)
    return d, r.stdout


def deswizzle(raw, w, h):
    out = np.zeros((h, w, 4), np.uint8); src = np.frombuffer(raw, np.uint8).reshape(-1, 4)
    ys, xs = np.mgrid[0:h, 0:w]
    idx = np.zeros((h, w), np.int64); bit = 0; x = xs.copy(); y = ys.copy(); sw, sh = w, h
    while sw > 1 or sh > 1:
        if sw > 1: idx |= (x & 1) << bit; x >>= 1; bit += 1; sw >>= 1
        if sh > 1: idx |= (y & 1) << bit; y >>= 1; bit += 1; sh >>= 1
    out[:] = src[idx]
    return out


def main():
    a = [x for x in sys.argv[1:] if not x.startswith('--')]; extra = [x for x in sys.argv[1:] if x.startswith('--')]
    cap, ks = a[0], [int(x) for x in a[1:]]
    total = None
    for k in ks:
        if k < 0:
            if total is None:
                _, out = run(cap, 0, extra); total = int(re.search(r'draws \(BEGIN_END\) (\d+)', out).group(1))
            k = total + 1 + k
        d, out = run(cap, k, extra)
        m = re.search(r'\[REPLAY\] stopped after draw.*', out)
        if not m: print(k, 'not reached'); continue
        line = m.group(0); print(line)
        sf = int(re.search(r'sfmt (\w+)', line).group(1), 16); pitch = int(re.search(r'pitch (\w+)', line).group(1), 16)
        cw, ch = map(int, re.search(r'clip (\d+)x(\d+)', line).groups())
        raw = open(os.path.join(d, 'replay_tgt.bin'), 'rb').read()
        if (sf >> 8) & 0xF == 2:
            w, h = 1 << ((sf >> 16) & 0xFF), 1 << ((sf >> 24) & 0xFF); img = deswizzle(raw[:w * h * 4], w, h)
        else:
            aa = (sf >> 12) & 0xF; w = cw * (2 if 3 <= aa <= 5 else 1); h = ch * (2 if aa in (4, 5) else 1)
            w = min(w, pitch // 4); h = min(h, len(raw) // pitch)
            img = np.frombuffer(raw[:pitch * h], np.uint8).reshape(h, pitch // 4, 4)[:, :w]
        fmt = sf & 0x1F
        rgb = img[..., 1:4] if fmt == 8 else img[..., [2, 1, 0]]
        o = os.path.join(WORK, 'screenshots', 'upto_%d' % k)
        Image.fromarray(np.ascontiguousarray(rgb)).save(o + '.png'); Image.fromarray(np.ascontiguousarray(img[..., 0])).save(o + '_a.png')
        print('  ->', o + '.png', '%dx%d fmt %d' % (w, h, fmt), 'rgb mean', rgb.reshape(-1, 3).mean(0).round(1), 'max', rgb.max())


if __name__ == '__main__':
    main()
