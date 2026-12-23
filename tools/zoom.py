# Same small areas of several pictures side by side, enlarged without smoothing.  python tools/zoom.py out.png a.bmp b.bmp ... -- x0,y0,x1,y1 ...   (areas in 3840x2160 pixels)
import sys; from PIL import Image
a = sys.argv[2:]; k = a.index('--'); I = [Image.open(f).convert('RGB') for f in a[:k]]; B = [list(map(int, b.split(','))) for b in a[k + 1:]]; W = 1920 // len(I)
H = [W * (b[3] - b[1]) // (b[2] - b[0]) for b in B]; S = Image.new('RGB', (W * len(I), sum(H))); y = 0
for b, h in zip(B, H):
    for c, i in enumerate(I): q = i.width / 3840; S.paste(i.crop([int(v * q) for v in b]).resize((W - 4, h - 4), 0), (c * W, y))
    y += h
S.save(sys.argv[1])
