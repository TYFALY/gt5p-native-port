# Boot into a race, hold gas and press Select (change view) every few seconds; screenshots/views.png shows each view live.
#   python tools/views.py [views=4] [secs per view=7]       (RACE_DIR picks the run folder)
import sys, os, time, subprocess
from PIL import Image, ImageStat, ImageDraw
n = int((sys.argv[1:2] or [4])[0]); per = float((sys.argv[2:3] or [7])[0]); d = os.environ.get('RACE_DIR', 'racetest')
r = subprocess.run([sys.executable, '-u', 'tools/race.py'], capture_output=True, text=True); print(r.stdout.strip()); r.returncode and sys.exit(1)
def press(k, f): open(d + '/remote.txt', 'w').write('%d %s %d\n' % (time.time_ns() // 1000000 % 100000000, k, f))
def shot():
    for _ in range(8):
        b = open(d + '/last.bin', 'rb').read()
        if len(b) == 0x2000 * 1080:
            _, R, G, B = Image.frombytes('RGBA', (1920, 1080), b, 'raw', 'RGBA', 0x2000).split(); return Image.merge('RGB', (R, G, B))
        time.sleep(0.1)
S = Image.new('RGB', (3 * 640, n * 360)); D = ImageDraw.Draw(S)
press('C', 3000); time.sleep(8)                                      # the start camera hands over to the player
for v in range(n):
    if v: press('CE', 6); time.sleep(0.4); press('C', 3000)
    for k in range(3):
        time.sleep(per / 3); im = shot()
        if im:
            S.paste(im.resize((640, 360)), (k * 640, v * 360)); D.text((k * 640 + 4, v * 360 + 345), 'view %d  mean %.0f  white %.0f%%' % (v, sum(ImageStat.Stat(im).mean) / 3, 100 * sum(im.convert('L').histogram()[250:]) / (1920 * 1080)), fill=(255, 255, 0))
S.save('screenshots/views.png'); subprocess.run([sys.executable, 'tools/race.py', 'stop'])
