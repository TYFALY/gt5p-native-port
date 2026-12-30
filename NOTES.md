# GT5 Prologue (BCES00104, EU v01.00) — RE notes

## Disc image
- `Gran Turismo 5 - Prologue (Europe) ... (v01.00).iso`, 6.45 GB, Redump layout, **already decrypted**
  (sector data is plaintext; Redump region table at sector 0 is just left over). No disc key needed.
- File table: `iso_listing.txt` (type, start LBA, size, path). Large files are multi-extent (>1 GB parts).

| File | Size | Notes |
|---|---|---|
| PS3_GAME/USRDIR/EBOOT.BIN | 423 KB | retail SELF, PPU64, entry 0x71808: small boot loader |
| PS3_GAME/USRDIR/EMAIN.SELF | 17.2 MB | retail SELF, PPU64, entry 0xf8d168: the actual game |
| PS3_GAME/USRDIR/GT.VOL | ~1.95 GB (2 extents) | Polyphony volume, encrypted (no plaintext magic) |
| PS3_GAME/USRDIR/TV.DAT | ~4.2 GB (4 extents) | GT-TV video data, encrypted |
| PS3_UPDATE/PS3UPDAT.PUP | 256 MB | system firmware update bundled on disc |

- SELF: SCE v2, key_rev 1, self_type 3, auth id 0x1010000001000003, program type 4 (disc APP).
  Requires appldr key revision 1 to decrypt to ELF.
- PARAM.SFO: PS3_SYSTEM_VER 02.1600, RESOLUTION 46 (720p/1080p), SOUND_FORMAT 279.

## Extracted
`work/disc/` holds all files under 64 MB (SFO, icons, EBOOT.BIN, EMAIN.SELF).

## Tools (work/tools)
- `isols.py <iso>`: list ISO9660 tree
- `extract_small.py <iso> <outdir> <listing>`: extract files from the listing
- `selfinfo.py <self>...`: dump SCE/SELF header fields

## Decrypted executables (2026-12-14)
- `elf/EBOOT.elf`, `elf/EMAIN.elf`: decrypted once with RPCS3 `--decrypt` (RPCS3 then deleted; not used to run anything).
- EMAIN.elf: PPU64 big-endian, code 0x10000–0xf38548 (r-x), data 0xf40000 (+0x289768 mem), single TOC r2 = 0x1027418.
- `.opd` at 0xf8d158: 74,840 descriptors -> 37,265 unique functions. Ghidra mapped 37,708 functions, 83.6% of .text bytes.
- `ppc_census.txt`: 3,075,546 instructions, 229 distinct forms. Only ~3.7k AltiVec ops on PPU; 271 direct `sc` syscalls;
  49k lwarx/stwcx. pairs (atomics, likely refcounting).
- `imports_named.txt`: 433 imported functions in 24 libraries, 423 named (NID = LE u32 of SHA1(name+suffix)[:4]).
- No standalone SPU ELFs inside EMAIN.elf. SPU code comes via SPURS (cellSpurs, 22 imports) and SGX audio (`sgx*.c`);
  SPU binaries are probably embedded raw or loaded from GT.VOL.
- Engine: Polyphony "adhoc" script VM (PDISTD/PDIEXT, `st_*.cpp` structures); `MBufferDecryptManager` = VOL decryption.
- Ghidra project: `ghidra_proj/GT5P` (run with JDK 25 at C:\Program Files\Java\jdk-25.0.5.0.3).


## Recompilation and boot (2026-12-14)
- Code range is .init (0x10200) + .text (0x10230) + .sceStub.text (0xBCB998..0xBCEFDC). Each import stub is
  0x20 bytes: loads a descriptor from its slot, saves r2, `bctr`. The runtime points every slot at a fake
  descriptor in 0xE0000000 whose code address (0xE1000000 + 4*n) routes to a native handler.
- Switch tables: `cmplwi` bound + `lwzx` from a base register. The base is often two loads deep
  (`lwz r30,d(r2)`, then `lwz r11,-0x8000(r30)`) and set in the prologue; a backward register tracer
  resolves 160 tables. About 94 real `bctr` sites are left unresolved (fall back to indirect dispatch).
- Validation: run on its own, the translated game code reproduces strlen (2 copies), memcpy (3),
  memset (1) and strcmp (5) exactly, across many inputs.
- Loader ABI for the main thread: r3 argc, r4 argv (u64 pointers), r5 envp, r7 thread id, r8/r9/r10 TLS
  image vaddr / file size / mem size (PT_TLS: 0x1023698, 8, 0x1DC). TLS block: r13 = block + 0x7030.
- EMAIN.SELF expects the arguments EBOOT.BIN gives it: `boot_from=bdvd|gamedata|hddgame`, `install_condition=...`.
  Without them it shuts down right after init.
- ISO: GT.VOL and TV.DAT are multi-extent (2 and 4 extents), contiguous on disc.
- GCM: cmd buffer 64 KiB at io 0x30000000 (1 MiB IO), later maps 0x40000000 +0xEE00000 as IO; 720p,
  display buffers at local offsets 0 and 0x880000, pitch 0x2000.

## Session 2026-12-15: boot progress
- Guest setjmp/longjmp (0x9FD348/0x9FD46C, used by the GT.VOL decompressor) now map to a host setjmp/longjmp written in naked asm.
- cellGcm vblank, flip, user and second-V handlers run on a 59.94 Hz vblank thread. The game's 5-vblank wait needed this.
- Recompiler: the jump-table bound now uses the cmplwi on the index register (fixed the switch at 0x2EA408).
- cellSaveData (Auto/Fixed/List Load2/Save2) is implemented in runtime/savedata.cpp and stores saves in data/savedata/<dir>/.
- SPURS custom workloads are in runtime/wkl.inc:
  - The policy module 0xF35480 runs in the SPU interpreter with the SPURS kernel context at LS 0x100.
  - readyCount lives in guest CellSpurs memory (spurs+wid), and the PM decrements it with getllar/putllc.
- SPU interpreter: added interrupts (IE flag on bi*/iret, vector at LS 0) and DMA list stall-and-notify (ch25/ch26). The PM relies on both.
- Result: the main loop runs at about 43 frames/s. From about frame 600 on, each frame has 110 begin/end, 93 drawArrays, 2 clears, 21 fragment programs and 16 textures, always the same, which looks like a static screen (logo/title?) waiting for input.
- Next: an RSX renderer (D3D11/Vulkan) with vertex/fragment program translation, then cellPad input.

## Session 2026-12-15 (b): what the static screen is
- Added runtime/pad.cpp: cellPad (1 connected DS3 on port 0) read from the host keyboard via GetAsyncKeyState
  (arrows=dpad, Z/Enter=cross, X/Backspace=circle, A=square, S=triangle, Q/E=L1/R1, 1/3=L2/R2, Space=start, Tab=select, IJKL=left stick).
  build.sh now also makes a user32 import lib.
- gcm.cpp dumps the textures bound to unit 0 during frame 700 (tex_NN.bin in the cwd). Findings: a 1920x1080 A8R8G8B8 linear
  render target is sampled by the last draws of each frame (composite/post pass; empty because RSX is null); small main-memory
  textures decode fine (a 46x46 navigation-arrow icon, a 32x52 lavender gradient).
- The game decrypts GT.VOL entries itself (~125 chunked reads at startup); no format reversing needed to boot.
- Main loop: PPU thread 0x17 runs FUN_006722a0 per frame (vtable frame loop at 0x689a10). It has a state machine at obj+0x198:
  state 0 waits until FUN_00960ee8() (= byte at (*(0x1021d70-0x8000 table))->+0x2c, i.e. guest 0x119B53C) becomes nonzero, calls a
  vfunc, state 1 then after 9.9 s calls FUN_00bcef7c(-1). The flag is never written in our runs -> something the game expects from the
  system (callback / async job completion) never fires. Next: find the writer of 0x119B53C (xref the class ctor 0xA62DA8 / 0x95C3D8).
- Pad bug found+fixed: the game's CellPadInfo uses CELL_MAX_PADS=127 arrays (vendor_id@+12, product_id@+0x10A, status@+0x208), not 7.
  After the fix the game calls cellPadGetData/GetCapabilityInfo/InfoPressMode every frame (~2700 calls/45 s).
- The 'ready' flag at guest 0x119B53C is really an EXIT request: forcing it to 1 makes the game call sys_process_exit. Not a boot gate.
- An autopress.txt file in the working dir makes pad.cpp tap Start+Cross every 2 s (no effect on the screen yet; frame stats unchanged:
  93 drawArrays, 16 textures, 21 shader programs per frame, 127 GT.VOL opens total).
- Remaining stubs worth checking as the reason the screen never advances: cellSysutilCheckCallback (no events ever delivered),
  cellGameDataCheckCreate2, sceNp*, cellNetCtl*, cellAudio*. Real renderer is still needed to see anything.

## Session 2026-12-15 (c): first pixels
- runtime/window.cpp: GDI window (1280x720) presenting the current display buffer. runtime/rsx_soft.inc (included by gcm.cpp): software RSX -
  NV40 vertex program interpreter (layout verified against the game's 4xDP4 MVP shader), NV40 fragment program interpreter (subset; layout
  verified on `MOV o,f[COL0]`), A8R8G8B8/R5G6B5/B8/DXT1/3/5 textures (linear+swizzled, nearest), blending, clears, quads/polygons/strips/fans.
- The game double-buffers display buffers at local offsets 0 and 0x880000 (1920x1080 surface, pitch 0x2000, viewport 1280x720) and renders straight into them.
- Screen at flip 900 (screenshots/boot_screen.png): dark title bar, one title line, 3 light-blue text lines, two buttons - a text dialog.
  Text draws (FP 0x03EFED01, TEX with UN coords) sample a 1920x1080 A8R8G8B8 texture at local 0x1100000 that is ALWAYS ZERO:
  nothing renders to it (surface colA only alternates 0 / 0x880000), no RSX transfer methods are issued (checked), and only 8 SPURS jobs ever
  run (all at boot). So whatever fills this text layer (SPU workload 0-3? PPU?) never runs. Workloads 0-3 never get readyCount; only wl 4 does.
- Next: find what produces the 0x1100000 layer. Ideas: find the code that sets texture offset 0x01100000 (cellGcmSetTexture caller) and who
  writes the buffer; check SPURS workloads 0-3 trigger (they use PM 0xF35480; data 0x40017B00/0x4001FB80/0x40027C00/0x4005AD00).
- CORRECTION to the above: 0x1100000 is the DEPTH BUFFER (zeta offset 0x214 = 0x01100000, pitch 0x21C = 0x2000), not a text layer. The text-area
  draws (FP 0x03EFED01: TEX with coords = f[TEX0].zw, UN) sample the depth buffer as an A8R8G8B8 texture. Nothing writes it because depth
  clear/test/write were not implemented; soft_clear_zs() now implements the clear (ZSTENCIL value @0x1D8C) but the picture did not change, so the
  glyph shapes must come from elsewhere (stale texture state? other texture units? FP decode of the TEX/MAD pair is still unverified).
- Debug tools added: rt_watch_range(ea,size) in runtime.cpp (reports first 6 guest writes with host RIP/stack).
- Still missing for a real port: depth test/write, correct text path, cellAudio, savedata/game-data check, a GPU backend, asset browser/format work
  for GT.VOL / TV.DAT, SPU text/physics work (only boot-time jobs run), real input device handling beyond keyboard.

## Session 2026-12-15 (d): text atlas, game data, dialog
- Glyph draws (FP 0x03EFED01) use vertex tex coords spaced 50 texels apart (cells 2..45, 52..95, ...) = a font atlas, 1920x1080 UN ARGB8 at local
  0x1100000 (which is ALSO the zeta offset). rt_watch_range proves nothing ever writes that memory (trap validated on the display buffer).
  The game imports no cellFont*, so it rasterizes glyphs itself; the code that fills the atlas (PPU or SPU job) is not producing output.
- CORRECTION: "only 8 SPURS jobs run" was wrong - g_trace_jobs just limits printing to the first 8. Jobs may run all along.
- cellGameDataCheckCreate2 is now implemented (calls the game callback with a new, empty game-data dir): no visible change.
- ELF strings: install_condition=need_nothing, boot_from=gamedata, startInstall/checkInstall/createGameData (PDIEXT::MGameDataUtil) - the game
  has an install/game-data flow; the dialog may belong to it. Pressing Start/Cross (autopress.txt) does not dismiss the dialog.
- Next ideas: trace SPU job binaries that write to EA 0xC1100000 or any DMA put to RSX local; log SPU DMA PUT destinations > 0xC0000000;
  find the glyph rasterizer (search code for the 50-texel cell constant / 0x2C=44 glyph size); check cellSysutil callback events (none are
  delivered: cellSysutilCheckCallback always returns with no events) - the dialog may wait for a sysutil event.
- Pad fixes: digital1 bits are SELECT=1 L3=2 R3=4 START=8 UP=0x10 RIGHT=0x20 DOWN=0x40 LEFT=0x80; pressure order is RIGHT,LEFT,UP,DOWN,TRI,CIR,CRO,SQU,L1,R1,L2,R2.
  Still no change in the dialog with autopress on. No SPU DMA ever targets RSX local memory (logged). Glyph atlas producer still unknown.

## Session 2026-12-15 (e): the game reacts to input
- ROOT CAUSE of "pad ignored": the game only accepts pad data when (button[1]>>4)&0xF == 7 (pad code) and (button[1]&0xF)*2 is the data length
  (0x18 = 24 words with sensors). pad.cpp now sets button[1]=0x007C. With autopress.txt present the game now leaves the dialog: the screen cycles
  dialog (93 draws) -> black fade (2-3 draws) -> dialog ... while FS opens stay at 127 (no new assets loaded).
- The dialog is almost certainly the TRC auto-save notice: strings in guest memory "This game supports the auto-save feature. / Please do not
  turn off the system while the HDD access / indicator flashes during the saving process." (3 lines = 3 light-blue lines). The in-game string table
  (mem dump at 0x40E2A939..0x40E2D200 area) also has: install/patch prompts, "Create game data on the HDD.", save/load messages, ranking errors.
- cellGameDataCheckCreate2 now invokes the game callback; it answers CBRESULT_OK_CANCEL (1) = game data is fine, nothing to create.
- Next: after OK the game fades to black and returns to the dialog; find what it waits for next (title-screen assets? a sysutil/np event? SPU work).

## (f) Save-data loop fixed: AutoLoad2 must run funcStat even with no data
- Caller of cellSaveDataAutoLoad2 is FUN_00938fe0 (lr 0x009390B4); result is stored at obj+0x70, thread wrapper FUN_0093d2f8.
- With the old shortcut (return 0x8002B410 NODATA without callbacks) the game re-ran AutoLoad2 in a fresh thread
  (with a new memory container each time, syscalls 341/342) 46+ times and kept falling back to the notice screen.
- Now funcStat is always called (isNewData=1). The game answers CBRESULT -4 (ERR_NODATA) itself, we return the
  matching error, and the retry loop is gone: exactly 1 AutoLoad2 call.
- Result: frame 600+ now has 256 draws / 26 textures (was 93 / 16): a full text screen (title, paragraphs, 2 buttons).
  Screenshot: screenshots/frame900_v2.png. Text glyphs are still smeared blocks (atlas problem unchanged).
- Dump converter note: display dumps use pitch 0x2000, 1280x720, big-endian ARGB.
- Tools: tools/ghidra_scripts/XrefsTo.java (does not find imports: they have no names; use the [SAVE] caller lr log instead).

## (g) Terms screen passed; next crash = null C++ locale facet
- The 256-draw screen is "SUPPLEMENTAL TERMS FOR GRAN TURISMO 5 PROLOGUE" (Accept / Decline). Default focus is
  the wrong button: Cross alone opens an "are you sure you wish to exit" dialog (323 draws). Right + Cross accepts.
  pad.cpp autopress now cycles Right, Cross, Circle, Left, Cross, Circle (2 s slots) when autopress.txt exists.
- After accepting, the game loads more GT.VOL chunks (131 opens), then dies:
  `unresolved indirect call to 0 from lr 00848F88` in FUN_00848ed0 (virtual call, object param_1 == NULL).
  Backtrace (new, printed by the crash handler): 008A4EF0 00880864 00881278 00882008 008A0AE8 007C92F8 ...
  Caller FUN_008807d8 gets the object from FUN_00a0fd68(iVar9) where iVar9 = *(*(stream+0x3c)+8) + (id-1)*4.
  That looks like std::locale/use_facet (facet table entry empty), i.e. an iostream or string formatting call.
  Next: check which facet id is empty and why (static init of std::locale, or a stubbed HLE returning 0).

## (h) Past the terms screen: no crash, menu-like screen reached (screenshots/frame_next.png)
- Crash 1 (null object at 0x848F88) was the game's own back() on a null entry after cellHttpUtilFormUrlEncode,
  which was a stub that left the output buffer unwritten. Now implemented in savedata.cpp (percent-encoding, NUL, *required).
- Crash 2 (indirect call to 0x65A300): jump-table size misdetected. The bound check compares a masked copy
  (rlwinm r0,r9,0,24,31) of the index register; ppurecomp.find_jump_table now follows such copies (aliases).
  Table at 0x659D40 has 29 entries (was 2). Regenerated gen/ (this also removed all the temporary [T349]/[FACET]/[848ED0] traces).
  Stats after regen: 244 jump tables, 434 unresolved bctr, 1 unresolved call, 4826 illegal-opcode sites.
- Full build needed after regen: `sh build.sh` (not --skip-gen). New debug option: `--wrange=<hex ea>` (writers of 0x40 bytes).
- Crash handler now prints a guest backtrace (PPC64 slots: chain at +4, LR at +0x14 of the 64-bit slots).
- Result: 987 flips in 150 s with no crash; frame 900: 353 draws, 48 textures. Screen: top bar, 3 centered text lines,
  7 labels along the bottom (a menu), glyphs still smeared blocks (glyph atlas at 0x1100000 never written).

