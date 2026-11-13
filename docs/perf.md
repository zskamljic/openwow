# Performance log

Compare openwow against the original client on fixed scenes. Record: date, commit, scene and camera,
resolution, settings, and for both clients avg/p1/p99 frame time and CPU/GPU time.

| Date | Commit | Scene | Original (avg / p99 ms) | openwow (avg / p99 ms) | Notes |
|---|---|---|---|---|---|
| 2026-10-11 | T-0034 | Northshire (-8990,-100,95) yaw -40, 9 tiles: terrain, 27 WMOs, 13 564 doodads | not yet measured | 620 fps uncapped (1.6 ms avg), 1920×1080, RTX 2070, release | one draw per batch per instance, distance culling only |
| 2026-10-12 | T-0036 before culling | Northshire (-8990,-100,95) yaw -40, 9 tiles | not yet measured | 1.76 / p99 2.82 | release, 1920×1080, RTX 2070, `--novsync --stats --frames 600` |
| 2026-10-12 | T-0036 before culling | Stormwind canal (-8740,740,109.7) yaw 180 | not yet measured | 2.28 / p99 3.15 | same |
| 2026-10-12 | T-0036 before culling | Ironforge forge (-4890,-1000,519.6) yaw 315 | not yet measured | 2.42 / p99 6.22 | same |
| 2026-10-12 | T-0036 | Northshire, same camera | not yet measured | 0.80 / p99 1.70 | frustum culling per terrain chunk, WMO instance + group, M2 instance |
| 2026-10-12 | T-0036 | Stormwind canal, same camera | not yet measured | 0.72 / p99 1.14 | same |
| 2026-10-12 | T-0036 | Ironforge forge, same camera | not yet measured | 0.43 / p99 0.89 | same |
| 2026-10-12 | T-0036 | streaming: `--pos -8950 -132 200 --yaw 0 --fly 200`, 1280×720 | not yet measured | 1.18 / p99 1.91, max 24.5 | worst tile add 23 ms (new WMOs + Crystal Lake liquid textures) after worker prefetch; 88 ms before |
| 2026-10-12 | T-0037 | Northshire, same camera (release) | not yet measured | 0.55 / p99 1.38 | animated M2s; culling once per frame in M2Renderer::prepare instead of per pass |
| 2026-10-12 | T-0037 | Stormwind canal, same camera (release) | not yet measured | 0.73 / p99 1.07 | same |
| 2026-11-12 | 70fe3bb (before T-0386) | online, Owtwo at Undercity (1600,240,-40), 6 tiles, 13 WMOs, 5045 doodads, FrameXML UI | not yet measured | release 4.60 / p99 6.02, max 6.91; debug 192.66 / p99 234.65 | `--login owtest:owtest --char Owtwo --novsync --no-validate --stats --frames 900`, RTX 2070; debug: 78% in M2Renderer::floorBelow's walk over every doodad (ObjectPresenter::unitPose's ground snap per unit) |
| 2026-11-12 | T-0386 | same | not yet measured | release 2.36 / p99 6.15 and 2.12 / p99 2.83 (two runs); debug 40.54 / p99 109.37 | M2 floor and collision queries through SphereGrid (32-yard cells); debug's rest is -O0: bone matrices 27%, WMO BSP floor 12%, camera collision 10% |
| 2026-11-12 | T-0385 before | online, Owtwo idle at Goldshire (-9472,214), 9 tiles, 38 WMOs, 16770 doodads, FrameXML UI | not yet measured | release 6.65 / p99 11.82, max 18.12 over 40 000 frames; 399 fps at the start, 90 at the end | `--login owtest:owtest --char Owtwo --novsync --no-validate --stats --frames 40000 -v`; GameUi::update copied the Lua VM's error list every frame, and T-0362's errors add 3 a frame |
| 2026-11-12 | T-0385 | same | not yet measured | release 1.47 / p99 2.08, max 2.98; flat ~670 fps | the list by reference |
| 2026-11-12 | T-0385 | online, Owtwo idle at Northshire (-8949,-132), 8 tiles, 26 WMOs, 12492 doodads | not yet measured | release 1.59 / p99 2.39, max 3.07; debug 16.68 / p99 20.88, max 22.15 | debug 400 frames; still the copy (no spikes idle) |
| 2026-11-12 | T-0385 | online, Owtwo idle at Goldshire | not yet measured | debug 14.72 / p99 17.89, max 18.58 | after the copy fix, 600 frames |
| 2026-11-12 | T-0385 | online, Owtwo idle at Stormwind trade district (-8833,628), 9 tiles, 38 WMOs, 10077 doodads | not yet measured | release 2.32 / p99 3.32, max 4.05; debug 25.29 / p99 28.19, max 28.66 | 3000 / 500 frames |
| 2026-11-12 | T-0385 | flying Northshire -> Goldshire (`--say ".gm fly on" --yell ".modify speed all 8" --face 159 --keys "3+jump 6-jump 6+forward 40-forward" --frames 9000`) | not yet measured | release 2.97 / p99 4.47, max 69.48 | every frame over 33 ms: ObjectPresenter::sync showing 3-8 new units (42-66 ms), T-0398 |
| 2026-11-12 | T-0385 | walking in Stormwind (`--face 200 --yell ".modify speed all 6" --keys "3+forward 45-forward" --frames 1800`) | not yet measured | debug 26.83 / p99 39.36, max 58.62 | max: a unit spawn (publish 35.9 ms); 33-43 ms frames: player+world 6-13 (WMO collision at -O0), render 18-21, publish 6.5 a frame (T-0387) |
| 2026-11-12 | 7d26168 (before T-0399) | online, Owtwo idle in Stormwind (-8883,633), 8 tiles, 26 WMOs, 9583 doodads, FrameXML UI | not yet measured | release 1.21 / p99 1.98, max 4.21; again 1.46 / p99 2.19, max 3.02 | `--login owtest:owtest --char Owtwo --novsync --no-validate --stats --frames 5000`; FrameScript::update looked up "OnUpdate" in every frame's script list each frame (~20% of the main thread in the T-0385 profile) |
| 2026-11-12 | T-0399 | same | not yet measured | release 1.09 / p99 1.85, max 2.96; again 1.03 / p99 1.57, max 2.30 | the update visits only FrameRegistry::updating(), the frames with an OnUpdate handler; runs alternated with the one above |
| 2026-11-12 | e16497e (before T-0398) | online, Owtwo teleported Northshire -> Goldshire, ~105 units shown at once | not yet measured | release max 55.23, 42.38, 45.71 (three runs; avg 1.6 / p99 2.3) | `tools/server.sh cmd 'tele name Owtwo $home'`, then `--login owtest:owtest --char Owtwo --novsync --no-validate --stats --command-after 4 ".tele goldshire" --frames 15000`; the slow frame is publish 40-45 ms: ObjectPresenter::sync adding the units on the main thread. Prof build (timers per unit): 350 ms in one frame for 173 adds, BLP decode 65%, M2 prepare 25%, GPU upload 10% |
| 2026-11-12 | T-0398 | same | not yet measured | release max 14.71, 14.64, 15.50 (three runs; avg 1.3-1.5 / p99 2.0-2.2), no frame over 33 ms | World::requestUnit: a worker prepares each unit's model, textures and body; the unit shows from the frame they are ready. The T-0385 flight row no longer spikes before or after (it flies ~230 yards now): release max 10.80 before, 10.20 after (`--frames 45000`) |
| 2026-11-13 | 522c096 (before T-0377) | online, Owtwo ghost at Azeroth graveyard (1773, 769, 56), 9 tiles, 31 WMOs, 8990 doodads, 52 known spells; TargetFrame + BuffFrame explicitly shown | not yet measured | release avg 1.29 / p99 2.84, max 5.27 over 4,992 frames | `--login owtest:owtest --char Owtwo --novsync --no-validate --stats --lua-after 1 "TargetFrame:Show(); BuffFrame:Show()" --frames 5000`; one run, whole-frame timing |
| 2026-11-13 | T-0377 | same | not yet measured | release avg 0.81 / p99 1.57, max 2.19 over 5,000 frames | same command and settings; one run, whole-frame timing; indicative only, not an isolated aura-query profile |

`--stats` also logs each frame over 33 ms with its time per phase (`slow frame N: ... server, player+world,
publish, hud, framexml, render, report, untimed`; T-0385). For call stacks, build a frame-pointer profile build
(release has none, so `perf record -g` and even `--call-graph dwarf` come back empty):
`cmake --preset release -B build/prof -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_FLAGS="-fno-omit-frame-pointer -mno-omit-leaf-frame-pointer"`,
`cmake --build build/prof --target openwow`, `perf record -F 1999 -g -o run.perf -- build/prof/src/app/openwow ...`,
and `perf script -i run.perf --comm openwow -F ip,sym,srcline --no-inline` for the source line of a caller.
