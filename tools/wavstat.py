# loudness timeline of a recording made with --wav:  python tools/wavstat.py racetest/audio.wav [screenshots/audio.png]
import sys, numpy as np
from PIL import Image, ImageDraw
b = open(sys.argv[1], 'rb').read()[44:]
a = np.frombuffer(b[:len(b) // 4 * 4], '<i2').reshape(-1, 2).astype(np.float32) / 32768
print('%.1f s recorded' % (len(a) / 48000))
for i in range(0, len(a), 48000 * 5):
    c = a[i:i + 48000 * 5]; rms = float(np.sqrt((c ** 2).mean())); pk = float(np.abs(c).max())
    print('%4d s  rms %.4f  peak %.3f  clipped %.2f%%  %s' % (i // 48000, rms, pk, 100 * (np.abs(c) > 0.999).mean(), '#' * int(rms * 200)))
if len(sys.argv) > 2 and len(a) > 2048:
    W, H = 1200, 400; m = a.mean(1); hop = max(1, (len(m) - 2048) // W)
    S = np.stack([np.abs(np.fft.rfft(m[x * hop:x * hop + 2048] * np.hanning(2048)))[:400] for x in range(min(W, (len(m) - 2048) // hop))], 1)
    S = np.clip((np.log10(S + 1e-4) + 2) / 4, 0, 1)[::-1]
    Image.fromarray((S * 255).astype(np.uint8)).save(sys.argv[2])
blk = np.abs(a[:len(a) // 256 * 256]).reshape(-1, 512).max(1) == 0
live = blk[int(15 * 187.5):]
if len(live): print('silent 5 ms blocks after 15 s: %.1f%%  (chopped-up audio shows up as a high number here)' % (100 * live.mean()))
