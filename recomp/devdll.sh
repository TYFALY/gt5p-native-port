#!/bin/sh
OUT=${OUT:-build_dev}   # OUT=build_rt sh devdll.sh = another output folder; copies exe/ini/shaders there on first use
# Rebuild only the renderer DLL into $OUT/ (usable while a game from build/ or build_soak/ runs). Run from work/recomp.
rm -f $OUT/gt5p_gpu.dll.old* 2>/dev/null; [ -f $OUT/gt5p_gpu.dll ] && mv -f $OUT/gt5p_gpu.dll $OUT/gt5p_gpu.dll.old$$   # a running game keeps its (renamed) file, so building never waits for it
PATH="/c/msys64/mingw64/bin:$PATH" g++ -O2 -march=x86-64-v3 -shared -static ${SYM:+-g} $([ -n "$SYM" ] || echo -s) -I../thirdparty/streamline/include gpu/gpu.cpp -o $OUT/gt5p_gpu.dll -ld3d11 -ld3dcompiler_47 -ldxgi -lwinmm -lgdi32 -ldinput8 -ldxguid && echo dev dll ok
