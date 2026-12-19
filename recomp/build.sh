#!/bin/sh
# Builds the recompiled game (gt5p.exe) and the validation harness. Run from work/recomp.
#   sh build.sh             full build
#   sh build.sh --skip-gen  relink only, keep recompiled game objects
set -e
CXX="/c/Program Files/LLVM/bin/clang++.exe"
LLD="/c/Program Files/LLVM/bin/lld-link.exe"
FL="-std=c++20 -ffreestanding -O1 -w -march=x86-64-v3 -fno-math-errno -fno-exceptions -fno-rtti -mno-stack-arg-probe -Iruntime"
LDF="-nologo -subsystem:console -entry:mainCRTStartup -nodefaultlib -stack:16777216,2097152"
mkdir -p obj/gen build

"/c/Program Files/LLVM/bin/llvm-dlltool.exe" -d build/kernel32.def -l build/kernel32.lib -m i386:x86-64
printf "LIBRARY user32.dll\nEXPORTS\nGetAsyncKeyState\nRegisterClassA\nCreateWindowExA\nDefWindowProcA\nPeekMessageA\nDispatchMessageA\nAdjustWindowRect\nGetDC\nReleaseDC\nGetClientRect\nLoadCursorA\nSetProcessDPIAware\nGetSystemMetrics\nSetWindowLongPtrA\nSetWindowPos\nGetWindowRect\nMonitorFromWindow\nGetMonitorInfoA\nShowCursor\nGetPropA\n" > build/user32.def
printf "LIBRARY gdi32.dll\nEXPORTS\nStretchDIBits\nSetStretchBltMode\nPatBlt\n" > build/gdi32.def
"/c/Program Files/LLVM/bin/llvm-dlltool.exe" -d build/gdi32.def -l build/gdi32.lib -m i386:x86-64
"/c/Program Files/LLVM/bin/llvm-dlltool.exe" -d build/user32.def -l build/user32.lib -m i386:x86-64

# 009798A8 is the game's busy-wait for SPU job completion: yield inside the loop so it does not starve the SPU threads
f=gen/ppu_183.cpp
if ! grep -q ppu_spin_wait $f; then
  sed -i '/^PPU_FUNC(009798A8)/,/^L_00979984:/s|^  goto L_00979928;|  { extern void ppu_spin_wait(); ppu_spin_wait(); } goto L_00979928;|' $f
  "$CXX" $FL -c $f -o obj/$f.obj
fi
if [ "$1" != "--skip-gen" ]; then
  ls gen/*.cpp | xargs -P 12 -I{} "$CXX" $FL -c {} -o obj/{}.obj
fi
"$CXX" $FL -O3 -c runtime/gcm.cpp -o build/gcm.obj
"$CXX" $FL -O3 -c runtime/spu.cpp -o build/spu.obj
# recompiled SPU blocks: tools/spugen.py writes gen_spu/*.cpp; only changed files are recompiled
mkdir -p obj/gen_spu
[ -f gen_spu/table.cpp ] || python ../tools/spugen.py
ls gen_spu/*.cpp | xargs -P 12 -I{} sh -c 'o=obj/$1.obj; [ "$o" -nt "$1" ] && [ "$o" -nt runtime/spu_ops.inc ] || "$0" $2 -O2 -c "$1" -o "$o"' "$CXX" {} "$FL"
for f in runtime hle hle_names lv2 fs kernel spurs savedata pad audio window boot; do "$CXX" $FL -c runtime/$f.cpp -o build/$f.obj; done
"$CXX" $FL -fno-builtin -c runtime/crt.cpp -o build/crt.obj
"$CXX" $FL -c tests/find_libc.cpp -o build/find_libc.obj
"$CXX" $FL -c build/leaf_list.cpp -o build/leaf_list.obj
COMMON="build/runtime.obj build/gcm.obj build/fs.obj build/kernel.obj build/spurs.obj build/spu.obj build/savedata.obj build/pad.obj build/audio.obj build/window.obj build/hle.obj build/hle_names.obj build/lv2.obj build/crt.obj obj/gen/*.obj obj/gen_spu/*.obj build/kernel32.lib build/user32.lib build/gdi32.lib"
"$LLD" $LDF -map:build/gt5p.map -out:build/gt5p.exe build/boot.obj $COMMON
"$LLD" $LDF -out:build/find_libc.exe build/find_libc.obj build/leaf_list.obj $COMMON
PATH="/c/msys64/mingw64/bin:$PATH" g++ -O2 -shared -static -s gpu/gpu.cpp -o build/gt5p_gpu.dll -ld3d11 -ld3dcompiler_47 -ldxgi -lwinmm
echo built build/gt5p.exe build/find_libc.exe
