# London start, sampled: sh tools/lonprof.sh [seconds]   RACE_EXE picks the build (default build_dev, DLL built with SYM=1)
rm -f racetest/quiet.txt; export RACE_HUD_TIMEOUT=60 RACE_EXE=${RACE_EXE:-recomp/build_dev/gt5p.exe}
timeout 80 python tools/gt5.py start race --track ${TRACK:-london} --res=2 --ssx=2 --ssy=2 --texup --rtgi --fxaa --framegen=1 --speedguard=0 $OPT | tail -1; touch racetest/quiet.txt; export GT5_PID=$(cat racetest/pid.txt)
python tools/gt5.py steer 0 1 2400 >/dev/null; sleep 3; python tools/dllprof.py ${1:-8} $(dirname $RACE_EXE)/gt5p_gpu.dll | head -${LINES_:-42}; sleep 6
grep -a "\[FPS\]" racetest/game.log | tail -20 | awk '{printf "%d ",$2} END{print ""}'
grep -a "GPROF" racetest/game.log | tail -9 | sed -E 's/.*frames ([0-9]+) draws ([0-9]+) \| draw ([0-9]+)ms \(tex ([0-9]+)ms.*/\1 \2 \3 \4/' | awk '{printf "  %d draws per frame, %.2f ms per frame (textures %.2f), %.2f us per draw\n",$2/$1,$3/$1,$4/$1,1000*$3/$2}'
python tools/gt5.py quit >/dev/null; rm -f racetest/quiet.txt
