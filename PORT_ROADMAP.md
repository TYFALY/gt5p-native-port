# GT5 Prologue native PC port: roadmap

Approach: static recompilation (the method behind N64Recomp and XenonRecomp/Unleashed Recompiled).
Game code is translated once into C++ and compiled into a Windows .exe together with a runtime that
replaces the PS3 OS and libraries. No emulator at run time.

## Status
| # | Milestone | State |
|---|---|---|
| 0 | Decrypt executables, function map, import list, instruction census | done |
| 1 | PPU recompiler: ELF + function map -> C++ (big-endian memory, 229 instruction forms, CR/XER/LR/CTR, atomics) | done: 37,722 functions, 160 switch tables, builds into a 40 MB native exe |
| 2 | Runtime core: 4 GB guest address space, ELF loader, TOC/OPD calls, PPU threads -> host threads, lv2 syscalls (271 `sc` sites) | working: threads, TLS, mutex/cond/semaphore/event queue/port/timer, memory, tty |
| 3 | Library HLE: 433 imports. Order: sysPrxForUser, sys_fs (map /dev_bdvd to extracted disc), sys_io (pad -> XInput/SDL), cellSysutil, cellAudio (-> WASAPI/SDL) | done for everything the offline game uses: sys_fs from the ISO, cellPad -> XInput + keyboard (rumble), cellAudio -> WASAPI, cellSaveData -> data\savedata, sysutil callbacks, audio-out config |
| 4 | SPU: find SPURS task/job binaries, recompile SPU code (128-bit SIMD -> SSE/AVX) or rewrite hot jobs natively | done: all 21 SPU images lifted statically, 0 interpreted blocks in a race. The 4-core FIFO desync came from SPU puts that release a parked RSX jump in the middle of a transfer (now written last) |
| 5 | Graphics: translate RSX/GCM command buffer (cellGcmSys, 28 imports) to Vulkan or D3D12; shader translation (RSX vertex/fragment programs -> SPIR-V) | done: D3D11 renderer, NV40 programs -> HLSL with a disk cache and background compiles, 58-60 fps in races. Open: cockpit view overexposed |
| 6 | Assets: reverse MBufferDecryptManager, unpack GT.VOL/TV.DAT; video via cellPamf/cellDmux/libvdec -> FFmpeg | not needed: the game reads GT.VOL itself; no offline path plays video, so the codec open calls fail cleanly |
| 7 | Stub online (sceNp, cellHttp, cellSsl, sys_net) so the game runs offline | done: NetCtl/NP report offline, NetStart dialog returns cancelled; News/GT-TV/Online/Rankings say not signed in and return |
| 8 | First boot to menu, then in-race; fix mismatches against original hardware behaviour | done: all offline modes, saves across restarts, 15-minute race soaks. Release in work/release/ (play.bat, gt5p.ini, README.md) |

## Where boot gets to (build/gt5p.exe)
1. Loads EMAIN.elf, wires 433 imports, indexes the ISO.
2. Runs `_start` with the arguments EBOOT.BIN passes (`boot_from=bdvd`, `install_condition=need_nothing`):
   TLS, heap, 383 static constructors, SPURS instance, GCM init (720p, 2 display buffers, tiles, zcull),
   audio/pad/keyboard/mouse/USB init, reads PARAM.SFO and the GT.VOL index from the disc.
3. Starts 5 PPU threads (job manager, PDI workers, spurs printf handler).
4. Kicks the first SPURS job chain and polls for its completion. These chains now complete, so boot reaches the menus and races (status as of 2026-12-16).

## Build and run
```
cd work/recomp
python -I ppurecomp.py ../elf/EMAIN.elf ../functions.csv gen --units 256   # regenerate C++ (from work/: see NOTES)
sh build.sh            # full build (~35 s, 12 cores); sh build.sh --skip-gen relinks only
./build/gt5p.exe       # expects the ISO two folders up; log on stdout
./build/find_libc.exe  # validation: finds the game's own strlen/memcpy/memset/strcmp by behaviour
```
Toolchain: LLVM clang/lld-link only, no MSVC or Windows SDK (freestanding, kernel32 import lib from a .def).

## Size estimate
- 3.07 M PPU instructions -> roughly 20–40 M lines of generated C++ (needs split compilation units).
- Hardest parts: milestone 5 (RSX) and 4 (SPU). These are months of work each, even for experienced teams.

## Files
- `elf/EMAIN.elf`: decrypted game code
- `functions.csv`: function entry, size, callers, callees
- `imports_named.txt`: library, NID, function name
- `ppc_census.txt`: instruction usage
- `recomp/ppurecomp.py`: the PPU -> C++ recompiler; `recomp/gen/`: its output (256 files)
- `recomp/runtime/`: ppu.h (CPU state + instruction helpers), runtime (memory, loader, dispatch), hle (import wiring),
  kernel (threads + sync objects), lv2 (syscalls), fs (ISO + data folder), gcm (GCM, video out, null RSX), boot (entry)
- `recomp/tests/find_libc.cpp`: behaviour-based validation harness
- `tools/`: scripts (isols, extract_small, selfinfo, elfinfo, ppc_census, resolve_nids, Ghidra script)
