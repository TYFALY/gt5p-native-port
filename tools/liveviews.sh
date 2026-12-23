#!/bin/sh
# Live race in run folder $1: pictures at the start, driving and in the other camera views -> screenshots/live.png, plus fps and warnings. Options after $1 go to the game.
while [ -e PERF_LOCK ]; do sleep 5; done   # speed is being measured
d=$1; shift; export RACE_DIR=$d RACE_HUD_TIMEOUT=120; rm -f screenshots/live_*.png
python tools/gt5.py start race --dir $d "$@" | tail -1; export GT5_PID=$(cat $d/pid.txt); s() { python tools/gt5.py shot screenshots/live_$1.png > /dev/null; }
if python tools/gt5.py status > /dev/null 2>&1; then
s a; python tools/gt5.py steer 0 1 3000; sleep 8; s b; python tools/gt5.py perf 4; for v in 1 2 3; do python tools/gt5.py press select; sleep 4; s v$v; done; python tools/gt5.py quit; fi
python -c "
from PIL import Image
S=Image.new('RGB',(1920,1620))
for i,n in enumerate(('a','b','v1','v2','v3')):
    try: S.paste(Image.open(f'screenshots/live_{n}.png').convert('RGB').resize((960,540)),((i%2)*960,(i//2)*540))
    except OSError as e: print('missing', n)
S.save('screenshots/live.png')"
grep -a "CRASH\|FIFO?\|STALL\|VRAM\|failed" $d/game.log | head -20
