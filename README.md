<div align="center">

<img src="docs/img/hero.jpg" width="100%" alt="A Nissan GT-R leads a Viper past the hotel and the crowd at Eiger Nordwand, running in the port at 4K">

# Gran Turismo 5 Prologue, on your PC

**The 2008 PlayStation 3 game, rebuilt as a real Windows program. In 4K. Without an emulator.**

![Platform](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6?style=for-the-badge)
![Status](https://img.shields.io/badge/status-playable-2EA043?style=for-the-badge)
![License](https://img.shields.io/badge/license-GPL--3.0-D22128?style=for-the-badge)

[**Pictures**](#take-a-look) · [**What's new on PC**](#better-than-you-remember-it) · [**Play it**](#play-it) · [**How it works**](#how-it-works) · [**Help out**](#help-wanted)

</div>

---

Gran Turismo 5 Prologue never came to PC. This project takes the code on your own disc, translates it once into C++, and compiles it
into a normal `.exe`. You start it, pick a car, and drive.

All **72 cars** and **6 tracks** are there, along with Arcade, Time Trial, Drift Trial, events, replays, the garage, the dealerships and your saves.

> [!IMPORTANT]
> **No game files are included.** You need your own disc (European version, BCES00104, v01.00) and its decrypted `EMAIN.elf`.

## Take a look

<img src="docs/img/eiger.gif" width="100%" alt="A white Mercedes-Benz SL 55 AMG races past the crowd and the Hotel Bellevue at Eiger Nordwand">

<div align="center"><sub>A Mercedes-Benz SL 55 AMG at Eiger Nordwand, Switzerland</sub></div>

<br>

Everything here was recorded in the port, not on a PS3. Click a large photo to see it at 3840 x 2160.

<img src="docs/img/suzuka.jpg" width="100%" alt="The grid under the Suzuka Circuit bridge">

<div align="center"><sub>On the grid at Suzuka</sub></div>

<br>

<img src="docs/img/cockpit.jpg" width="100%" alt="Cockpit view with the driver's hands on the wheel">

<div align="center"><sub>The cockpit view</sub></div>

<br>

| | |
|:---:|:---:|
| <img src="docs/img/london.jpg" alt="Ferrari F40 in London"> | <img src="docs/img/mypage.jpg" alt="My Page in the main menu"> |
| Ferrari F40 in London | My Page |

<img src="docs/img/tracks.jpg" width="100%" alt="High Speed Ring, Eiger Nordwand, London, Suzuka, Daytona and Fuji">

<div align="center"><sub>High Speed Ring · Eiger Nordwand · London · Suzuka · Daytona · Fuji</sub></div>

<br>

<img src="docs/img/showroom.jpg" width="100%" alt="Six cars in the showroom">

## Better than you remember it

<a href="docs/img/garage.jpg"><img src="docs/img/garage.jpg" width="100%" alt="The pit garage at Suzuka with a Mitsubishi Lancer Evolution X: PS3 picture settings on the left, this port on the right, with close-ups of the headlight, the roof line and a mechanic's helmet"></a>

<div align="center"><sub>The pit garage at Suzuka: the same moment with the PS3's picture settings (left) and with everything switched on (right). Both sides were drawn by this port, so the left one is not a recording of a PS3. Click it to see it larger.</sub></div>

<br>

- **1080p, 1440p or 4K picture** with smoother edges.
- **NVIDIA DLSS and DLAA** (optional, RTX cards): calm, clean edges on fences, signs and cars, for less work than drawing the scene at double size. **Reflex** shortens the way from your controller to the screen. You add NVIDIA's files yourself, [here is how](release/README.md#dlss-and-reflex-files-from-nvidia).
- **AI-upscaled textures** (optional): roads, grass, walls, adverts, cars and the baked track shadows at up to four times the size. You make the pack yourself, [see below](#sharper-textures).
- **Real ray tracing** on RTX-class cards: exact shade where things touch, light that bounces off walls, reflections in the car paint. Dry roads stay dry.
- **Natural sun shadows.** The shadow map has 16 times the detail of the original. A shadow is crisp where a car touches the road and gets softer further away.
- **Sharper reflections** in paint, glass and chrome, also 16 times the detail.
- **Daylight that looks like daylight:** roads, trees and shaded car bodies were nearly black on the PS3. They are now lit the way your eye would see them, while real black stays black. Gentle colour grading and a soft glow round it off, and one switch (`grade=0`) brings back the original look.
- **Clear-coat car paint:** bodywork gets a glossy lacquer layer, and metallic colours get fine flakes up close. `carpaint=0` brings back the PS3 paint.
- **Lens flare.** The lens flares when you face the sun (`flare`).
- **Smoke and dust with depth.** Clouds behind the cars catch the sun, cast shade on themselves and fade softly where they touch the road (`smoke`).
- **Real 3D grass along the track.** Thousands of blades and wild flowers on the verges, lit to match the lawn behind them, with a smooth fade in the distance.
- **Contact shade.** Soft shade where things meet: under the cars, along kerbs, in the corners of buildings (`ssao`).
- **No more late textures.** After your first race on a track, the game knows its big textures and loads them while the loading screen is still up, even from a slow hard disk.
- **Motion blur** on NVIDIA RTX cards: the road streaks past at speed while the gauges and your own car stay sharp. `motionblur=0` turns it off.
- **Replays like on TV.** The camera focuses on the car, and scenery close to the lens goes soft (`dof`, with DLSS on).
- **Realistic driving.** On the console, normal races let your tyres turn and brake (or accelerate) at the same time with 50% more grip than they should have, and driving onto grass costs no grip at all. Here that bonus is gone for every car, grass takes away 40% of the grip, and dirty tyres stay slippery until they are clean again. Road tyres brake at about 1 g like real ones. They slide while cold, fade when overheated and wear down, and brakes get weaker when you lean on them corner after corner. Want it harder still? `physics=2` also takes away traction control and stability aid, and `physics=3` the ABS, so the wheels lock. `physics=0` brings back the console feel.
- **Rivals with a temper.** Every driver has their own pace and nerve. Bold ones brake late, careful ones early. With a car on their tail they move over once to defend, and under pressure they miss gears, run wide or brake too late.
- **Consequences.** Hit something and the steering pulls, the engine loses power or a tyre goes flat. Cut a corner or ram a rival and your throttle is limited for a few seconds.
- **Feel the limit.** The controller buzzes as the tyres start to slide and thumps when a wheel locks, and the squeal follows the real slip. USB steering wheels get force feedback from the front tyres. (Brand new, and not yet tried with a real wheel.)
- **Chaos mode.** One switch (`chaos`) for everything that can go wrong. Every car has its own weight, springs and bodywork. Clip a barrier, slide sideways onto the grass or lose a wheel, and whether it rocks, tips or rolls over follows from the blow itself. In every race a few rivals burst a tyre, lose their brakes, spin or roll to a stop trailing smoke, and damage costs grip and power. Bent suspension pulls to one side, a flat tyre drags. Damaged rivals get patched up out of your sight and race on, so the field stays alive, though one or two may drop out for good. A restart hands everyone a whole car again. Your own car has bad luck now and then too. Switch it off in the launcher, or in the F1 menu in the middle of a race, and you get the untouchable cars of the console.
- **Hands on the wheel.** The driver's hands are back in the cockpit view; earlier versions of this port left them out.
- **Crowds in colour.** The people in the grandstands were grey cut-outs in earlier versions of this port. Now you can see their clothes.
- **Your controller, your buttons.** The confirm prompt changes to match what you hold: PlayStation, Xbox or Switch pad, or the keyboard. (Brand new: so far only the keyboard symbol has been seen in the game itself.)
- **Change it while you play.** Press **F1** for a live settings menu.

<img src="docs/img/crowd.jpg" width="100%" alt="The same grandstand before and after: grey cut-outs, then people in coloured clothes">

<div align="center"><sub>The same grandstand, before and after the crowd fix</sub></div>

<br>

<img src="docs/img/menu.jpg" width="100%" alt="The F1 menu over a race in London">

### How fast is it?

Measured on a Ryzen 5 7500F and an RTX 5060 Ti at 1440p, with DLSS and ray tracing. In busy scenes the game lowered the ray tracing by one step and picked a faster DLSS model by itself:

| | Game speed |
|---|:---:|
| London, once the race is moving | about 100 fps |
| Suzuka, first half minute of driving | 72 to 98 fps |
| The camera flight before a start, all cars in view | 45 to 60 fps, with short dips |

The console version stops at 60. Here races can go further: `maxfps=1` matches your screen, and you can also pick a number such as 100, 120 or 200. Car speed, steering and the race clock keep their real pace. Menus stay at 60.
If your card cannot keep up, the game turns ray tracing off by itself.

## Play it

There is no ready-made download, because the program is built from your own copy of the game.

Once it is built, the launcher does the rest. Show it your disc image or disc folder and your `EMAIN.elf`. It checks both, remembers them, and gives you
picture presets and a Play button. It looks like the game's own My Page, with your car behind it.

<img src="docs/img/launcher.png" width="70%" alt="The launcher, ready to play">

### Build it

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
sh ../launcher/build.sh        # the launcher; put it next to gt5p.exe
```

For DLSS, unpack NVIDIA's Streamline kit to `thirdparty/streamline` before you build. Without it everything else still builds.

**Toolchain:** LLVM `clang` and `lld-link`, plus MinGW-w64 `g++` (MSYS2) for the renderer DLL. No MSVC and no Windows SDK are needed. Controls, `gt5p.ini` settings and run
instructions are in [release/README.md](release/README.md).

> Plan for roughly 700 MB of generated source and objects, and a 77 MB executable.


### Sharper textures

The texture pack is made on your PC from your own copy of the game, so it can't be offered as a download. You need Python with NumPy and Pillow, and
[Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN/releases/tag/v0.2.5.0) (the Windows `ncnn-vulkan` zip) unpacked into `thirdparty/realesrgan`. Build the packer once:

```
g++ -O2 -march=x86-64-v3 -std=c++17 -static tools/texpackc.cpp -o tools/texpackc.exe
```

Then, for each track (`highspeedring`, `daytona`, `new_fisco`, `eiger`, `suzuka`, `london`):

```
python tools/texpack.py export suzuka          # drives a race by itself and saves the textures it sees
python tools/texpack.py prep texsrc/suzuka
python tools/texpack.py up                     # the AI part, a few minutes per track
python tools/texpack.py pack release/texpack.pak texsrc/suzuka     # name all your tracks here
```

The game finds `texpack.pak` next to `gt5p.exe` by itself. `texpack=0` in `gt5p.ini` shows the original textures.

## Skip the menus

The running game takes commands, which is great for testing, screenshots, or just getting to London quickly:

```
python tools/gt5.py start race --track london --car F2007    # from nothing to driving
python tools/gt5.py car "Viper GTS"                          # any of the 72 cars in the showroom
python tools/gt5.py shot picture.png                         # full-size screenshot
```

You can also pause, step one frame at a time, slow time down, and read or search the game's memory. `tools/gt5_mcp.py` offers the same as an MCP server.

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
| `launcher/` | Setup, file check, picture presets and Play |
| `tools/` | Ghidra scripts, NID resolver, SPU lifter, capture/replay and regression tools, automated race driver |
| `NOTES.md` | Reverse-engineering notes: register maps, pitfalls, every bug hunt |

### One bug, from sight to fix

<img src="docs/img/glass.jpg" width="100%" alt="Mustang tail lamps: clear before, red after">

The Mustang's tail lamps had no red. One command saved that frame, and a second listed every draw that touched the lamp. The last one used
a constant colour that the renderer ignored. Four lines of code fixed every lamp and tinted window in the game.

## What works

| Area | State |
|---|---|
| PPU recompiler | **Done.** 37,722 functions, 229 instruction forms, 160 jump tables resolved, 256 compilation units |
| Runtime and syscalls | **Done.** Threads, mutex/cond/semaphore/event queue/timer, 4 GB guest address space |
| Library HLE | **Done** for the offline game: 433 imports, filesystem from the ISO, saves, sysutil, pad, audio |
| SPU | **Done.** All 21 SPU images lifted statically, 0 interpreted blocks in a race |
| Graphics | **Done, with bugs.** NV40 shaders to HLSL, shader cache, async compile, 1080p to 4K picture, DLSS / DLAA, enlarged textures, hardware ray tracing (screen-space version for other cards), 4096 shadow map, colour stage |
| Audio | **Done.** WASAPI, under 1% silent blocks in a race |
| Input | Xbox pads and keyboard work. PlayStation and Switch Pro support is new and still needs testing on real pads |
| Online / PSN | Stubbed. The game reports "not signed in" and returns to the menu |
| Video (GT-TV) | Not needed offline. Decoder calls fail cleanly |
| Linux / macOS / Vulkan | Not started. See [Help wanted](#help-wanted) |

The full story, bug by bug, is in [NOTES.md](NOTES.md). The plan is in [PORT_ROADMAP.md](PORT_ROADMAP.md).

## Help wanted

You don't need to write code to help:

- **Play it and report back.** AMD and Intel graphics cards and older processors matter most. Use the **Compatibility report** issue template.
- **Try your controller**, especially a DualShock 4, DualSense or Switch Pro pad.

If you do write code:

- **Hardware ray tracing.** It only knows the objects the game draws for the current picture, so things behind the camera are missing from reflections.
- **Other releases of the game.** `tools/portversion.py` finds most of what differs. The rest is in [docs/VERSIONS.md](docs/VERSIONS.md).
- **The other button symbols.** Only the confirm button changes so far.
- **Linux and Steam Deck.** This needs a Vulkan renderer and a new system layer.

[CONTRIBUTING.md](CONTRIBUTING.md) explains how to get started.

## Questions

**Is this an emulator?** No. The game's code is translated to native PC code before you run it. A small library stands in for the PS3's system software.

**Can you send me the game?** No, and please don't ask in the issues. You need your own disc.

**Does it work with the US or Japanese disc?** Not yet. The program is translated from one exact release, the European disc v01.00. The launcher recognises other
releases and tells you. [docs/VERSIONS.md](docs/VERSIONS.md) lists what a second release needs; if you own one, that is a great way to help.

**Will other games work?** This project is only about GT5 Prologue. For the full GT5, see [gt5-recomp](https://github.com/MormonFTP-hub/gt5-recomp).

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
