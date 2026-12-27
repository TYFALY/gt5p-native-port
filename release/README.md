# Gran Turismo 5 Prologue — native PC port

This folder runs Gran Turismo 5 Prologue (European release, BCES00104) as a native Windows program. The PS3 PowerPC code
is statically recompiled to x86-64, the SPU jobs are recompiled ahead of time, and the RSX graphics are drawn with Direct3D 11.
There is no emulator.

## What you need

- Windows 10 or 11, 64-bit, with a Direct3D 11 graphics card.
- **Your own copy of the game.** Nothing from the game is included here:
  1. An ISO image of your own disc (BCES00104).
  2. `EMAIN.elf`: the decrypted main executable data from that disc (`PS3_GAME/USRDIR/EMAIN.SELF`). Make it from your
     own disc and console keys with a SELF decrypter.

By default the game looks for these files at the paths it uses in the development tree:
`..\..\Gran Turismo 5 - Prologue (Europe) (En,Fr,De,Es,It,Nl,Pt) (v01.00).iso` and `..\elf\EMAIN.elf`, both relative to this folder.
Anywhere else, set `iso=` and `elf=` in `gt5p.ini`.

## Starting

**With the launcher:** start `PrologueLauncher.exe` (built by `launcher/build.sh`, placed in this folder). It asks for your disc
image or disc folder and your `EMAIN.elf`, checks them, writes their places to `gt5p.ini` and has a Play button. See
[launcher/README.md](../launcher/README.md).

