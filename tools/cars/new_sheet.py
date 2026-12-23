# python tools/cars/new_sheet.py FROM TO : cars FROM..TO (e.g. 08_00 11_01), six photos each -> screenshots/cars/_sheet.png
import sys, glob, os
from PIL import Image, ImageDraw
a, b = sys.argv[1:3]; D = [d for d in sorted(glob.glob('screenshots/cars/[0-9][0-9]_[0-9][0-9]')) if a <= os.path.basename(d) <= b and os.path.exists(d + '/5.jpg')]
S = Image.new('RGB', (6 * 322, len(D) * 184)); W = ImageDraw.Draw(S)
for r, d in enumerate(D):
    for i in range(6): S.paste(Image.open('%s/%d.jpg' % (d, i)).convert('RGB').resize((320, 180)), (i * 322, r * 184))
    W.text((4, r * 184 + 165), os.path.basename(d), fill=(255, 255, 0))
S.save('screenshots/cars/_sheet.png'); print(len(D), 'cars')
