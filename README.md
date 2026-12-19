<div align="center">

# Gran Turismo 5 Prologue: native PC port

**Not an emulator. The PS3 game code is recompiled to x86-64 and runs as a normal Windows program.**

![Platform](https://img.shields.io/badge/platform-Windows%2010%2F11-blue)
![Renderer](https://img.shields.io/badge/renderer-Direct3D%2011-informational)
![Status](https://img.shields.io/badge/status-playable-brightgreen)
![Performance](https://img.shields.io/badge/races-58--60%20fps-brightgreen)
![PRs](https://img.shields.io/badge/PRs-welcome-orange)
![License](https://img.shields.io/badge/license-GPL--3.0-blue)

<img src="docs/img/race.jpg" width="860" alt="Gran Turismo 5 Prologue running natively at High Speed Ring">

*Arcade race at High Speed Ring, rendered by the port at 2560x2160 internal resolution and downsampled.*

</div>

---

## What is this?

A static-recompilation port of *Gran Turismo 5 Prologue* (EU, BCES00104, v01.00), in the spirit of
[N64Recomp](https://github.com/N64Recomp/N64Recomp) and XenonRecomp. The game's ~3 million PowerPC instructions and its
Cell SPU jobs are translated **once, ahead of time** to C++. They are compiled with a small runtime that replaces the PS3
operating system and system libraries. The RSX GPU command stream is drawn with Direct3D 11.

There is no PPU interpreter or JIT, and no emulator at run time.

**It plays.** Boot, menus, Arcade, Time Trial, Drift Trial, Event races, replays, garage, dealerships and saves all work, at a
steady 58-60 fps in races on a mid-range 6-core CPU. A few bugs remain, and **that is where we want your help** (see
[Help wanted](#help-wanted)).

> **No game content is in this repository.** You need your own legally obtained disc image and your own decrypted
> `EMAIN.elf`. The generated C++ is not published either: you regenerate it locally from your own ELF.

## Status

| Area | State |
|---|---|
| PPU recompiler | **Done.** 37,722 functions, 229 instruction forms, 160 jump tables resolved, 256 compilation units |
| Runtime and syscalls | **Done.** Threads, mutex/cond/semaphore/event queue/timer, 4 GB guest address space |
| Library HLE | **Done** for the offline game: 433 imports, filesystem from the ISO, saves, sysutil, pad, audio |
| SPU | **Done.** All 21 SPU images lifted statically, 0 interpreted blocks in a race |
| Graphics | **Done, with bugs.** NV40 shaders to HLSL, shader cache, async compile, 2x vertical supersampling |
| Audio | **Done.** WASAPI, under 1% silent blocks in a race |
| Input | **Done.** XInput with rumble, plus keyboard |
| Online / PSN | Stubbed. The game reports "not signed in" and returns to the menu |
| Video (GT-TV) | Not needed offline. Decoder calls fail cleanly |
| Linux / macOS / Vulkan | Not started. See [Help wanted](#help-wanted) |

Full milestone table: [PORT_ROADMAP.md](PORT_ROADMAP.md). Dated engineering log with every finding: [NOTES.md](NOTES.md).

## How it works

```
EMAIN.elf ──► ppurecomp.py ──► 37k C++ functions ─┐
 (your disc)   (PPU → C++)                        ├─► clang + lld ─► gt5p.exe ──► gt5p_gpu.dll (D3D11)
SPU images ──► spustatic/spugen ──► SPU blocks ───┘        ▲
                                                           │
                            runtime: lv2 syscalls, SPURS, cellGcm, cellPad, cellAudio,
                                     cellSaveData, sysutil, sceNp stubs, ISO filesystem
```

| Path | What lives there |
|---|---|
| `recomp/ppurecomp.py` | The PowerPC to C++ recompiler |
| `recomp/runtime/` | The PS3 OS and library replacement (kernel, lv2, SPU, SPURS, GCM, pad, audio, filesystem, saves) |
| `recomp/gpu/gpu.cpp` | The Direct3D 11 renderer and RSX shader translator |
| `tools/` | Ghidra scripts, NID resolver, SPU lifter, capture/replay and regression tools, automated race driver |
| `NOTES.md` | Reverse-engineering notes: register maps, pitfalls, every bug hunt |

### Tooling that makes contributing fast

Reverse-engineering a whole game is slow unless the loop is short. This repo has the loop built in:

- **Frame capture and offline replay.** `--capture=N` saves one frame's full RSX state, and `--replay` re-renders it
  without booting the game, in about 0.1-0.3 s. Graphics bugs can be bisected draw by draw.
- **Renderer regression check.** `python tools/check.py` replays all saved captures against the current build in about 3 s
  and reports same/CHANGED per frame.
- **Hands-off race driver.** `python tools/race.py` goes from cold boot to driving in an Arcade race in about a minute,
  with no manual menu navigation.
- **Soft renderer.** `--soft` runs a CPU rasterizer to tell game-data oddities from GPU-backend bugs.
- **Profiler, per-thread tracing and memory write watchpoints** built into the runtime.

## Build and run

You supply two things from your own copy of the game:

1. The ISO of your disc (BCES00104).
2. `elf/EMAIN.elf`, the decrypted `PS3_GAME/USRDIR/EMAIN.SELF` from that disc. Make it with a SELF decrypter and your own
   console keys.

Then a function map (`functions.csv`) from the Ghidra scripts in `tools/ghidra_scripts`, then:

```
cd recomp
python -I ppurecomp.py ../elf/EMAIN.elf ../functions.csv gen --units 256   # generate C++ (once)
sh build.sh                    # full build, ~35 s on 12 cores
sh build.sh --skip-gen         # runtime-only rebuild
```

**Toolchain:** LLVM `clang` and `lld-link` only. No MSVC and no Windows SDK are needed. Controls, `gt5p.ini` settings and run
instructions are in [release/README.md](release/README.md).

> Plan for roughly 700 MB of generated source and objects, and a 40 MB executable.

## Help wanted

This is a big reverse-engineering project and the remaining problems are interesting. Good places to jump in:

### 1. Cockpit view is overexposed (hard, high value)

<img src="docs/img/overexposed.jpg" width="640" alt="Overexposed camera view">

In some cars (seen with the Citroen C4 at High Speed Ring) the camera is blown out. The auto-exposure luminance pass reads a
weight (0.101) from vertex attribute register 3. It is set by an earlier fill draw and inherited. In theory real hardware
sees the same value, so something about attribute latching or the exposure chain differs. We tried a default value, an
array latch and an emitter trace, and all were wrong. We also fixed a stale-surface bug in the exposure sample, which was
not the cause. Details are in `NOTES.md` section (aa) and `TODO.md` item 2. **Someone who knows NV40/RSX vertex-attribute
state will likely crack this quickly.**

### 2. Daytona hangs on load with 4 CPU cores (hard)

With `--cores=4`, loading a Daytona race sometimes never finishes: black frames, SPUs idle, one job-chain thread polling in
SPU job b96. More cores are fine. This looks like a scheduling or lost-wakeup race. A related FIFO desync is already
fixed. See `NOTES.md` section (ad).

### 3. High Speed Ring asphalt tiles (medium)

Faint light and dark tiles on the track surface. They also show up in the soft renderer, which suggests the game's own data,
but nobody has proven it against real hardware. A comparison against PS3 footage or hardware captures would settle it.

### 4. Ports and backends (big, open-ended)

- A Vulkan backend, which opens the door to Linux and Steam Deck.
- A Linux or macOS runtime. The recompiled code is mostly portable and the OS layer is the Windows-specific part.
- Widescreen, higher internal resolution, a proper frame limiter, and motion vectors plus jitter for temporal upscalers.

### 5. Easier wins

- Test on your hardware and send a report (see below). We especially need AMD and Intel GPUs and low core-count CPUs.
- Try every track and car and note crashes or visual glitches.
- Read `NOTES.md` and tell us what is unclear. Docs patches are welcome.
- Test with a different region's disc. Only the EU v01.00 disc has been tried.
- Package the build and the first-run experience: an in-app setup wizard, clearer error messages.

See [CONTRIBUTING.md](CONTRIBUTING.md) for the workflow and ground rules.

## Image quality options

All are off by default and set in `gt5p.ini` (or as `--option` on the command line). The first four switch presentation to a
Direct3D 11 swapchain, which has no FPS overlay (the `[FPS]` log line still prints).

| Option | What it does |
|---|---|
| `fxaa=1` | FXAA 3.11 anti-aliasing on the final image |
| `upscale=1` | Catmull-Rom bicubic upscale to the window size with contrast-adaptive sharpening |
| `framegen=1` | Frame generation: block-matching motion estimation and an interpolated frame between real frames (about 2x output rate, about half a frame of added latency) |
| `dxpresent=1` | Swapchain presentation only |
| `ssao=1` | Experimental screen-space ambient occlusion (mild; tune with `--ssao_rad`, `--ssao_fov`) |
| `shadowcmp=1` | Experimental depth-compare for the car shadow map. Lights the road but still blackens some far geometry |

DLSS is not integrated: it needs the NVIDIA Streamline SDK, per-pixel motion vectors and camera jitter, which this renderer
does not produce yet. Frame generation here is the port's own and works on any GPU.

## Hardware and compatibility reports

Please open an issue using the **Compatibility report** template with your CPU, GPU, Windows version, the car and track,
and the FPS counter (`fps=1` in `gt5p.ini`). Reference system: Ryzen 5 7500F, 58-60 fps in races.

## FAQ

**Is this an emulator?** No. The game code is translated to native x86-64 before you run it. The runtime is a replacement
for the PS3 OS, so closer to a compatibility layer than an emulator.

**Does it include the game?** No. Bring your own disc image and decrypted executable. Do not ask for these in issues.

**Will it support GT5 / GT6 / other PS3 games?** This project targets GT5 Prologue. The recompiler and runtime are written to
be reusable. For the full GT5, see the community project [gt5-recomp](https://github.com/MormonFTP-hub/gt5-recomp), which
shares the same engine. Pull requests that generalise things are welcome.

**Why does the 4-core limit matter?** Much of the PS3's work is spread over SPU threads. On few cores the host has to time-slice them
and ordering bugs show up. That is how the Daytona hang was found.

## Credits and references

- The [RPCS3](https://github.com/RPCS3/rpcs3) source was invaluable as hardware documentation for RSX methods, SPURS and
  lv2 syscalls. No emulator code is used to run the game.
- [gt5-recomp](https://github.com/MormonFTP-hub/gt5-recomp) and [ps3recomp](https://github.com/sp00nznet/ps3recomp) (MIT) for
  ideas and reference fixes.
- [N64Recomp](https://github.com/N64Recomp/N64Recomp) and XenonRecomp for proving the approach.
- [Ghidra](https://ghidra-sre.org/) for the function map and decompiler exports.

## License

The code in this repository is licensed under the [GNU GPL v3.0](LICENSE). The license covers this project's own code only, not the
game. Game files and anything extracted from them are not part of this repository and are not licensed by it.

## Legal

This is a research and preservation project. It contains no Sony or Polyphony Digital code or assets, and you must own the
game to use it. *Gran Turismo* is a trademark of its owners. This project is not affiliated with or endorsed by Sony
Interactive Entertainment or Polyphony Digital.
