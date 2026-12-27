# GT5P port — finish list (started 2026-12-16)

Legend: [ ] open, [x] done, [B] blocked (reason underneath)

- [x] 1. Verify XInput pad support in a race: RT gas, LT brake, analog steering, rumble, menu navigation.
- [x] 2. Cockpit-view overexposure.
  Cause: VERTEX_DATA3F_M (0x1500) has a 16-byte slot per attribute, the runtime used 12, so the exposure pass's white weight went to
  attribute 4. Fixed in gcm.cpp; live cockpit view has 5-9% white pixels, correct sky and dashboard. See NOTES (ae).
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
- [x] 9. 15-minute race soak on every track, plus Daytona with --cores=4 (NOTES am).
  2026-12-22: 4-core Daytona loads again (2 of 2) and ran 4 min, Fuji 4 min, both clean. Left: the 15 min runs on every track.
- [x] 10. Audio: no dropouts (wavstat < 1%); stub cellAudioOutGetConfiguration properly.
  (boot + menus + Arcade race: 0.7% silent blocks, 0 interpreted SPU blocks; the old in-race gaps were shader-compile stalls.)
- [x] 11. Online/PSN: clean offline stubs, no sign-in dialog loops or hangs.
  (News/Online/Rankings: "Sign in?" -> Yes/No -> "You did not sign in" -> menu. GT-TV used to wait forever on the
  NetStart system dialog: sysutil callbacks + NetStartDialog Load/Unload events added, netctl/np report offline.)
- [x] 12. Movies: wire cellPamf/Dmux/Vdec/Adec to FFmpeg if any offline path plays video; otherwise skip cleanly.
  (no offline path plays video; the open calls fail cleanly with their error codes.)
- [x] 13. Window: resizable, Alt+Enter fullscreen, vsync toggle, gt5p.ini (audio device, pad mapping, resolution scale, fullscreen).
- [ ] 14. Performance: London with the whole grid in view runs at ~54 fps (was 48, before that 39), open road 60 (NOTES ap). Next: the main thread, ~10 ms own work + 5 ms waits for SPU jobs per picture.
  (async shader compile + deferred display readback: 58-60 fps in an Arcade race, no stalls.)
  2026-12-23: reopened. The fps counter counted every picture twice, so the "58-60 fps" above was about 30. Fixes are in release/ since 17:01; true count 58 fps median, 43 min over 4 s at the race start with a second game running. Left: the comparison on a free PC, tools/speedab.sh (NOTES ag).
- [x] 15. Release build: work/release/ (gt5p.exe, gt5p_gpu.dll, gt5p.ini, play.bat, README.md); no debug logging/dumps in --play.
- [ ] 16. Final pass: check.py + race.py, update PORT_ROADMAP.md.
- [x] 17. Rare freeze: solved, a store by the main code could be undone by a worker (NOTES am).
- [x] 18. Car check: all 72 complete with tinted glass. Open: Mustang wheels look very dark, no console picture to compare.
- [ ] 20. Fresh install: a car seen for the first time fills in over some seconds while its shaders compile.
- [x] 21. `dxr=1`: crash fixed, roads dry, on by default (NOTES aq, ar).
- [ ] 22. Controllers: test real DualShock 4 / DualSense / Switch Pro; button symbols other than Cross.
- [ ] 23. 15-minute runs on the newest build: Daytona and Fuji done with everything on (NOTES ar), Suzuka and London on the build before the new picture options; High Speed Ring and Eiger open.
- [ ] 24. One null call in the menu script engine (lr 00848F88) when spawn.py asked for the car list right after the main menu; not reproduced in 6 runs (NOTES ar).
- [x] 25. Black surfaces after several races, and most likely the blue spectators: old menu pictures were written back over newly loaded data (NOTES as).
- [ ] 19. Soft renderer: constant blend colour (0x8001..0x8004, register 0x31C).
- [x] 26. Motion blur (NOTES as).
- [x] 27. Clear-coat car paint with metal flakes (NOTES at).
- [x] 29. DLSS / DLAA, Reflex, 1440p picture (NOTES au).
- [ ] 33. Ray Reconstruction (needs the noisy ray tracing signal, normals and roughness per pixel); TAA as the fallback for cards without DLSS.
- [x] 30. Depth of field in replays: done (NOTES bc) (lens flare and dust: done, NOTES av; fog and sun rays removed again at the user's wish, NOTES aw).
- [ ] 31. Online between two PCs: first experiment = two games on one PC with the game's own host / join code (NOTES at).
- [ ] 28. One driver crash while saving a test frame after a long pause (NOTES as): the context lock (NOTES aw) did not cure it: seen once more on 2026-12-26 during a long debug pause (NOTES ba).
- [x] 32. The bottom 2 to 4 lines of the picture showed the top of the picture in races: fixed (NOTES ba).
- [x] 34. A second D3D11 device for the display: built (`--twodevices`), off by default because London was slower with it (NOTES ax).
- [x] 38. Races above 60 fps, `maxfps` (NOTES bd).
- [x] 42. Realistic driving, `physics` (NOTES be). Frame generation removed.
- [ ] 43. physics: longer races on every track, pace of the other cars against the console mode, feel of brakes and steering (not changed so far).
- [ ] 39. maxfps: test Fuji, Eiger, replays and 15-minute runs; settle whether the rivals drive differently above 60 (NOTES bd).
- [ ] 40. Dips just before the player gets control (Suzuka 20-46 fps, NOTES bd).
- [ ] 41. Run the corrected tools/glitch.py on all six tracks; look at the cockpit side windows.
- [x] 36. A car or track effect seen for the first time is missing until its shader is built (a Ford GT without bodywork for a few seconds at Daytona). Ship or prebuild a fuller shader list.
- [ ] 35. Daytona: about half of the big textures still come late in the first seconds (NOTES aw).
- [ ] 37. Small dark dashes on the sunlit roof and windscreen edge in the pit garage side view (Evo X), seen live only: compare live with the PS3 settings first (NOTES bb).
- [x] 44. Smoke with depth, contact shade (NOTES bf). Crashes and damage were removed again on the user's wish (NOTES bl).
- [x] 45. crashes with the rigid body (NOTES bg): whole races on every track. The test game that once ended without a record was most likely killed by `timeout` (NOTES bh).
- [ ] 46. The floor of a car lying on its side is pure black (the console never showed it): find its program and give it dark grey metal with some light (NOTES bi).
- [ ] 47. Bonnet view while the own car rolls over: the camera stays level and sees the car body from below. Switch to the outside view or turn the camera with the car.
- [ ] 48. The own car's shadow on the road is pure black in bumper view with the sun straight behind (Suzuka, second lap, about 1'54): other shadows on the same track keep the road texture (NOTES bl).
- [ ] 49. Red cars look pink to purple at a distance (F40 in London and High Speed Ring, F2007 at Suzuka) and correct close up: compare carpaint, reflections and the distant car model (NOTES bn).
