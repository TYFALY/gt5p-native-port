#!/bin/sh
# Builds the recompiled game (gt5p.exe) and the validation harness. Run from work/recomp.
#   sh build.sh             full build
#   sh build.sh --skip-gen  relink only, keep recompiled game objects
set -e
CXX="/c/Program Files/LLVM/bin/clang++.exe"
LLD="/c/Program Files/LLVM/bin/lld-link.exe"
FL="-std=c++20 -ffreestanding -O1 -w -march=x86-64-v3 -fno-math-errno -fno-exceptions -fno-rtti -mno-stack-arg-probe -Iruntime"
GFL="$FL -O2 -DPPU_FAST"   # game code: see PPU_FAST in runtime/ppu.h
LDF="-nologo -subsystem:console -entry:mainCRTStartup -nodefaultlib -stack:16777216,2097152"
mkdir -p obj/gen build; cp kernel32.def build/kernel32.def

"/c/Program Files/LLVM/bin/llvm-dlltool.exe" -d build/kernel32.def -l build/kernel32.lib -m i386:x86-64
printf "LIBRARY user32.dll\nEXPORTS\nGetAsyncKeyState\nGetForegroundWindow\nGetWindowThreadProcessId\nRegisterClassA\nCreateWindowExA\nDefWindowProcA\nPeekMessageA\nDispatchMessageA\nAdjustWindowRect\nGetDC\nReleaseDC\nGetClientRect\nLoadCursorA\nSetProcessDPIAware\nGetSystemMetrics\nSetWindowLongPtrA\nSetWindowPos\nGetWindowRect\nMonitorFromWindow\nGetMonitorInfoA\nShowCursor\nGetPropA\nSetPropA\n" > build/user32.def
printf "LIBRARY gdi32.dll\nEXPORTS\nStretchDIBits\nSetStretchBltMode\nPatBlt\n" > build/gdi32.def
"/c/Program Files/LLVM/bin/llvm-dlltool.exe" -d build/gdi32.def -l build/gdi32.lib -m i386:x86-64
"/c/Program Files/LLVM/bin/llvm-dlltool.exe" -d build/user32.def -l build/user32.lib -m i386:x86-64

# 009798A8 is the game's busy-wait for SPU job completion: yield inside the loop so it does not starve the SPU threads
f=gen/ppu_183.cpp
if ! grep -q ppu_spin_wait $f; then
  sed -i '/^PPU_FUNC(009798A8)/,/^L_00979984:/s|^  goto L_00979928;|  { extern void ppu_spin_wait(); ppu_spin_wait(); } goto L_00979928;|' $f
  [ -z "$OLDGEN" ] || "$CXX" $GFL -c $f -o obj/$f.obj
