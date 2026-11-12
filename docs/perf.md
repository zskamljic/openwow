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
