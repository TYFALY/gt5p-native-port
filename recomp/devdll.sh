#!/bin/sh
# Rebuild only the renderer DLL into build_dev/ (usable while a game from build/ or build_soak/ runs). Run from work/recomp.
rm -f build_dev/gt5p_gpu.dll.old* 2>/dev/null; [ -f build_dev/gt5p_gpu.dll ] && mv -f build_dev/gt5p_gpu.dll build_dev/gt5p_gpu.dll.old$$   # a running game keeps its (renamed) file, so building never waits for it
PATH="/c/msys64/mingw64/bin:$PATH" g++ -O2 -march=x86-64-v3 -shared -static -s gpu/gpu.cpp -o build_dev/gt5p_gpu.dll -ld3d11 -ld3dcompiler_47 -ldxgi -lwinmm -lgdi32 && echo dev dll ok
