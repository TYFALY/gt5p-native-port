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

Double-click `play.bat`. Close the window to quit; save from the game's own Save menu.
Saves go to `data\` in this folder. To keep progress from another copy, copy its `data\` folder here.

The first races build the shader cache in `shadercache\` (a few seconds of missing objects while new shaders compile in
the background). Later runs load it from disk.

## Controls

Gamepad (XInput: Xbox controllers and compatible pads):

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

## Settings (gt5p.ini)

`fullscreen`, `vsync`, `scale` (window size as a multiple of 1280x720), `audio` (part of an output device name; game.log lists
the devices on `[AUDIO]` lines), `mute`, `padmap`, `fps` (counter in the top-right corner), `fxaa`, `upscale`, `framegen`, `dxpresent`, `ssao`, `shadowcmp` (image quality, all off by default; see the main README), `iso`, `elf`.
Options on the command line (`play.bat --fullscreen`) override the file.

## Known issues

- Cockpit view is overexposed (too bright). The exterior and bumper views are correct.
- High Speed Ring asphalt shows faint light and dark tiles.
- Online features (News, GT-TV, Online races, Rankings) are unavailable. The game reports that you are not signed in and
  goes back to the menu.
- Event classes B, A and S unlock as on the PS3: win the Class C trophies first.
- Frame rate: 58-60 fps in races on a 6-core Ryzen 5 7500F. Slower CPUs with 4 or fewer cores may drop below 60.
- The picture is shown one or two frames late (the display buffer is read back from the GPU without stalling it).

## Known issues

- With the game limited to 4 CPU cores (`--cores=4`), loading a Daytona race sometimes never finishes. Machines with more cores are not affected.
- The cockpit view can look overexposed in some cars (Citroen C4 at High Speed Ring seen); the bumper and chase views are fine.
