#!/bin/sh
# Rebuilds runtime files into build_dev/ (exe + map) without touching build/: sh devexe.sh kernel [gcm spu ...]   DLL: devdll.sh
rm -f build_dev/gt5p.exe.old* 2>/dev/null; [ -f build_dev/gt5p.exe ] && mv -f build_dev/gt5p.exe build_dev/gt5p.exe.old$$   # a running game keeps its (renamed) file, so building never waits for it
CXX="/c/Program Files/LLVM/bin/clang++.exe"; LLD="/c/Program Files/LLVM/bin/lld-link.exe"
FL="-std=c++20 -ffreestanding -O1 -w -march=x86-64-v3 -fno-math-errno -fno-exceptions -fno-rtti -mno-stack-arg-probe -Iruntime"
mkdir -p build_dev/obj
for f in "$@"; do o=; case $f in gcm|spu) o=-O3;; esac; "$CXX" $FL $o -c runtime/$f.cpp -o build_dev/obj/$f.obj || exit 1; done
L=; for f in boot runtime gcm fs kernel spurs spu savedata pad audio window hle hle_names lv2 crt; do [ -f build_dev/obj/$f.obj ] && L="$L build_dev/obj/$f.obj" || L="$L build/$f.obj"; done
"$LLD" -nologo -subsystem:console -entry:mainCRTStartup -nodefaultlib -stack:16777216,2097152 -map:build_dev/gt5p.map -out:build_dev/gt5p.exe $L obj/gen/*.obj obj/gen_spu/*.obj build/kernel32.lib build/user32.lib build/gdi32.lib && echo "dev exe ok"
