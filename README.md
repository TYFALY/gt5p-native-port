# Gran Turismo 5 Prologue: native PC port (static recompilation)

An attempt to run *Gran Turismo 5 Prologue* (EU, BCES00104, v01.00) as a native Windows program instead of under an
emulator. The PS3's PowerPC (PPU) and Cell SPU code is translated ahead of time to C++ and compiled together with a small
runtime that stands in for the PS3 OS and system libraries. The RSX graphics commands are drawn with Direct3D 11.
This is the same idea as N64Recomp and XenonRecomp.

**No game content is in this repository.** You need your own disc image and your own decrypted `EMAIN.elf`. The generated
C++ is not included either, because it is a translation of the game's code. You regenerate it locally from your own ELF.

## What we did

| Area | Result |
|---|---|
| PPU recompiler (`recomp/ppurecomp.py`) | ELF and function map to C++. 229 instruction forms, big-endian guest memory, CR/XER/LR/CTR, atomics, 160 jump tables resolved by a backward register tracer. 37,722 functions, split into 256 units. |
| Runtime (`recomp/runtime/`) | 4 GB guest address space, ELF loader, TOC/OPD calls, PPU threads mapped to host threads, about 270 lv2 syscalls, mutex/cond/semaphore/event queue/timer. |
| Library HLE | 433 imports. Filesystem reads straight from the ISO, pad via XInput and keyboard (with rumble), audio via WASAPI, save data in a local folder, sysutil callbacks. Online (NP, NetCtl, HTTP) reports "offline" cleanly. |
| SPU | All 21 SPU images lifted statically (128-bit SIMD to SSE), SPURS policy modules run as host threads. No interpreted SPU blocks in a race. |
| Graphics (`recomp/gpu/`) | RSX command stream to D3D11. NV40 vertex/fragment programs are translated to HLSL, with an on-disk shader cache and background compilation. 2x vertical supersampling of the race scene. 58-60 fps in races on a Ryzen 5 7500F. |
| Gameplay | Boots to the menus. Arcade, Time Trial, Drift Trial, Event races, replays, garage, dealerships, options and saves (including across restarts) all work. 15-minute race soaks pass. |
| Tooling (`tools/`) | Ghidra export scripts, NID resolver, SPU disassembler and static lifter, and a capture/replay setup that re-renders a single frame offline in about 0.1-0.3 s so graphics bugs can be bisected without playing. |

Design notes and a dated log of every finding are in [NOTES.md](NOTES.md). The milestone table is in
[PORT_ROADMAP.md](PORT_ROADMAP.md), the open checklist in [TODO.md](TODO.md).

## Problems we currently have

1. **Cockpit view overexposed (blocked).** In some cars (seen with the Citroen C4 at High Speed Ring) the cockpit camera is
   blown out. Exterior and bumper views are exposed correctly. The luminance pass uses a weight (0.101) from vertex attribute
   register 3 that is set by an earlier fill draw and then inherited, so on real hardware the same command stream should give
   the same value. Three attempted fixes (default value, array latch, emitter trace) were all wrong. A related bug where
   auto-exposure sampled a stale, older surface is fixed but did not cure this. The exact car and track still need to be
   reproduced to capture the frame.
2. **Daytona hangs on load with 4 CPU cores (blocked).** With the game limited to 4 cores (`--cores=4`), loading a Daytona
   race sometimes never finishes (black frames, SPUs mostly idle, one job-chain thread polling). Machines with more cores are
   not affected. The root cause of an earlier 4-core desync is fixed (SPU puts that release a parked RSX jump are now written
   last and queued per SPU), and a few-core nap in yield loops is ported. Neither fixed this hang.
3. **High Speed Ring asphalt shows light and dark tiles.** It also appears in the software renderer, and the tiles differ
   only in vertex attribute data, so it is probably the game's own data, but this is not proven.
4. **Display latency.** The picture is one or two frames late because the display buffer is read back from the GPU
   asynchronously to avoid stalls. A synchronous readback of a render target the game samples costs about 2.6 ms per frame.
5. **No online features.** News, GT-TV, Online and Rankings say you are not signed in and return to the menu. No offline path
   plays video, so the video decoder imports just fail cleanly.
6. **Release packaging is unfinished.** A release build with no debug logging and a final regression pass are still open
   (TODO items 15 and 16). The ISO and ELF paths are still relative to the development tree unless you set `iso=` and `elf=`
   in `gt5p.ini`.
7. **Build is Windows-only and heavy.** It is clang and lld-link only (no MSVC or Windows SDK). The generated sources are
   hundreds of MB and a full build takes roughly 35 s on 12 cores.

## Building (outline)

You supply `elf/EMAIN.elf` (decrypted from your own copy of `PS3_GAME/USRDIR/EMAIN.SELF`) and a function map
`functions.csv` (made with the Ghidra scripts in `tools/ghidra_scripts`).

```
cd recomp
python -I ppurecomp.py ../elf/EMAIN.elf ../functions.csv gen --units 256
sh build.sh              # full build; `sh build.sh --skip-gen` relinks only
```

Controls, settings and run instructions for the finished build are in [release/README.md](release/README.md).

## Legal

This is a research and preservation project. It contains no Sony or Polyphony Digital code or assets. Gran Turismo is a
trademark of its owners. Use it only with a game you legally own.
