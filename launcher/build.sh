#!/bin/sh
# Builds PrologueLauncher.exe (MinGW-w64 g++, linked statically: only Windows' own DLLs are needed).
set -e
cd "$(dirname "$0")/src"
export PATH="/c/msys64/mingw64/bin:$PATH"
mkdir -p ../build
windres app.rc -O coff -o ../build/app.res
g++ -std=c++20 -O2 -s -Wall -Wno-unknown-pragmas -municode -mwindows -static -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 \
  core.cpp pad.cpp app.cpp ../build/app.res -o ../build/PrologueLauncher.exe \
  -lgdiplus -ldxgi -ld3d11 -lbcrypt -lcomctl32 -lshell32 -lole32 -luuid -lgdi32 -luser32 -lwinmm
ls -l ../build/PrologueLauncher.exe
