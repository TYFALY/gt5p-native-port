#!/bin/sh
# Every SPU instruction in two versions of spu_ops.inc on the same registers: sh recomp/optest/build.sh OLD_GIT_REV [NEW_GIT_REV]   (from work/)
O=recomp/optest/bin; mkdir -p $O; git show $1:recomp/runtime/spu_ops.inc > $O/ops_old.inc; if [ -n "$2" ]; then git show $2:recomp/runtime/spu_ops.inc > $O/ops_new.inc; else cp recomp/runtime/spu_ops.inc $O/ops_new.inc; fi
python - <<'P'
import re
s=open('recomp/optest/bin/ops_new.inc').read(); o=open('recomp/optest/bin/ops_old.inc').read()
rx=r'(?:SPUOP void|\b(?:[WHBFD]|FC|DC|VF)_(?:IMM|RR|RRT|RI7|LANES|LANES_T)\()\s*(op_\w+)'
a,b=set(re.findall(rx,s)),set(re.findall(rx,o)); print('only in one version:',sorted(a^b))
skip={'op_heq','op_hgt','op_hlgt','op_heqi','op_hgti','op_hlgti'}
open('recomp/optest/bin/list.inc','w').write('\n'.join('X(%s)'%n for n in sorted((a&b)-skip)))
P
for v in x86-64-v3 x86-64-v4 znver4; do (PATH="/c/msys64/mingw64/bin:$PATH" g++ -O2 -march=$v -Wno-unused -Irecomp/runtime -I$O recomp/optest/optest.cpp -static -o $O/optest_$v.exe && echo "== $v" > $O/$v.txt && $O/optest_$v.exe >> $O/$v.txt) & done; wait; cat $O/x86-64-v3.txt $O/x86-64-v4.txt $O/znver4.txt
