# Contributing

Thanks for helping. This project moves fastest when changes are small, measured and reproducible.

## Ground rules

- **Never commit game data**: no ISO contents, no `EMAIN.elf`/`EMAIN.SELF`, no generated `gen/` or `gen_spu/` sources, no
  captures (`*.cap` contain game memory), no screenshots of extracted assets. Do not ask for them in issues either.
- Keep changes focused. One bug or feature per pull request.
- Say how you verified it: `python tools/check.py` output, an FPS number, a capture replay, a before/after screenshot.

## Getting set up

See "Build and run" in the [README](README.md). The fast development loop:

| Goal | Command |
|---|---|
| Rebuild the runtime only | `cd recomp && sh build.sh --skip-gen 2>&1 \| grep -i error` (the script does not stop on compile errors, so always grep) |
| Cold boot to driving in a race | `python tools/race.py` (stop with `python tools/race.py stop`) |
| Drive 12 s and save a capture and screenshot | `python tools/race.py --cap 12` |
| Renderer regression across saved captures | `python tools/check.py` (`--bless` accepts new output as baseline) |
| Re-render one captured frame offline | `gt5p.exe --replay=file.cap` |
| Profile | `--prof=S` then `python tools/prof.py` |
| Limit CPU cores to test low-end PCs | `--cores=N` |

## Tips from the logs

- Debug logging must be capped with static counters. Unbounded logs change timing.
- Gate debug code on `>=` ranges, not `==`, when it keys off the flip counter (it is bumped from several threads).
- Do not glob-delete capture files. The regression baselines live in them.
- Add a dated section to `NOTES.md` for anything you learn, including dead ends. They save the next person hours.

## Pull requests

1. Fork and branch from `main`.
2. Make the change and run `tools/check.py` for anything that touches the renderer.
3. Describe what was wrong, what you changed, and how you tested it.

## Good first issues

Look for the `good first issue` and `help wanted` labels. The README's "Help wanted" section lists the large open problems.
