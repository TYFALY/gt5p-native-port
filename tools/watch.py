# Film a running game: python tools/watch.py [seconds] [step] [dir] -> screenshots/watch.png (timeline sheet)
import sys, time
from PIL import Image, ImageStat
secs, step = float((sys.argv[1:2] or [40])[0]), float((sys.argv[2:3] or [4])[0]); d = (sys.argv[3:4] or ['racetest'])[0]
t0 = time.time(); shots = []
while time.time() - t0 < secs:
    try:
        b = open(d + '/last.bin', 'rb').read()
        for w, h, pt in ((1280, 720, 0x2000), (1920, 1080, 0x2000), (1920, 1080, 0x1E00)):
            if len(b) == pt * h:
                _, r, g, bl = Image.frombytes('RGBA', (w, h), b, 'raw', 'RGBA', pt).split(); shots.append((time.time() - t0, Image.merge('RGB', (r, g, bl)).resize((480, 270)))); break
    except OSError: pass
    time.sleep(step)
S = Image.new('RGB', (4 * 480, (len(shots) + 3) // 4 * 270))
for i, (t, im) in enumerate(shots): S.paste(im, (i % 4 * 480, i // 4 * 270))
S.save('screenshots/watch.png'); print(' '.join('%.0f:%.0f' % (t, sum(ImageStat.Stat(im).mean) / 3) for t, im in shots))
