#!/bin/sh
# Builds the whole port from your own copy of the game, in one go (Git Bash or MSYS2 on Windows):
#   sh build_game.sh path/to/EMAIN.elf
# The finished game is put in release/. Running it again only repeats what changed.
set -e
cd "$(dirname "$0")"
die() { echo "build_game: $1" >&2; exit 1; }
[ -n "$1" ] || die "name your EMAIN.elf: sh build_game.sh path/to/EMAIN.elf"
[ -f "$1" ] || die "no such file: $1"
command -v python > /dev/null || die "Python 3 is needed (python)"
[ -f "/c/Program Files/LLVM/bin/clang++.exe" ] || die "LLVM is needed in C:\\Program Files\\LLVM (llvm.org)"
[ -f /c/msys64/mingw64/bin/g++.exe ] || die "MinGW-w64 is needed in C:\\msys64 (msys2.org, then: pacman -S mingw-w64-x86_64-gcc)"
mkdir -p elf texdump
[ "$1" -ef elf/EMAIN.elf ] || cp "$1" elf/EMAIN.elf

echo "== game code to C++"
[ -f recomp/gen/ppu_table.cpp ] || (cd recomp && python -I ppurecomp.py ../elf/EMAIN.elf - gen --units 256)
[ -f recomp/gen_spu/table.cpp ] || { python tools/spustatic.py && python tools/spugen.py texdump/spustatic.bin; }
echo "== compile"
rm -f recomp/build/gt5p.exe recomp/build/gt5p_gpu.dll   # so that a failed build cannot pass for a new one
(cd recomp && sh build.sh)
sh launcher/build.sh
for f in recomp/build/gt5p.exe recomp/build/gt5p_gpu.dll launcher/build/PrologueLauncher.exe; do [ -f "$f" ] || die "$f was not built, see the messages above"; cp "$f" release/; done
echo "Done. Start release/PrologueLauncher.exe"
