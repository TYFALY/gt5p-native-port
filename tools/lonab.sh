#!/bin/sh
# Alternates two builds in the same London start: sh tools/lonab.sh folderA folderB [rounds] ; about 65 s per run
for i in $(seq ${3:-2}); do for b in $1 $2; do echo "== $b"; RACE_EXE=$b/gt5p.exe sh tools/lonm.sh | grep -v "draws per flip\|flips\|AVX\|in the race"; sleep 2; done; done
