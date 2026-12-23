#!/bin/sh
# Waits for a free graphics card, then compares race-start speed: release settings, 4x height, minimum graphics, old interrupt timing. sh tools/speedab.sh [max minutes to wait] [names...]
R="--res=2 --ssx=2 --ssy=2 --texup --rtgi --fxaa --speedguard=0"
one() { n=$1; shift; echo "== $n"; python tools/startfps.py 20 "$@"; }
python tools/gpufree.py ${1:-60} || exit 1
shift; trap 'rm -f PERF_LOCK' EXIT
for n in ${*:-release high min oldirq}; do case $n in
release) one $n $R;; high) one $n $(echo $R | sed s/ssy=2/ssy=4/);; min) one $n --res=1 --speedguard=0;; oldirq) one $n $R --irqvbl=1;; esac; done
