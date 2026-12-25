#!/bin/sh
# Second pass over the game code (ppulocal.py) and its compile: gen/ -> genl/ -> obj/genl/. Only files whose text changed are compiled again (ALL=1 = everything).
CXX="/c/Program Files/LLVM/bin/clang++.exe"; mkdir -p obj/genl
FL="-std=c++20 -ffreestanding -O2 -DPPU_FAST -w -march=x86-64-v3 -fno-math-errno -fno-exceptions -fno-rtti -mno-stack-arg-probe -Iruntime $GFLX"
[ -n "$NOGEN" ] || python -I ppulocal.py gen genl || exit 1
ls genl/*.cpp | xargs -P ${J:-10} -I{} sh -c 'o=obj/genl/$(basename $1).obj; [ -z "$ALL" ] && [ "$o" -nt "$1" ] && [ "$o" -nt runtime/ppu.h ] || "$0" $2 -c "$1" -o "$o"' "$CXX" {} "$FL"
