# Frame rate caps: maxFPS and maxFPSBk

How the original paces its main loop, and how openwow does the same (T-0254).

## The original

- CVars `maxFPS` ("Set FPS limit", default 200) and `maxFPSBk` ("Set background FPS limit", default 30), registered
  in 0x0076A630. Their handlers (0x00769830, 0x00769860) turn a value of 1..7 into 8 and store it through two
  setters (0x00681770 -> `0x00C5DF7C`, 0x00681790 -> `0x00C5DF74`).
- 0x006836D0 (called by each Gx device right after it presents, e.g. the OpenGL device's swap at 0x0069E220):
  ```c
  cap = maxFPS ? maxFPS : UINT_MAX;
  bk  = maxFPSBk ? maxFPSBk : UINT_MAX;
  if (!device->active /* +0xF64 */ && bk <= cap) cap = bk;
  if (cap < 9) cap = 8; else if (cap == UINT_MAX) return;
  now = OsGetAsyncTimeMs();
  if ((unsigned)(g_nextFrameMs - now) < 1000) { OsSleep(g_nextFrameMs - now); now = OsGetAsyncTimeMs(); }
  g_nextFrameMs /* 0x00C60308 */ = now + 1000 / cap;
  ```
  So the wait is measured from when the loop last woke, in whole milliseconds (200 fps is 5 ms, 30 fps is 33 ms),
  and a deadline a second or more away is not waited for. `+0xF64` is read as "the window is active" (unverified:
  it chooses the background cap).

## openwow

- `ow::app::FrameLimiter` (src/app/include/ow/app/frame_clock.hpp) is that function; `pace()` in src/app/main.cpp
  calls it after each frame. "Background" is: no keyboard focus, or covered (`SDL_WINDOW_OCCLUDED`), or minimised.
- `--max-fps N` and `--max-fps-bk N` set the two CVars. `--novsync` sets both to 0 unless they are given: it is the
  as-fast-as-it-goes mode `--stats` and unattended `--frames` recipes were written for.
- With vsync (FIFO) a compositor that thinks the window is hidden hands out a swapchain image about once a second,
  and waiting for it held the whole client (logic, movement, network) at 1 fps. In the background
  `gx::Renderer::setNonBlocking` makes `renderFrame` acquire with a zero timeout and skip the frame when no image is
  free; the loop keeps its 30 fps. A pending `--screenshot` still waits for its image.
- `-v` prints both rates when they differ: `30.3 fps, 1.0 drawn` is a covered window (measured 2026-10-28 under
  Wayland, a 1280x720 window under a 2560x1400 one; it was `1.0 fps` before).
