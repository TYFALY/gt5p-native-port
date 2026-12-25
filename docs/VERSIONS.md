# Other releases of the game

## State

The port runs one executable only: the `EMAIN.elf` of the European disc, **BCES00104 version 01.00**. The program is translated
ahead of time, so addresses of that file are built into `gt5p.exe`. Another release (USA, Japan, Asia/Korea, a download version,
or a disc with an update such as Spec III) has its code elsewhere and needs its own build. No such build exists, and none of the
steps below has been tried on another release: only the European disc was available.

The launcher recognises other releases and says so.

## Everything that depends on this executable

### Recompiler (`recomp/ppurecomp.py`)

| What | Value | Found by `portversion.py` |
|---|---|---|
| `TEXT_VA`, and `0x10230` in `load_entries` | `0x10200` | yes (`TEXT_VA`; `0x10230` is the second descriptor) |
| `STUB_INIT`, `STUB_VA`, `TEXT_END` | import stubs | yes, from the stub instruction pattern |
| `SETJMP`, `LONGJMP` | libc | yes, by code hash |
| `TOC` | `0x1027418` | yes, from the entry descriptor |
| Function descriptor table `0xF8D158`, `0x922C0` bytes (`load_entries`) | | yes (`OPD_TABLE`, `OPD_COUNT`) |
| `functions.csv` (made with Ghidra) | 37k starts | yes: `--functions` writes one. On this executable it holds every Ghidra entry plus 130 more |
| Jump tables | found by instruction pattern (`find_jump_table`) | nothing to port, but check the printed `bctr_unresolved` count |

### Build script (`recomp/build.sh`)

Hooks inserted with `sed` into the generated code: `009798A8` (a yield in the SPU busy-wait; it also names the labels
`L_00979928` and `L_00979984`), `0012D3F0` (`rt_script_frame`), `0099B240` (`rt_vring`), `006722A0` (`rt_pace`),
`009605C0` (`g_free_pace`). The first one also names the generated file `gen/ppu_183.cpp`. All are found by code hash.

### Runtime and renderer

| File | What | Kind |
|---|---|---|
| `runtime/boot.cpp` | `ENTRY_OPD 0x00F8D168`, `STUB_BEGIN_FIELD 0x00F38520` | layout, found |
| `runtime/boot.cpp` | boot arguments (`/dev_bdvd/.../EMAIN.SELF`, `boot_from=bdvd`) | right for discs only |
| `runtime/runtime.cpp`, `runtime/script.inc` | return addresses `0x007E7370`, `0x007E6B68` | point inside a function, found |
| `runtime/script.inc` | script functions `000CAD50 000CB5E0 000C1A18 0002BCF8 004BBFC0 0081ADB8 00A11BF8 008678B0` (debug channel only) | found |
| `runtime/script.inc` | descriptor table `0x00F8D158`, `74840` entries; vtable range `0x00F00000..0x01100000` | layout |
| `runtime/runtime.cpp` (`HITS_N`), `gpu/debug.inc` | end of the code segment `0x00F40000` (debug only) | layout (`DATA_VA`) |
| `runtime/gcm.cpp` `jobq_report` | global `0x0102233C` (stall report) | found through the code that reads it |
| `runtime/gcm.cpp` `rt_vring` | global `0x0119CAA0` (off by default, `--ringbig`) | found through the code that reads it |
| `runtime/gcm.cpp` `rt_vring`, `rt_pace` | field offsets: record `+4/+12`, stride `0x180`; `app+0x1C` | **not checked by the tool** |
| `gpu/gpu.cpp` | video-memory offsets `0x01980000` (menu 3D scene) and `0x03F00000` (shadow map) | chosen by the game at run time: **test by looking** |
| `gpu/padicons.inc` | hash of the confirm-button texture | data hash: differs if the artwork differs (Japan probably does) |

The HLE imports (`hle_names.cpp`) go by NID and do not depend on the version. A release that imports other functions will log them.

### SPU code and tools

`tools/spustatic.py` finds the SPU images by their first instructions and takes sizes from the game's own table, and
`tools/spugen.py` only reads its output, so no addresses need porting. Both assume `elf/EMAIN.elf`. The test tools
(`tools/*.py`, `tools/ui_ref/`) contain more addresses and screen pictures of this release; the game does not need them.

## The version profile

One JSON file per executable, `versions/<id>.json`, tied to it by SHA-256:

- `layout`: the constants of the table above, derived from the file alone.
- `functions`, `points`, `globals`: the hooked places. In the reference profile each has its address and what is needed to find
  it again: a hash of its code with branch targets and address parts removed, partial hashes of eight instructions, the hashes of
  what it calls and of its neighbours, and, for globals, which instructions of which functions read them. No instructions and no
  game data are stored.

## Porting to another release

```
python -I tools/portversion.py port elf/OTHER.elf -o versions/draft.json --functions functions_other.csv
```

The tool exits with 1 and lists everything it could not find or only found as *similar*. Each of those has to be checked in
a disassembler. Then:

1. Make the code take its addresses from the profile (**not done yet**): `ppurecomp.py --profile versions/x.json` reads
   `layout` and `setjmp`/`longjmp`, and also writes `gen/profile.h` with a `#define` per place. `boot.cpp`, `runtime.cpp`,
   `script.inc` and `gcm.cpp` include that header instead of their numbers. `build.sh` reads the function addresses from the
   same header and locates each generated file with `grep -l '^PPU_FUNC(address)'` (as it already does for most hooks); the
   spin-wait `sed` takes its two labels from `points`.
2. Recompile, lift the SPU code from the new executable, and build.
3. Add the release's file sizes, hashes and title id to `launcher/src/known.h`, and let the launcher hold one entry per release.
4. Play it. The renderer was tuned on this release's frames.

Download versions and updates need more than addresses: they run from the console's hard disk (`/dev_hdd0/game/<id>/USRDIR`),
so the runtime has to serve that folder, pass other boot arguments, and for an update overlay its files on the disc's.

## What has been tested

`python -I tools/portversion.py selftest elf/EMAIN.elf`: the executable against itself; two copies with the code cut into
364 blocks and reordered, branches and descriptors rewritten (all 15 hooked functions move, all 21 places are found);
a moved global; and a changed function, which is reported as *similar*, not as exact.

This does **not** show how well the matching does on a real other release, where the compiler may have allocated registers
differently, inlined differently or the source may differ. Expect some functions to come out as *similar* or *not found*,
most likely in the script engine and renderer setup.
