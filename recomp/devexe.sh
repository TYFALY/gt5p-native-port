#!/bin/sh
OUT=${OUT:-build_dev}   # OUT=build_rt sh devdll.sh = another output folder; copies exe/ini/shaders there on first use   GEN=obj_fast/gen = other game code objects
# Rebuilds runtime files into $OUT/ (exe + map) without touching build/: sh devexe.sh kernel [gcm spu ...]   DLL: devdll.sh
rm -f $OUT/gt5p.exe.old* 2>/dev/null; [ -f $OUT/gt5p.exe ] && mv -f $OUT/gt5p.exe $OUT/gt5p.exe.old$$   # a running game keeps its (renamed) file, so building never waits for it
CXX="/c/Program Files/LLVM/bin/clang++.exe"; LLD="/c/Program Files/LLVM/bin/lld-link.exe"
FL="-std=c++20 -ffreestanding -O1 -w -march=x86-64-v3 -fno-math-errno -fno-exceptions -fno-rtti -mno-stack-arg-probe -Iruntime"
mkdir -p $OUT/obj
for f in "$@"; do o=; case $f in gcm|spu) o=-O3;; esac; "$CXX" $FL $o $DBG -c runtime/$f.cpp -o $OUT/obj/$f.obj || exit 1; done
L=; for f in boot runtime gcm fs kernel spurs spu savedata pad audio window hle hle_names lv2 crt; do [ -f $OUT/obj/$f.obj ] && L="$L $OUT/obj/$f.obj" || L="$L build/$f.obj"; done
"$LLD" -nologo ${DBG:+-debug} -subsystem:console -entry:mainCRTStartup -nodefaultlib -stack:16777216,2097152 -map:$OUT/gt5p.map -out:$OUT/gt5p.exe $L ${GEN:-obj/gen}/*.obj obj/gen_spu/*.obj obj/gen_spu4/*.obj build/kernel32.lib build/user32.lib build/gdi32.lib && echo "dev exe ok"
