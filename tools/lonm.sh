#!/bin/sh
# NOTRACE=1: only the fps (writing the three traces costs a dip of its own at seconds 2, 5 and 8).
# London start with the full grid: fps per second, main thread's waits for SPU jobs, draw time.  RACE_EXE=... sh tools/lonm.sh [game options]
[ -n "$REUSE" ] || ! tasklist | grep -qi "gt5p.exe" || { echo "NOT VALID: a gt5p.exe is STILL RUNNING"; exit 1; }
rm -f racetest/quiet.txt; export RACE_HUD_TIMEOUT=60 RACE_EXE=${RACE_EXE:-recomp/build/gt5p.exe}
[ -n "$REUSE" ] || timeout 80 python tools/gt5.py start race --track ${TRACK:-london} --res=2 --ssx=2 --ssy=2 --texup --rtgi --fxaa --framegen=1 --speedguard=0 "$@" | tail -1
cp racetest/game.log "${KEEP:-racetest/lonm_start.log}"; tail -n +1 racetest/game.log | grep -a "CRASH\|STALL" | head -3; touch racetest/quiet.txt; export GT5_PID=$(cat racetest/pid.txt)
L=$(grep -a -c "\[FPS\]" racetest/game.log); python tools/gt5.py steer 0 1 2400 >/dev/null || { echo "GAME DIED, log kept in ${KEEP:-racetest/lonm_start.log}"; rm -f racetest/quiet.txt; exit 1; }; if [ -n "$NOTRACE" ]; then sleep 17; else for k in 1 2 3; do sleep 2.6; python tools/gt5.py trace t$k.bin 300 >/dev/null; done; sleep 9; fi
grep -a "\[FPS\]" racetest/game.log | tail -n +$((L+1)) | awk '{f[NR]=$2; s+=$2; printf "%d ",$2} END{printf "\nmean %.1f over %d s\n",s/NR,NR}'
python tools/gt5.py quit >/dev/null; rm -f racetest/quiet.txt; for k in 1 2 3; do python tools/spinwait.py racetest/t$k.bin 2>/dev/null | head -1; python tools/timeline.py racetest/t$k.bin screenshots/tl$k.png | head -2; done
grep -a "GPROF" racetest/game.log | tail -9 | sed -E 's/.*frames ([0-9]+) draws ([0-9]+) \| draw ([0-9]+)ms.*/\1 \2 \3/' | awk '{printf "%d draws %.1f ms | ",$2/$1,$3/$1} END{print ""}'; grep -a "AVX\|CRASH\|STALL" racetest/game.log | head -3