## (i) Text rendering investigation (VecFont) and renderer additions
- Fonts: the game has a vector font system (N7PDIFONT::*, "VecFont", "VecFont_TST", "VecFont_Masked", /font/vec/%s.vec,
  vecfont_shaders.bin). No cellFont import. Glyph cells are 54x54 texels in a 1920x1080 A8R8G8B8 UN LN texture at local 0x1100000
  (= the main surface's zeta offset). Text draws are quads sampling that texture (FP 0x03EFED01 / 0x03EFF001).
- Write trap on the real address 0xC1100000 (--wrange=C1100000): with my depth clear disabled (nozs.txt) NOTHING ever writes
  it. So the glyph raster pass never runs, or runs through a path my renderer drops.
- The six 256-wide offscreen targets (colA 0x03B80000 + n*0x7FFC00 step) are only cleared, never drawn to.
- Draw method census (cumulative): ARRAY_ELEMENT16 (0x1800) x2255, ARRAY_ELEMENT32 (0x1804) x451, BEGIN_END x75408,
  DRAW_ARRAYS x36006, DRAW_INDEX (0x1824) x0. Immediate-mode elements were unhandled; now collected between BEGIN and END and drawn.
- Renderer additions: depth test/write (Z24S8 only, 0xA6C func, 0xA70 mask, 0xA74 enable), color mask 0x324 (0 = depth-only),
  nodepth.txt / nozs.txt switch files for experiments, [PIX]/[TARGET]/[TEXUSE]/[STATE]/[DMETH] debug lines.
- Input: autopress is now frame driven (every 90 flips: slot 0 = Right, slot 1 = Cross), repeatable between runs.
- Still unexplained: who should fill the 0x1100000 atlas. Candidates: a draw type my renderer drops, or an SPU/PPU job
  that never ran (workloads 1..3 are registered but nothing wakes them).

## (j) The game does issue 2D-engine (subchannel) commands (earlier "none" was wrong)
- Every other flip from ~1286 on: 0x6184/0x6188 = FEED0000 (DMA objects), 0x630C = 0x0F8FF680 (dest offset), 0x6300 = 0xB (format),
  0x6304 = 0x10001000 (pitches), then 0xA304 = 0x14, 0xA308/0xA30C = 0x00010004, 0xA400/0xA404/0xA408 = 0x40A0, 0xA40C = 0x3F80,
  followed by a second set with 0xA304 = 0xC and zero payloads. Not yet decoded; these are small (16x? sized) and may be label/notify
  style writes rather than the glyph atlas. Logged with `[2D]` lines (first 700 events).
- Next: decode these against the NV3062/NV3089/NV309E register layout and implement transfers (NV0039 M2MF, NV3089 scaled image).

## (k) Hang after pressing Cross on the 7-label menu (black screen, 1 draw/frame)
- Input script: autopress.txt is now a button script, one char per 30 flips (R,L,U,D right/left/up/down, C cross, O circle, S start, N none),
  and it only starts once a frame with >= 200 begin/end pairs (the terms screen) has been seen. Script that works:
  `NNRNNCNNNNNCNCNC...`: terms -> notice dialog -> 7-label menu (frame ~900, 353 draws, 48 textures).
- After Cross on the menu the screen goes black (frame: 1 draw, clear only) and the game stops reading GT.VOL (153 opens total).
- Thread dump at exit: main thread (0x01000000) is in sys_cond_wait inside FUN_0015b110 (waits for a flag at obj+0xC4), called via
  0015B210 <- 0015D928 <- 007E7370 <- 007E75B8 <- 0082AB18 <- 00898FF8 <- 00881278 <- 00882008 <- 008A0AE8 (same UI path as the old facet crash).
  Pool workers (PDI threads, function 0x9614C8: lock, wait on cond, run job, signal) are all idle in cond waits; one pool worker (tid 0x1C,
  cond 0x12CA) is never signalled; the manager (tid 0x17) joins PDI threads (FUN_00961750 = shutdown: clear flag +0x21, signal, join).
- Kernel debug aids added: [JOIN] (caller + target), [COND] wait/signal traces for selected ids, [SC] syscall trace for tids 0x17/0x1C.
- Open question: which thread should set the flag the main thread waits on (a loader job that is never started or never finishes).

## (l) Hang analysis, round 2
- FUN_0015B110 posts a named request ("boot", then "arcade") to the mode thread (tid 0x17, "PDI:1000000:40a88510"), signals cond at obj+0xAC and
  waits on obj+0x98 for the reply. "boot" returns; "arcade" never gets its reply. Nobody ever writes obj+0xC4 (watched, zero writes).
- tid 0x17 does handle "arcade": it opens GT.VOL, reads 0xB1F2 bytes at 0x60525000, then a zero-length read, then ping-pongs with a loader worker (tid 0x0C).
- New tool: `--trace=<tid hex>` (call ring buffer, PPU_TRACE emitted by ppurecomp.py at every function entry; dumped at --time timeout).
  Last calls of tid 0x17 end in a destructor/teardown chain (0x66A250 -> pool shutdown 0x961750), i.e. the arcade-mode object is torn down
  right after the zero-length read, without the reply to main being sent. Suspect: the zero-length GT.VOL read / decrypt result is treated as failure.
- Next: check what the game expects from the 0xB1F2 header chunk at GT.VOL+0x60525000 (decrypted by game code) and the cellFs read return values.

## (m) Arcade entered: cond-var fix + FIFO sync fix (2026-12-15)
- ROOT CAUSE of the "arcade" hang: kernel.cpp cond vars used a token counter, so a thread that signalled and then
  immediately waited on the same cond (pool shutdown FUN_00961750: lock, clear +0x21, signal, wait, unlock, join)
  consumed its own wake-up; the worker (FUN_009614C8) never woke and the join hung forever.
  cond_wait/cond_signal now keep a FIFO of waiting tids with per-waiter woken flags (signal marks one existing
  waiter, signal_all marks all, signal_to (syscall 110) targets r4). [COND] logging is off by default now.
- Next crash: RSX "get outside IO map". The FIFO CALLed into the per-frame scratch ring (sub-lists + inline vertex
  data), but the PPU had already overwritten it with a later frame. Fix: cellGcmSetFlipImmediate now waits (up to 2 s)
  until the RSX thread has drained the FIFO (get == put) before reporting the flip. The FIFO decoder keeps a 16-entry
  history and dumps build_calltgt.bin / build_caller.bin on the first out-of-map get.
- Result: after Cross on the menu the game loads ~210 GT.VOL chunks, the mode thread (tid 0x17) runs the arcade
  frame loop (0x11CED8 update -> 0x11A6A0 wait), and SPURS workloads 0 and 1 run real SPU code for the first time
  (5 SPUs each, ~40-130 M instructions). Main thread waiting in FUN_0015B110 for the "arcade" reply is expected
  (the reply comes when the mode ends).
- Open: frames stop being submitted ~flip 1150 during arcade loading. Workload 1 SPUs mostly sit in an atomic
  poll loop with decrementer back-off (LS 0x4540-0x4630, called from 0x15340): idle workers waiting for a task.
  Find what the loading code waits on (which task/queue should feed workload 1; check atomic GETLLAR/PUTLLC and the
  lock-line reservation-lost event in spu.cpp). LS dumps of busy SPUs are written on --time timeout as ls_w<wid>_<n>.bin.
- Autopress is timing-sensitive: some runs open the "exit?" dialog instead of accepting (~1 in 3). Re-run if
  frame 600 shows 323 draws.

## (n) 2026-12-15 — VecFont text, FP constant patching, menus
Text now renders correctly (terms screen, welcome text, bottom menu, credits, captions).
Fixes in runtime/rsx_soft.inc / gcm.cpp:
- Stencil test/ops implemented (Z24S8 stencil byte at zoff+y*zp+x*4+3, two-sided). VecFont rasterises glyphs with
  stencil INVERT fans into zeta 0x1100000, then samples it as ARGB8 with remap 0xAAFF (B = stencil).
- Texture ctl1 remap (g_tex[u][4]) applied in tex_sample.
- Blend regs are 0x310 enable / 0x314 sfactor / 0x318 dfactor (were off by one slot); alpha test 0x304/0x308/0x30C.
- Blend factor args: both factors take (src, srcA, dst, dstA). Swapped dst args erased earlier glyphs.
- FP: separate fp16 H register file (R[64+n]); output H0 unless SHADER_CONTROL(0x1D60)&0x40; R[] must be 128 wide.
- FP: texcoord inputs f4..f11 = vertex outputs 7..14 (mix(7+k)); w0 bit30 = no-dest (cc-only) write.
- Draw batching across DRAW_ARRAYS within one BEGIN/END (fans keep pivot); top-left fill rule.
- Constant vertex attribute methods (0x1500/0x1880/0x1940/0x1900/0x1980/0x1E40) mapped into 0x1C00 regs.
- NV3062 (0x6184..0x630C) + NV308A image-from-CPU (0xA304/0xA308/0xA400+) implemented: the game patches
  fragment-program constants in place with tiny 4x1 Y32 uploads to the FP area (0x0F8FF680 etc). Without it all
  FP literals were stale (lighting/exposure = 0).
State: autopress reaches main menu -> Dealerships (ACURA, ...). 3D/photo passes render into a 4x-SSAA ARGB8 target at
local 0x1980000 (sfmt 0x3148, pitch 0x2800, 2560x1440 phys, zeta 0x2A80000) but NOTHING ever resolves it to the display:
no draw samples it, no NV3089 blit. Likely gated on SPU work (SPURS workload idle, see (m)). Software shading of that
target costs ~2 s/frame (2.3M px) -> need a real GPU backend for speed.
Debug probes left but disabled: [2D], [FRAME], draw_state_log in soft_draw; [HDRUSE]/[HDRSURF] capped.
Screens: screenshots/text10_0600.png (terms), text10_0900.png (welcome+menu), last112.png (dealerships).

## (o) 2026-12-15 — tooling, immediate-mode vertices, scene composite
- Tooling: `--ff=N`, `--capture=N` + `--replay=file.cap` (a frame re-renders offline in ~0.1-0.3 s),
  `--hits=N` (per-function entry counts from flip N -> hits.bin; `python tools/hits.py hits.bin [other.bin]`),
  Ghidra exports in ghidra_export/ (calls, datarefs, strrefs, full decompile of 37,708 functions),
  `tools/stubmap.py` -> ghidra_export/stubs.txt (import stub address -> library function).
- Capture writer bug: WriteFile on uncommitted guest pages failed and truncated the file. Now 64 KB chunks, zero-fill.
- cellSpursCreateJobChain re-created at the same ea (17x) added new entries while find_chain returned the first
  (stale, "running") one -> KickJobChain did nothing. Now reuses the slot (shuts down the old chain first).
- SPURS workloads 0-3 idle is normal in menus: [RCS] log shows only wid 4 is signalled
  (0x0093C3B0 <- 0x00637130). Workload task-push functions are 0x0097B0F4..0x0097B56C (called through the TOC).
- ROOT CAUSE of the never-composited 4xAA scene: the downsampler PDIScene (0x009A01F8, called 38x) and many 2D
  quads draw in IMMEDIATE MODE (VERTEX_DATA*_M methods between BEGIN/END, no arrays). The runtime only stored these
  as constant attributes. Now: inside BEGIN/END the write that completes attribute 0 (0x1508/0x1884/0x1940/0x1900/
  0x1984/0x1E40/0x1C0C) snapshots all 16 attributes as a vertex; END draws them (rsx_soft g_imm/g_imm_on).
  Result: the legal/copyright screen (DXT1 image, screenshots/legal_imm.png), the cursor sprite, and the HDR scene
  resolve ([HDRUSE] unit 0 off 01980000 rect 0A0002D0 fp 0F8FF681) now reach the display.
- Open: the resolved 3D background (Altstadt menu scene) shows colour-gradient tiles (screenshots/live132.png) —
  scene shading/textures wrong. Debug with a capture of a 3D frame (~flip 320) + --replay.
- Swizzled render targets (SURFACE_FORMAT type 2, e.g. sfmt 08090248 = 512x256) are now written with swz_off
  (rsx_soft surf_off) in draws and clears.
- Replay bisect: `--replay=x.cap --upto=K` stops after the K-th BEGIN_END(0) and dumps replay_tgt.bin + display.
  frame0700.cap (texdump2): draw 103 (HDR resolve) is correct; draw 117 (fp 057306C1: depth-of-field, decodes
  depth from tex0 = zeta 0x02A80000 RGB-packed, then 6x TXL tex2 = 0x04300000 with LOD H1.w, plus tex1 = 16x16
  noise sampled at f0 = WPOS) turns the screen into colour-gradient tiles. NEXT: check TXL (explicit-LOD) handling,
  the f0/WPOS input, and sampling a Z24S8 depth buffer as A8R8G8B8 (depth bytes order) in the soft renderer.

## (p) 2026-12-16 — 3D renders; FPS counter; renderer ~4.3x faster
- 3D was broken by a stack of renderer gaps, all fixed: TXL/TXB/TXD missing; half-float (type 3) vertex attrs read as 0;
  primitive restart (0x1DAC/0x1DB0) unimplemented; AA surfaces not rasterized at sample resolution; FP condition codes,
  KIL predicate, compare ops, dst scale missing; FP programs truncated at 64 words; 0*inf must be 0; tex8/tex9 inputs
  (VP o15/o6); VP constant index was masked to 8 bits; VP condition codes / ARL missing.
- Main menu (Ahrweiler) and Dealership (Ford GT, Focus ST) render.
- Perf: 12-thread banded rasterizer + 8-wide AVX2 fragment interpreter + gcm.cpp at -O3. Replay of frame 780:
  ~625 ms -> ~145 ms, output identical. Live: 3D menu 2-4 -> 10-12 fps, 2D ~33 -> ~44 fps.
- Tools: `--replay=x.cap --dstat=1` per-draw stats + [PROF] timing; [FPS] log line and on-screen counter;
  remote.txt "<seq> <key>" presses a pad key in a running game; play.bat runs with keyboard input (cwd work/play).
- Open: 60 fps needs a GPU (D3D11) backend with NV40->HLSL shader translation; CPU shading is the limit.
  Visual bugs: cyan patch in the Ahrweiler sky, stray outline by the lamp sign, cars very dark in Dealership.
  Race not reached yet. remote.txt presses still auto-repeat at low fps (untested after the 1-flip change).

## (q) 2026-12-16: D3D11 renderer
- recomp/gpu/gpu.cpp -> build/gt5p_gpu.dll (mingw g++, built by build.sh), loaded at runtime; `--soft` = old CPU renderer.
  NV40 vertex AND fragment programs are translated to HLSL (compiled blobs cached in build/shadercache). The CPU only
  fetches vertex attributes. Surfaces stay on the GPU; display buffer is read back at flip; depth/stencil sampled as
  ARGB is emulated (text is stencil-then-cover and samples Z24S8).
- Measured live: 2D screens 40-100 fps, 3D menu 20-24 fps (was 4-6). In 3D the RSX thread is idle ~76% (self-jump park
  included, see [RPROF]): the renderer is no longer the limit, the game side is. Next: SPU recompilation
  (workload 1 runs ~9e9 interpreted instructions per SPU in 120 s).
- Pitfall: timeBeginPeriod(1) shortens any timeout counted in Sleep(1) calls (semaphore acquire did -> FIFO desync).
- External reference (MIT): github.com/MormonFTP-hub/gt5-recomp = playable full-GT5 port, same engine, ps3recomp-based.
  Worth reading before doing races/SPU/audio: GT5/scripts/lift_spu_jobs.py, joblist.py, audio*.py, GT5/patches/ps3recomp.patch.
  github.com/sp00nznet/GT5P = a GT5 Prologue ps3recomp port, pre-alpha (no frame yet); see its docs/progress.md
  (setjmp/longjmp patch, switch targets the lifter misses).


## r. SPU recompiler + 60 fps (2026-12-16)
- 3D menu went 24 fps -> 60 fps (Ryzen 5 7500F). With `--cores=4`: 48-60 fps (same fast CPU, so only an approximation
  of a low-end PC; no test on real weak hardware yet).
- What mattered, in order: SIMD shufb (was ~40% of SPU time); AOT basic-block SPU recompiler (tools/spugen.py);
  QPC for the vblank thread and kwait deadlines (GetTickCount64 has 15.6 ms granularity); PPU job-wait loop
  f_009798A8 yields (patched by build.sh); SPU idle polling backs off (spu_idle_poll), with Sleep(1) only under 8
  logical CPUs - on 12 the Sleep(1) costs ~12 fps, on 4 its absence costs ~25.
- Do not cap SPU threads per workload below 5: some jobs contain a 5-SPU barrier.
- One 4-core run desynced the FIFO (stale word parsed as a jump outside the IO map) and froze at 0 fps. The RSX thread
  now resumes at put in that case. This is a recovery; the race that produces it is not root-caused.
- Only boot + 3D menu are measured. Races not tested; new scenes will hit unrecorded SPU blocks (interpreted).

## (s) 2026-12-16: lamp-sign outline, draw-49 state

- Replayed `frame0780.cap` (from texdump) to draw 49: first draw into the HDR target 0x01980000 (2560x720). Its state: blend off,
  alpha test off, depth test on (zt=1, zw=1), colour mask 0x01010101, two textures (tex0 2048x2048 fmt 0x0C8829, tex1 1024x1024 fmt 0x0B8629),
  111 triangles, 85 verts. Draw 101 (display copy) only passes the HDR result through, so the outline is already present at draw 49.
- Forcing depth off for draw 49 leaves the lamp stroke unchanged. It does reveal geometry at the left and right edges that the depth
  test currently hides, so draw 49's depth state (or the depth contents it tests against) needs a closer look. Not yet explained.
- Replay logs, the draw-state log and the depth switch were temporary. gpu.cpp and gt5p_gpu.dll are back to their original state.
- Still open: the cause of the lamp stroke; the cyan Ahrweiler sky patch; the dark dealership cars (not captured yet).
- Roadmap (PORT_ROADMAP.md) updated: SPURS chains run, menus and some races render, D3D11 renderer active.

## (t) 2026-12-16 — races render; one-command test loop
Fixes:
- Clears ignored the scissor: the mirror-rect depth clear wiped the main view -> black 3D view in races (gpu.cpp, rsx_soft.inc).
- FP DIV (op 58) is vector / src1.x, was splatting x; FP abs modifier is bit 29 only for src0, bit 18 for src1/src2 (bits 28-30
  of the later words are the result scale) -> black bands / checker patterns on asphalt. Both renderers.
- VP output register 0x1F means "no output"; it was written to o15.
- D3D11 renderer had no face culling (0x183C enable, 0x1830 face): back faces drew over guardrails -> black rails.
- Atomics: stwcx/stdcx and PUTLLC/GETLLAR/DMA puts share a lock + per-line version counters (race-Start freeze on a job-queue
  counter). Races have started repeatedly since; cause inferred, not proven.
Tooling: tools/race.py (boot -> race, ~1 min), tools/check.py (7-capture regression, ~3 s), tools/ui.py (screen mapping).
Open:
- 2P Battle split-screen race: 3D view black, HUD fine.
- Dark checker pattern seen on the asphalt in some live High Speed Ring frames (bend, 16th place); not in frame2232.
- No audio at all (cellAudio stubbed). D3D-only culling: --soft still draws back faces.

## (u) 2026-12-16 — audio
- runtime/audio.cpp implements cellAudio: a time-critical host thread is the "hardware" (256 frames / 5.33 ms), downmixes running
  ports to stereo, advances the read index, pushes to the notify event queues (kernel_queue_by_key). Output through waveOut.
- The game mixes only 2 blocks ahead of the read index; we play 10 blocks behind it (53 ms) to absorb SPU jitter.
- First version produced 60-75% empty blocks. Not a clock or wake-up problem: sgx-audio-thr waits for ~16 SPURS jobs per block and
  those were too slow. Fixes: (1) AOT-recorded the audio job code, (2) crt.cpp memset was a byte loop and every job clears a 256 KB
  LS, (3) last-hit cache for AOT variants at a pc, (4) after 160 interpreted instructions spu_run looks for the next block — unrolled
  DSP code is longer than one recorded block and used to stay interpreted until the next branch. Result: ~0.3% empty blocks racing.
- Enabling audio reached new code: ppurecomp.py find_jump_table under-counted a 33-entry table at 0x4E3114 (crash 004E32CC); it
  now extends bound-based tables by scanning entries.
- A loudness check does not catch chopped audio; use wavstat.py's dropout percentage and the spectrogram.
- Not done: cellAdec/cellDmux (movies, GT-TV), surround output (downmixed), cellAudioOutGetConfiguration/GetDeviceInfo are stubs.


## (v) 2026-12-16 — static SPU lifting (idea from the GT5 port)
- Every SPU program is inside EMAIN.elf and starts with four `ila $r2` (as GT5's scripts/spu_jobs_from_eboot.py finds them):
  14 SPURS job/policy images at 0xECDD80..0xF28200 and 4 Wws jobs (0xC0DEC0DE at +0x20) at 0x1014800..0x1050380.
  LS bases measured against recorded blocks: jobs 0x3000, Wws 0x4000, policy module (0xF25480, workloads 0-3) 0xA00.
  Sizes: the game stores {guest addr, size} pairs at 0x1057DCC.. (and 0x1010BB0/0x1012178); Wws text size at +0x14.
- tools/spustatic.py: linear sweep + branch targets + return points + in-image code-address words -> 21,734 blocks.
  It reproduces 4,819 of the 4,861 blocks recorded live (99%) with no run. gen_spu now has 21,260 blocks (build +~5 s).
- Race (race.py --cap 70 --rec): 0 interpreted misses. Audio silent blocks 3.4% vs 53% with the recorded-only set in the same
  race; fps 54.9 vs 53.0 (one other static run gave 42.5: race fps varies a lot run to run). check.py: all 7 frames same.
- Backup of the recorded-only store: recomp/data/spublocks.bin.prestatic.

## (w) 2026-12-16 — audio output to the right device; movies scoped
- User reported no sound on their headset. The game's audio itself is fine (race wav: menu music from ~11 s). Output used
  waveOut on WAVE_MAPPER, opened once, no logging. The machine's default device is "FxSound Speakers" (a virtual FxSound
  device that forwards elsewhere); the headset jack is "Haut-parleurs (Realtek(R) Audio)".
- audio.cpp now uses WASAPI shared mode (vtable COM calls, no SDK; AUTOCONVERTPCM 48k s16 stereo, 100 ms buffer), checks
  the default device once a second and reopens on change or error, logs all playback devices. `--audio=<substring>` picks a
  device (play.bat: `set AUDIO=Realtek`). `--waveout` = old path. Backup: runtime/audio.cpp.prewasapi.
- Movies: driven by the adhoc menu scripts (MMovieFace/MMoviePS3, CONFIG_MOVIE_ROOT "/movie/%s/" inside GT.VOL, GT-TV
  "/gttv_bd" in TV.DAT). Boot + race never call cellPamf/Dmux/Vdec/Adec (all unhandled -> return 0). Porting needs FFmpeg
  shared DLLs (only static ffmpeg.exe is installed) and the reference port's codec code (patch lines 54-3440, 6259+).
- Movie hunt (ui.py): idling at the title plays a real-time attract replay (no codec calls). Options has no movie entry.
  GT-TV (main menu, 2nd icon) asks for a PSN sign-in and stops at "You did not sign in" — it needs sceNp/NetCtl stubs that
  report signed-in plus the GT-TV catalogue from the old servers. So movie decoders alone play nothing in this build; parked.
  FFmpeg 9.1 shared DLLs + headers are in tools/dl/ffmpeg/x/ (gyan.dev, downloaded with user OK). Reference codec sources
  (upstream ps3recomp @4e8f3ca + GT5 patch) were rebuilt in the session scratchpad only.
- Visible render bugs seen on the way (all reproducible with ui.py): race frames heavily overexposed (sky and rails blown
  white, screenshots/race.png); large pitch-black areas on road/walls in the Daytona attract replay; magenta/pink
  reflections on the C4 in the Kyoto menu; dark Ahrweiler title scene with the car apparently floating.
- tools/ui.py now starts the game with --mute --wav (+GT5P_ARGS).

## x. Race overexposure fixed: texture sRGB gamma + SHADER_PACKER sRGB output (2026-12-16)
- Cause: texture gamma bits (0x1A08+0x20*u = g_tex[u][2], bits 20-23: R,G,B,A) were ignored, and so was
  NV4097_SET_SHADER_PACKER (0x1FEC, nonzero = encode fragment output to sRGB; the game toggles it 1/0 per frame).
  Per RPCS3: gamma applies after the remap, only to formats 0x81-0x88, 0x8B, 0x8D-0x8F, 0x97, 0x9D, 0x9E (format & ~0x60),
  never to depth/X16/float formats. Texture gamma alone made frames very dark; with the output encode they are correct.
- GPU (gpu.cpp): rmap() decodes s2l per channel from rm>>16; cbuffer field `srgb` (C struct S.pad) = g_reg[0x1FEC/4]!=0,
  PS applies l2s. Soft (rsx_soft.inc): g_s2l table + tex_gamma(), l2s at the rasterizer output (no libm: f_exp2/f_log2).
- check.py: 5 of 7 frames changed, all better (Daytona walls no longer black, Fuji/High Speed Ring sky blue). Re-blessed.
- Soft renderer race replay: colours right, but black triangles in the sky (soft-only; GPU fine). Not investigated.
- Also this session: NV3089 scaled-image blit (0xC100-0xC43F, [SIFM]), --upto=K / --dstat=1 / --dumploc, tools/upto.py,
  GT5P_HLSL (dump HLSL), GT5P_KDUMP=<fp hex> (log FP constants), gpu_sync() readback.
- BUT live race after the fix (race.py --cap 12, cockpit view at High Speed Ring, flip 3872): still blown out to white,
  same in GPU replay of that capture (screenshots/race_live_replay.png). The bumper-cam race.cap from before is correct.
  So a second cause remains, likely auto-exposure: the exposure value comes from the previous frames' luminance
  (downsample -> readback by CPU/SPU), which a one-frame replay inherits from captured state. Next: find where the
  exposure constant feeding the composite (HDR*k + bloom) comes from, and whether our luminance readback is wrong.

## y. Auto-exposure trace (2026-12-16)
- Chain per race frame: draw "702" fp 0F8FFD41 = HDR scene (local 0x01980000) * COL0 (immediate-mode attr 3) -> 128x64 at
  local 0x04300000; fp 057319C1 / 057317C1 reduce it to 16x8 at 0x043A0000 (row 80 of that surface); NV3089 SIFM copies
  that 16x8 block to main memory (IO 0x00E02240) for the CPU; composite fp 0F8FF181 = lerp of 2 horizontal samples * K[11]
  (=5,5,5). No exposure term in post: exposure is applied in the scene itself.
- Logs added: [LUMV] (attrs of the 0F8FFD41 draws, every 60 flips), [SIFMPX] (16x8 block avg of byte 2 *100, every 60
  flips), REPLAY "stopped after" line now prints stencil regs 0x328-0x348, zeta and z test.
- Good frames (Daytona, Fuji, 2nd live race): luminance weight COL0 ~ (0.80, 0.83, 0.94), block avg ~52/255 and stable
  (live: ramps 3 -> 52 over ~2 s after race start, then flat). Looks right on screen.
- Bad frame (Citroen C4 cockpit, High Speed Ring, flip 3872, capture since overwritten): COL0 = grey 0.101 and block
  values <= 26/255 -> the game keeps exposure high -> white. Stencil not involved (single luminance draw).
  Cause of the 0.101 weight NOT found. Next: reproduce (race.py picks the car the game offers; that run got the C4),
  keep the capture under another name, and trace who writes COL0 for the luminance draw (game code / SPU).

## z. 2026-12-16 — XInput gamepad
- runtime/pad.cpp reads the first connected XInput controller (xinput1_4.dll, loaded at run time; rescans once a second
  when none is connected) on top of the keyboard. A cross, B circle, X square, Y triangle, LB/RB L1/R1, sticks (dead zone
  2500), LS/RS L3/R3, Start/Back. Triggers: RT -> Cross pressure (gas), LT -> Square pressure (brake), GT5P's default
  scheme; `--padmap=ps3` sends them to R2/L2. cellPadSetActDirect -> XInputSetState (rumble).
- Verified only that the build boots to a race (race.py --cap 12). Not tested with a physical controller.

## (aa) 2026-12-16 — finish-list session (TODO.md)
- Pad: no physical controller on this PC, so pad.cpp reads a virtual XInput state from xinput.txt in the cwd
  ("buttons lt rt lx ly rx ry"); ui.py steps `X=0,0,255,-32768,0,0,0:3` / `X=off:1`. Verified in a race: RT gas, LT brake,
  analog steering, Start pause / B resume, Back = change view. Rumble never fired: cellPadGetCapabilityInfo reported 1;
  the game gates cellPadSetActDirect on bit 0x10 (FUN_00933248). Now 0x13 -> [RUMBLE] log lines, motors driven.
  race.py/ui.py delete a leftover xinput.txt (held RT = held Cross, race.py could not press anything).
- Cockpit overexposure (blocked): the luminance draw (fp 0F8FFD41) VS is o1 = v3, v3 not supplied inline, so the weight is the
  attr-3 register, last set to 26/255 (0x3DD0D0D2) for draw 460 (a fill into the 128x64 luminance target) and inherited.
  Exterior views inherit ~0.8-1.0 from HUD colours. Tried: COL0=1 when output mask lacks diffuse (draw does output it: no
  effect; GT5P_NODIFF), latching the last array vertex into the attribute registers after array draws (`--latch=1`, breaks
  Ahrweiler/Kyoto menus), tracing the emitter FUN_009a1bb8 (only writes attr 3 with per-vertex colours). Not found what the
  real hardware does differently. Tools added: replay `--dlog=1` (per draw: target, fp, blend, stencil, attr3), `--dlogm=K`
  (every method of draw K), GT5P_TDBG=<fp> (texture/VS binding of that FP), VS dumps tagged `// vp <key>`.
- gpu.cpp: PS cbuffer S was 336 bytes; growing the struct overran the mapped buffer. Now 352.
- 2P Battle split screen: both halves render (fixed by the scissor-limited clears of section t). race.py `--menu` stops on the
  main menu; 2P from there: `ui.py R:2 C:4 C:4 C:4 C:4 C:3 R:1.5 C:3 C:3 C:4 C:4 C:4` (track, P1 car+options, P2 car+options, Start, OK).
- Magenta = gpu.cpp's fallback for texture formats it did not decode (only B8/R5G6B5/ARGB8/DXT were). Seen: 0x9E D8R8G8B8 (64x64
  noise texture of the road-marker quads, fp 05731501, tinted by a game-set colour) and 0xB0 linear DEPTH24_D8 (menu blur
  passes: red smears in Kyoto/My Page captures). mem_texture now decodes every RSX format to RGBA8 (16-bit, D8/D1 variants,
  G8B8/HILO, X16/Y16X16, half/float, depth as raw bytes). [TEXFMT] logs any format still unsupported. GT5P_TEXDUMP=<ea> dumps a
  texture's raw bytes + the state of the draw using it.

