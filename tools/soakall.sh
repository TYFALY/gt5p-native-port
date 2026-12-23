#!/bin/sh
# Soak a queue of tracks one after another in one run folder; keeps every log and picture. Run from work/ (Git Bash).
#   sh tools/soakall.sh racetest2 900 0 2 5          tracks 0, 2, 5 for 15 min each in racetest2
#   GT5P_ARGS=--cores=4 LABEL=c4 sh tools/soakall.sh racetest 900 1
# Results: soaks/t<track><label>.txt (race.py output), .log (game log), _NN.png (a picture every 150 s). Start one per folder, two at most.
d=$1; secs=$2; shift 2
tag=${d}_; [ "$d" = racetest ] && tag=
mkdir -p soaks
for t in "$@"; do
  o=soaks/t$t$LABEL; : > $o.start   # only pictures newer than this belong to this run
  RACE_DIR=$d python tools/race.py --track $t --soak $secs > $o.txt 2>&1
  echo "exit $?" >> $o.txt
  if grep -q "could not select\|never reached" $o.txt; then echo "retry" >> $o.txt; RACE_DIR=$d python tools/race.py --track $t --soak $secs >> $o.txt 2>&1; echo "exit $?" >> $o.txt; fi   # lost in the menus: once more
  cp $d/game.log $o.log
  new() { [ "$1" -nt $o.start ] && cp "$1" "$2"; }
  new screenshots/${tag}race_track.png ${o}_track.png
  for f in screenshots/${tag}soak_??.png; do new "$f" ${o}_${f##*soak_}; done
  if grep -q "never reached\|could not" $o.txt; then new screenshots/${tag}race_stuck.png ${o}_stuck.png; fi
  grep -q "frozen" $o.txt && new screenshots/${tag}race_hang.png ${o}_hang.png
  rm -f $o.start
  echo "== track $t $LABEL"; cat $o.txt
done
