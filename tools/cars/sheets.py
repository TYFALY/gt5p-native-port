# sheets.py: one row per car (name + 5 views), 5 cars per page -> screenshots/cars/sheet_NN.jpg
import glob, os
from PIL import Image
C = 'screenshots/cars'
cars = sorted(d for d in glob.glob(C + '/??_??') if os.path.exists(d + '/5.jpg'))
for p in range((len(cars) + 4) // 5):
    S = Image.new('RGB', (6 * 384, 5 * 216), (40, 0, 40))
    for i, d in enumerate(cars[p * 5:p * 5 + 5]):
        for k in range(6): S.paste(Image.open(d + '/%d.jpg' % k).resize((384, 216), Image.LANCZOS), (k * 384, i * 216))
        n = Image.open(d + '/name.png').crop((0, 205, 520, 241)).resize((390, 27)); S.paste(n, (0, i * 216 + 189))
    S.save(C + '/sheet_%02d.jpg' % p, quality=88)
print(len(cars), 'cars', (len(cars) + 4) // 5, 'pages')
