# Performance log

Compare openwow against the original client on fixed scenes. Record: date, commit, scene and camera,
resolution, settings, and for both clients avg/p1/p99 frame time and CPU/GPU time.

| Date | Commit | Scene | Original (avg / p99 ms) | openwow (avg / p99 ms) | Notes |
|---|---|---|---|---|---|
| 2026-10-11 | T-0034 | Northshire (-8990,-100,95) yaw -40, 9 tiles: terrain, 27 WMOs, 13 564 doodads | not yet measured | 620 fps uncapped (1.6 ms avg), 1920×1080, RTX 2070, release | one draw per batch per instance, distance culling only |
