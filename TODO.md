# GT5P port — finish list (started 2026-12-16)

Legend: [ ] open, [x] done, [B] blocked (reason underneath)

- [x] 1. Verify XInput pad support in a race: RT gas, LT brake, analog steering, rumble, menu navigation.
- [B] 2. Cockpit-view overexposure: luminance weight COL0 = 0.101 (NOTES y). Trace who writes it and fix.
  Blocked: the weight is the attr-3 register (VS o1 = v3, not supplied inline), set to 26/255 for an earlier fill draw and
  inherited; with the same command stream the hardware would see the same value. Three fixes tried (default COL0, array
  latch, emitter trace), none right. See NOTES (aa). Exterior views are correctly exposed.
- [x] 3. 2P Battle split screen: the 3D view is black.
- [x] 4. Magenta reflections on the C4 in the Kyoto menu.
- [x] 5. Dark dealership cars. (Acura lot + NSX showroom render normally after the (aa) texture-format work.)
- [x] 6. Lamp-sign outline and the cyan Ahrweiler sky patch. (alpha-to-coverage, AA control 0x1D7C bit 4)
- [x] 7. Dark checker pattern on the High Speed Ring asphalt.
  The strong pattern was the lost sRGB/out32 state (see NOTES ab). What remains is mild light/dark asphalt tiles: same in the
  soft renderer, tiles differ only in vertex attr 14 (x = 0 vs 1) and their per-tile map, so it is the game's own data.
- [x] 8. Every menu mode reachable without a crash: Arcade, Event races (S/A/B/C), Time Trial, Drift, dealerships, garage, options, replays, save/load across restarts.
  (Arcade single race, Time Trial (HSR), Drift Trial (Fuji), Event C-1 race + pause/restart/exit, replay watch + Save Replay,
  Replay theater, Garage, Options, Dealerships, game Save, reload after restart (credits/car/replay kept) all work.
  Classes B/A/S are locked by the game until all Class C trophies are won: its own "cannot compete" dialog shows.
  race.py now handles a saved game (attract screen instead of the tip dialog).)
- [B] 9. 15-minute race soak on every track, plus a --cores=4 run; root-cause the 4-core FIFO desync.
- [x] 10. Audio: no dropouts (wavstat < 1%); stub cellAudioOutGetConfiguration properly.
  (boot + menus + Arcade race: 0.7% silent blocks, 0 interpreted SPU blocks; the old in-race gaps were shader-compile stalls.)
- [x] 11. Online/PSN: clean offline stubs, no sign-in dialog loops or hangs.
  (News/Online/Rankings: "Sign in?" -> Yes/No -> "You did not sign in" -> menu. GT-TV used to wait forever on the
  NetStart system dialog: sysutil callbacks + NetStartDialog Load/Unload events added, netctl/np report offline.)
- [x] 12. Movies: wire cellPamf/Dmux/Vdec/Adec to FFmpeg if any offline path plays video; otherwise skip cleanly.
  (no offline path plays video; the open calls fail cleanly with their error codes.)
- [x] 13. Window: resizable, Alt+Enter fullscreen, vsync toggle, gt5p.ini (audio device, pad mapping, resolution scale, fullscreen).
- [x] 14. Performance: steady 60 fps in races; profile with --prof, fix top hotspots.
  (async shader compile + deferred display readback: 58-60 fps in an Arcade race, no stalls.)
- [ ] 15. Release build: work/release/ (gt5p.exe, gt5p_gpu.dll, gt5p.ini, play.bat, README.md); no debug logging/dumps in --play.
- [ ] 16. Final pass: check.py + race.py, update PORT_ROADMAP.md.