## (ab) 2026-12-16 — alpha-to-coverage, items 5-7
- Dealership (Acura lot, NSX showroom) renders normally now; the dark cars were fixed by the (aa) texture formats.
- Ahrweiler cyan patch = backdrop billboard (draw 69, fp 071FADC1, alpha = tex1.y) drawn opaque. The draw sets AA control
  0x1D7C = 0xFFFF0011: bit 4 = alpha-to-coverage on the 4x target (sfmt 0x3148). gpu.cpp now emulates it (afunc 8: ordered
  2x2 alpha threshold) when blend is off and the target is multisampled; also brings back catch fences and grandstand rails
  (frame7882 Daytona, HSR). GT5P_NOA2C=1 turns it off. Lamp-sign outline gone with it.
- Pitfall hit: an edit that cut the rest of the `S.afunc = ...` line dropped S.aref/S.out32/S.pad (sRGB output) -> every 3D
  scene dark and high-contrast, live and replay. Debug helpers added: GT5P_TEXWHITE=<unit>, GT5P_OLDFMT, TDBG prints ctl0.
- HSR asphalt: remaining light/dark tiles also appear in --soft; draws 534/535 (fp 0BB61FC1) differ only in attr 14.x (0/1)
  and the per-tile u3 map (same mean). Treated as game data.

## (ac) 2026-12-16 — menu modes, offline network (items 8, 11)
- Reached with ui.py: Arcade (single race, Time Trial, Drift Trial), Event C-1 (race, restart, exit, replay, Save Replay), Replay
  theater, Garage, Options, Dealerships, Save. Restart reloads the save (attract screen first; R leaves it). race.py waits 55 s for
  the tip dialog and otherwise walks the menu (saved game). Event classes B/A/S are locked by the game until Class C trophies.
- GT-TV hung in an invisible wait: it calls cellNetCtlNetStartDialogLoadAsync and waits for sysutil event 0x0802. gcm.cpp now has
  real cellSysutilRegister/Unregister/CheckCallback (events queued, delivered on the CheckCallback thread), NetStart Load posts
  LOADED+FINISHED, Unload writes result DIALOG_CANCELED (0x80130190) and posts UNLOADED. NetCtlGetState -> Disconnected,
  GetInfo -> NOT_CONNECTED, sceNpManagerGetStatus -> OFFLINE (-1) (all were stubs leaving stack garbage).
- Item 10 part: cellAudioOutGetConfiguration/GetDeviceInfo/GetState return one LPCM 2ch 48 kHz device.
- ui.py presses are sometimes dropped or land late while the menu animates: wait >= 2.5 s between menu moves.

## (ad) 2026-12-17: shader stalls, display readback, movies, window/ini
- Shader cache key skipped the per-run `// fp <offset>` line (821 recompiles per race before). Uncached shaders now compile on
  2 worker threads (gpu_async, off in --replay/--capture so check.py stays exact); the draw is skipped until ready. No 0-fps stalls.
- Race fps 36-45 -> 58-60: gpu_flip read the display surface back synchronously (Map waited for the whole GPU frame).
  Now surf_readback_async: CopyResource to staging at flip, written to guest memory at a later flip with MAP_FLAG_DO_NOT_WAIT.
  One sync readback per frame remains (~2.6 ms, a render target the game samples as a texture).
- Movies: no offline path plays video (GT-TV is online-only); Pamf/Dmux/Vdec/Adec open calls return their error codes.
- gt5p.ini next to the exe: key=1 -> --key, 0 -> --nokey, else --key=value (runtime.cpp rt_cmdline). Alt+Enter/F11 borderless,
  F9 vsync, resizable letterboxed window, --scale, --fullscreen, --novsync, --nofps. --play without --time runs until closed.
- Item 10: after the shader fixes wavstat over boot+menu+race = 0.7% silent 5 ms blocks (was ~1-3% with stalls).
- 4-core FIFO desync root cause: the game releases a parked RSX (jump-to-self) with an SPU put that overwrites the jump with new
  commands. spu.cpp only wrote the jump word last when it was the transfer's first word; logs show it mid-transfer
  (+0x3888 of a 0x4000-byte put). A plain memcpy let the RSX thread read the new header before its arguments when the copy was
  preempted (likely with 4 cores). dma_one now scans IO-mapped puts for self-jumps (gcm_fifo_offset, EA->IO table) and stores them last.
- race.py: `--track N` (Track Select, moves to HSR by its name label, then N x Right), `--soak S` (hold gas, 30 s checks for exit or a
  frozen picture, soak_NN.png every 150 s), RACE_DIR=racetest2 for a second game. A 2-lap Arcade race ends after ~3 min; the soak
  then continues through results and the replay.
- Second half of the desync (seen once in a 4-core soak after the fix above: header 009D207F read from unwritten words): a
  command buffer over 16 KB arrives as several puts/list elements, so releasing the jump at the end of the first one lets the RSX
  run into the next one before it lands. Releases are now queued per SPU (t.rel_*) and stored at list end, on a tag-status read
  (ch 24) or before any non-PUT MFC command. Not yet confirmed by a full 4-core race (later 4-core runs hit the load stall below).
- Async display readback: under load (4 cores, two games) MAP_FLAG_DO_NOT_WAIT never succeeded -> picture never updated.
  Flush after the staging copy; after 2 misses the Map waits. Shader workers run at normal priority (below-normal could starve).
- Open (blocked): with --cores=4 the Daytona race load sometimes never finishes (2 of 4 runs; black 1920x1080 frames, ~550
  draws/frame, SPUs mostly halted, one job chain thread polling in SPU job b96, no shader compiles pending, 277% of 400% CPU).
  A good 4-core run loads in ~130 s and races at 47-58 fps. The [FS] 0x900-byte reads at 10/s are the music stream, not the load.
- --play: the GPU DLL prints nothing (quiet(): [GPROF], logf_); runtime prints only [FPS]/[CRASH]; no dumps.

## (ae) 2026-12-17 — ideas taken from gt5-recomp
- gt5-recomp changelog (v0.1.4x): GT5's exposure sample (16x8 copy) was read from the first surface in the list that covers that
  memory, an older taller surface from an earlier screen, so exposure followed a frozen patch. gpu.cpp sub-rect texture path
  (the `(f & 0x20)` copy from a covering surface) had the same first-match loop; it now takes the covering surface with the
  highest `stamp` (drawn last). check.py: all frames same; race.py --cap 12 (bumper view) exposure fine. NOT yet confirmed on the
  cockpit-view overexposure (TODO 2): needs a cockpit race (C4 at High Speed Ring) to compare. Backup: gpu/gpu.cpp.prestale.
- Not yet ported: few-core spin->nap (gt5-recomp: <=8 logical CPUs, yielding threads nap 50 us on a waitable timer; command
  walker woken by SPU put) for the --cores=4 load hang (TODO 9).
- Few-core nap ported (kernel.cpp rt_yield: <=8 logical CPUs -> 50 us timer nap instead of Sleep(0); used in SPU channel waits, RSX get waits,
  ppu_spin_wait, sys yield). check.py unchanged; --cores=4 HSR race fine. --cores=4 Daytona (race.py --track 1): 3 of 3 runs still never
  reach the HUD (game.log: 1920x1080 clip, music-stream FS reads only, flips continue) -> the Daytona 4-core load hang is NOT fixed by this.
- pad.cpp remote.txt: key 'E' = Select (change view). drive.py racetest x "E:6" 4 -> screenshots. Repro of overexposure with the (ae) surface fix
  in place: first Select press after the race start (screenshots/cockpit1.png, a trackside/TV-style camera with the dials) is blown out
  (white grandstands, bloom), the next view (bumper, cockpit2.png) is exposed fine. So TODO 2 is not the surface-order bug; it is view
  specific. Next: capture that frame (racetest/capture.txt) and run replay --dlog=1 on the luminance draw fp 0F8FFD41.
- Overexposure follow-up: cockpit1.png was 3.4 s after the race start, i.e. inside the auto-exposure ramp (NOTES y: 3 -> 52 over ~2 s); the same
  view at ~5 s (bad1.png, capture racetest/bad_view.cap flip 8642) is exposed normally and its luminance draw weight a3 = (0.80,0.83,0.94).
  So no persistent overexposure reproduced in this car/track; TODO 2 (C4 cockpit at HSR, weight 0.101) still needs that exact car.
