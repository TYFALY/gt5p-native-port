#!/bin/sh
# sh difftest/run.sh SEED [share, 1 = all functions, 10 = a tenth]: 6 processes; prints differences, totals and the outside calls whose argument registers differ
S=${1:-1}; N=${2:-1}; cd "$(dirname "$0")/bin" || exit 1; P=6
for k in 0 1 2 3 4 5; do ./difftest.exe old.dll new.dll ../../genl/regs.bin ../../../elf/EMAIN.elf $S $k $((P*N)) > out_$S.$k.txt 2>&1 & done; wait
grep -h "^DIFF" out_$S.?.txt | cut -c1-${W:-260} | head -${MAX:-40}; grep -h "^part" out_$S.?.txt; echo "sites: $(grep -h '^SITE' out_$S.?.txt | awk '{print $2,$3}' | sort -u | wc -l), r3/r4/f1: $(grep -h '^SITE' out_$S.?.txt | awk '$3==3||$3==4||$3==33' | awk '{print $2,$3}' | sort -u | tr '\n' ';' | cut -c1-500)"
