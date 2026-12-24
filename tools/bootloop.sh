#!/bin/sh
# Starts a race N times in run folder DIR and keeps the log of every failed start.  sh tools/bootloop.sh DIR N TRACK [game options]
D=$1; N=$2; T=$3; shift 3; export RACE_DIR=$D RACE_HUD_TIMEOUT=50 RACE_EXE=${RACE_EXE:-recomp/build/gt5p.exe}
for i in $(seq $N); do
  timeout 60 python tools/gt5.py start race --track $T "$@" > $D/start.txt 2>&1; P=$(cat $D/pid.txt); cp $D/start.txt $D/start_$i.txt
  if grep -q "in the race" $D/start.txt && GT5_PID=$P timeout 8 python tools/gt5.py page >/dev/null 2>&1; then R=ok; else R=FAILED; cp $D/game.log $D/fail_$i.log; tasklist //FI "PID eq $P" | grep -q gt5p && R="FAILED (still running: hung)"; tail -2 $D/start.txt; fi
  echo "$D $i $R $(grep -a -c 'CRASH\|STALL' $D/game.log) crash/stall lines"
  GT5_PID=$P timeout 8 python tools/gt5.py quit >/dev/null 2>&1; sleep 2
done
