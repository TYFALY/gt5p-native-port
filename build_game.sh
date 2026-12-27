#!/bin/sh
# Builds the whole port from your own copy of the game, in one go (Git Bash or MSYS2 on Windows):
#   sh build_game.sh path/to/EMAIN.elf                 with functions.csv already in this folder
#   sh build_game.sh path/to/EMAIN.elf path/to/ghidra  makes functions.csv first (Ghidra 12, about 10 minutes)
# The finished game is put in release/. Running it again only repeats what changed.
set -e
cd "$(dirname "$0")"
die() { echo "build_game: $1" >&2; exit 1; }
[ -n "$1" ] || die "name your EMAIN.elf: sh build_game.sh path/to/EMAIN.elf [path/to/ghidra]"
[ -f "$1" ] || die "no such file: $1"
command -v python > /dev/null || die "Python 3 is needed (python)"
[ -f "/c/Program Files/LLVM/bin/clang++.exe" ] || die "LLVM is needed in C:\\Program Files\\LLVM (llvm.org)"
[ -f /c/msys64/mingw64/bin/g++.exe ] || die "MinGW-w64 is needed in C:\\msys64 (msys2.org, then: pacman -S mingw-w64-x86_64-gcc)"
mkdir -p elf texdump
[ "$1" -ef elf/EMAIN.elf ] || cp "$1" elf/EMAIN.elf

if [ ! -f functions.csv ]; then
  [ -f "$2/support/analyzeHeadless.bat" ] || die "functions.csv is missing. Name your Ghidra folder as well, to make it: sh build_game.sh $1 path/to/ghidra_12.x_PUBLIC"
  echo "== function map (Ghidra)"
  mkdir -p ghidra_proj; w() { cygpath -aw "$1"; }
  # through a batch file, because a folder name with spaces does not survive the way from sh to a .bat
  printf '@echo off\r\ncall "%s" "%s" GT5PMAP -import "%s" -overwrite -processor PowerPC:BE:64:A2ALT-32addr -scriptPath "%s" -preScript SeedOpdAndExport.java seed -postScript SeedOpdAndExport.java export "%s"\r\n' \
    "$(w "$2/support/analyzeHeadless.bat")" "$(w "$PWD/ghidra_proj")" "$(w "$PWD/elf/EMAIN.elf")" "$(w "$PWD/tools/ghidra_scripts")" "$(w "$PWD/functions.csv")" > ghidra_proj/map.bat
  cmd //c "ghidra_proj\\map.bat" < /dev/null > ghidra_map.log 2>&1 || true
  [ -f functions.csv ] || die "Ghidra made no function map, see ghidra_map.log"
fi

echo "== game code to C++"
[ -f recomp/gen/ppu_table.cpp ] || (cd recomp && python -I ppurecomp.py ../elf/EMAIN.elf ../functions.csv gen --units 256)
[ -f recomp/gen_spu/table.cpp ] || { python tools/spustatic.py && python tools/spugen.py texdump/spustatic.bin; }
echo "== compile"
rm -f recomp/build/gt5p.exe recomp/build/gt5p_gpu.dll   # so that a failed build cannot pass for a new one
(cd recomp && sh build.sh)
sh launcher/build.sh
for f in recomp/build/gt5p.exe recomp/build/gt5p_gpu.dll launcher/build/PrologueLauncher.exe; do [ -f "$f" ] || die "$f was not built, see the messages above"; cp "$f" release/; done
echo "Done. Start release/PrologueLauncher.exe"
