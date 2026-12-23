#!/bin/sh
# Proof for the FIFO fix (NOTES ag): races with a 1 ms gap forced into every SPU write that crosses a 1 MB boundary over a parked jump.
# mode 2 = unprotected as before (must desync), 3 = protected (must stay clean).   sh tools/fifotest.sh <run folder> <track> <mode...>
d=$1; t=$2; shift 2; mkdir -p soaks
for m in "$@"; do
  python tools/gt5.py start race --track $t --dir $d --res=1 --fifoold=$m > $d/load.txt 2>&1; python tools/stall.py 75 $d > $d/stall.txt
  cp $d/game.log soaks/fifo_mode$m.log; L=soaks/fifo_mode$m.log
  echo "mode $m: $(tail -1 $d/load.txt) | boundary writes $(grep -a -c 'across a 1 MB' $L) (max 20 logged), garbage $(grep -a -c 'FIFO?\] [is]' $L), outside map $(grep -a -c 'outside IO' $L), long waits $(grep -a -c 'waiting over 2 s' $L), stalls: $(tail -1 $d/stall.txt)"
  p=$(cat $d/pid.txt); GT5_PID=$p python tools/gt5.py quit > /dev/null 2>&1; sleep 2
done
