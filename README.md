<div align="center">

# GRAN TURISMO 5 PROLOGUE
### The PS3 game, rebuilt as a native Windows program

**3 million PowerPC instructions. 21 Cell SPU programs. Translated to C++, compiled to x86-64. No emulator.**

![Platform](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6?style=for-the-badge)
![Renderer](https://img.shields.io/badge/Direct3D-11-5C2D91?style=for-the-badge)
![Status](https://img.shields.io/badge/status-playable-2EA043?style=for-the-badge)
![License](https://img.shields.io/badge/license-GPL--3.0-D22128?style=for-the-badge)

<img src="docs/img/hero.jpg" width="100%" alt="Cockpit of the Ferrari F2007 in London, running in the port">

[**See it**](#see-it) · [**Control it**](#drive-the-game-from-your-terminal) · [**How it works**](#how-it-works) · [**Build it**](#build-and-run) · [**Help out**](#help-wanted)

</div>

---

| 37,722 | 72 | 6 | 4K | 0 |
|:---:|:---:|:---:|:---:|:---:|
| functions recompiled | cars, each one command away | tracks | picture, with enlarged textures | emulated CPU instructions in the PPU code |

Boot, menus, Arcade, Time Trial, Drift Trial, events, replays, garage, dealerships and saves all work. The game targets 60 fps: a 15-minute
Suzuka run had a median of 60 on a Ryzen 5 7500F and RTX 5060 Ti. Race starts dip lower, and [some bugs remain](#help-wanted).

> [!IMPORTANT]
> **There is no game content here.** You need your own disc image (EU, BCES00104, v01.00) and your own decrypted `EMAIN.elf`.
> The generated C++ is not published either: you create it locally from your own copy.

## See it

<img src="docs/img/eiger.jpg" width="100%" alt="Ferrari F40 at Eiger Nordwand">

<div align="center">

<img src="docs/img/tracks.jpg" width="100%" alt="High Speed Ring, Eiger Nordwand, London, Suzuka, Daytona and Fuji running in the port">

<sub>High Speed Ring · Eiger Nordwand · London<br>Suzuka · Daytona · Fuji</sub>

</div>

### The showroom

<img src="docs/img/showroom.jpg" width="100%" alt="Six cars in the port's showroom">

All of these are pictures from the port, not from a PS3. A script picked the cars and tracks, and turned the showroom cars.

## Drive the game from your terminal

Skip the menus. The running game listens on a local pipe and does what you tell it:

```
python tools/gt5.py start race --track london --car F2007    # cold start to driving
python tools/gt5.py car "Viper GTS"                          # put any of the 72 cars in the showroom
python tools/gt5.py scene setModelRotation 0 180 0           # talk to the game's own scene console
```

<img src="docs/img/menu.jpg" width="100%" alt="The F1 menu over a race in London">

| You want to | Use |
|---|---|
| Change the picture live | **F1** in the game |
| Pause, step one frame, slow time down | `pause`, `step`, `speed` |
| Read, search or lock memory | `read`, `scan`, `lock` |
| Find the code behind a button press | `funcs 2 cross` |
| Remove one draw call to see what it drew | `draws`, `skip draw` |
| Learn why a frozen game is stuck | `threads`, `tools/spulive.py` |

`tools/gt5_mcp.py` offers the same controls as an MCP server.

## What works

| Area | State |
|---|---|
| PPU recompiler | **Done.** 37,722 functions, 229 instruction forms, 160 jump tables resolved, 256 compilation units |
| Runtime and syscalls | **Done.** Threads, mutex/cond/semaphore/event queue/timer, 4 GB guest address space |
| Library HLE | **Done** for the offline game: 433 imports, filesystem from the ISO, saves, sysutil, pad, audio |
| SPU | **Done.** All 21 SPU images lifted statically, 0 interpreted blocks in a race |
| Graphics | **Done, with bugs.** NV40 shaders to HLSL, shader cache, async compile, 4K picture, enlarged textures, screen-space ray-traced ambient light |
| Audio | **Done.** WASAPI, under 1% silent blocks in a race |
| Input | **Done.** XInput with rumble, plus keyboard |
| Online / PSN | Stubbed. The game reports "not signed in" and returns to the menu |
| Video (GT-TV) | Not needed offline. Decoder calls fail cleanly |
| Linux / macOS / Vulkan | Not started. See [Help wanted](#help-wanted) |

Milestones: [PORT_ROADMAP.md](PORT_ROADMAP.md). Every finding, dated: [NOTES.md](NOTES.md).

## How it works

The game is translated **once, ahead of time**, in the spirit of [N64Recomp](https://github.com/N64Recomp/N64Recomp). A small runtime
stands in for the PS3's operating system, and the graphics commands are drawn with Direct3D 11.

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

### One bug, from sight to fix

<img src="docs/img/glass.jpg" width="100%" alt="Mustang tail lamps: clear glass before, red glass after">

*Left: the Mustang's tail lamps had no red. Right: fixed.*

1. A script photographed every car, and the lamps looked wrong.
2. One command captured the frame. It replays without the game in under a second.
3. `python tools/pixhist.py frame.cap 505,345` listed every draw that touched that pixel, in 45 seconds.
4. The last one blended with a *constant colour*, `980300` (dark red), that the renderer ignored. Four lines fixed every lamp and tinted window in the game.

### A short loop for a huge game

- **Capture a frame, replay it offline** in 0.1 to 0.3 s without starting the game, and bisect it draw by draw.
- **`tools/check.py`** replays the saved captures in about a minute and names every one that changed.
- **`tools/race.py`** goes from cold start to driving in about a minute, hands off.
- **`--soft`** draws on the CPU, to tell the game's own oddities from renderer bugs.
- **Profiler, thread timeline and memory watchpoints** are built in.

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

**Toolchain:** LLVM `clang` and `lld-link`, plus MinGW-w64 `g++` (MSYS2) for the renderer DLL. No MSVC and no Windows SDK are needed. Controls, `gt5p.ini` settings and run
instructions are in [release/README.md](release/README.md).

> Plan for roughly 700 MB of generated source and objects, and a 77 MB executable.

## Picture options

Set them in `gt5p.ini`, as `--option`, or live with F1. The release settings use the 4K picture (`res=2`), enlarged textures (`texup=1`),
ray-traced ambient light from what is on screen (`rtgi=1`) and `fxaa=1`. All of them: [release/README.md](release/README.md).

| Option | What it does |
|---|---|
| `fxaa=1` | FXAA 3.11 anti-aliasing on the final image |
| `upscale=1` | Catmull-Rom bicubic upscale to the window size with contrast-adaptive sharpening |
| `framegen=1` | Frame generation: block-matching motion estimation and an interpolated frame between real frames (about 2x output rate, about half a frame of added latency) |
| `dxpresent=1` | Swapchain presentation only |
| `ssao=1` | Experimental screen-space ambient occlusion (mild; tune with `--ssao_rad`, `--ssao_fov`) |
| `shadowcmp=0` | Turns off the depth compare for the game's shadow map (on by default: sunlit road and real cast shadows) |


## Help wanted

### 1. High Speed Ring asphalt tiles (medium)

Faint light and dark tiles on the track surface. They also show up in the soft renderer, which suggests the game's own data,
but nobody has proven it against real hardware. A comparison against PS3 footage or hardware captures would settle it.

### 2. Ports and backends (big, open-ended)

- A Vulkan backend, which opens the door to Linux and Steam Deck.
- A Linux or macOS runtime. The recompiled code is mostly portable and the OS layer is the Windows-specific part.
- Real path tracing: a D3D12/DXR backend that rebuilds the track and car geometry as a scene. Today's `rtgi` only traces what is on screen.
- Motion vectors plus jitter for temporal upscalers.

### 3. A rare freeze (hard)

Seen three times, always on a fully loaded PC: the workers that prepare the car and track geometry fill their buffers and wait for the graphics thread, which waits for them. The buffers are now three
times larger, which should cure it, but it is too rare to be sure. If a game stops for good, please attach the `[STALL]` lines of the log and the output of `python tools/spulive.py`.

### 4. Easier wins

- Test on your hardware and send a report (see below). We especially need AMD and Intel GPUs and low core-count CPUs.
- Try every track and car and note crashes or visual glitches.
- Read `NOTES.md` and tell us what is unclear. Docs patches are welcome.
- Test with a different region's disc. Only the EU v01.00 disc has been tried.
- Package the build and the first-run experience: an in-app setup wizard, clearer error messages.

See [CONTRIBUTING.md](CONTRIBUTING.md) for the workflow and ground rules.

## Compatibility reports

Open an issue with the **Compatibility report** template: CPU, GPU, Windows version, car, track and the FPS counter (`fps=1` in `gt5p.ini`).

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
- [Tourline Prologue](https://github.com/mathewdouglas/Tourline-Prologue) (MIT), the US-disc port: its debugging log pointed to the
  causes of the exposure, shadow and reflection bugs fixed here.
- [N64Recomp](https://github.com/N64Recomp/N64Recomp) and XenonRecomp for proving the approach.
- [Ghidra](https://ghidra-sre.org/) for the function map and decompiler exports.

## License

The code in this repository is licensed under the [GNU GPL v3.0](LICENSE). The license covers this project's own code only, not the
game. Game files and anything extracted from them are not part of this repository and are not licensed by it.

## Legal

This is a research and preservation project. It contains no Sony or Polyphony Digital code or assets, and you must own the
game to use it. *Gran Turismo* is a trademark of its owners. This project is not affiliated with or endorsed by Sony
Interactive Entertainment or Polyphony Digital.
