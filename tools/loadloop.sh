#!/bin/sh
# Loads one track again and again and keeps the evidence of every freeze: sh tools/loadloop.sh <run folder> <track> <times> [game options]   (RACE_EXE picks the build)
# Result: soaks/load_t<track>_<n>.txt/.log + stall samples for runs with a freeze; one line per run on screen.
d=$1; t=$2; n=$3; shift 3; mkdir -p soaks
for i in $(seq 1 $n); do
  rm -f $d/stall_*.txt; RACE_HUD_TIMEOUT=${RACE_HUD_TIMEOUT:-90} python tools/gt5.py start race --track $t --dir $d "$@" > $d/load.txt 2>&1 &
  sleep 20; python tools/stall.py ${STALL_SECS:-70} $d > $d/stall.txt; wait
  s=$(grep -a "waiting over 2 s\|acquire timeout\|FIFO?\] [is]\|across a 1 MB" $d/game.log | tr '\n' '|')
  echo "run $i: $(tail -1 $d/load.txt) | $(tail -1 $d/stall.txt) | $s"
  if [ -n "$s" ] || [ -f $d/stall_0.txt ]; then cp $d/game.log soaks/load_t${t}_$i.log; for f in $d/stall_?.txt; do [ -f $f ] && cp $f soaks/load_t${t}_${i}_$(basename $f); done; fi
  p=$(cat $d/pid.txt); GT5_PID=$p python tools/gt5.py quit > /dev/null 2>&1; sleep 2
done
