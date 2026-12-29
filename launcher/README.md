# Prologue Launcher

One small Windows program that sets the port up and starts it. It needs nothing installed (only Windows' own DLLs).

```
sh launcher/build.sh        # -> launcher/build/PrologueLauncher.exe (MinGW-w64 g++)
```

Put `PrologueLauncher.exe` next to `gt5p.exe` and `gt5p_gpu.dll` and start it.

- **First start:** drop your disc image or extracted disc folder. `EMAIN.elf` is found by itself next to it, otherwise the launcher asks for it. If there is
  no `gt5p.exe` yet and the folder `build` of the download is there, the launcher then builds the game (`build/build.py`, see [builder/](../builder/)) with
  a progress bar. Stopping keeps what is finished. A newer download offers to build again.
  Only `iso=` and `elf=` are written to `gt5p.ini`. Saves in `data\` are never touched.
- **Later:** a main page laid out like the game's own My Page, with calendar, clock, world map and weather, and seven icons: Play, Picture,
  Effects, Controls (settings with Low to Ultra presets; OK or Cancel), Game Files (Verify Files, Change Disc, Open Folder), Verify and Folder.
  Keys: arrows and Tab move, Left/Right change the selected setting, Page Up/Down change section, Enter presses, Esc goes back.
- Menu sounds are the game's own: it saves `data\menu.sgd` from your disc the first time My Page has been open for about 8 seconds. Until then the launcher is silent. Switch: Options, Controls, Launcher sounds (`launchersounds`).
- The car behind the page is your own: the game saves `data\mypage.bmp` about 8 seconds after it shows My Page. Until then the page has a plain
  dark background. The weather is typical for the town, month and hour. It is not a live forecast, and nothing is sent or fetched.
- The game reads disc images only, so for a folder the launcher makes `disc\disc.iso` next to the game. The folder is only read.
- It contains no key or game file and does no decryption itself: "Unlock with RPCS3" hands EMAIN.SELF of your disc to your own
  RPCS3 (`rpcs3 --decrypt`; without the window: `--unlock DISC --rpcs3 rpcs3.exe`). `EMAIN.elf` is checked against the expected SHA-256 and against
  the readable header of `EMAIN.SELF` on your disc.

## Command line (for tests)

| Command | Result |
|---|---|
| `--check <iso-or-folder> [--elf file] [--full] [--pc]` | findings as JSON; exit 0 good, 1 disc problem, 2 program problem |
| `--setup <iso-or-folder> --elf file [--dir folder]` | the wizard without a window, with the build |
| `--start [--dir folder] [--game-args "..."]` | start the game as Play does and wait |
| `--make-image <folder> <out.iso>` | only the image from a folder |
| `--shot <folder> [--scale 1.5] --disc x --elf y [--bad z]` | draw every page to PNG files |

`python -I launcher/tests/test_launcher.py launcher/build/PrologueLauncher.exe <scratch folder> --iso disc.iso --elf EMAIN.elf`
runs the checks against made-up discs for each wrong case and against your own.