**By hand:** double-click `play.bat`. Close the window to quit; save from the game's own Save menu.
Saves go to `data\` in this folder. To keep progress from another copy, copy its `data\` folder here.

Shaders are kept in one file, `shadercache.pak`, next to the exe. If it is missing, the first races build it again (a few seconds of missing objects
while new shaders compile in the background).

## Controls

Gamepad: Xbox (XInput) pads. DualShock 4, DualSense and Switch Pro pads are new and not yet tested with real hardware. The confirm prompt follows the device used last (`padicons=`):

| Pad | PS3 | In the game |
|---|---|---|
| RT / LT | analog Cross / Square | accelerate / brake |
| Left stick | left stick | steer, menus |
| A / B / X / Y | Cross / Circle / Square / Triangle | confirm / back / as on the PS3 |
| LB / RB | L1 / R1 | as on the PS3 |
| D-pad, Start, Back | D-pad, Start, Select | menus, pause |

With `padmap=ps3` in gt5p.ini, the triggers act as the PS3's L2/R2 buttons instead. The pad rumbles when the game asks for it.

Keyboard:

| Key | PS3 |
|---|---|
| Arrows | D-pad |
| Z or Enter | Cross (accelerate) |
| X or Backspace | Circle |
| A | Square (brake) |
| S | Triangle |
| Q / E | L1 / R1 |
| 1 / 3 | L2 / R2 |
| Space / Tab | Start / Select |
| I J K L | left stick |
| Alt+Enter or F11 | fullscreen on/off |
| F9 | vsync on/off |
| F1 | debug menu: change the picture settings live |
| F2 / F3 | pause / one frame forward |
| F5 | screenshot at full resolution, into `shots\` |
| F6 | capture the next frame for debugging (~500 MB file) |
| F8 | save the current picture settings to gt5p.ini |

## Settings (gt5p.ini)

The file explains every setting. The picture ones:

| Setting | Default | What it does |
|---|---|---|
| `res` | 1440 | size of the picture, best the size of your screen: 1 = 1920x1080, 1440 = 2560x1440, 2 = 3840x2160 (4K) |
| `dlss` | 2 | NVIDIA DLSS for the race scene: 1 = DLAA (best picture), 2 = quality, 3 = balanced, 4 = performance, 0 = off. RTX cards, needs the files below; replaces `ssx`, `ssy` and `fxaa` in races while it is on |
| `reflex` | 0 | NVIDIA Reflex, less delay between controller and picture, but slower in crowded races: 1 = on, 2 = boost, 0 = off. Needs the same files |
| `ssx` | 2 | width of the 3D scene: 2 = 5120 columns, 1 = 2560 columns (faster) |
| `ssy` | 2 | height of the 3D scene: 4 = twice as many lines, smoothest, needs a fast card |
| `speedguard`, `vramguard` | 1, 1 | the game turns dxr down, picks a faster DLSS model and later lowers ssy, ssx and texup by itself when the graphics card is too slow or its memory is full |
| `texup` | 1 | road, wall and decal textures enlarged 2x along their edges (up to 1.8 GB of video memory) |
| `rtgi` | 1 | screen-space ray-traced ambient light, 0 to 3 |
| `fxaa` | 1 | edge smoothing |
| `dxr` | 3 | hardware ray tracing for `rtgi`: exact contact shade, bounced light and reflections on car paint. 1 to 3 = more rays, 0 = off. Needs an RTX-class card |
| `maxfps` | 1 | frame rate limit in races: 1 = automatic (suits your screen, 120 at most), or 60, 75, 100, 120, 125, 150, 200. Car speed and lap times stay the same. Menus keep 60 |
| `physics` | 2 | driving physics: 0 = as on the console (extra grip when turning while braking or accelerating, grass costs nothing), 1 = realistic (no extra grip for anybody, slippery grass), 2 = realistic without traction control and stability aid, 3 = no ABS either. From 1 up tyres and brakes have a temperature, tyres wear, rivals have their own pace and make mistakes, blows cost steering, power or a tyre, and cutting corners or ramming limits your throttle for a few seconds. Counts from the next race |
| `ffb` | 100 | force feedback of a steering wheel in %, 0 = off (`ffbflip=1` turns the direction round, `wheelpedals=1` swaps accelerator and brake). Not yet tried with a real wheel |
| `nopenalties` | 0 | 1 = no penalties |
| `chaos` | 1 | Chaos mode, one switch for everything that can go wrong: blown tyres, spins, failing brakes, breakdowns with smoke, flying wheels, roll-overs, dents and scratches. Rivals fail every 20 to 45 seconds, your own car about once in ten minutes, and damage costs grip and power. Restarting the race repairs every car. 0 = off as on the console; switching it off in the F1 menu during a race repairs every car too |
| `ssao` | 1 | contact shade: soft dark where things meet, under cars and in corners; 0 = off, up to 2 |
| `smoke` | 1 | tyre smoke and dust with depth and sunlight, without hard edges; 0 = the flat discs of the console |
| `upscale`, `shadowcmp` | 1, 1 | sharpened window scaling, sun shadows |
| `texpack` | 1 | sharper textures from `texpack.pak`, if you have made one |
| `shadowres` | 4 | sharpness of the sun shadows (1 = PS3) |
| `shadowsoft` | 1.5 | sun shadows are sharp where things touch the ground and softer further away; 0 = hard edges, up to 2 |
| `cuberes` | 4 | sharpness of the reflections in car paint, glass and chrome (1 = PS3) |
| `carpaint` | 1 | glossy lacquer on car bodies, fine flakes in metallic colours; 0 = PS3 paint, up to 2 |
| `grade` | 1 | brighter shade, colour and soft glow; 0 = original look, up to 2 |
| `flare` | 2 | lens flare while the sun is in view; 0 = off, up to 2 |
| `motionblur` | 2 | road and scenery streak with speed in races, instruments stay sharp; 0 = off, up to 2. NVIDIA RTX cards only |
| `dof` | 1 | in replays the scenery nearest and furthest from the camera is a little out of focus; 0 = off, up to 2. Needs DLSS on |
| `sharpen` | 0.6 | sharpening after DLSS, 0 to 1 |
| `aimodel` | 0 | DLSS model: 0 = automatic (M up to 1440p, NVIDIA's choice above), 10 to 13 = J, K, L, M |
| `fogfix` | 1 | coloured, shaded grandstand crowds (the fog factor the PS3 hands to shader programs) |
| `crowdres` | 4 | size of the picture the crowd figures are drawn from (1 = PS3 size, up to 4) |
| `debug` | 1 | F1 menu and the local pipe for `tools/gt5.py`; 0 turns both off |

### DLSS and Reflex: files from NVIDIA

NVIDIA's files are not part of this project. Without them the game runs as usual, with DLSS and Reflex off. To add them:

1. Download `streamline-sdk-v2.14.16.zip` from the releases of [NVIDIA-RTX/Streamline](https://github.com/NVIDIA-RTX/Streamline/releases).
2. Make a folder `dlss` next to `gt5p.exe`.
3. Copy these from the zip's `bin/x64` into it: `sl.interposer.dll`, `sl.common.dll`, `sl.dlss.dll`, `sl.reflex.dll`, `sl.pcl.dll`, `nvngx_dlss.dll`, `NvLowLatencyVk.dll`.

`game.log` then says `[DLSS] ready`.

On a weak graphics card, start with `ssx=1`, `res=1`, `texup=0` and `rtgi=0`.
Also: `fullscreen`, `vsync`, `scale` (window size as a multiple of 1280x720), `audio` (part of an output device name; game.log lists the devices on
`[AUDIO]` lines), `mute`, `padmap`, `fps`, `iso`, `elf`. Options on the command line (`play.bat --fullscreen`) override the file.

## Known issues

- High Speed Ring asphalt shows faint light and dark tiles.
- Track Select: pressing Cross while the page is still opening leaves no track highlighted, and Cross then does nothing. Press left or right once.
- Online features (News, GT-TV, Online races, Rankings) are unavailable. The game reports that you are not signed in and goes back to the menu.
- Event classes B, A and S unlock as on the PS3: win the Class C trophies first.
- The game itself runs at up to 60 fps. Slower CPUs with 4 or fewer cores drop below that in full races.
