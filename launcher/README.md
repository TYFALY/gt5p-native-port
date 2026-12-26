# Prologue Launcher

One small Windows program that sets the port up and starts it. It needs nothing installed (only Windows' own DLLs).

```
sh launcher/build.sh        # -> launcher/build/PrologueLauncher.exe (MinGW-w64 g++)
```

Put `PrologueLauncher.exe` next to `gt5p.exe` and `gt5p_gpu.dll` and start it.

- **First start:** choose (or drop) your disc image or extracted disc folder, then your `EMAIN.elf`, then look at the PC check.
  Only `iso=` and `elf=` are written to `gt5p.ini`. Saves in `data\` are never touched.
- **Later:** five tiles: Play, Game files (Verify files, Change disc, Open folder), Picture, Effects and Controls
  (settings with Low to Ultra presets; Save or Cancel). Keys: arrows and Tab move, Left/Right change the selected setting,
  Page Up/Down change section, Enter presses, Esc goes back.
- The game reads disc images only, so for a folder the launcher makes `disc\disc.iso` next to the game. The folder is only read.
- It does not decrypt anything and contains no key or game file. `EMAIN.elf` is checked against the expected SHA-256 and against
  the readable header of `EMAIN.SELF` on your disc.

## Command line (for tests)

| Command | Result |
|---|---|
| `--check <iso-or-folder> [--elf file] [--full] [--pc]` | findings as JSON; exit 0 good, 1 disc problem, 2 program problem |
| `--setup <iso-or-folder> --elf file [--dir folder]` | the wizard without a window |
| `--start [--dir folder] [--game-args "..."]` | start the game as Play does and wait |
| `--make-image <folder> <out.iso>` | only the image from a folder |
| `--shot <folder> [--scale 1.5] --disc x --elf y [--bad z]` | draw every page to PNG files |

`python -I launcher/tests/test_launcher.py launcher/build/PrologueLauncher.exe <scratch folder> --iso disc.iso --elf EMAIN.elf`
runs the checks against made-up discs for each wrong case and against your own.
