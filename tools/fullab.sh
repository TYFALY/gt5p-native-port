#!/bin/sh
# Full-resolution A/B of renderer options with the dev build (recomp/devdll.sh): sh tools/fullab.sh <capture> "<args A>" "<args B>" -> screenshots/fullab.png
# (two crops of each picture at 2560x1440, A left, B right). NAME=value words set environment variables. Run from work/.
cap=$1; mkdir -p rp_dev_a rp_dev_b
run() { d=$1; shift; e=; a=; for w in $*; do case $w in --*) a="$a $w";; *) e="$e $w";; esac; done
  (cd rp_dev_$d && rm -f full.bmp && env GT5P_FULLDUMP=full.bmp $e timeout 60 ../recomp/build_dev/gt5p.exe --replay=../$cap $a > log.txt 2>&1; grep -a "REPLAY\] frame\|failed" log.txt | sed "s/^/$d: /"); }
run a "$2" & run b "$3" & wait
python - <<'P'
from PIL import Image
S = Image.new('RGB', (1610, 1410))
for k, n in enumerate('ab'):
    im = Image.open('rp_dev_%s/full.bmp' % n).convert('RGB'); print(n, im.size); im = im.resize((2560, 1440), Image.LANCZOS)
    im.save('rp_dev_%s/full.png' % n); S.paste(im.crop((880, 600, 1680, 1300)), (k * 810, 0)); S.paste(im.crop((0, 0, 800, 700)), (k * 810, 710))
S.save('screenshots/fullab.png')
P
