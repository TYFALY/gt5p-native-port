# film a boot: python tools/film.py dir seconds out.png  -> contact sheet, one frame per 2.5 s. Kills the game it started.
import sys, os, time, subprocess, shutil
from PIL import Image, ImageDraw
d, secs, out = sys.argv[1], float(sys.argv[2]), sys.argv[3]
shutil.copy('texdump/autopress.txt', d + '/autopress.txt')
for f in ('remote.txt', 'last.bin'):
    if os.path.exists(f'{d}/{f}'): os.remove(f'{d}/{f}')
p = subprocess.Popen([os.path.abspath('recomp/build/gt5p.exe'), '--time=%d' % (secs + 30)], cwd=d, stdout=open(d + '/film.log', 'w'), stderr=subprocess.STDOUT)
fr, t0 = [], time.time()
try:
    while time.time() - t0 < secs:
        im = None
        try:
            b = open(d + '/last.bin', 'rb').read()
            for w, h, pt in ((1280, 720, 0x2000), (1920, 1080, 0x2000), (1920, 1080, 0x1E00), (1280, 1080, 0x1400)):
                if len(b) == pt * h: im = Image.frombytes('RGBA', (w, h), b, 'raw', 'RGBA', pt).resize((240, 135)); a, r, g, bl = im.split(); im = Image.merge('RGB', (r, g, bl)); break
        except OSError: pass
        fr.append((time.time() - t0, im)); time.sleep(2.5)
finally:
    p.kill(); os.remove(d + '/autopress.txt')
S = Image.new('RGB', (8 * 242, (len(fr) + 7) // 8 * 150), (0, 90, 0)); D = ImageDraw.Draw(S)
for i, (t, im) in enumerate(fr):
    x, y = i % 8 * 242, i // 8 * 150
    if im: S.paste(im, (x, y + 14))
    D.text((x + 3, y + 1), '%.0fs' % t, fill=(255, 255, 0))
S.save(out)
