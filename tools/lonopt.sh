#!/bin/sh
# Alternates option sets on one build in the same London start: RACE_EXE=... sh tools/lonopt.sh rounds "--pin=1" "--pin=2" ... ; about 55 s per run. Prints fps, waits, draw time.
n=$1; shift; for i in $(seq $n); do for o in "$@"; do echo "== $o"; sh tools/lonm.sh $o | grep -a -v "draws per flip\|^flips\|in the race\|AVX"; done; done
