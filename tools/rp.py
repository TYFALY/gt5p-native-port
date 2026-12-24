# replay one capture with the current build: python tools/rp.py racetest/racemode.cap out.png [extra gt5p args]
import sys, os, subprocess
from PIL import Image
cap, out = sys.argv[1], sys.argv[2]; d, n = os.path.split(cap)
if os.path.exists(d + '/replay_out.bin'): os.remove(d + '/replay_out.bin')
r = subprocess.run([os.path.abspath(os.environ.get('RACE_EXE', 'recomp/build/gt5p.exe')), f'--replay={n}'] + sys.argv[3:], cwd=d, capture_output=True, timeout=120, env=dict(os.environ))
open(d + '/replay.log', 'wb').write(r.stdout)
b = open(d + '/replay_out.bin', 'rb').read()
for w, h, pt in ((1280, 720, 0x2000), (1920, 1080, 0x2000), (1920, 1080, 0x1E00), (1280, 1080, 0x1400)):
    if len(b) == pt * h:
        _, R, G, B = Image.frombytes('RGBA', (w, h), b, 'raw', 'RGBA', pt).split(); im = Image.merge('RGB', (R, G, B)); im.save(out); print(out, im.convert('L').getextrema()); break