- NV0039 memory-to-memory copy (subchannel 1, methods 0x2184..0x2328, trigger 0x2328 buffer notify) added to gcm.cpp from gt5-recomp
  (their fix for wrong track textures after GT5's texture-heap defrag). [M2MF] log lines show use; none fired in an HSR Arcade race
  (boot + menus + race), so GT5P may only use it on some tracks/loads. Backup gcm.cpp.prem2mf.
- MISTAKE: `rm -f racetest/frame*.cap` deleted the check.py captures racetest/frame2572, frame7882, frame2232, frame_hsr20. check.py now uses
  racetest/race, cockpit, bad_view (baselines re-saved from the 2026-12-17 build). Never glob-delete caps again.
- Not applicable / not taken from gt5-recomp: launcher, DLSS/FSR/SMAA/frame generation, texture packs, mods, Linux/Vulkan, GT5-only camera/HUD
  features. Possible later: per-worker SPURS wake signals (-6% CPU, +4% fps on 4 cores).

## (ae) 2026-12-17 — vertical supersampling of the race scene
- The race scene target is 2x MSAA horizontal only (surface fmt 0x3148, clip 1280x1080 -> 2560x1080), so near-horizontal edges
  (fence wires, rails, bridge) were stair-stepped. gpu.cpp now renders that target at 2560x2160 (Surf.vs = 2, g_ssy; vs_of() when AA bits == 3).
  Guest-visible behaviour is unchanged: surf_bytes/readback/initial upload use h/vs (every vs-th row), texture sampling of the surface
  uses surf_hg() (game texel height), and the game's own downsample pass bilinear-averages each row pair for free.
  GT5P_NOSSY=1 turns it off (A/B). Measured: no fps change in race.py runs (40 fps both, capture/logging overhead). check.py baseline re-blessed.
- release/gt5p_gpu.dll still the old build: copy recomp/build/gt5p_gpu.dll there in item 15.

## (af) 2026-12-18 — depth-only passes, partial sync readback, faster vertex fetch
- **Black Race Mode / "slow Arcade load" fixed.** Depth-only passes (shadow map: surface target 0x220 = 0, colour offset 0,
  pitch 0x40; also 0x05732680.. linear pitch-64 cascades) were given real colour surfaces. Offset 0 is display buffer 0, so the
  pass replaced its surface and in async (play) mode buffer 0 stayed black: race.py saw black last.bin (flips%20 -> buffer 0) and
  waited ~150 s. gpu.cpp `target_surface()`: target 0 or linear pitch <= 64 -> scratch RGBA8 target (`null_surface`, never read back).
  Swizzled targets keep their pitch-64 surface (a pitch-only rule dropped the glare in bad_view). Boot -> driving now ~55 s.
- **gpu_sync partial readback**: the game reads a 16x8 auto-exposure block out of the 2048x2156 scene target at 0x04300000 every frame;
  each read used to copy the whole surface back. `surf_readback_rows` copies only the touched rows (linear, no async copy pending,
  < 1/4 of the height). Pixel-identical on race.cap. Readback 262 ms -> ~170 ms per 2 s.
- **Vertex fetch**: rsx_soft.inc decodes attributes once per draw (`attr_setup`/`fetch_fast`, attribute-outer loop); pool from 4096 verts.
- Race FPS (logging + capture on): 37.5 -> ~56. Remaining CPU hog: job-chain SPU thread (audio mixer chain, ~90% of a core).
- gcm.cpp: M2MF copies sync the GPU source range first; `--capasync=1` keeps async readback on while capturing.
- Tools: race.py `--film` (screenshots/film_SSS.png every 3 s), `RACE_PRESS_BLACK`; tools/rp.py <cap> <png> replays one capture; prof.py `-a`.
- All diagnostics of (ae)/(af) removed (JOBPROF, LONGWAIT, SPINW, RDY, FS timing, FLIPDBG, SURFCMP, LASTDBG). Baselines re-blessed.

## (ag) My Page black sky panels: alpha-to-coverage without MSAA (2026-12-18)
- Symptom: in the My Page / attract Kyoto (Shorenin) scenes, big straight-edged black quads covered the sky, with trees drawn over them.
- Cause: tree-card draws (fp ...0901, ...07c1, ...0601 variants) set AA control 0x1D7C = ffff0010 — alpha-to-coverage bit on, AA enable
  bit 0 off, single-sample target (0x208 = 0x148), no blend, no alpha test. Their shader outputs rgb premultiplied by texture alpha,
  so transparent texels became opaque black. gpu.cpp only emulated A2C when bit 0 and an AA surface format were both set.
- Fix (gpu.cpp, next to the existing A2C dither): A2C bit without multisampling -> alpha test >= 0.5 (one sample's coverage).
  GT5P_NOA2C=1 disables both paths for A/B. check.py: all 7 frames same; attract loop filmed clean.
- How it was found (menu captures do not replay faithfully, so all live): forcing the sky texture magenta left the panels black
  (something drew over the sky), then skipping draws by FP in two parallel runs (racetest + racetest2) isolated the group.
  The per-FP debug switches (skip / magenta / no-z) and the per-draw log were temporary and removed; gpu.cpp.skydebug keeps them.
- Also this session: rsx_soft.inc per-draw buffers are growable (draw_reserve, VirtualAlloc; was a fixed 64K-index cap),
  g_bat 2M, gcm.cpp g_el 256K, build/kernel32.def gained VirtualFree; gpu.cpp logs "[GPU] draw too big" instead of dropping silently.

## (ah) Audio SPU job chain: register-local SPU blocks, block-check cache (2026-12-18)
- The "audio mixer" thread (job chain 0, ea 0x400B9B80) is paced by audio: 18 jobs per 5.33 ms block (3375 jobs/s), ~800 M SPU
  instructions/s of real DSP (blocks b324/b96/b294: fm/fa/fma/shufb loops). It used ~97% of a core in a race (prof.py).
- Generated blocks (tools/spugen.py) now copy the registers they touch into a local `SPUReg rf[128]` and write back the
  ones they may write on exit (`out:` label; before g_ops calls for channel/stop ops). spu_ops.inc ops take `SPU_RFA`
  (`, SPUReg* rf` under SPU_LOCAL_REGS, nothing for the interpreter). For the compiler to keep rf in host registers:
  float ops use SSE intrinsics (fma/fms/fnms -> _mm_fmadd/fmsub/fnmadd: the scalar versions were already contracted to FMA,
  so results are unchanged), ls_load/ls_store one 16-byte pshufb, and gen_ctrl (cbd/chd/cwd/cdd...) builds its mask with
  vector compares instead of a runtime-indexed byte store (that one store had kept the whole array on the stack).
- spu_run: per-thread cache `t.bcache[pc>>2] = {def, epoch}`. A block checked once is not re-compared against LS until the
  epoch changes: spu_init_thread, or a write into [code_lo, code_hi) by stq*, DMA get or getllar (spu_ls_written).
- Check: differential test of all 187 inlined ops, old vs new, interpreter and local-register forms, 37,400 random cases,
  0 mismatches (scratch optest: includes spu_ops.inc.preregs and the new spu_ops.inc in namespaces; g++ needs
  -ffp-contract=fast to match clang's FMA contraction). check.py: all 7 frames same.
- Result (race, prof 105 s): audio chain thread 97% -> 63% of a core, of which a third is now waiting (busy ~42%).
  DSP blocks 40% -> 20% of the thread, spu_run 15% -> 7%. Job rate and instruction rate unchanged. Silent 5 ms audio blocks
  1.3-1.6% -> 0.2%. SPURS workload threads (b80) also use the new blocks.
- Backups: spu_ops.inc.preregs, tools/spugen.py.preregs, spu.cpp.prebc, spu.h.prebc. Temporary [JOBRATE] log removed.
- Left (not looked into): dma_one ~4% of the thread; memset of the 256 KB LS per job ~1%.

## (ab) Frame generation, direct present, FXAA/upscale, shadow compare (2026-12-18)
- present.inc: swapchain present, motion-search frame interpolation, FXAA + bicubic upscale + CAS. DLSS not integrated (needs Streamline SDK, motion vectors, jitter).
- Shadow map (tex unit 13) was never depth-compared before; implemented in gpu.cpp behind --shadowcmp. Result: road lit, but black patches on far geometry, so it stays off.
  Open: compare with real PS3 footage to fix projection/bias; cockpit exposure still unresolved (see --expfix=1, experimental).

## (ac) PS3 reference footage (2026-12-19)
- work/reference/: gt5p_hsr_fwd.mp4, gt5p_hsr_rev.mp4 (YouTube, channel dlimes13, 1080p60, Arcade Single Race High Speed Ring, Ferrari F2007 bumper/chase cams). Frames: ffmpeg -ss T -i clip -frames:v 1 out.png.
- PS3 look: asphalt is very dark grey/near black with only a few soft cast-shadow bands and a soft contact shadow under cars; strong bloom at tunnel exits; sky/clouds bright.
  => shadowcmp=1 (bright striped road) is further from the PS3 than the default (dark road); the default road darkness is roughly right. Compare like-for-like needs our capture of the same car/camera (F2007, chase cam).
- Same-spot comparison (lap 0'21, 8th, banked corner; PS3 reference/ps3_t21.png vs port screenshots/fx_race.png): layout identical, HUD identical.
  Road mean RGB PS3 (80,80,77) vs port live (33,42,55) navy-tinted; sky PS3 (120,160,212) vs port (157,212,249) = ~30% brighter => exposure too high (same family as the cockpit white-out).
  Replay of race.cap gives a neutral grey road (90,89,87); live run with --shadowcmp gives neutral dark grey road (38,38,40) with cast-shadow stripes, live without it gives navy.
  So shadowcmp may look better LIVE than in replays (the black patches were seen in replays only). Not yet confirmed with a matched frame.

## (ad2) Exposure check with --expfix=1 (2026-12-19)
- Live race at High Speed Ring with --expfix=1: replay --dlog=1 confirms the luminance draw (fp 0F8FFD41, target 04300000) gets a3 = 0.80/0.83/0.94, yet the frame is still washed out (27.8% of pixels saturated, sky mean ~198/209/211 vs ~120/160/212 in PS3 footage).
- So the attr-3 weight is not the (only) cause. Next suspects: the reduction chain after draw 688 (fps 057319C1, 057317C1, 05731241 into 04300000 / 05732680 / 057B2680 / 057D2680) and the final tone-map/bloom pass constants. Note that --expfix lives in the runtime, so replays cannot test it.

## (ae) Exposure, shadows, reflections: causes found via Tourline Prologue (2026-12-22)
- Source: github.com/mathewdouglas/Tourline-Prologue (MIT, US disc BCUS98158), docs/progress.md + progress-archive.md. Causes carried over, code written for this port.
- Exposure / C4 cockpit white-out (TODO 2): VERTEX_DATA3F_M 0x1500 uses 16-byte attribute slots (we used 12). The exposure pass sets attr 3 = white
  at 0x1530; that landed in attr 4 and the pass inherited the previous fill colour as its weight. [LUMV] a3 is now 1,1,1,1. --expfix removed. This corrects (ad2).
- Shadow compare black patches: not a projection/bias error. Fragment source operands have a precision/saturate modifier (I.w[2] bits 19-27, 4 = saturate)
  that was ignored. With it, --shadowcmp is correct and is now the default (contradicts (ab)/(ac), which kept it off).
- Also added: `_bx2` expand (opdest bit 21), cube maps (car probe at local 0x03B80000, 256x256, 9 mips, face stride 0x7FC00), volume textures (wheels; BC volumes are
  VTC, 4 slices per block), polygon offset (0xA68/0xA78/0xA7C, decals -5/-200), sampler R wrap.
- SPU: denormals flushed (MXCSR FTZ/DAZ inside spu_run) as on the hardware.
- Regression met on the way: Race Mode went black. cube_texture() read the game's 1x1 dummy cube at local 0 = display buffer 0 back from the GPU, surf_readback marked the
  display surface clean and the async display copy stopped. Live targets are now skipped. It looked random because it depends on which buffer is being drawn.
- Same builds also got stuck on Track Select ("Eiger Nordwand / City" text, Cross ignored) in several runs. Not seen in any run after the cube fix, including 3 with Cross
  hammered while the screen opens (tools/earlypress.sh). The link between the two was not traced, so treat it as probably, not certainly, the same bug.
- TODO 9: --cores=4 Daytona, which never loaded in 3 of 3 earlier runs, loaded in 2 of 2 and raced a 4 min soak (median 50 fps with a second game running). Fuji 4 min soak fine too.
  Why it loads now was not isolated (SPU denormal flush is the likely candidate). The 15 min soak on every track is still to do.
- Dark picture on the back of High Speed Ring (0'32-0'38) is the auto-exposure driving into the sun: every view dims gradually there. Not matched against PS3 footage.
- Saved captures "cockpit" and "bad_view" still look white in check.py: they hold exposure state saved by the old build. Judge exposure live (tools/views.py).
- gt5p.ini image options (fxaa, upscale, framegen, dxpresent, ssao, shadowcmp) never reached the renderer: the DLL read GetCommandLineA(), the ini is merged in rt_cmdline().
  gcm.cpp now passes rt_cmdline() to gpu_options() before gpu_init; new DLL options must use opts(). Checked: ini and command line give identical replays.
- release/ holds this build; the previous one is in recomp/build_old/ (also the "old=" variant of tools/ab.py).

## (af) Debug channel, 4K picture, texture work, "Track Select hang" (2026-12-22)
- Track Select "hang" explained: not a hang. Cross pressed while the page opens leaves no track highlighted (placeholder text "Eiger Nordwand / City"); Cross does nothing until a direction is
  pressed. Checked live on a stuck run: left, right, down and circle all work. race.py recognises it (`notrack`) and nudges. A thread-start race was suspected and refuted (delaying thread starts changed nothing).
  This replaces the "stuck on Track Select" guess in (ae).
- Race-start freezes ("compile 2189 ms, 117"): not compiling, but opening ~7000 small cache files on a slow drive (~18 ms each). Now one shadercache.pak; blobs are stripped of reflection data. A race start has no compile stall left
  (one 2.6 s spike of 2 shaders was seen in the first run, while the old pack was being migrated).
- Texture lookup: every bound texture was hashed whole every frame. Unchanged for 60 checks -> one rotating quarter per frame. 150-350 ms -> 61-74 ms per 2 s of race. Two threads at ~75% of a core in the profile sit in system/driver
  modules, not in our code (tools/prof.py prints them as "halt" because that is the last symbol of the exe).
- Alone on this PC (6 cores, RTX 5060 Ti), High Speed Ring, 23 s: before min 35 / p10 46 / median 58; with res=2 texup rtgi fxaa min 53 / p10 54 / median 60. Measured before the texture-hash change. The game's own clock caps at 59.94.
- rtgi: screen-space only (depth + colour of the finished frame). It is not path tracing: that needs all geometry and materials, also off-screen, and DXR; the game sends mostly what is visible.
- vsync/F9 had no effect on the direct-present path (always tearing). Fixed. Options parsed lazily showed as "off" in the menu before a race. Fixed.
- Debug pipe + menu + tools/gt5.py + tools/gt5_mcp.py. Guest clock (ppu_mftb) is virtual while debug is on, so pause and slow motion also stop the game's timers.
- Soaks (15 min each, two games at a time): see soaks/ and TODO 9. "[SPU->FIFO] parked jump" is the FIFO fix of (ad) reporting that it caught a case, not an error; race.py no longer counts it.

## (ag) Pixelated picture, double-counted fps, late interrupts, stronger ray tracing (2026-12-23)
State: in recomp/build and release/ since 2026-12-23 17:01 (previous release: recomp/build_old/release_1222).
- **Pixelated picture**: the game's scene-to-screen shader rounds x to one of 1280 columns (`floor`), so more scene pixels never reached the 4K picture. With res=2 that floor is dropped and the
  copy filters (RESOLVE_SRC, has_floor, S.pad3[2] bit 16; GT5P_NOFIX=r = off). New option ssy=2|4 (scene height). Verified on 6 replays.
- **All fps figures before this section are about twice the real rate.** cellGcmSetPrepareFlip only queues a buffer, the flip is the cellGcmSetFlipImmediate that follows; the runtime flipped on both
  (every second flip had 0 draws). Also ran all post-processing twice, the second time from a game thread. Fixed in gcm.cpp (g_prepared, flip_report). g_flips now counts pictures: last.bin is written
  every 10 flips (was 20), autopress steps are 15 flips (was 30).
- **Interrupts**: flip and user (cellGcmSetUserCommand) handlers were only called at the next vblank, so a 22 ms picture cost 33 ms. They are now delivered at once by the vblank thread (irq_kick /
  irq_deliver); --irqvbl=1 = old way. Gain not measured yet.
- Renderer thread (gpu/mt.inc, --gputhread=0 = off), vertices packed to the attributes in use (vstride_of / input_layout / fetch_col), constants uploaded only when changed, exposure rows read back one
  frame late (GT5P_NOFIX=x = wait). check.py: all 7 captures same as before.
- rtgi.inc: 8 rays at two radii, contact shade, bounce colour, screen-space reflections on paint/glass (weak on road, none on walls facing down). Checked on still frames only. About 2 ms (replay, noisy).
- vram.inc: gives up quality steps when the game is above the video memory share Windows grants it. Did NOT help when CUDA jobs filled the card: Windows still reported a 7.1 GB share.
- **London freeze: cause not proven.** With a forced 1 ms gap in 18 boundary writes the unprotected build (--fifoold=2) stayed clean, so the 1 MB boundary theory is doubtful. The protection stays (harmless).
- **Speed figures of 2026-12-23 after 00:02 are invalid**: Python/CUDA jobs and Blender of other projects used the card (later CPU 100 %, 0.5 GB RAM free; every build ran at 1-2 fps).
  tools/gpufree.py waits for a free card, tools/startfps.py says NOT VALID when something else was running, tools/speedab.sh = the comparison to run (new / old interrupts / minimum graphics).
- New tools: gt5.py `trace <file> <ms>` + tools/timeline.py (who works and who waits per frame), tools/liveviews.sh (live pictures of every camera view), RACE_EXE for check.py.
- play.bat started recomp/build without any settings; it now starts release\gt5p.exe with release\gt5p.ini (saves stay in play\data).

## (ai) Car lamps, long fragment programs, broken menu captures (2026-12-23 afternoon)
- **Blue / rainbow car lamps (NSX, Audi TT, Alfa 147, ...): fixed.** Cause: load_fp stopped after 512 slots. The lamp programs with refraction are longer, so the translated shader ended half way and H0 still held the
  normal map. Now FP_MAX = 2048 instructions (K[2048] only in programs over 512 instructions, so the text and the cache of all others stay the same). An endless program is logged as `[FPOP] fragment program without an end`.
- Two real gaps found on the way, neither was the cause: LIF/LIT/DDX/DDY/REFL were missing, and branch instructions (word 2 bit 31: BRK CAL IFE LOOP REP RET) were run as MUL etc. build_ps now emits if / else / for.
  Jump targets count microcode slots, and a constant takes a slot. CAL and a conditional RET are not implemented (logged). **The soft renderer still ignores branches.**
- **Captures of menu scenes were broken** (showroom, My Page and Race Mode replayed as streaks): the game rewrites small vertex buffers in main memory several times per frame, and a capture saved memory once, at the end.
  soft_draw now stores the bytes each draw reads (stream entries 0xFEAD / 0xFEAE). Old captures still load, but the old menu ones (mypage, racemode, frame6000, shorenin, frame6022, frame0965) stay wrong: do not judge menus by them.
  racetest/dealer.cap (NSX, showroom) is a good one and is part of check.py. `--capsum=1` prints a state checksum per draw while recording and replaying: the first line that differs shows what was lost.
- Vertex formats now as in RPCS3 RSXVertexFetch.glsl: type 1 = (v + 0.5) / 32767.5, type 6 = (v << 5, v << 5, v << 6) / 32767 (was / 1023, / 511). No visible change in the 7 captures.
- Showroom / garage scene (local 0x01980000, 1920x1080, no AA on the PS3): with ssx=2 it is drawn at 4x4 (7680x4320 at res=2) and averaged by the game's own copy. Dots in panel gaps are hairline gaps of the model;
  they get softer, not gone. Old idea that ssx / ssy apply there was wrong: they only applied to the 2x-MSAA race scene.
- Tools: tools/cars/capcar.py (ANY=1 = first brand; one boot to a captured frame in about a minute), tools/cars/grab.py (same on a running game), tools/fpfind.exe (find + disassemble a program in a capture),
  tools/lamp_ab.py (before / after), tools/liveviews.sh. recomp/build/kernel32.def is inside the ignored build/ folder: a fresh checkout cannot link without it.

## (aj) Direct control of the menus: page names and jumps (2026-12-23)
- Every call the menu scripts (adhoc) make into the engine passes one indirect call: lr 0x007E7370 (methods: ret, self, argc, argv) or 0x007E6B68 (functions: ret, argc, argv).
  runtime/script.inc hooks it in ppu_call_indirect when `--debug` is on. Object text = virtual +0xC (toString into a std::string).
- Screens are persistent MRootWindow objects, named e.g. `__projects__::ArcadeProject::DealerSelectRoot`. The game changes screen with MRenderContext.startPage(page) 0x000CAD50
  (pushPage 0x000CB5E0 / closePage 0x000C1A18 for popups). TopRoot = main menu, CourseSelectRoot = Track Select, PitSceneRoot = race menu, DealerSelectRoot = brand grid,
  DealerTopRoot = brand page + car list, CarColorSelectRoot = 3D car view, SplitRoot = 2P battle. During a race the arcade pages are unloaded.
- `gt5.py page | pages | goto <name>` (tools/jump.py), MCP tools menu_page, goto_page, script_calls. Launch to dealership: ~17 s (was over a minute). startPage must run on the script thread
  (tid 0x17) inside one of its own calls: from the pad thread it crashes. An idle menu makes no script calls, so a request taps Select to wake it.
- goto CourseSelectRoot from the main menu crashes (call to 0 at lr 00845058, in the page's onInitialize): it needs a value that the Arcade button's script sets first. Not solved; race.py still presses Cross
  there but now checks the page name instead of the picture. DealerSelectRoot works. The other pages are untested.
- race.py lost its way when two games ran next to the user's own GPU jobs (1-8 fps): picture matching. With `--debug` in GT5P_ARGS it now waits for page names, and boots 20 s faster (no fixed wait for the tip dialog).
- tools/cars/walk.py: jump to the dealership, game clock at 300 %, page checks from the raw picture. 20-30 s per car instead of 1-2 min.
- Two 4K games plus other GPU programs do not fit in 8 GB of video memory: 1-6 fps. Use `--res=1` for tests that are not about the picture at 4K.

## (ak) Any car on any track by command; a freeze caught alive (2026-12-23 evening)
- tools/spawn.py, gt5.py car / race / scene / call / natives and MCP tools. Requests run at the start of 0012D3F0 (menu event loop, once per frame, patched in by build.sh): a car change takes ~0.35 s.
  Do not open a car while the last one still loads: the script thread then waits for ever in a thread join (sys 44).
- The game contains Polyphony's scene console (execCommand 0x0002BCF8, ~137 commands registered at 01066xxx).
- The game streams car parts in per frame. On a busy PC a fixed wait photographs half a car (missing panels, black rims): allcars.py now waits for 150 frames and 6 s. Not a renderer bug.
- Blitz ER34: mirrored lettering on the right side is the game's data (one side texture, clamp addressing, used on both sides). Whether the real car had it is not known.
- London soak 15 min passed. Its `[FIFO?] invalid header` was a word with count 0 (harmless); the check now ignores those.
- **Freeze in the showroom, cause open** (soaks/hang_showroom.log, PC at 100 % CPU): RSX parked at 0DCAC150, SPUs 0, 1, 4 of workload 0 wait for room in their 1 MB vertex rings (labels E2010480 + 16 n still at the
  ring start), so nobody releases the jump. Theory "rel_flush writes a re-parked jump over a filled gap" tested and wrong: 0 cases in 524288 releases. New: g_fhist (who wrote each command buffer line, printed with
  [STALL]) and tools/spulive.py (all SPUs of a hung game from outside).
- build.sh renames the exe and DLL before linking, so it no longer fails while a game runs; kernel32.def is now in recomp/.

## (al) All tinted glass was drawn clear (2026-12-23 night)
- Found by photographing every showroom car: Mustang, Jaguar XK and Copen tail lamps had no red. Glass draws use blend dst factor 0x8001 (GL_CONSTANT_COLOR) with the tint in register 0x31C (ARGB: 980300 red
  lamp, F54C00 orange, 779494 window). blend_of() returned ONE for 0x8001..0x8004 and OMSetBlendState got no factor. Fixed in gpu.cpp; `GT5P_NOFIX=b` = the old picture. Constant alpha (0x8003/4) uses alpha in rgb.
  The soft renderer (rsx_soft.inc blend_f) still ignores the constant colour.
- New `python tools/pixhist.py file.cap x,y ...` = pixel history: every draw that changes a point, with blend state and shader, in about 45 s for a 532-draw frame. Use it first for any wrong colour.
- The freeze logger's table mixed lines 512 KB apart (index & 4095); now 65536 lines and only lines that really match are printed.
- Speed of the first pictures at 4K was limited by other programs holding 5 GB of graphics memory; two 4K games at once fill 8 GB and run at 3 to 10 fps.

## (am) The rare freeze: solved (2026-12-23 night)
- Symptom: `[STALL] flip`, the RSX parked at the first of ten draw gaps nobody filled, always behind the same job queue slot (0x115 in the showroom). Three different sightings, one cause.
- How the game works: the PPU builds one job queue per frame (headers 40017B00 / 4001FB80, entries 8 bytes from +0x80, up to 0x120), then starts the workers once (ready count 5, from 0099B1A0). Small draws are
  batched: the PPU reserves a slot, SPU workload 2/3 (threads 0x110, 0x118) fills it later with GETLLAR/PUTLLC. An empty slot looks like the end of the queue: to the workers, and to the game's own wait (009798A8).
- Cause: our PUTLLC compared the 128-byte line, then copied all 128 bytes back. The PPU's plain stores do not take that lock, so one landing between compare and copy was undone. It hit the renderer state line 0119D100:
  0119D100 (number of batched draws waiting) and 0119D138 (which of the two frame buffers is in use). With either one lost, a reserved slot is never filled and the frame never finishes.
- Fix: line_commit() in spu.cpp writes only the doublewords the SPU changed, each with a compare-and-swap; if the first one has changed, the PUTLLC fails, as on the console.
- Proof: `--atomgap=60000` holds the gap open. With `--atomold=1` (old copy): stores LOST, frozen after 2 cars. Without it: the same stores kept, 10 cars, no freeze (`tools/ringtest.py 45 --atomgap=60000 [--atomold=1]`).
- Wrong turn: full geometry rings. In one sighting they were full, so they were enlarged; the next freeze had them a quarter full. The game's own 1 MB size is back, `--ringbig=1` gives 3.25 MB, `--ringkb=N` any size.
- Tools: `tools/queuewatch.py` (empty slots in the live queues; normal while a frame is being built), `tools/spulive.py` (worker registers and local stores of a stuck game).
- Showroom check of all 72 cars on the fixed build: every body complete, lamps and windows tinted. The Skyline Coupe Concept '07 has blue lenses front and rear (sharp detail, taken as the car's design); the polished
  wheels and badge of the Mustang '07 reflect almost black (not compared with a console).
- Cars seen for the first time looked like skeletons on the release: in play mode a part is skipped until its shader is compiled, and the release had its own, smaller shadercache.pak. `tools/shpack.py out.pak other.pak ...`
  now merges packs (4693 shaders). Not solved for a fresh install: the first look at a car still fills in over some seconds.
- The menu script once waited forever for a car load after 30 fast car swaps while a second game kept the PC busy (loader threads idle, picture still at 60 fps, script thread polling in 00436B90). Seen only with the
  photo tool, which swaps cars far faster than a player can; tools/cars/allcars.py now restarts the game when it happens. Cause not looked for.
- Pitfall: spawn.py reuses a running game, so after a build stop the old one first, or the test runs on the old exe.
- Speed, free PC, release build (tools/startfps.py): High Speed Ring start 30 fps for ~13 s, then 60. The same with --res=1 and with the full 4K settings, graphics card at 30-60 %, RSX thread idle 60 %: the limit is the
  game's own frame work on the PPU threads. Next step for speed: `gt5.py trace` during the first 10 s and see which PPU thread runs longer than 16.7 ms.
- Daytona on 4 cores, 15 min, fixed build: no bad lines, median 37 fps with a second game running, one 5 s wait while the race loaded that ended by itself.

## (an) Race start, frame generation, controllers, hardware ray tracing (2026-12-23 late night)
- Why the start ran at exactly 30 fps: the game asks for 2 vblanks per picture in show scenes (004D9DB0 writes app+0x1C), and 009605C0 makes the next four pictures as slow as the slowest one. rt_pace (gcm.cpp) sets the
  interval to 1 and skips the smoother; `--ps3pace=1` = as on the console. (Wrong: "the game clock follows real time". A race makes one step per vblank, see NOTES bd.)
- The RSX thread waited 6.4 ms per picture for the 512x128 car reflection map: it now gets the previous picture's copy (surf_readback_late, gpu.cpp; `GT5P_NOFIX=y` = wait).
- Idle SPU workers polled with Sleep(0). They now sleep, and one watcher thread wakes them when a line they polled changes (spu.cpp park_watch; `--spupark=2` = old). Start: 47 -> 53 fps. Not used with fewer than 8 logical CPUs.
- The game code was built with -O1 and the compiler had to assume that a store to guest memory changes the guest registers. PPU_FAST (ppu.h): `__restrict` context, volatile guest accesses, one check for tracing, -O2. Start: 53 -> 55 fps.
  The hint would change the linker names, so the functions carry asm names; host_setjmp flushes the context around it.
- Measured start, High Speed Ring, full 4K settings: about 55 fps, 53 with frame generation, was 30. Single runs, so +-2 fps.
- What limits it now: the main thread waits 9.4-9.8 ms per picture in 009798A8 for SPU jobs (trace kind 14, `tools/spinwait.py`), the D3D11 thread is 92 % busy. Open: which job set the 1.5-2.5 ms waits at 10-12 ms belong to. The trace shows no
  sleeps (kind 15) in that run; not explained yet.
- `tools/profline.py prof.txt exe` = hottest functions and lines per thread, from a build with `DBG="-g -gcodeview"`. tools/prof.py uses the map of recomp/build: with an exe from another folder its names are wrong.
- Frame generation uses the optical flow engine of the card (nvof.inc, nvofapi64.dll of the driver, interface 2.0, both directions, ~1 ms each); block matching stays for other cards. `--framegen=1..3` generated pictures, `--nvof=0` = block matching.
- `--dxr=1` (dxr.inc, D3D12 on the same card): contact shade, one bounce, reflections on cars and road; triangles come from stream output, so only what the camera sees. One live race crashed with C0000005, cause unknown: off by default.
  In the menus the passes ran on replays without a visible change; live menus not checked. Shaders: `python tools/dxilc.py` (dxcompiler.dll).
- Controllers: pad_hid.inc reads DualShock 3/4, DualSense, Switch Pro over HID; parsing, checksums and rumble bytes were checked with a test hook only, never with a real pad. padicons.inc replaces the Cross prompt (seen live: keyboard); the other
  symbols are not identified yet.
- Checked with the final build: check.py 8 x same, `ringtest.py 45 --atomgap=60000` 10 cars without a freeze, races at High Speed Ring, Suzuka and London, My Page, Dealership. No 15-minute run on this build.

## (ao) London at 35-45 fps: four causes on three threads (2026-12-24)
- Report: a race in London stayed at 40-45 fps. Reproduced hands-off: `sh tools/lonm.sh` = London start with the full grid, fps per second + three traces; `sh tools/lonab.sh folderA folderB 2` alternates two builds (single runs differ by +-2 fps).
  `python tools/optcost.py london` switches one picture option at a time: fps hardly moves, card 60-76 % busy, so the graphics card was not the limit.
- The D3D11 thread needed 20.5 ms for the ~2400 draws of the grid. It bound every state on every draw, and more than half of its time was `getenv` in debug switches. Now r_draw binds only what changed (`GT5P_NOFIX=z` = everything),
  `getenv(name)` is looked up once per call site, shaders are found through a hash table: about 9 ms.
- SPU jobs: a quarter of the worker time was our dispatcher. "Checked code" was one range from the first to the last block; jobs keep data in between, so nearly every data write threw all checks away. Now one byte per 16 bytes of local store says
  "checked code here", and a write drops only the blocks that reach into it (spu_code_written), and only if a code word really changes (spu_code_store: data often shares the last
  16 bytes with code). An identical reload changes nothing. Rechecked blocks: 16-36 % -> 2-5 %.
  Trap: the first version called a function for every store inside the range (1.6 per block run) and was SLOWER (51 instead of 53.5 fps). The test must stay inline. `DBG=-DSPU_STAT OUT=build_st sh devexe.sh spu` counts it ([SSTAT] lines).
- SPU instructions: shufb, selb, the quadword shifts and rotates, the insertion controls (cbd..cdx) and the word shifts were scalar or long sequences. Rewritten with SSE/AVX2, and the blocks are built twice: AVX2, and AVX-512 with VBMI
  (shufb = one instruction). spu.cpp picks at start ("[SPU] AVX-512 blocks"); `--spuavx512=0` = AVX2. The gain of AVX-512 over AVX2 is small (54.3 against 52.6, one run each).
  Proof: every operation, old against new, 60,000 random inputs each, both builds: no difference (a planted fault is found).
- RSX thread: 16-bit indices are converted 8 at a time, triangles go straight to the shared vertices.
- build.sh did not recompile the SPU blocks when spu.h changed: fixed (they contain the inline store test and the thread layout).
- `gt5.py start` ignored RACE_DIR, so two loops shared one folder: fixed. `sh tools/bootloop.sh DIR N TRACK [options]` = N starts, log of every failed one.
- Result, crowded part of the London start (seconds 6-13), same PC, alternating runs: 38-40 fps -> 47-50; waits for SPU jobs 9-12 -> 5-6.5 ms, drawing 21 -> 10 ms per picture. Open road stays at the game's cap of 60.
  Runs made while another program uses the PC are worthless (one release run fell to 2-8 fps when a browser opened).
- Freeze of ~7 s while a race loaded (Suzuka, `[STALL]`, `[GPROF] ... compile 6664ms, 132`): shaders from the pack were handed to the graphics driver on the drawing thread; a shader the driver has not seen takes 50 ms to 2 s. Now the compile workers do
  that too and the drawing thread waits at most 4 ms per shader (job_put/job_wait, gpu.cpp). `GT5P_SLOWDRV=200` = every creation takes 200 ms: no freeze, windows and small parts are missing for some seconds. Without it 141 shaders cost 0.2 s.
  "[GPROF] compile 3-7 s, 2" at boot is something else: reading the 180 MB pack from disk.
- Checked: check.py 8 x same, London and Suzuka 5 minutes each side by side (before the shader change), Suzuka 5 starts and High Speed Ring after it. No 15-minute run.
- Start tool: with two games booting at once it can land on the wrong menu page (SplitRoot) and gives up; start again.
- Open: ONE start of the first AVX-512 build stopped answering between main menu and race; its log was overwritten. 8 starts afterwards (4 AVX-512, 4 AVX2) were clean, so the cause is unknown.

## (ap) Mesh cache: crowded scenes about 20 % faster (2026-12-24 night)
- Where the time goes in the London crowd: the RSX command thread is busy 90-94 %, half of it converting and copying vertices (2,400 draws, 520,000 vertices, 33 MB per picture). The main game thread waits two thirds of its time.
  76 % of the vertices are the same as in the picture before (96 % on the open road).
- runtime/meshcache.inc: a mesh whose memory nobody writes stays in a buffer on the graphics card. Guest memory is allocated with MEM_WRITE_WATCH; once per picture GetWriteWatch lists the written pages (0.4 ms). Vertices and triangle
  lists are stored apart. `--meshcache=0` or `gt5.py knob 3 1` = off. `--meshcheck=1` converts again at every use and compares; `--meshcheck=2` ignores all writes and must report bad meshes (it does: 1,500 per sample).
- MISTAKE worth remembering: for hours the cache looked like 48 -> 59 fps with "bad 0" and 8 x same in check.py, but r_draw returned early when a draw brought no vertices of its own, so every stored mesh was NOT DRAWN: no road, no
  stands. The checker compares memory, not the screen, and check.py replays captures, which do not use the cache. Only a look at a live picture showed it. A speed gain counts only after comparing a live picture with the option on and off.
- tools/livelab.py: pauses a race in the crowd (the game keeps drawing the full scene) and switches settings back and forth in the same game; repeats agree within about 1-2 fps, single race starts differ by 5. It prints how much other
  programs used the processor. `SHOTS=1` compares the pictures, `-p gt-main,gt-rsx` profiles threads (threads are named gt-*), `MOVING=1` profiles while driving. tools/freepc.py = is the PC free enough to measure?
- `gt5.py knob N V` = switches for such tests (runtime/debug.h). Knob 6 = microseconds between vblanks (4000: gains above 60 fps become visible).
- `gt5.py speed` changed another option (fixed). tools/ringtest.py took a slow load for a freeze (fixed).
- Tried without gain: the main thread alone on a core (51.5 off, 50.0 on). Removed.
- Result: held crowd scene without the 60 fps cap 51.5 -> 62.3 fps (second build 53.0 -> 61.5), same picture (0.003 % of pixels differ by more than 8, largest 10). Whole London starts, old and new alternating, seconds 6-13:
  41 and 48 -> 57 and 51 fps, one second at 32. Open road 60 (the cap). Drawing 10 -> 8.5 ms in the crowd, 5.5 -> 4 ms on the open road.
- Checked: check.py 8 x same, showroom car changes with --meshcheck=1 (0 bad), London (release settings) and Suzuka (--meshcheck=1, 58 samples, 0 bad) 5 minutes each, pictures of London, Suzuka, High Speed Ring looked at. No 15-minute run.
- Next limit: the RSX thread now waits a third of its time. The main game thread has about 10 ms of its own work per picture plus 5 ms waiting for SPU jobs.

## (aq) Steady race starts: workers, registers, shaders, textures; ray tracing works; launcher (2026-12-25)
London, paused in the crowd, full 4K settings, 60 fps cap lifted (tools/livelab.py): release of 2026-12-24 about 62-65 fps, now about 90. Live start with the cap: mean 56-57 with single seconds at 30-48 -> 59.4, lowest second 55
(one run on an otherwise nearly free PC, Chrome used 23 % of the graphics card). Repeated, alternating: release 53.9 and 56.4, new 58.5 and 56.4, new with dxr=1 57.8 and 59.2; first second still 32-54.
- **SPU loops left their block at every pass.** `loop` in spugen.py required interrupts to be off, but the jobs run with them on, only for event 2 (DMA list stalled), which only the program's own DMA commands raise. spu_may_loop() lets
  a block without DMA go round inside; branches through a register to the block's own start count as loops too. knob 7 1 = as before. 62 -> 78 fps.
- **SPU compares, conversions and integer operations as intrinsics** (spu_ops.inc): the lane loops came out of the compiler one lane after the other. Proof: `sh recomp/optest/build.sh OLDREV [NEWREV]`, every one of 181 instructions, 300,000 random and
  extreme inputs each, v3, v4 and znver4 builds: 0 differ.
- **Renderer queue sends only changed 64-byte pieces** of registers and vertex constants (mt.inc q_diff). knob 8 1 = everything.
- **Indirect calls** remember the function by address (runtime.cpp g_fast_fn) in place of a binary search over 40,000. knob 9 1 = search.
- **Registers in local variables** (recomp/ppulocal.py: gen -> obj/genl), the method of XenonRecomp plus a whole-program analysis of which registers a function reads, changes and returns. Object code 54 -> 44 MB, main thread about 1 ms less per picture,
  no measurable fps on its own (80 vs 80), because the drawing threads were the limit. Proof: recomp/difftest runs all 37,722 functions in both forms on random registers and memory: 141,231 runs same, 72 different, 9,585 skipped (did not end).
  The differences looked at were random data hitting the caller's stack, NaN bits and uninitialised buffers; not all 72 were traced. `OLDGEN=1 sh build.sh` = without it.
- **The dips at a race start were one-off work on the renderer thread**, found with the new tools/slowframes.py (trace -> what each slow frame waited for) and GT5P_SLOWLOG=1 (draws over 2 ms):
  shaders created when first drawn, 90-200 in a second = 50-140 ms -> two low-priority threads give the whole pack to the driver at start-up (`--shaderwarm=0` = off); textures decoded one pixel at a time, 17 in one picture = 70 ms -> texdec.inc,
  blocks from a palette and big ones on four cores, 1024x1024 DXT5 5.0 -> 0.8 ms, RGBA 9.5 -> 0.5 ms, same bytes (tools/texdectest.cpp, 981 random textures).
- **Measuring mistakes to avoid:** lonm.sh wrote three trace files during the start, which caused dips of its own at seconds 2, 5 and 8 (NOTRACE=1 now); a game left running took 37 % of the graphics card and spoiled two runs (lonm.sh now refuses).
- **With the processor work cut, the graphics card is near its limit** in the crowd at 3840x2160 with ssx=2 ssy=2 (about 90 % busy).
- **Hardware ray tracing (dxr=1..3).** The crash: a wait for the card gave up after 2 s and reset command memory the card was still reading. Now x_wait never goes on; the picture is skipped. Road, floor and paint reflections, sky colour in the road,
  live switch in F1. Shop windows carry the car paint flag: at a flat angle the reflection wiped out what is behind the glass, so its share is limited to 0.4. dxr.hlsl -> dxr_shaders.h with tools/dxilc.py.
- **Grey crowds** were a missing input: FOGC.y is the fog factor the hardware computes (1 with fog off), not a vertex output (fogfix.inc). crowdres=4 draws the figures larger.
- **Launcher** (launcher/), profiles of other game releases (tools/portversion.py, docs/VERSIONS.md).

## (ar) Remaster look: shadows, reflections, colour, honest ray tracing (2026-12-25 evening)
- **Roads looked wet with dxr=1** (user report). Asphalt was given a mirror term (0.65 at flat angles) and the bounced light was made more colourful on purpose: barriers and red cars smeared onto the road. Ground no longer mirrors, in both versions;
  the bounce keeps 20 % of its tint (it is added to a display-encoded picture, where a full tint is far too strong). Paint: 5 % straight on, at most 12 %, so decals stay readable. No effect closer than 0.9 m (lit cockpit displays went dark).
- **shadowres=4**: the sun shadow pass (1024x1024, no colour target) is drawn at 4096. The compare code takes its size from the texture, so no shader changes. Costs about 1 fps of 88.
- **cuberes=4**: the 6 faces of the car's surroundings (local 0x03B80000, 256x256) at 1024. First version ran at 20 fps: the game samples parts of the faces as plain textures, and the copy-from-surface path refused scaled surfaces, so each one went through
  main memory (42 readbacks per picture). Now about 2 fps.
- **grade=1** (grade.inc): bloom, haze from the real depth, contrast, colour. Runs on the finished scene before the HUD. Menus keep neutral greys and get no haze. About 4 fps of 86.
- London crowd without the cap: 89 (all off), 82 (all on), 68 (all on + dxr=1).
- **ini values of 1** arrive as "--key" without "=1": dxr=1, crowdres=1 were ignored. New numeric options must accept both.
- **Speed guard** did not count the wait for ray tracing and never fired; it now switches dxr off first.
- Baked lightmaps are not possible: the tracks come with their lighting already baked in, and there are no editable scenes.
- Open: one null call in the menu script engine (lr 00848F88) when tools/spawn.py called getCarCodeList 3 s after the main menu appeared; 6 of 6 repeats fine on this and the old build.
- 15-minute races on this build with everything on (dxr=1, grade=1, framegen=1), two games at once: Daytona 0 bad lines, median 40 fps; Fuji 0 bad lines, median 39. Both dropped to 6-19 fps in the same seconds around minute 10, so the PC was busy; not a speed figure. A first [FPS] line of 0.0 is the start of the program.

## (as) Replacement textures (2026-12-25 evening)
- recomp/gpu/texpack.inc: `texpack.pak` next to the exe, BC7 with all mip levels, found by a hash of the guest texels (so it also works when the game loads the texture elsewhere). Read through a file mapping and created by two background threads; the
  game's own version shows until then. `texpack=0` = off, live option `texpack`. The video memory guard drops the pack together with the enlarged copies.
- `gt5.py texexport <folder>` during a race writes every texture in use + index.txt. "gamma 7" = colour picture (309 of 507 at High Speed Ring, 64x64 and up); "gamma 0" = normal maps, masks, light data: never through a picture upscaler.
- `tools/texpack.py export TRACK` / `prep` / `up` / `pack OUT FOLDERS` does the whole job with Real-ESRGAN x4plus (thirdparty/, git-excluded). Kinds: colour pictures; S = baked track shadows (black and white, up to 2048, now up to 4096);
  N = bumps xyz (blue), G = bumps with x in rgb and y in alpha. Data goes through the upscaler one channel at a time with full contrast. The difference to the original at its own size is added back, so colours and grain stay. Tiling bump maps get their own
  grain once more, 4x finer (GRAIN=0.6): fine asphalt up close. texsrc/skip.txt = exceptions.
- High Speed Ring: 412 textures, 818 MB file, 637 MB of video memory in use at the start line, no measurable cost (63 vs 62 fps, PC not free). Big textures unused for 10 s are freed once half of the budget (2.6 GB) is taken.
- tools/texpackc.cpp = packer (own BC7 mode 6 encoder; the PSNR it prints comes from decoding again). 309 textures, 202 MB in 7 s.
- Proof: a pack with green tint turned road, grass, cars and stands green in a moving race.
- Pitfall: the pause menu of a race (rtlab.py with a track) keeps showing a finished picture of the scene; textures and geometry changes do not show there. Use the debug channel's `pause` + `step`.

- All six tracks: 1646 textures, 3.3 GB file, 15 minutes to pack while other work ran. `tools/tour.py OUT A B` drives every track in ONE game and photographs each with two settings; `spawn.leave()` = from a race back to the menu.
- **Damaged game data after several races: solved.** A picture the game drew once (a 640x360 menu picture at local 0c9b0000, 512x128 pictures elsewhere) stays marked as not written back. The game then frees that memory and loads the next track's shader
  programs or textures there; the next overlapping read made surf_readback write the old picture over them. Fuji as the fifth race had black kerbs, stands and pit walls and ran at 22 instead of 58 fps (1000 garbage programs); most likely also the blue spectators seen once.
  Now surf_stale() (gpu.cpp) forgets a picture nobody drew to for 8 frames when its memory no longer holds what we last saw ([STALE] lines). Found with `knob 14` on two damaged addresses while replaying the failing order of tracks: the writer was our own dll.
  How to spot this kind of fault: [FPOP] lines (instructions that do not exist) = shader memory was overwritten.
- `gt5.py tex N` on a replaced (BC7) texture crashed the game: pres_dump now skips block-compressed formats.
- **Black roads after several races in one game**: the pixel shader table held 2048 programs; a full table made r_draw return without drawing, so only the depth pass was left. Seen in the fifth and sixth race of a tour (Fuji, Daytona), never in the first four.
  Tables are now 16384 / 8192 (gpu.cpp PS_MAX, VS_MAX), a full one is logged, `gt5.py status` prints both counts. The vertex program lookup was a linear search and is a hash table now.

- Tour with everything fixed (one game, six tracks, pack on, 4K): 58.0 to 58.9 fps on every track; Fuji and Daytona look right as the fifth and sixth race.
- **Motion blur** (`--motionblur[=0..2]`, ini, F1, launcher; present.inc ps_mblur): every pixel averaged over 12 points along its own way since the last picture, half a frame long. The motion comes from the card's optical flow engine (nvof.inc), the same data
  frame generation uses, so NVIDIA RTX only. Pixels that did not change between two pictures (instruments, map, own car) stay sharp and are left out of the average. Races only (g_race_frame). Generated pictures are made from the blurred ones.
  No measurable cost with frame generation on: Suzuka, 24 one-second readings each, 58.5 fps with and 57.3 without.

- **Wavy edges and a ragged strip at the border in the first seconds of a race (and in replays):** the game's own heat haze for long lenses, program key B69B6EF8. It bends the finished scene with the 128x128 texture "noise" (raw white noise, 1.3 repeats across
  the picture, up to about 7 of 1920 pixels) where the depth is large. Decoded correctly, but at 4K every edge got steps. gpu.cpp HAZE_SRC now reads the noise with a cubic B-spline, centred on no shift, and never past the scene's last pixel.
- Distance haze of `--grade` stopped at 2500 m with a hard line across the hills behind Fuji's main straight; it now fades out from 900 m.
- Frame captures were cut off at 16M entries, too few for a full race grid (replays then showed the stored picture, whatever the settings: check that two settings give different pictures). Limit is 64M now. racetest/heat.cap = Fuji start with heat haze.
- Reading a texture out of a capture by hand: the low two bits of the format say where it lives, 1 = video memory, 2 = main memory, at the same offset.
- Open: one crash inside the NVIDIA driver (nvwgf2umx.dll +6746A3) when a capture was started after a minute of pause; not seen in the next two captures.

- Release build at Fuji, own settings, real fps: free PC 110 readings mean 57.9, 5% low 47.9, min 24.7 (25-40 in the first 10 s with the full grid, then 60). Two 5-minute drives before it gave means of 50.0 and 48.2 with drops to 6-8 fps;
  other programs were busy before both (a compiler in the first, 3.6 cores of something not identified in the second), so the cause of those drops is likely but not proven. Record other programs' load next to the fps.

### Which modern graphics techniques fit this port
- Here already: hardware ray tracing and ray-traced reflections (dxr), ambient occlusion (dxr, rtgi, ssao), the game's own live cube maps at 4x, its baked shadows (upscaled), bloom, colour grading, distance haze, frame generation, motion blur, stored shaders.
- Can be written here without anything new: clear-coat paint with metal flakes, sun rays and lens flare (needs the sun's direction: the shadow map matrix of a draw gives it), smoothing over time (TAA, motion from the optical flow), depth of field for replays,
  lower input delay, HDR output (needs an HDR screen), more light bounces / ReSTIR (heavy for a mid-range card).
- Need a vendor's kit, and exact motion vectors from the game: DLSS, DLAA, Ray Reconstruction, Reflex, FSR, XeSS. They relieve the graphics card; in crowds the processor is the limit here.
- Belong to another engine or machine: Lumen, MegaLights, Nanite, Virtual Shadow Maps, Substrate, Runtime Virtual Texturing, PCG, World Partition, Niagara, TSR, Chaos (Unreal), VFX Graph (Unity), PSSR (PS5 Pro), Metal (Apple).
- Tools for artists making new content: Houdini, Substance, Megascans, photogrammetry, LiDAR, Gaussian splatting, AxF, EmberGen. New tyre or body physics (PhysX, Jolt, Pacejka, soft bodies) would replace the game's own driving feel.
- No gain here: DirectX 12 Ultimate, Vulkan, mesh shaders, variable rate shading, DirectStorage. They help a busy graphics card or loading; the limit is the game's main thread.

## (at) Clear-coat paint, one-command test, online research (2026-12-25)

- **Clear-coat car paint** (`--carpaint[=0..2]`, ini, F1, launcher; paint.inc, paint.hlsl): every program that samples the live cube map (unit 14) gets an extra step on its final colour. Kinds: 2 = paint (colour comes from a table read by viewing angle, unit 0
  with coordinates from a register), 1 = livery picture, 0 = glass, lamps, chrome (left alone). Adds a lacquer layer (6.5 % reflection straight on, more at the edges, bright surroundings expanded), a small sharp highlight from the sun or lamp behind the shadow
  mask, and metal flakes of 0.5 mm that fade out with distance. Metallic is recognised by itself: the paint table changes with the angle. Main body program 96BC2A58.
- The place on the car comes through the unused `.w` of three vertex outputs (vscl.w = -12345 switches it on). The strength sits in bits 24-30 of pad3.x; bit 31 is fogfix. It first used bit 31 too, which left a weak grain with the paint switched off.
- See-through draws are left out: a sticker on a window (BLITZ ER34, "SHAFT") became a white rectangle.
- **Open: the bottom 2 to 4 of 1080 lines show the top of the picture** in live races (London, High Speed Ring, Suzuka; also in pictures from before this session, with every picture option off as well). Clamping unit 0 of the scene copy (scene0) did not change it.
  Hardly visible in heat.cap, not in race.cap. Next: `gt5.py draws` + `skip draw` in a paused London race. Test: brightness of the last 12 rows against the rows above.
- **`python tools/go.py [track]`** = build, saved frames, race, photo, fps with a note when other programs were busy, errors from the log. `python tools/paintlab.py OUT.png "-,+" a.cap b.cap` = paint off / built in / any .hlsl file, about 4 s per picture, no build.
- Two commands to one game at the same time: the second one fails with "does not answer". That is the pipe, not a hang.

### Online play between two PCs: what the program contains
- Official service: closed in 2011, no private replacement found. The program asks a web server ("Grim") for events and rankings; none of that can be reached any more.
- The race part does not need that server in principle: MOrganizer has buildRace (004230f8), joinRace (00429ec0), requestEntry, setNetworkStartSync, startSession, is_host; race parameters have online_on, is_lan, entry_max, disable_collision. Real code, not empty stubs.
  It talks over plain sockets (sendto 00715290.., recvfrom 00714f00..) and brings its own NAT detection. It imports neither sceNpMatching2 nor sceNpSignaling.
- Today the port says "offline" everywhere and its sockets do nothing.
- Way A, the game's own netcode: real sockets behind the socket calls, a made-up player name, buildRace / joinRace called through the debug channel instead of the lost lobby. Smallest useful experiment: two games on one PC. Gives the game's own lag handling, collisions and results.
  Not known: what the race code wants from the server first (session keys, entry list), and whether is_lan skips it.
- Way B, own netcode: each game sends its car's position, speed and wheels, and the other shows it in place of a computer car. Independent of the old server. Not known: where a car's state lives in memory; collisions would only be rough.
- Finding each other over the internet, both ways: a code to copy and paste or a very small meeting server, then hole punching (libjuice, MPL-2.0, does this and relays). About one home connection in five needs a relay (measured in 2006, probably different today). A virtual LAN program would do for a first test.
- Order: A with two games on one PC, decide after that. Every player needs their own copy of the game.

## (au) 1440p picture, DLSS / DLAA, Reflex (2026-12-25)

- **Picture size is a fraction now** (`--res=1`, `1440`, `1800`, `2` or `2160`): g_res is a float, surfaces keep float scales hs / vs, `surf_wi / surf_hi` give the guest size back. Compare sizes in guest units, never in real pixels. The saved frames stay identical at res=1 and 2.
- **DLSS through NVIDIA's Streamline 2.14.16** (dlss.inc, `--dlss=1..4`, `--reflex=1..2`), D3D11, MinGW, headers only. Works where the scene is composited, after ray tracing and grading, before the instruments; replaces ssx / ssy / fxaa while it is on.
- **Exact motion without touching the shaders:** the game keeps object -> clip in vertex constants 0-3. Every different matrix gets a number that is written into the stencil buffer (unused in this pass). At the end each object is paired with itself in the picture before
  (same program and draw sizes, nearest to where it was heading); one full-screen pass turns depth + number into motion. 80 to 225 objects per picture. The mirror is a second camera and is matched by itself. Check: the picture before, moved by it, differs from the next one by 1.3 instead of 3.0.
- The shift per picture (jitter) is added to the viewport offset; DLSS wants the same sign as the shift. Against a sharp reference: right sign 11.1, others 11.8 to 13.8 (one scene, the people in it move, so a weak margin).
- Textures are read sharper while DLSS runs (mip bias -0.6 DLAA to -1.5 performance), otherwise grass and tarmac look soft.
- Streamline pitfalls: the plugin path must be absolute; Present has to go through its wrapped swapchain or "presentCommon() was not observed"; Present and evaluation on two threads need a lock; no downloads at run time (flags).
- The speed guard steps DLSS from DLAA towards performance when the card is too slow.
- Graphics card load, London, 60 fps, nothing else running: 4K with double-size scene 54 %, 1440p with double-height scene 40 %, 1440p DLAA 38 %, 1440p quality 36 %, 4K quality 55 %. The game's main thread still sets the speed at a race start: DLSS does not help there.
- The DLLs are under NVIDIA's own licence and stay out of the repository.
- London start, release settings (1440p, DLAA, Reflex, ray tracing), another program using about a core: 60 on the open road, 44 to 56 with all cars close together, worst second 34. Frozen crowd: DLSS on 43.8, off 46.1, single readings 35 to 48, so no clear difference.
- An ini line `key=1` arrives as plain `--key`. dlss and reflex first accepted only `--key=1`, so they worked in every test and stayed off in the release. Always finish with one run on the release folder's own ini and read the log.

## (av) 2026-12-25: fog, sun rays, flare, dust; ghosting in the mirror; mirror-like facades; the counter shows both rates
- "Locked to 60 / frame generation does nothing": it worked (frames 854, generated 850), but the counter only showed the game's own rate, which is capped at 60 by the game logic. Now two numbers: green = pictures handed to the
  screen, counted in pres_present_tex, yellow = the game. framegen=2 is the default (180 on a 200 Hz screen); pres_ngen() never makes more than the screen can show.
- Reflex cost 9 fps in the frozen London crowd (70.8 against 80.0; processor-limited, so its waiting only hurts): off by default. London start afterwards: mean 56, lowest second 48 (before: mean 52, lowest 34).
- Glassy buildings: the "car paint" flag of dxr.hlsl was set for every surface with an environment map, which shop windows and facades have too. Now only for the vertex programs of car bodies (VSEntry.car = paint_vs).
- DLSS ghosting: scenery and traffic line up exactly (measured at the shift of each picture; the dump used to pair the wrong pictures, fixed). What was wrong: the rear-view mirror got the motion of the main camera (up to 9 px), and new
  objects without a partner in the last picture kept old pixels. Both now carry a mask (kBufferTypeBiasCurrentColorHint) that tells DLSS to prefer the new picture; the mirror has no motion.
- recomp/gpu/air.inc: `--fog`, `--flare`, `--dust` (0..2). Height fog and screen-space sun rays from the depth buffer; sun = the light constant of the car paint programs, by majority vote (some materials have their own lamp); world axes from
  the track pieces' matrices. Dust = soft particles carried along with DL.cam, raised by moving objects of dlss.inc where the ground is coloured like soil or grass (so it needs DLSS on). `GT5P_SUNTEST=1` puts the sun ahead, for tests.
- Not done: Ray Reconstruction (needs noise-free guide pictures from the ray tracer), depth of field in replays.


## (aw) 2026-12-26: trails, instruments, hands on the wheel, late textures, a driver crash

- **Trails behind everything (generated pictures).** Three causes in present.inc: the motion picture stored the motion of the surface *behind* an edge (now `ps_dil`: every pixel takes motion and distance of the nearest surface
  in 3x3 pixels), points outside the new picture were cut off instead of taken from the old one, and frame generation guessed motion although dlss.inc knows it exactly. With DLSS on it now uses that.
- **Instruments.** Generated pictures take the instruments from one real picture, lifted off with the scene copy made before the game draws them (`pres_base`). White digits over a white road line cannot be told apart in one picture, so `hud()`
  then looks at the previous one. The constant for that (`tt.z`) must be 0 in real pictures: while the constant buffer was not bound there, real pictures lost digits and showed camouflage patterns in the meters.
- **"The graphics feel wrong":** the haze, fog and lifted shades of (as)/(av). All removed (`fog` no longer exists); contrast, glow and saturation are lower. The user wants no fog or haze.
- **Driver's hands.** The game reuses the memory of the scene's depth picture for a smaller one while it draws the cockpit. `depth_surface()` threw the big one away, so the hands failed the depth test everywhere. Two sizes at one address now live side by side.
- **Late textures = the pop-in.** The pack was read through a file mapping: small pieces, two threads, on a USB hard disk (136 MB/s straight, about 50 scattered). Cold start at Suzuka: 330 of 462 big textures late, the last after 8.0 s. Now one read per
  texture in file order (4.3 s) and `ta_*` in texpack.inc: the game learns per place which textures came and which 64 KB parts of the disc were read in the 45 s before (texpack.use, only hashes and positions). When three parts that belong
  to one place only are read again, its textures go to the card during the menus and the loading page. Cold start then: 3 textures more than two pictures late. `--texahead=0` = off, `gt5.py status` shows the numbers, `tools/teach.py` drives all tracks once.
- **Loading time is not the disk:** race start 38 s with a cold cache, 37 s warm, most of it menu pages; the loading page itself takes 1.7 s, the way from it to driving about 4 s.
- **The game's own detail levels:** scale `S` at 0x01049180 (distance 200, visibility 1.8), written per view by FUN_005dea98 from the track's settings block (+0x20, +0x34; two copies on the heap). Multiplying them by 15 or dividing by 4 changed neither the
  number of draws nor the picture at Suzuka, so they were left alone. Compare only while driving: the camera before the start moves by itself.
- **Driver crash:** two threads were inside nvwgf2umx.dll at once. D3D locks the context for its own calls (SetMultithreadProtected), NVIDIA's direct calls (optical flow, slEvaluateFeature) do not take that lock while the display thread copies and presents.
  They are now wrapped in `ctx_lock` / `g_ctxmt->Enter()`; order: DL_lock first, then the context. Probably also the crash of TODO 28 and the exits without a record. `[CRASH] in <module> +offset` names the module; `addr2line` on a `SYM=1` dll the line.
- `tools/exitwatch.py FOLDER` = exit code of a game. `gt5.py quit` returns before the process is gone: wait for the pid before the next start, or spawn.py attaches to the dying game.
- The keyboard only counts while our own window is in front. Launcher: dark, glossy GT5 look.
- **The clean picture was taken one step too early (the biggest fault, in every race picture).** `pres_base` copied the picture right after the draw that samples the scene (fp 9FF6B857). That draw only parks the raw scene in the right two thirds of the
  picture as scratch space; the picture itself is made by the two opaque full-screen draws after it (83D60A31 = exposure and depth effects, 4927862E = glow). So the "picture without instruments" was a dark squeezed copy, and motion blur, frame generation and
  the lifting of the instruments all mixed it in: outlines of the whole picture at two thirds of its width, a vertical line at one third, garbled "Position / Lap". Now every opaque full-screen two-triangle draw into that picture renews the copy.
- **Car bodies were treated as standing on the road.** The game leaves out hidden triangles, so the triangle counts of a car's 100-200 draws change every picture and dlss.inc did not find them again. `dl_match` now has a second pass by programs, similar
  size and place (60 of 78 paired before, 108 of 109 after); fast wheels move as a whole without their spin (`dl_nospin`).
- **The race intro had no camera.** `find_camera()` refused strong zooms (the TV cameras of the intro), so DLSS, ray tracing and exact motion were off for about 240 pictures at every start. Limit raised from 20x to 200x.
- ps_fx: where the old picture shows something with another motion (the own car) the new picture's pixel is taken (`alien`), shadows stay with their car (`mean9`), pixels that do not change close to the camera stay (cockpit).
- Instruments for this: `gt5.py knob 9 1`, then `fgshot` also saves the previous picture, the clean picture (fg_b), the blurred ones (fg_mp, fg_mc) and the motion (fg_xd raw); knob 9 = 2 shows the generated picture without instruments, 3 the search error; log
  lines [DLWHO] and "[FG] exact motion ..., motion missing ...". A fault in a generated picture: look at fg_b first. `skip draw N 5000` = the picture right after draw N-1.
- Two games with all options at once run out of memory on 16 GB (1 to 40 fps, torn pictures): film with one game.
- **Frame generation cost the game speed** (Daytona 47 fps with it, 60 without, graphics card only 65-80 % busy): Present ran while holding the slot lock, DL_lock and the context, about 3 ms each, three times per picture. The slot lock is separate now (`P.scs`), the
  display queue is larger and is asked with DO_NOT_WAIT: Daytona about 51 to 56. London starts vary too much to show it (old 42 and 50, new 44, 48 and 53). What is left is the driver working inside Present with the context locked ("[FG] ... Present x ms each");
  the cure would be a second D3D11 device for the display, with shared textures and a shared fence.
- Dust on asphalt at Daytona: the yellow line counted as soil. Strong yellow without green no longer does.

## (ax) 2026-12-26: the trail behind the car, the loading logo, a display device of its own, new README photos

**The trail behind your own car was DLSS, not frame generation.** It was in the real pictures too: a second, faint rear bumper on the dark road, shifted by exactly one picture of road movement.
Road that the car has just uncovered points back to where the bumper was. DLSS notices that in bright places and not in dark ones. The bias hint (`kBufferTypeBiasCurrentColorHint`) does nothing with the current models.
What works (dlss.inc, `hidden()`): keep the depth of the picture before, compare it with the distance this point HAD then (move() returns it), nearest of 9 points 2 pixels apart because smoothed edges reach further than the depth,
and give DLSS a motion that points out of the picture there (own texture `DL_md`; frame generation and motion blur keep the true motion `DL.mv`, whose z is now that old distance). `knob 9 4` = off, for comparing.

**Generated pictures (ps_fx).** The old picture counts only where the same surface was there, now with the exact old distance (7 % instead of 25 %). Background next to a car must MOVE like the background, not only be far away.
Instruments are taken apart exactly from two pictures (`hud()`). Left over: a small tear in the own shadow at the bottom left. Letting the shadow rule (`keep`) work across strong contrast cures it but breaks white road markings and lettering: do not.

**Loading logo and menus:** no generated pictures there any more (no exact motion = no guess). They flickered between a guess and the real picture.

**Display device (OFF by default, `--twodevices`):** London with framegen=1 lost 1 to 2 fps with it (old 59.1 and 59.3, new with it 56.3 and 57.1, without it 58.1; after the early exits below 59.2). Daytona with framegen=2: 54 to 59 without, 59 to 60 with it (one run each).
ps_fx needs early exits: an offset that moves like the one already found is skipped, the 9-point averages only run where something moves. That was worth about 1 to 2 fps.
How it works: the swap chain has its own D3D11 device (shared textures and fences), so Present no longer holds the lock of the game's context. Streamline then missed its Present call: `pres_tidy()` presents an 8x8 windowless chain once per picture.
Pictures are shown at an even beat (`P.period`): 8 ms each while driving, before 3 to 14.

**A shader that does not compile** in present.inc crashed the game at the second flip. Now it falls back to the plain display and the log has `[FG] name: error`.

**Tools:** `tools/film.py N folder` = every picture that goes to the screen, one after another (red corner = generated). `tools/photo.py OUT "london|1378"` = 4K photos without instruments (`knob 9 5` + fgshot -> fg_b.bmp).
`fgshot` files: fg_i generated, fg_r real, fg_i1 with `knob 9 3` = which rule was used. Camera button: the first press after the start is often lost and views go round; recognise the chase view from the picture, do not count.

**Later the same day: specks, hollow digits and cut road markings in generated pictures** (all in present.inc, seen with `tools/film.py` at 120 mph, compared with `fgshot`)
- Dark specks beside trees, stands and stripes: the "uncovered place" search ran wherever near and far lay side by side, even when both moved alike, and fetched colours from up to 24 pixels away. It now needs at least 2.5 pixels of difference in motion.
- Hollow gauge digits over white road markings: `hud()` took everything lighter than the scene for solid. A soft edge is now a mix of the digit's colour and the dial behind it (lightest and darkest place around it).
- White lines ended above the bottom edge: `alien()` took the road for the own car, because the road moves less towards the horizon. Only a much slower or sideways motion counts now.
- A thin line across the lower road: the sky sliver at the bottom (TODO 32) reaches 10 of 1440 rows, the limit was 8. Now 1.2 % (0.988), and motion blur does not read those rows.
- `gt5.py shot` does not contain the F1 menu or the counter; `film` does.
- `tools/photo.py` releases the throttle before it leaves a race (it hung there). Fuji is `new_fisco`.
- A car whose shaders were never built shows up without bodywork for some seconds (Ford GT at Daytona, TODO 36). After a photo tour merge the shader packs.
- Speed, London, user settings, one run each: new 59.0 and 51.6, version before these fixes 40.1 in between: single runs swing with whatever else the PC does, so compare in turns.

## (ay) Save data format, 2026-12-26
- GAME.DAT = encrypt(deflated(tree)). The engine's own functions do both steps: `decrypt` 349088 and `encrypt` 348930 take a buffer object (data pointer +0x14, length +0x18). Put the bytes into a buffer borrowed from `ReadFile('/icon/gt5p/game_icon.png')` (25 KB) with `write` and call them with jump.call.
- Deflated part: little-endian 0xfff7eec5, little-endian minus the plain size, raw deflate stream (zlib, wbits -15).
- `tools/savetree.py` = unpack / pack / get / show of the plain tree (byte-exact round trip). Outer map: version, buffer (the GAME_STATUS tree, packed again), journal (deflated XML, build details).
- user_profile: cash (config.cash_limit 2000000), garage.pool[150] (1216 bytes a car: code at 0x34, colour byte 0x40, obtain id u16 at 0x4b0), garage.car_num / obtain_id / riding_id (the obtain id of the current car), record.events[64].result (0 gold, 1 silver, 2 bronze, -1 none), can_buy_f2007_07, can_watch_ending, quicktune_available; branch.can_you_try_race_s.
- S class and the laurels appear when all results are set. Factory data of a car: setCarCode on the showroom object, then read its 1216-byte block.
- Never call an engine function on a guessed object address: the game closes.

## (az) My Page gadgets, dust removed, new launcher, 2026-12-26
- The calendar, clock, map and weather of My Page were missing because the game asks its server for them. runtime/mypage.inc answers those questions itself
  (`online.weather` = "1", `online.gtnews.enable`) and switches on the two script flags for calendar and weather. The date was wrong (1943) until syscalls 144/145 and cellRtc
  returned the real clock.
- Weather is made from typical values for the 21 towns (mypage_weather.h), by month and local hour. It is not live.
- data/mypage.bmp: the scene without the menu, taken at the first blended draw after the scene copy, 8 s after the page was built. At 3 s the page is still dark (fade-in).
- Dust effect removed everywhere; an old `dust=1` in gt5p.ini is ignored.
- Launcher redrawn after My Page and the Options page: launcher/src/app.cpp (1600x900 units), map outlines in worldmap.h. All shapes are drawn by the program; the only game picture is the
  player's own data/mypage.bmp.
- Checked: 8 saved pictures same, launcher tests, window driven by keys and clicks, My Page after a visit to the dealerships, `--mypage=0`, one Daytona start (50 fps at the moment of reading, no errors).

## (ba) 2026-12-26: picture faults, brighter shade, Eiger GIF
- **Bottom lines / right column showed the top of the picture** (TODO 32): the game's screen effects read a small texture that lies inside a
  larger surface and rely on clamping at the texture's own edge. `sub_prog()` in gpu.cpp lists those programs; `tex_expr` clamps their
  coordinates to the last valid texel (`tscale.zw`). The old 0.988 workaround in ps_fx / ps_mblur is gone.
- **Car windows** kept no object number because blended draws were skipped, so DLSS and the added pictures moved them wrongly. Blended draws now
  write the number too, if they test depth.
- **Scratches on walls and pillars** in generated pictures: the rule "a shadow stays with its car" fired on any wall. It now also needs something
  near that hardly moves on the screen (`still` in ps_fx).
- **White specks along bright roofs**: ps_mblur left pixels alone that looked like the previous picture. With exact motion and a picture without
  instruments nothing has to be guessed, so `mv8` = 1 there (`tt.z`).
- **Look** (grade.inc `local()`): local brightness with an edge-preserving base, a multiplication, so black stays black; LIFT / DETAIL / SHARP at the
  top of the file. Runs on the race scene before DLSS. Sharpening only without DLSS (DLSS has its own). The raw London street is very dark
  (the exposure is applied later), hence the low start of the smoothstep.
- **One smeared picture after a hiccup**: when the game skips a moment the camera moves several pictures' worth at once and ps_mblur smeared the whole screen.
  `mblur_calm()` compares the camera's way (five points, 40 m ahead) with the picture before and holds the blur near its previous strength ("[MBLUR] jump" in the log).
- **Films without instruments**: `knob 9 5` + `film N dir` = every third real picture, live. Do not film the race intro step by step: its camera follows the real clock
  and jumps. `fgshot` works while paused too (redraws of a paused game no longer answer it). The GIF is ffmpeg palettegen / paletteuse (96 colours, 640 wide, 86 pictures, 9.8 MB).
- Speed (livelab, London crowd, 4 rounds): grade=1 51.5 fps, grade=0 52.3 fps.
- Open: one crash inside the NVIDIA driver (nvwgf2umx, called from pres_flip in r_idle) while the game was held by the debug pause for over a minute with menu key presses sent to it.
  A second long pause, resume and pause did not repeat it. Only the F2 / debug pause uses this path (TODO 28).

## (bb) Pit garage comparison for the README (2026-12-26)
- docs/img/garage.jpg: the same captured frames drawn twice by the port, with the PS3's picture settings (1080p, no smoothing) and with ours (4K). It is not a PS3 recording and says so.
- Car lacquer was also put on people: the "paint" programs are shared with the crew's suits, helmets and the driver's gloves. A draw with bone weights and bone numbers (attrmask & 0x82 == 0x82) is a person and gets no lacquer.
- Ray-traced shade in menu scenes only at 45 % (dxr.inc), and the shade lift of grade.inc now runs in menu 3D scenes too: the garage was too dark before.
- Dotted highlights on the bonnet: the menu scene is copied down twice (program key 9FF6B857, then 7680x4320 -> 2048x2156 for the depth blur) and the copy skipped rows. Both copies now average (`shrink`, RESOLVE_SRC).
- g_reg[0x8E4] and the draw list show a program's ADDRESS; its key is g_pskey.
- rp.py keeps one pixel of every N, so thin lines look dotted in it. Full-size picture: GT5P_FULLDUMP=file.bmp. Menu scene before the effects: GT5P_SCENEDUMP=file.bmp.
- One game can now write several captures (gcm.cpp g_cap_on).
- A paused menu is not redrawn: settings changed during `pause` do not show. Compare live, taking turns between settings.
- Open: small dark dashes on the sunlit roof and windscreen edge of the Evo X in the garage's side view, seen live only. Not DLSS, motion blur, ray tracing, shadowres or cuberes (each switched off live, still there). Not yet compared live with the PS3 settings, so it may be original.

## (bc) Soft shadows, sharpening, replay blur, glitch finder (2026-12-26)
- DLSS 5: the public Streamline kit 2.14.16 names the feature (`sl.dlss_nr`, id 1004) but holds no dll, header or guide for it. Nothing to integrate until NVIDIA publishes it. The inputs it needs (colour, motion) exist in dlss.inc.
- post.inc = finishing pass on the DLSS picture before the instruments: `sharpen`, `dof` (only with a narrow replay camera, focus on the car nearest the middle). gpu.cpp SOFT_SRC = soft sun shadow (`shadowsoft`).
- DLSS model `aimodel`: automatic = M up to 1440p (about 0.3 ms), NVIDIA's choice at 4K (M costs 4 ms there).
- Dashes behind and under moving cars = DLSS (gone with dlss=0). Fixed with dlss.inc `passed()` (was a moving thing on this spot?) together with model M. Not separated: model 0 with passed() was never photographed at the right moment.
- London crowd at 4K: soft shadows 0.7 ms, sharpening and blur 0.4 ms (PC not free, a browser used 2 cores).
- New shader text = new cache keys = missing roads at the first race. soft_standin() draws with the old form until the new one is built (Suzuka and Fuji checked with an old pack).
- tools/glitch.py: look at glitch_*_seen.png first. The first full run filmed the race intro, so its low counts prove nothing. The corrected version (waits 12 s) has not been run yet.
- A new option must not begin with the name of an existing one (strstr): --softshadow switched on --soft. `gt5.py pause` does not redraw: compare settings in the game's own pause menu or in a replay.
- Open: run glitch.py on all tracks, look at the cockpit's side windows in generated pictures after the present.inc change, launcher settings (written and built, not tested or installed).

## (bd) Races above 60 fps, speed fix (2026-12-26)
- **Why races were slow:** the graphics card, 91-98 % busy in race starts; bounced light (rtgi) and dxr cost the most. The soft shadow programs of (bc) are now cheaper and built in their own low-priority queue. `speedguard` acts sooner in races (vram.inc speed_quick): over 17.2 ms per picture = dxr level 1, then the faster DLSS model K. Daytona start 45.6 -> 59.2, London 53.0 -> 59.0 fps, both under the 60 limit.
- **maxfps:** a race makes one step per vblank of a fixed 1/60 s. gcm.cpp race_rate() changes together: vblank period, 25 stored 1/60 constants (+ 1001/60000 at 00F84090 and 00F7D140), 50.0 at 00F80400, 59.94 at 00F801E8, and the race clock (hooks in build.sh: 005A4BA8 race timer, 0057A480 per car, 00590FC0 steps to ms, 004EF088 shows). Only while the race timer counts; menus and the grid page stay at 60 (raised there, button presses were missed). app+0x190 cannot tell a race from a menu.
- `maxfps=1` = screen Hz / (framegen + 1), 60 to 120. 200 Hz screen with framegen=1: 100 real + 100 added. framegen adds fewer pictures when the real rate leaves no room (present.inc pres_ngen).
- **Proof:** Daytona clock against real time equal at 60, 120 and 200, same speed at the same place. Steering at High Speed Ring: half lock after 0.50 s, 90 % after 0.92-0.98 s at 60 and at 120. Whole races on Daytona, full gas: player 3'21.561 (60), 3'21.142 (100), 3'19.209 (120); winner 2'16.793 / 2'16.614 / 2'16.419; first lap 1'44.509 / 1'44.977 / 1'45.082. Rivals in the middle of the field differ by up to about 15 s between runs; bias or chance not settled. Results page, grid page and check.py (8 same) fine.
- **Speed with maxfps=1 at the user's settings:** London about 100 once moving (50-63 in the intro), Suzuka 72-98 (one run disturbed by other programs: 10-64), Daytona 83 on average. 200 steps per second cost so much processor time that only 73 were reached.
- Open: seconds before the player gets control at Suzuka dip to 20-46 fps, at the 60 limit too; varies a lot between runs, other programs were busy. Fuji, Eiger, replays above 60 and long runs with maxfps not tested.
- tools/userfps.py (speed with the user's own settings), tools/fconst.py (finds stored constants).
- Leaked DLSS 5 files are not used: unlicensed and from unofficial sources. Wait for NVIDIA's kit.

## (be) Frame generation removed, realistic driving (2026-12-26)
- **Frame generation is gone** at the user's wish (torn and doubled pieces in the added pictures): option, launcher entry, optical flow use for it, texts. `maxfps=1` = up to 100 on a 200 Hz screen, 120 on 120/144/240 Hz. `fgshot` is now `picshot`. nvof.inc stays for motion blur.
- **`--physics`** (runtime/physics.inc, called from the hook on 0061E498 in build.sh = builds one race car): 0 console, 1 realistic (release default), 2 also without traction control and stability aid. Read when a race starts; live: `knob 11 N+1` or the F1 menu.
- What the game does: driver block of 13 bytes, [8] = Professional. Arcade races ask for 0 = Standard. Tuning table at 0103E234: +0xb = 50 (% larger friction circle of the player in Standard = side and length force TOGETHER, 0060F530; not more side force alone), +0xd = 20 (% of the other cars, in both modes). Realistic sets [8] = 1 and +0xd = 0.
- Professional also runs 0061FF90: factor +0xa8 per wheel. Measured: 0.60 on grass, 0.80 to 0.93 on the road with dirty tyres (+0xa4 = dirt), recovering as they clean. In Standard that code returns before it sets anything but 1.
- Car: state = *(car+0xc), +0x698 speed, +0x6a0 velocity, +9 professional; wheels at state+0x74+i*0x114: +0x68 grip, +0x58 load in N, +0xe9 off the road, +0xe5 surface.
- Measured with tools/drivetest.py at High Speed Ring: grip 1.50 / 1.00 / 1.00 for levels 0 / 1 / 2; braking in a straight line the same in all three (1.24 to 1.28 g).
- Steady circle at full lock on Daytona's straight (about 25 km/h, one run each): 1.06 g console, 0.99 g realistic on the road; about 1.0 g against 0.6 g with wheels on the grass. So the difference is felt when turning under brakes or power and off the road, much less in a steady corner. Turning under brakes itself was read from the code, not measured.
- Other cars, first 35 s at High Speed Ring: nobody off the road with either tyre rule, 1260 to 1609 m driven (console) and 1452 to 1741 m (realistic). One run each, so the difference in distance proves nothing.
- Level 0 is unchanged: a whole Daytona race at 60 fps gave the same times to the millisecond as before the hook (player 3'21.561, winner 2'16.793). check.py: all 8 pictures same; launcher tests passed.
- Whole Daytona race with `--physics=1` (maxfps=1): completed to the results. Full gas without steering: player 3'17.375, winner 2'16.559, second 2'20.861; most other cars 1 to 5 s slower than on the console setting, one 18 s. One run, other programs used the PC heavily (750 MB of memory free), so no speed figures from it.

## (bf) Crashes and damage, smoke with depth, better contact shade (2026-12-27)
- **`--crashes`** (runtime/crash.inc, hooks in build.sh): 0 console, 1 on, 2 = the player's car fails too. Test: `gt5.py knob 12 V`, V = kind*100 + car (1 spin, 2 blowout, 3 breakdown, 4 roll-over, 5 wheel off, 6 full damage, 7 repair). Random failures: once per 25 minutes and car on average.
- Dents and scratches (gpu/damage.inc, damage.hlsl, damage2.hlsl): crash.inc stores where each car is in the last four views; a draw belongs to the car nearest to the origin of its matrix. The vertex program bends the body, the paint program adds scratches.
- Damaged cars have SEPARATE programs, built when first needed. Putting the text into every car program made the game rebuild all of them at the first start (four worker threads at 90 %, 15 fps for minutes). Until a program is ready (over 1.5 s for the paint, first time only) the normal one draws.
- Full-screen passes call ClearState: a constant buffer of our own (b3) must be bound again together with the others.
- **`--smoke`** (gpu/smoke.inc, smoke.hlsl): replaces the picture of the game's own puffs (program F93F6E4E) by noise with depth and sunlight. `GT5P_SMOKE=file` + `knob 5 N` reloads it live; `tools/hlslc.py` shows compile errors.
- A puff with +0x2C and +0x2E (sine, cosine of its turn) = 0 has no size. If GtDbg in debug.h grows, rebuild all runtime files that use it (fs gcm kernel pad runtime spu spurs).
- **`--ssao`** is now ground-truth style contact shade: about 1.9 ms in the London crowd against 4.5 ms before (same load on the PC, other programs running, so only the comparison counts). Whole picture there: 25-28 fps with the previous version, 27-29 now.
- Defaults of the repo ini = the user's own settings (physics 2, dxr 3, flare 2, motionblur 2, vsync 0, reflex 2).

## (bg) 2026-12-27: crashes with a rigid body
- The roll-over of (bf) was a fixed movement added when drawing. Now runtime/body.inc = rigid body beside the game's own car (4-6 sub-steps, spring wheels, 14 contact points, friction), started by a hit over 0.6 m/s in one step, a slide, a flat tyre or a lost wheel, handed back when upright and calm.
- Coupling (crash.inc rt_crash_step): the game's change of speed goes into the body (tyres at ground height only while a wheel carries load, otherwise the body gains spin in the air; hits at the edge of the box with a share upwards), the body's speed, heading and wheel loads (rt_crash_grip) go back.
- Drawing: snapshot turn = pitch, yaw, MINUS roll in degrees. The driver figure takes place and turn (radians) in 00566188: hook rt_crash_driver, else the driver stays upright outside the rolled car.
- Failures: one rival every 18-45 s, near the player first: blowout, no brakes (new kind 8), spin, breakdown. A failing rival moves off the road away from the player; before that it stopped on the racing line and the field ran into it.
- `knob 12 4xx` = 9 m/s sideways. The game log has [CRASH2] and, for the player, [BODY] (up %, degrees turned, speed x10, height cm, load %, spin x100).
- No sign or size of the steering input known: st+0x51C/0x520 are only the limits.

## (bh) 2026-12-27: crash films checked picture by picture, restart, suspension
- Restart from the pause menu kept the wrecks: rt_car_setup (once per car when a race is built, also on restart) now calls rt_crash_new = whole car.
- Films: `film N dir` (tools/film.py) with `--res=1` + `knob 15 1` = every drawn place of the player's car in the log ([LOOK] step, body on, pitch yaw roll in 1/100 degree, place in mm, 4 wheel heights in mm; a wheel that came off has large values, that is no fault).
- Freeze of 0.7 s at the first dents = compile() waited for each of about 20 stored programs. g_nowait in damage.inc: the normal programs draw until the others are there. Longest gap between two pictures now 30 ms.
- Tyre smoke while the car was in the air: the game's own car skids on below. rt_smoke_puff removes young puffs near a body whose wheels carry nothing (own puffs carry 0x5A in the last byte of their strength). Smoke was bright blue (sky light): greyed in smoke.hlsl; thin near the camera, or the car behind it looked like clay.
- Suspension of the body: b.sag 6.2 cm road, 7 cm heavy, 3.2 cm racing cars; dampers soft in, hard out; grass and sand are uneven (b.bump); bent suspension, a flat tyre and a missing wheel pull to their side and drag; 0.4 s blend back to the game's own car.
- The game's own springs (not changed) lean the test car 3.4 degrees at 1.0 g in corners.
- A game that "ends by itself" with exit code 8F was killed by the `timeout` in front of the script that started it. Start the game in a script without `timeout`.

## (bi) 2026-12-27: 3D grass beside the track, whole races on every track
- The game draws its grass (GTCourse::RenderGrass, program 0FD7EC63) as ONE triangle list of up to about 18,000 vertices written straight into a command list. We kept the first 1024 and dropped the rest, so nearly all 3D grass was missing. rsx_soft.inc IMM_MAX = 6144 (a multiple of 12) and gcm.cpp imm_flush(): a full buffer of points, lines, triangles or quads is drawn and the list goes on.
- gpu/grass.inc changes that program in three places: less difference between blade cards (half of them were nearly black on a bright lawn), blade edges cut at half a pixel, distance fade with scattered pixels (the 2x2 pattern of alpha-to-coverage gave rows of stripes).
- Grass job block j = W(W(0101FB40) - 0x7FEC): +8 number of 16 KB blocks, +0xC command list, +0x6C ambient, +0x7C sun, +0xC4 fade distance, +0xC8 draw distance, +0x90 patches.
- `gt5.py draws` also prints `vb` (address of the vertices). It needs a running picture: not while paused.
- **tools/fullrace.py OUT [tracks]**: drives whole races by itself and writes one line per race and a sheet screenshots/OUT_track.jpg. GRASS=folder also saves pictures with 3D grass. Run it in the background, never under `timeout`.
- Cars lie 0x1e7c apart in memory: car i = player + (i - player) * 0x1e7c.
- First whole race at High Speed Ring: the field piled into one wreck on lap 2. Rivals now brake for and move aside from a stopped or slow car ahead (crash.inc yield, dodge). A hit throws a car upwards less the slower it was.
- Whole races on all six tracks (--res=1, realistic driving, crashes for all; the driver of the test is slow): all finished, no crash of the game, no overwritten shader memory. Middle / slowest tenth fps: Suzuka 83/60, Fuji 88/62, London 93/73, Daytona 96/81, High Speed Ring 81/58, Eiger 89/70.
- [CRASH2] was limited to 200 lines per GAME, so later races looked free of crashes and the test driver did not notice its own flat tyres. The limit (400) now counts per race.
- check.py: only bad_view changed, and only the strip of grass (blessed).
- With ssao/rtgi/dxr on (the player's settings) the blades and the lawn around them were nearly black: the shade passes took each blade for a solid thing. gpu/grassz.inc gives them the depth of the scene without the grass (copy before the first grass draw, copy after it, only pixels the grass covered go back). The grass is the last solid draw of the scene. All earlier grass pictures were made with --res=1 without these effects: **look at a change with the player's own settings too.**
- Cost of the grass at 4K, paused scene: below 1 fps of about 45 (the readings differ by more than that from each other).
- Run again after the log fix: London 243 s, 98/75 fps; Daytona 231 s, 91/71 fps; the test driver mends its own flat tyres now. userfps High Speed Ring start: mean 62, worst 5 s 45.

## (bj) 2026-12-27: Chaos mode, one switch
- `chaos=0|1` replaces `crashes=0..2` (ini, `--chaos` / `--nochaos`, F1 menu, launcher "Chaos mode"). On = everything, also failures of the player's own car (the old 2). `g_dbg.crash` is 0 or 1 now.
- Old settings files keep working: without a `chaos` line the game (gcm.cpp chaos_opt), F8 (d_save) and the launcher (Ini::parse) read `crashes` and write it back as `chaos`.
- Switched off during a race it makes every car whole (crash.inc, first line of rt_crash_step); before, the dents stayed on the cars.

## (bk) 2026-12-27: tyres, brakes, rivals, consequences, feel (runtime/drive.inc, active with physics 1 to 3)
- Grip of a wheel = +0x58 (not +0xA8, which the old crash code scaled for nothing); brake pedal a wheel really uses = +0x84 (car +0x52C is only the pedal). Both crash effects were too weak before and are fixed.
- Road tyres x0.80, racing x0.91: Citroen C4 brakes at 1.02 to 1.04 g (was 1.24 to 1.28). Temperature, wear and brake fade per wheel; `[DRIVE]` lines in the log every 5 s.
- physics=3 = no ABS. The game function 00617858 always applies its anti-lock whatever the setting says, so drive_grip puts the full pedal back: front wheels stand still after 0.6 s.
- Rivals: hook 00606678 = inputs of one computer driver (gas, brake, steering). Own pace, brake point, temper; pressure from a car close behind gives missed gears, late braking, running wide; one move to defend.
- Contact (chaos off): bent steering, lost power, puncture. Penalties limit the throttle for a few seconds, `--nopenalties`. Fuel changes the weight.
- Feel: rt_feel (pad.cpp adds it to the game's vibration), hook 0062AB28 = squeal of one wheel, hook 004E2D70 = view of the cameras in and on the car (view number at cam+0x204: 26 cockpit, 6 bonnet; matrix at +0x10 with rows right, up, back, place in the world). `--feellog=1` = buzz, thump, wheel force %, squeal front/rear %, head mm, speed.
- gpu/wheel.inc: DirectInput steering wheels with constant force (`--ffb`, `--ffbflip`, `--wheelpedals`, `--nowheel`). Written without a wheel here: never tried on real hardware. It also draws the short messages (Penalty, Puncture ...); `gt5.py shot x.png window` shows them, a plain shot does not.
- A game that is still closing answers the next script ("game does not answer"): wait until gt5p.exe is gone.
- **Correction to (bi):** its whole races ran with physics 0, not with realistic driving: fullrace.py read its options only from GAME and ignored GT5P_ARGS. It takes both now and prints the level it found in the log.
- Tyre heat first stuck at the 190 degree limit after 3 minutes; now rolling heat 0.040, cooling 60 + 3 v: 60 degrees cruising, about 110 driven hard, 139 with the rough test driver.
- Field report of fullrace.py (`rivals: km ...; standing at the end N`). Suzuka, 110 s: physics 0 no chaos 3.4 km each, physics 1 no chaos 2.8 km, nobody standing. Physics 1 + chaos: 11 of 15 standing. Cause: healthy cars queued behind wrecks (the yield rule braked them to walking pace, the sideways dodge fades with speed) and a rival without a wheel never drove again.
- Fix (crash.inc): below 9 m/s a rival goes round a wreck; out of sight (140 m and 14 s, or 300 m and 7 s) a damaged rival is mended, at most two stay out. Same test: 4 standing, two of them retired.
- Suzuka, 640 s with physics 1 + chaos: 13 of 15 rivals kept racing (11.6 to 16.4 km), 2 out for good, 3 standing at the end, 70 repairs out of sight, no crash of the game, 72 / 45 fps at --res=1. The rough test driver did 11.7 km and did not finish in time.
- 75 s each, physics 1 + chaos: High Speed Ring, London, Eiger, Fuji, Daytona without a crash; at most 3 rivals standing at the end. London and Eiger start 12 cars, so fullrace.py lists 4 empty slots with 0.0 km. Physics 0 without chaos: nobody standing. Restart from the pause menu: car whole again. check.py: all same.
- NOT done: full races on those five tracks with this build, a real steering wheel, fps with the release settings.
- Corner-cut penalty: a car shoved onto the grass got one. Not any more for 5 s after a blow, nor with a blown tyre, lost wheel, spin or failed brakes (5 shoves: 0 penalties; steering onto the grass: 1). Changed after the track runs above.

## (bl) Original driving again, chaos mode removed, screen kept on, lean shader list, trailer (2026-12-27)
- User: the driving felt ruined, cars always crashed and flipped. Chaos mode (crash.inc, body.inc, damage.inc/.hlsl, hooks 0053C100 and 00566188) is deleted, `physics` is 0 by default. Levels 1 to 3 (drive.inc) remain as an option.
  With 0 every hook of drive.inc returns at once and the other cars have the 20 % larger friction circle of the disc again.
- "The display turns off": Windows switched the screen off after 3 minutes without mouse or keyboard; a gamepad does not count. window.cpp calls SetThreadExecutionState(ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED) every 20 s while the
  game window is in front. Separate and NOT proven fixed: the Windows log has display driver errors (nvlddmkm 153) on 23, 25 and 26 December.
- shadercache.pak had grown to 762 MB (16,294 pixel shaders, mostly of old versions). All of it was read into memory and handed to the driver at every start. Now: every track and every car once with the release settings into a new pack
  (scratch script shlist.py; put the old pack next to it as shadercache.old). shadercache.old is only mapped and indexed in the background, whatever is used from it moves to the new pack.
- The committed memory of the process (Task Manager "commit") is mostly buffers of the graphics driver that are never touched; the working set is what occupies RAM. blocks: guest memory 420 MB, renderer queue 192 MB (always all touched).
- `knob 12 1` = shows the picture without gauges on screen (trailer, photos). ffmpeg `gfxcapture=hwnd=N` films the game window alone, also with --bg=1; `--wav` writes the sound.
- The new shader list is 127 MB: six tracks (49 MB) and all 72 cars. A repeated London race built 0 MB of shaders.
- Direct3D 12 is not worth it: in the London start with every option on the graphics card is 97-99 % busy and the game's main thread waits 83 % of the time. The picture options decide the speed, not the API.
- `unresolved indirect call to 0101F2C0 from lr 000CADF4` after a race = our own tool: spawn.show() reused the car view page remembered before the race, which the race had freed. spawn.leave() now forgets it.
- Music: the table at 402D6000 names the songs (GT5P_Race13 = 0074.sgb = "We Have Control", Alloy Mental), stream headers from 402D3860 every 0xA0 bytes (+38 volume, +0C/+40/+4C/+54 length). Writing another song's name and length there makes the menu play it; volume 0 mutes the music only. Songs are never committed.
- Whole races with the original driving (tools/fullrace.py, own settings without speed guard): all six tracks finished clean, middle 72-79 fps, slowest tenth 52-60, nobody stuck.

## (bm) 2026-12-27: "the graphics look bad" = our own processing was too strong
- tools/rtlab.py style A/B on one frozen scene (user's own settings): turning single effects off showed that `grade` caused most of it. It raised fine detail (DETAIL), sharpened (SHARP) and added contrast, then DLSS sharpening 0.6 did it again: road like gravel, noisy grass, hard shadows. Ray tracing, contact shade and car paint were not the cause.
- grade.inc now: no detail boost, no sharpening of its own, hardly any contrast curve, less extra colour and glow. New DEEP lift (1.3, with LIFT 0.65; looked at in London and at Eiger): shade on a sunny road was 10 of 255 next to 76 (24 times darker in linear light, real shade is 5-8 times).
- Defaults: motionblur 2 -> 1, sharpen 0.6 -> 0.2 (also the user's ini and the launcher). A comparison script must wait until the old game has really closed, or it attaches to it.

## (bn) 2026-12-27: smooth trailer footage from the game's own replay cameras
- Replay after a race: pause menu, Exit, then the Replay icon on QuickArcadeRoot. TV cameras, no racing line; `knob 12 1` hides the instruments. Wait about 3.5 s before the first press on that page, an earlier one gets lost and starts a new race.
- Stutter-free film: `speed 40`, record the window at 60/s, drop the repeated pictures (ffmpeg mpdecimate) and play the rest at 60. Every picture is new. At speed 50 about 12% of the steps were missed.
- The film and the editing scripts stay on this PC (trailer/, not in the repo): the song and the pictures belong to others.
- Seen in this footage: red cars (F40, F2007) look pink to purple at a distance and turn red close up. Cause unknown (TODO 49).

## (bo) Trailer version 3: lit cars, races with engine sound (2026-12-27)
- `--filmsound` (audio.cpp): the audio clock follows the game speed, so at `speed 40` audio.wav still comes out at normal speed and fits the
  picture once repeated frames are dropped (mpdecimate, then 60 pictures/s). Clip and sound lengths agree; exact lip-sync was not measured.
- `gt5.py skip fp K1 K2 ...` hides up to 8 fragment programs at once.
- Dealership car on a black stage: hide the text and room programs (6D64CA25 439D95DF AEAAE2E9 0ED82805 3890A447), ambient and ambient cube 0.
  The key light is in guest memory: direction 406F4430, diffuse 406F4440, specular 406F4450 (4 floats each); a direct write sticks,
  the scene console is too slow to animate it. Light from +x shows only the outline, swinging to -x lights the car.
- Filming and editing scripts are local (trailer/scripts, not in the repository, like the trailer itself: game content and music).
- The game's recorded effects can be read from the memory of a running game: banks start with `SGXD` (name offset, header size, data size, then chunks
  RGND/SEQD/WAVE/NAME); a WAVE entry is 56 bytes: codec 3 = PS ADPCM, rate at +12, samples +32, size +44, offset +48. gt5prace = 52 race effects, gt5pshop, crowds.
- Long edits: Detent's straight cut drifted by up to 9 frames over 41 clips; joining on frames counted from the start of the song removes it.
## (bp) 2026-12-27: the launcher moves
- `launcher/src/motion.h` = clock, easing, springs and picture layers. GDI+ draws each layer once (photo, map, dial, calendar, icons, a whole sub page); SSE2 loops put them together 60 times a second. 1280x720: mean 5 ms a picture, worst 13 ms. Live: about half of one core on My Page in front, a twelfth on a resting sub page, nothing when minimised, behind another window or while the game runs.
- A sub page is drawn again only when something changed (`g_dirty`, set by repaint()) or still moves (`g_live`, set by glide() and Spring). A new effect inside a page must use those two or set `g_live`, or it freezes half way.
- `--film FILE` runs through every page with a made-up clock and writes raw BGRA pictures plus the time each part took; `--shot` and `--still` have no motion; `--front` animates behind other windows (to measure). Do not tie motion to Windows' own "animation effects" switch: it is off on many gaming PCs, and then nothing moved at all.
- Play: the game starts at once, the 0.9 s animation runs meanwhile, then the window is minimised (`launched()`).
- The launcher's background was the loading tunnel: the game takes that photo 8 s after My Page is built, also when the player had already gone on to a race. A press of a face button or START now drops the waiting photo (pad.cpp -> gpu_mypage_left).

## (bq) 2026-12-27: launcher with the steel GT emblem, controllers and menu music
- Emblem and music come from the player's own disc; the repository has neither. The game writes `data/logo.bmp` during its start screens (present.inc `emblem_flip`: the frames whose only picture is the emblem have at most 4 draws; the lettering's program 439D95DF stays in use, so the draw count decides) and
  `data/music/<disc position>.ac3` (runtime/songs.inc). Without the files the launcher shows its text title and stays silent.
- Songs on the disc: Dolby Digital, 48 kHz stereo, 192 kbit/s, encrypted. The game reads pieces of 0x900 bytes (3 frames) into a ring and decrypts them there; the recorder takes each piece a few reads later. After a hiccup the game reads several pieces at once (0x2400): that is not a new song.
  A song is kept after 60 s in the menus, never during a race, four at most; it takes as long as listening to it.
- The menu playlist in guest memory: count at 402D6050, song numbers (little endian, from 0) at 402D6058. Jazz: 0x15-0x17 (Menu22-24), 0x31-0x33 (GTHD_Menu01-03), 0x34. `gt5.py write` it right after start to hear only those. The idle menu goes into a demo race after a few minutes: press a direction now and then.
- `launcher/src/ac3.h` = small Dolby Digital decoder (mono and stereo), about 500 times faster than real time; against ffmpeg 35-47 dB, the rest is the random dither. `music.h` = player: random order, fades, silent while the game runs or another window is in front. Setting `launchermusic`, M key, Y / triangle.
- `launcher/src/pad.cpp` = XInput plus the game's own reader (pad_hid.inc) for PlayStation, Switch and generic pads. Tests without hardware: xinput.txt / hidtest.txt in the launcher's current folder, like in the game. The prompt at the top right shows the lower face button of the pad in use.

## (br) First public release (2026-12-27)

- The download holds the launcher, gt5p_gpu.dll, gt5p.ini, play.bat and the texts. gt5p.exe stays out: it is translated game code. `sh tools/package.sh v0.1.0 [dll folder]` makes it in dist/, with settings and texts from the last commit (the ini in use is the player's own).
- `sh build_game.sh EMAIN.elf [ghidra folder]` = everything from a fresh clone. Before this the README left out the SPU step (spustatic.py, spugen.py) and how functions.csv is made.
- Ghidra's analyzeHeadless.bat cannot be started from sh when its folder has a space in the name: build_game.sh writes a small .bat and runs that. Language: PowerPC:BE:64:A2ALT-32addr.
## (bs) The launcher builds the game (v0.2.0)

- A player unzips the download, drops the disc image on the launcher and gets a finished gt5p.exe. Nothing has to be installed. EMAIN.elf next to the disc image is found by itself; without it the launcher asks for it.
- `builder/makekit.sh` packs the folder `build` (194 MB, about 80 MB zipped): Python's program and library, clang++ and lld-link with only the 125 headers in use, the translator scripts, the runtime already compiled.
  `builder/build.py` runs there: 162 s on the Ryzen 5 7500F with a PATH that holds only System32, in a folder with a space and an accent.
- Ghidra is no longer needed: the .opd entries plus every `bl` target give the same 37,722 starts as the old functions.csv, and gen/ comes out identical (`ppurecomp.py elf - gen`).
- The sed hooks of build.sh are now `recomp/hooks.py`; it stops with an error when a hook finds nothing to change.
- The launcher runs the builder in a job object: Stop or closing the window ends all compilers, finished objects stay, the next Build goes on. `built.txt` against `version.txt` offers a rebuild after an update; a gt5p.exe without built.txt is left alone.
- Not done on purpose: unlocking EMAIN.SELF, which needs console keys.
- The clean-built exe drove a London race (this was open for v0.1.0).

## (bt) 2026-12-28: launcher waits for EMAIN.elf; trailer in the style of the game's menus
- The launcher does not unlock EMAIN.SELF (that needs the console's keys, which are not part of this project). On the Program page it now looks once a second next to the disc image, in elf/, in PS3_GAME/USRDIR, in Downloads,
  next to itself and next to a dropped EMAIN.SELF (`elf_places`, `elf_appeared`). A file counts when size and date stay the same for a second and nobody writes to it any more; then the build starts by itself.
- Trailer version 5 (local only): grey page names with reflections, icon row, My Page footage, soft fades instead of 3D transitions, less colour in the race shots.

## (bu) 2026-12-28: menu sounds in the launcher; trailer 6
- The game's menu sounds are the bank "gt5psys" (SGXD, PS ADPCM, 44.1 kHz): 0 ok, 1 cursor, 2+3 next, 4+5 return, 6 cancel, 7 disable, 8 select, 9 param. It lies in the heap (0x40000000 and up), not in the first 256 MB: `bank_write` in present.inc
  walks the committed memory and keeps it once as data/menu.sgd, together with the My Page picture. Never commit that file.
- `launcher/src/sounds.h` decodes and plays it (four voices, so quick key presses overlap). Setting `launchersounds`. The first version of the search looked below 0x10000000 only and found nothing.
- Trailer version 6 (local only): titles6.py lays the pages out like the real ones: Dealership (maker at the right, car name with reflection), map with a red dot at the circuit, running clock, button prompt, pointer over the icons. v6.py uses the real cursor sound.
  Rendering needs memory: Pool(6), chunksize 4, and no game at the same time.

## (bv) 2026-12-29: first steps to support the v03.00 disc
- The v01.00 image is lost; the v03.00 image (4.6 GB, PARAM says 01.00, other EMAIN.SELF / GT.VOL / TV.DAT) is in the folder above work/. EMAIN.elf of it: elf3/ (git-excluded, never commit).
- Program layout (code ranges, stubs, table pointer, function descriptors, library table) is now read from the file: ppurecomp.py layout(), boot.cpp elf_places(); gen/toc.txt for ppulocal.py. v01.00 translates to the same 37,722 function bodies.
- `tools/vermatch.py OLD.elf NEW.elf` matches functions by instructions, calls and neighbours: 27,330 of 56,269, 25 of 46 spots named in our code (2 more were setjmp/longjmp, taken from it).
- `recomp/v3build.sh` (needs v3/gen, v3/gen_spu) builds v3/gt5p.exe without hooks. It boots, opens PARAM.SFO and GT.VOL, then the main thread waits for good in an event queue receive (lr 007FEF08; callers 007F62BC, 007FA514, 007D492C=old 69C324).
  v3 imports 565 functions (old 433): new cellSpurs, cellSync, cellGcm, sceNp2, cellSaveData ones among them; stubbed so far seen: cellSync:AA355278, cellGcm:BD100DBC/4524CCCD, sysPrx:96328741.
- Fixed places in the runtime are only used when boot.cpp g_v1 is set. After these changes the v01.00 build compiles and links; it could not be run (no image).

## (bw) 2026-12-29: v03.00 boots, menus work, races run
- Startup hang: v03.00 creates its job chains with `_cellSpursJobChainAttributeInitialize` / `cellSpursCreateJobChainWithAttribute` / `cellSpursRunJobChain` (added to spurs.cpp).
- Its jobs take their work area from job context +32 (size = descriptor u16 at +30); without it they overwrote their own code (stop 0 at pc 307C). Set only for !g_v1.
- Its compiler writes switches with `lwax`: ppurecomp.py find_jump_table accepts it.
- hle_names.cpp: the count is now sizeof-based (a fixed 433 cut off added names).
- Checked live: online agreement page, My Page, Arcade, High Speed Ring race with 16 cars at 1440p with the user's ini, 49-60 fps while driving.
  The row's start position differs per boot (News asks for PSN sign-in), so read a screenshot between presses. gt5.py page/goto/car/script and all hooks are NOT active on v03.00 yet.
- Play: recomp/v3/play-v03.bat (git-excluded folder); saves in recomp/v3/run/data.

## (bx) 2026-12-29: the command tools work on v03.00
- The tools keep naming v01.00 addresses; runtime/script.inc translates them (SC_MAP) both ways. natives.table('v3') builds the same function names from v3/gen (recomp/v3/natives.txt); jump.call picks by `script v`.
- Spots were matched by the names they are registered under, then by instruction shape (7E7370 -> A71A40, 7E6B68 -> A72130) and calls (12D3F0 -> 075D88, the one hook hooks.py adds for v03.00).
- A number argument is built by hand there (table 01252E30, value at +0x1C). The download gadget overlay no longer replaces the page name.
- A menu step redraws a second two-item list in the same frames: spawn.py reads only the first list's calls.
- Tested: pages, goto DealerSelectRoot, `gt5.py car f2007`, spawn.py race london (driving in 25 s), MCP --selftest. Not tested: other cars/tracks, demo/leave paths. The driving features (hooks) are still off on v03.00.
- Use on a running game: GT5_PID=<pid>; for car/race also SPAWN_DIR=RACE_DIR=<folder whose pid.txt holds that pid>.

## (by) v03.00: driving, race rate, My Page and speed hooks; where the London start loses time
- runtime/v3map.h: `v3_at(v1 address)` for data and the few functions called by address. hooks.py V3 map carries the function hooks; the two in-function hooks that have no v01.00 twin pattern are added there (00BA9B90 yield at L_00BA9C10, 009135C0 sleep at L_00913650).
- Works on v03.00: driving features (tyre/brake heat, grip, vibration logs), above-60 race rate, My Page calendar/clock/map/cities (map object's set method is at +0x80, not +0x78; script tables 01263260/01263588/01263560). NOT working: the temperature stays "---". 004EF088 (show clock) has no confirmed twin.
- Method: recomp/v3/find.py (function twins), data.py/mapdata.py (data addresses by dataflow), call.py. git-excluded.
- Speed, London start: (1) rt_thread_note searched a list on every system call: ~50 % of one game thread (both versions; fixed with a slot cache); (2) worker wait 00BA9B90 had no yield; (3) 009135C0 is a queue poller that never sleeps and took a whole core. Measure: recomp/v3/lonm.sh label [options] (T=1 = timeline), recomp/v3/sym.py = profile by source line (build writes v3/gt5p.pdb). Effects off does not remove the dips: processor-limited.
- **The big one:** worker code the static SPU scan does not reach ran in the interpreter on v03.00 (London start 20-25 fps; with it compiled about 50). `--spurec` finds it; tools/spuextra.py turns a recording into recomp/spu_<entry>.txt (place, address, length: no game code), which spustatic.py reads. A new game version: record all six tracks, then run spuextra.
- Player side: makekit.sh adds lib_01292000 (gcm built with the v03.00 names) and the list; build.py picks it by the ELF entry. Launcher known.h holds both releases (v03.00 PARAM.SFO: APP_VER 01.00, VERSION 03.00). Player-style build of v03.00: 335 s on 12 threads, raced, same speed. Not published as a release.

## v03.00 save, 100% (2026-12-29)
- The v03.00 save is data/savedata/BCES00104-GAME-/GAME_P2.DAT (it also reads an old GAME.DAT). Same encryption; the tree has a 2-byte header `0d 00` and no table of type names (savetree.py HEAD3). `events` and `events_1st` (64 each); `can_you_try_race_s` and `no_entry_event_yet` sit under user_profile.
- Car blocks are the same 1216 bytes; 75 cars (new: 1445 Ferrari California, 1446 Lotus Evora, 1447 GT by Citroen). Scripts: recomp/v3/savedec.py, extracars.py, savebuild.py (test folder recomp/v3/savetest; save backups recomp/v3/save-backup-*).
- A save without the agreement answered opens BootProject::AgreementRoot: that is the user's to accept.

## LAN play is in the program (2026-12-29, probe recomp/v3/lanprobe.py)
- v03.00 has beginSearchLAN, searchLAN, finishSearchLAN, endSearchLAN, getSearchedLANNumber, getSearchedLANGameInfo (object 480158), setUseLAN / isLAN, buildRace / joinRace with is_lan. No menu leads to them.
- Called through jump.call they run without a crash. isNetworkAdaptorAvailable = 1, isCableConnected = 0, initializeNetwork = 0: the port's cellNetCtlGetState says "not connected", so no socket is ever opened.
- Next steps: (1) --lan: cellNetCtl reports connected with the PC's address; (2) sys_net socket calls on Winsock (broadcast allowed); (3) two games on one PC: buildRace with is_lan on one, search on the other; (4) over the internet: a virtual LAN program, no server needed.

## v03.00 start speed, what did not help (2026-12-29, London, user's settings, recomp/v3/lonm.sh)
- Seconds 6-14 of the start drop to 35-48 fps; before and after them 55-75. Single runs differ by up to 8 fps mean: alternate at least three.
- Thread priority (game + RSX threads above normal): 51.5 vs 52.1 without. Removed again. --spupark=2: much worse (39.4).
- Races held at 60 (--maxfps=60): the dip stays (41-46), so it is not the automatic 75-step rate. Effects and textures off: mean 49.6, also not the cause.
- Still open: the work of those seconds itself (about 1800 draws, 13 ms of drawing per frame on the RSX thread).
- Filmed all six tracks (recomp/v3/filmtracks.py): no broken geometry, missing textures or flicker seen. Fuji is `new_fisco` for spawn.race.

## Texture pack with cars and menus, capped (2026-12-29)
- Cars and menus exported with recomp/v3/texcars.py (showroom, one game). texpack.py: nothing made larger than TOPSIZE=1024 (baked shadows 2048).
- texsrc/all.pak: 3092 textures, 2.06 GB (before: 1646, 3.49 GB, tracks only). Installed in recomp/v3 and release; old ones kept as texpack.old.pak.
- Checked: HSR and London races filmed, four showroom cars, My Page.
- gt5 shot paths with spaces must go through gt5.shot(), not gt5.cmd('shot ...').

## Weak PCs (2026-12-29)
- CORRECTION: the "quarter-millisecond nap fixes the 4-thread start" result was FALSE and is reverted. The runs that looked fixed never reached a race (they timed the main menu, ~920 draws a frame; a London start has 1700-2400). Verified runs: nap 37.8/37.8 vs Sleep(1) 37.4 mean, both 15-18 fps for 8 s.
- --cores=4 on this PC is 2 physical cores (hyper-threads). 8 threads holds 46-60 through the same start. The collapse is a dual-core problem and is still open.
- ALWAYS check `gt5.py page` is OnboardMeterRoot before trusting a timing (recomp/v3/lonm.sh now prints NOT VALID otherwise): spawn.py race fails often and silently.
- PGO tried (-fprofile-generate, a race on each of the six tracks): no gain (4 threads, unverified runs: 34.6 vs 37.1). Removed. It needed profile.lib plus __chkstk / __security_cookie by hand.
- Launcher presets now set 16 keys; the first set-up applies the preset suggested for the PC (ini preset_auto=1). Low: upscaled textures, grade and sharp scaling stay, costly effects off, 60 fps race rate.
- Quiet PC, own settings, verified London starts, 12 threads: mean 61.5/60.1, dips to 43-46 for about 7 s, 77-82 once the pack spreads.
- Card work on Low in a race: ~13 million cycles a picture (util x clock / fps, rough). Half-height scene (GT5P_NOSSY without --ssy) changed nothing (13.2 vs 13.4). Menu scenes give very different numbers: compare races only.
- reflex=2 (the shipped default until now) cost speed: own settings, verified London starts, mean 60.7/60.9 -> 67.4/66.5/66.2 with reflex=0, after the start 82 -> 100. No visual change. Default now 0. Single options that gave less: dxr=1 (61.9/60.7), motionblur=0 (63.3), dlss=2 (67.3, but lower picture and dips to 38).
