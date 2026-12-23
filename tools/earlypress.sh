#!/bin/sh
# Does pressing Cross while Track Select opens leave it stuck? usage: RACE_DIR=dir [RACE_EXE=exe] sh tools/earlypress.sh name
d=${RACE_DIR:-racetest}
python -u tools/race.py --menu > $d/early.txt 2>&1 || { echo "$1: menu not reached"; exit 1; }
i=1; while [ $i -le 14 ]; do echo "8$i$$ C 5" > $d/remote.txt; sleep 1.3; i=$((i+1)); done
python tools/shot2png.py $d/last.bin screenshots/early_$1.png > /dev/null
python tools/race.py stop