fi
# 0012D3F0 is the menu event loop's per-frame update on the script thread: the one safe place to run requests from the debug channel (runtime/script.inc)
f=$(grep -l '^PPU_FUNC(0012D3F0)' gen/*.cpp)
if ! grep -q rt_script_frame $f; then
  sed -i 's|^PPU_FUNC(0012D3F0) {.*|&\n  { extern volatile uint32_t g_script_on; extern void rt_script_frame(PPUContext\&, uint8_t*); if (__builtin_expect(g_script_on, 0)) rt_script_frame(c, m); }|' $f
  [ -z "$OLDGEN" ] || "$CXX" $GFL -c $f -o obj/$f.obj
fi
# 0099B240 is the renderer's per-frame setup: larger SPU vertex rings (runtime/gcm.cpp rt_vring)
f=$(grep -l '^PPU_FUNC(0099B240)' gen/*.cpp)
if ! grep -q rt_vring $f; then
  sed -i 's|^PPU_FUNC(0099B240) {.*|&\n  { extern void rt_vring(uint8_t*); rt_vring(m); }|' $f
  [ -z "$OLDGEN" ] || "$CXX" $GFL -c $f -o obj/$f.obj
fi
# 006722A0 paces the main loop: it asks for 2 vblanks per picture in show scenes, and 009605C0 makes the next four pictures as slow as the slowest one (runtime/gcm.cpp rt_pace)
f=$(grep -l '^PPU_FUNC(006722A0)' gen/*.cpp)
if ! grep -q rt_pace $f; then
  sed -i 's|^PPU_FUNC(006722A0) {.*|&\n  { extern void rt_pace(uint8_t*, uint32_t); rt_pace(m, (uint32_t)c.r[3]); }|' $f
  [ -z "$OLDGEN" ] || "$CXX" $GFL -c $f -o obj/$f.obj
fi
f=$(grep -l '^PPU_FUNC(009605C0)' gen/*.cpp)
if ! grep -q g_free_pace $f; then
  sed -i 's|^PPU_FUNC(009605C0) {.*|&\n  { extern volatile uint32_t g_free_pace; if (g_free_pace) return; }|' $f
  [ -z "$OLDGEN" ] || "$CXX" $GFL -c $f -o obj/$f.obj
fi
# 0057A480 is the race clock: 50 units of 1/3000 s per step; it follows --maxfps (runtime/gcm.cpp race_rate)
f=$(grep -l '^PPU_FUNC(0057A480)' gen/*.cpp)
if ! grep -q g_race_tick $f; then
  sed -i '/^PPU_FUNC(0057A480)/,/^}/s|c.r\[0\] = c.r\[9\] + 0x32;|{ extern volatile uint32_t g_race_tick; c.r[0] = c.r[9] + g_race_tick; }|' $f
  [ -z "$OLDGEN" ] || "$CXX" $GFL -c $f -o obj/$f.obj
fi
# 00590FC0 turns the steps of a race into milliseconds, 004EF088 those of shows outside it (50/3 per step)
f=$(grep -l '^PPU_FUNC(00590FC0)' gen/*.cpp)
grep -q rt_race_units $f || sed -i -e '/^PPU_FUNC(00590FC0)/,/^}/{s|  c.r\[0\] = (uint64_t)ld32(m, (uint32_t)(c.r\[9\] + 0x50));|  c.r[0] = (uint64_t)rt_race_units((uint32_t)c.r[9], ld32(m, (uint32_t)(c.r[9] + 0x50)));|;/(int64_t)c.r\[0\] \* 50)/d}' -e '/^PPU_FUNC(00590FC0)/i extern int64_t rt_race_units(uint32_t, uint32_t);' $f
f=$(grep -l '^PPU_FUNC(004EF088)' gen/*.cpp)
grep -q rt_show_tick $f || sed -i -e '/^PPU_FUNC(004EF088)/,/^}/s/(int64_t)c.r\[29\] \* 50)/(int64_t)c.r[29] * rt_show_tick())/' -e '/^PPU_FUNC(004EF088)/i extern int64_t rt_show_tick();' $f
# 005A4BA8 is the main race timer (lap times), it counts when its first byte is set; its only caller 00595AC0 hands it 50 per step
f=$(grep -l '^PPU_FUNC(005A4BA8)' gen/*.cpp)
grep -q rt_race_step $f || sed -i 's|^PPU_FUNC(005A4BA8) {.*|&\n  { extern int64_t rt_race_step(uint32_t); c.r[4] = rt_race_step(ld8(m, (uint32_t)c.r[3])); }|' $f
# 0061E498 builds a race car: driver aids and physics mode (runtime/physics.inc, --physics)
f=$(grep -l '^PPU_FUNC(0061E498)' gen/*.cpp)
grep -q rt_car_setup $f || sed -i 's|^PPU_FUNC(0061E498) {.*|&\n  { extern void rt_car_setup(uint8_t*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t); rt_car_setup(m, (uint32_t)c.r[3], (uint32_t)c.r[4], (uint32_t)c.r[5], (uint32_t)c.r[7], (uint32_t)c.r[8]); }|' $f
# crashes and smoke (runtime/crash.inc, --crashes, --smoke)
hook() { f=$(grep -l "^PPU_FUNC($1)" gen/*.cpp); grep -q "$2" $f || sed -i "s|^PPU_FUNC($1) {.*|&\n  { $3 }|" $f; }
hook 0060B210 rt_crash_step 'extern void rt_crash_step(PPUContext\&, uint8_t*, uint32_t); rt_crash_step(c, m, (uint32_t)c.r[3]);'
hook 00606678 rt_drive_ai 'extern void rt_drive_ai(uint8_t*, uint32_t, uint32_t, uint32_t); rt_drive_ai(m, (uint32_t)c.r[3], (uint32_t)c.r[4], (uint32_t)c.r[5]);'
hook 0062AB28 rt_drive_squeal 'extern void rt_drive_squeal(uint8_t*, uint32_t, uint32_t); rt_drive_squeal(m, (uint32_t)c.r[3], (uint32_t)c.r[4]);'
hook 004E2D70 rt_drive_cam 'extern bool rt_drive_cam(PPUContext\&, uint8_t*); if (rt_drive_cam(c, m)) return;'
hook 006162E0 rt_crash_input 'extern void rt_crash_input(uint8_t*, uint32_t); rt_crash_input(m, (uint32_t)c.r[3]);'
hook 0060F530 rt_crash_grip 'extern void rt_crash_grip(uint8_t*, uint32_t); rt_crash_grip(m, (uint32_t)c.r[3]);'
hook 0053C100 rt_crash_look 'extern bool rt_crash_look(PPUContext\&, uint8_t*); if (rt_crash_look(c, m)) return;'
hook 00566188 rt_crash_driver 'extern bool rt_crash_driver(PPUContext\&, uint8_t*); if (rt_crash_driver(c, m)) return;'
hook 00630928 rt_smoke_draw 'extern void rt_smoke_draw(PPUContext\&, uint8_t*); rt_smoke_draw(c, m);'
hook 0062F040 rt_smoke_puff 'extern bool rt_smoke_puff(PPUContext\&, uint8_t*); if (rt_smoke_puff(c, m)) return;'
# The game code that is really built is gen/ after a second pass that keeps the guest registers in local variables (ppulocal.py -> genl/, NOTES aq); only changed files are
# compiled. OLDGEN=1 = without that pass (to compare; difftest/ proves both do the same).
G=obj/genl; [ -z "$OLDGEN" ] || G=obj/gen
if [ "$1" != "--skip-gen" ] && [ -z "$OLDGEN" ]; then sh gfl.sh; elif [ "$1" != "--skip-gen" ]; then
  ls gen/*.cpp | xargs -P 12 -I{} "$CXX" $GFL -c {} -o obj/{}.obj
fi
"$CXX" $FL -O3 -c runtime/gcm.cpp -o build/gcm.obj
"$CXX" $FL -O3 -c runtime/spu.cpp -o build/spu.obj
# recompiled SPU blocks: tools/spugen.py writes gen_spu/*.cpp; only changed files are recompiled
mkdir -p obj/gen_spu
[ -f gen_spu/table.cpp ] || python ../tools/spugen.py
ls gen_spu/*.cpp | xargs -P 12 -I{} sh -c 'o=obj/$1.obj; [ "$o" -nt "$1" ] && [ "$o" -nt runtime/spu_ops.inc ] && [ "$o" -nt runtime/spu.h ] || "$0" $2 -O2 -c "$1" -o "$o"' "$CXX" {} "$FL"
# the same blocks once more for processors with AVX-512 (names spu_* -> spu4_*); spu.cpp picks a set at start
mkdir -p obj/gen_spu4; V4D="-Dg_spu_block_tables=g_spu4_block_tables -Dg_spu_block_counts=g_spu4_block_counts -Dg_spu_table_count=g_spu4_table_count"; for i in $(seq 0 47); do V4D="$V4D -Dspu_blocks_$i=spu4_blocks_$i"; done
ls gen_spu/*.cpp | xargs -P 12 -I{} sh -c 'o=obj/gen_spu4/$(basename $1).obj; [ "$o" -nt "$1" ] && [ "$o" -nt runtime/spu_ops.inc ] && [ "$o" -nt runtime/spu.h ] || "$0" $2 -O2 -c "$1" -o "$o"' "$CXX" {} "$(echo "$FL" | sed 's/-march=x86-64-v3/-march=x86-64-v4/') -mavx512vbmi -mprefer-vector-width=128 $V4D"
printf "%s\n" runtime hle hle_names lv2 fs kernel spurs savedata pad audio window boot | xargs -P 8 -I{} "$CXX" $FL -c runtime/{}.cpp -o build/{}.obj
"$CXX" $FL -fno-builtin -c runtime/crt.cpp -o build/crt.obj
"$CXX" $FL -c tests/find_libc.cpp -o build/find_libc.obj
[ ! -f build/leaf_list.cpp ] || "$CXX" $FL -c build/leaf_list.cpp -o build/leaf_list.obj   # list for the optional libc finder (tests/find_libc.cpp)
COMMON="build/runtime.obj build/gcm.obj build/fs.obj build/kernel.obj build/spurs.obj build/spu.obj build/savedata.obj build/pad.obj build/audio.obj build/window.obj build/hle.obj build/hle_names.obj build/lv2.obj build/crt.obj $G/*.obj obj/gen_spu/*.obj obj/gen_spu4/*.obj build/kernel32.lib build/user32.lib build/gdi32.lib"
[ -f build/gt5p.exe ] && mv build/gt5p.exe "build/gt5p.exe.old$$" || true; [ -f build/gt5p_gpu.dll ] && mv build/gt5p_gpu.dll "build/gt5p_gpu.dll.old$$" || true   # a running game keeps its (renamed) files, so a build never waits for it
"$LLD" $LDF -map:build/gt5p.map -out:build/gt5p.exe build/boot.obj $COMMON
[ ! -f build/leaf_list.obj ] || "$LLD" $LDF -out:build/find_libc.exe build/find_libc.obj build/leaf_list.obj $COMMON
PATH="/c/msys64/mingw64/bin:$PATH" g++ -O2 -march=x86-64-v3 -shared -static -s -I../thirdparty/streamline/include gpu/gpu.cpp -o build/gt5p_gpu.dll -ld3d11 -ld3dcompiler_47 -ldxgi -lwinmm -lgdi32 -ldinput8 -ldxguid
echo built build/gt5p.exe build/find_libc.exe
rm -f build/gt5p.exe.old* build/gt5p_gpu.dll.old* 2>/dev/null || true   # those of closed games
