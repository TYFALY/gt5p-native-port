#!/bin/sh
# sh difftest/build.sh [obj folder of the old code] [of the new code]
export MSYS2_ARG_CONV_EXCL="*"; OLD=${1:-obj/gen}; NEW=${2:-obj/genl}; B="/c/Program Files/LLVM/bin"; mkdir -p difftest/bin
"$B/clang++.exe" -std=c++20 -ffreestanding -O2 -w -march=x86-64-v3 -fno-exceptions -fno-rtti -mno-stack-arg-probe -include intrin.h -Iruntime -c difftest/stub.cpp -o difftest/bin/stub.obj || exit 1
"$B/lld-link.exe" /nologo /dll /noentry /nodefaultlib /force:multiple /out:difftest/bin/old.dll difftest/bin/stub.obj "$OLD/*.obj" 2>&1 | head -5 &
"$B/lld-link.exe" /nologo /dll /noentry /nodefaultlib /force:multiple /out:difftest/bin/new.dll difftest/bin/stub.obj "$NEW/*.obj" 2>&1 | head -5 &
PATH="/c/msys64/mingw64/bin:$PATH" g++ -std=c++20 -O2 -w -march=x86-64-v3 -Iruntime difftest/difftest.cpp -o difftest/bin/difftest.exe -static -lwinmm || exit 1
wait
