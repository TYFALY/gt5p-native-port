"""Drives every track once so that the game learns which big textures belong to it (texpack.use, NOTES aw), with photos from the bumper and the cockpit.
RACE_EXE=... RACE_DIR=... SPAWN_DIR=... python -u tools/teach.py OUT [track ...]   ~50 s per track -> screenshots/_OUT.png"""
import sys, time; sys.path.insert(0, 'tools'); import gt5, spawn; from PIL import Image
out = sys.argv[1]; T = sys.argv[2:] or ['highspeedring', 'daytona', 'new_fisco', 'eiger_short', 'suzuka', 'london']; S = Image.new('RGB', (1920, 540 * len(T)))
spawn.menu(('--mute',))
for i, t in enumerate(T):
    t0 = time.time(); spawn.race(t); gt5.cmd('pad C 60000 128 128'); time.sleep(12)
    for v in (0, 1):
        f = 'screenshots/_%s_%s_%d.png' % (out, t, v); gt5.shot(f); S.paste(Image.open(f).convert('RGB').resize((960, 540)), (v * 960, i * 540)); gt5.cmd('pad CE 6 128 128'); time.sleep(.5); gt5.cmd('pad C 60000 128 128'); time.sleep(3)
    time.sleep(5); s = dict(l.split(' ', 1) for l in gt5.cmd('status').splitlines() if ' ' in l); print(t, '%.0f s' % (time.time() - t0), 'fps', s['fps'], s['texpack'], flush=True); S.save('screenshots/_%s.png' % out); spawn.leave()
gt5.cmd('quit')
