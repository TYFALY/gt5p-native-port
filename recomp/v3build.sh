#!/bin/sh
# Experimental: builds v3/gt5p.exe from the v03.00 program. Hooks: only the ones hooks.py maps for v03.00. Needs v3/gen and v3/gen_spu (ppurecomp.py, spugen.py with SPU_OUT=v3). Run from work/recomp.
CXX="/c/Program Files/LLVM/bin/clang++.exe"; LLD="/c/Program Files/LLVM/bin/lld-link.exe"; J=${J:-10}
FL="-std=c++20 -ffreestanding -w -gline-tables-only -gcodeview ${GF} -march=x86-64-v3 -fno-math-errno -fno-exceptions -fno-rtti -mno-stack-arg-probe -Iruntime"
mkdir -p v3/genl v3/obj/genl v3/obj/gen_spu v3/obj/gen_spu4 v3/build
python -I hooks.py v3/gen || exit 1
python -I ppulocal.py v3/gen v3/genl || exit 1
V4="-march=x86-64-v4 -mavx512vbmi -mprefer-vector-width=128 -Dg_spu_block_tables=g_spu4_block_tables -Dg_spu_block_counts=g_spu4_block_counts -Dg_spu_table_count=g_spu4_table_count"; for i in $(seq 0 47); do V4="$V4 -Dspu_blocks_$i=spu4_blocks_$i"; done
cat > v3/cc.sh <<X
o="\$1"; s="\$2"; shift 2; [ "\$o" -nt "\$s" ] && exit 0; "$CXX" $FL "\$@" -c "\$s" -o "\$o.part" && mv "\$o.part" "\$o"
X
{ for f in v3/genl/*.cpp; do echo "v3/obj/genl/$(basename $f).obj $f -O2 -DPPU_FAST"; done; for f in v3/gen_spu/*.cpp; do echo "v3/obj/gen_spu/$(basename $f).obj $f -O2"; echo "v3/obj/gen_spu4/$(basename $f).obj $f -O2 $V4"; done; } > v3/jobs.txt
xargs -P $J -L 1 sh v3/cc.sh < v3/jobs.txt || { echo "compile error"; exit 1; }
MAP="-Df_0060A358=f_00743480 -Df_0060A438=f_00743538 -Df_004E2D70=f_005DBEB8 -Df_0062F040=f_0075D228"
rm -f v3/build/gcm.obj; sh v3/cc.sh v3/build/gcm.obj runtime/gcm.cpp -O3 $MAP || exit 1
sh v3/cc.sh v3/build/spu.obj runtime/spu.cpp -O3 || exit 1
for f in runtime hle hle_names lv2 fs kernel spurs savedata pad audio window boot crt; do rm -f v3/build/$f.obj; sh v3/cc.sh v3/build/$f.obj runtime/$f.cpp -O1 $([ $f = crt ] && echo -fno-builtin) || exit 1; done
# (the driving features call a few functions of the program by name: the -D above give their v03.00 names; a new one gets a do-nothing stub)
python - <<'P'
import re, glob
h = sorted(set(re.findall(r'(?<![\w:])f_([0-9A-F]{8})\(', open('runtime/drive.inc').read() + open('runtime/smoke.inc').read())))
have = set()
for f in glob.glob('v3/genl/*.cpp'): have.update(re.findall(r'^PPU_FUNC\(([0-9A-F]{8})\)', open(f).read(), re.M))
open('v3/stubs.cpp', 'w').write('#include "ppu.h"\n' + ''.join('PPU_FUNC(%s) { (void)c; (void)m; }\n' % a for a in h if a not in have and a not in ('0060A358', '0060A438', '004E2D70', '0062F040')))
P
rm -f v3/build/stubs.obj; sh v3/cc.sh v3/build/stubs.obj v3/stubs.cpp -O1 || exit 1
"$LLD" -nologo -debug -pdb:v3/gt5p.pdb -subsystem:console -entry:mainCRTStartup -nodefaultlib -stack:16777216,2097152 -map:v3/build/gt5p.map -out:v3/gt5p.exe v3/build/*.obj v3/obj/genl/*.obj v3/obj/gen_spu/*.obj v3/obj/gen_spu4/*.obj build/kernel32.lib build/user32.lib build/gdi32.lib && echo "built v3/gt5p.exe"
