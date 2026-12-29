#!/bin/sh
# The folder "build" of a release: everything the launcher needs to make gt5p.exe on a PC without developer tools.
#   sh builder/makekit.sh <folder> <version>      needs LLVM and Python 3.11+ here; holds no game file and nothing made from one
set -e
cd "$(dirname "$0")/.."; K=$1; [ -n "$2" ] || { echo "usage: sh builder/makekit.sh <folder> <version>"; exit 1; }
[ ! -e "$K" ] || { echo "$K is already there"; exit 1; }
LL="/c/Program Files/LLVM"; CXX="$LL/bin/clang++.exe"; PY=$(cygpath -u "$(python -c 'import sys; print(sys.base_prefix)')")
mkdir -p "$K/recomp/runtime" "$K/recomp/lib" "$K/tools" "$K/clang/bin" "$K/python"; K=$(cd "$K" && pwd); printf '%s' "$2" > "$K/version.txt"
cp builder/build.py "$K/"; cp recomp/ppurecomp.py recomp/ppulocal.py recomp/hooks.py "$K/recomp/"; cp tools/spustatic.py tools/spugen.py "$K/tools/"
cp recomp/runtime/ppu.h recomp/runtime/spu.h recomp/runtime/spu_ops.inc recomp/runtime/runtime.h recomp/runtime/spu.cpp "$K/recomp/runtime/"
# the port's own runtime, compiled
cd recomp; FL="-std=c++20 -ffreestanding -O1 -w -march=x86-64-v3 -fno-math-errno -fno-exceptions -fno-rtti -mno-stack-arg-probe -Iruntime"
printf '%s\n' boot runtime gcm fs kernel spurs spu savedata pad audio window hle hle_names lv2 crt | xargs -P 8 -I{} sh -c 'x=; case $1 in gcm|spu) x=-O3;; crt) x=-fno-builtin;; esac; "$0" $2 $x -c runtime/$1.cpp -o "$3/recomp/lib/$1.obj"' "$CXX" {} "$FL" "$K"
[ "$(ls "$K/recomp/lib" | wc -l)" = 15 ]
# v03.00: the parts that call the game's functions by name, and the list of worker code the scan does not reach
mkdir -p "$K/recomp/lib_01292000"; cp spu_01292000.txt "$K/recomp/"
"$CXX" $FL -O3 -Df_0060A358=f_00743480 -Df_0060A438=f_00743538 -Df_004E2D70=f_005DBEB8 -Df_0062F040=f_0075D228 -c runtime/gcm.cpp -o "$K/recomp/lib_01292000/gcm.obj"
for l in kernel32 user32 gdi32; do cp build/$l.lib "$K/recomp/lib/"; done
# compiler and linker, with only the headers the game code includes
cp ../builder/LLVM-LICENSE.txt "$K/clang/LICENSE.txt"; cp "$LL/bin/clang++.exe" "$LL/bin/lld-link.exe" "$K/clang/bin/"; V=$(ls "$LL/lib/clang")
printf '#include "ppu.h"\n#include "spu.h"\n#include "runtime.h"\n#include <immintrin.h>\n#include <stddef.h>\n' > "$K/h.cpp"
for m in v3 v4; do "$CXX" -std=c++20 -ffreestanding -march=x86-64-$m -Iruntime -H -fsyntax-only -w "$K/h.cpp" 2>&1; done | tr -d '\r' | tr '\\' '/' | tr -s '/' | sed -n 's|.*/lib/clang/[0-9]*/include/||p' | sort -u > "$K/h.txt"
(cd "$LL/lib/clang/$V/include" && tar cf - -T "$K/h.txt") | (mkdir -p "$K/clang/lib/clang/$V/include" && tar xf - -C "$K/clang/lib/clang/$V/include"); rm "$K/h.cpp" "$K/h.txt"
# Python: the program and the part of its library in use, in the layout of the official "embeddable" package
cd "$PY"; D=$(basename "$(ls python3[0-9]*.dll | head -1)" .dll); cp python.exe $D.dll vcruntime140.dll "$K/python/"; cp LICENSE.txt "$K/python/LICENSE.txt"
cp DLLs/_ctypes.pyd DLLs/libffi*.dll DLLs/_hashlib.pyd DLLs/libcrypto*.dll "$K/python/" 2>/dev/null || true
python -I - "$K/python/$D.zip" <<'P'
import os, sys, zipfile
lib = os.path.dirname(os.__file__); z = zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED); skip = {'test', 'site-packages', 'idlelib', 'tkinter', 'ensurepip', 'lib2to3', 'turtledemo', 'distutils', 'pydoc_data', '__pycache__', 'unittest', 'sqlite3', 'asyncio', 'wsgiref', 'venv', 'dbm', 'curses', 'msilib', 'xmlrpc', 'xml', 'email', 'http', 'html'}
for d, ds, fs in os.walk(lib):
    ds[:] = [x for x in ds if x not in skip]
    for f in fs:
        if f.endswith('.py'): p = os.path.join(d, f); z.write(p, os.path.relpath(p, lib))
P
printf '%s.zip\n.\n' $D > "$K/python/$D._pth"
printf 'This folder makes gt5p.exe from your own copy of the game. The launcher uses it; there is nothing to start here.\r\n\r\nclang/   compiler and linker of the LLVM project, unchanged, see clang/LICENSE.txt: https://llvm.org\r\npython/  Python, see LICENSE.txt there: https://python.org\r\nthe rest belongs to the port: https://github.com/TYFALY/gt5p-native-port\r\n' > "$K/READ ME.txt"
du -sh "$K" "$K"/*
