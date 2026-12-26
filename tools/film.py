"""Every picture that goes to the screen, one after another: python tools/film.py N [folder] [first] [step] [crop x0 y0 x1 y1 in 0..1]  (game running) -> folder/film###.raw + screenshots/film.png
Red corner = picture made by frame generation. film.sheet(folder, picks, crop, out) draws a sheet of an existing film."""
import sys, os; sys.path.insert(0, 'tools'); import gt5
from PIL import Image, ImageDraw
def take(n, d):
    os.makedirs(d, exist_ok=True); r = gt5.cmd('film %d %s' % (n, os.path.abspath(d).replace('\\', '/'))); return r
def index(d): return [(int(a), int(b), float(c), int(w), int(h)) for a, b, c, w, h in (l.split() for l in open(d + '/film.txt'))]
def pic(d, e): return Image.frombytes('RGBA', (e[3], e[4]), open('%s/film%03d.raw' % (d, e[0]), 'rb').read(), 'raw', 'RGBA').convert('RGB')
def sheet(d, picks=None, crop=(0, 0, 1, 1), out='screenshots/film.png', cols=4, width=640):
    I = index(d); I = [I[i] for i in picks if i < len(I)] if picks is not None else I; w, h = I[0][3:]; b = (int(crop[0] * w), int(crop[1] * h), int(crop[2] * w), int(crop[3] * h)); H = width * (b[3] - b[1]) // (b[2] - b[0])
    S = Image.new('RGB', (cols * width, (len(I) + cols - 1) // cols * H))
    for i, e in enumerate(I):
        im = pic(d, e).crop(b).resize((width, H), Image.LANCZOS); g = ImageDraw.Draw(im); g.rectangle((0, 0, 60, 14), fill=(200, 0, 0) if e[1] else (0, 90, 0)); g.text((3, 1), '%d %.3f' % (e[0], e[2]), fill=(255, 255, 255)); S.paste(im, (i % cols * width, i // cols * H))
    S.save(out)
if __name__ == '__main__':
    a = sys.argv[1:]; d = a[1] if len(a) > 1 else 'racetest/film'; print(take(int(a[0]), d)); n = len(index(d)); f, s = int(a[2]) if len(a) > 2 else 0, int(a[3]) if len(a) > 3 else max(1, n // 24); sheet(d, range(f, n, s), tuple(map(float, a[4:8])) if len(a) > 7 else (0, 0, 1, 1))
