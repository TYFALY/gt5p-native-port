# The builder

This is how the launcher makes `gt5p.exe` on a player's PC, from the player's own `EMAIN.elf`, with nothing installed.

- `makekit.sh <folder> <version>` packs the folder `build` of a release: a small Python, clang and lld-link of the LLVM project, the translator scripts, and the
  port's own runtime already compiled. It holds no game file and nothing made from one. `tools/package.sh` calls it.
- `build.py EMAIN.elf <folder>` runs there. It finds the game's functions, translates them to C++, compiles about 350 files on all cores (fewer when memory
  is short) and links `gt5p.exe`. If it is stopped, the next run goes on with what is already compiled. At the end it removes its own working files.

It prints `P <0..1000> <text>` for progress, `E <text>` when something failed, and `OK`.
