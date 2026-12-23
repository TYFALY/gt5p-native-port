# python tools/cars/allsheet.py FROM TO : cars FROM..TO-1 of the alphabetical list -> screenshots/cars/_sheet.png
import sys, json, os
from PIL import Image, ImageDraw
O = 'screenshots/cars/all'; N = json.load(open(O + '/names.json')); C = sorted(N, key=lambda c: N[c])[int(sys.argv[1]):int(sys.argv[2])]
S = Image.new('RGB', (5 * 386, len(C) * 219)); W = ImageDraw.Draw(S)
for r, c in enumerate(C):
    for i in range(5):
        f = '%s/%s_%d.jpg' % (O, c, i)
        if os.path.exists(f): S.paste(Image.open(f).resize((384, 216)), (i * 386, r * 219))
    W.text((4, r * 219 + 200), '%s %s' % (c, N[c]), fill=(255, 255, 0))
S.save('screenshots/cars/_sheet.png'); print(len(C))
