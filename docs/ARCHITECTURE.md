# Architecture

## Strategy: hybrid

The original client is our **specification**. We use it in two ways:

1. **Native client (the product).** A fresh C++23 engine, built subsystem by subsystem. Each subsystem
   is designed from what we learn about the original (reverse engineering, plus public documentation),
   and is then checked against the original.
2. **Hook track (instrumentation and in-place verification).** `hook/` builds a 32-bit Windows DLL and
   a launcher with mingw. The launcher starts the original `Wow.exe` under Wine and injects the DLL.
   Nothing is written into the client directory. The DLL can:
   - trace: log packets (before encryption), Lua API calls, CVar reads, file opens and selected functions;
   - capture: dump D3D9 frames for visual comparison, and dump in-memory structures;
   - replace: detour a *pure-logic* original function (formulas, parsers, lookups) to a build of our
     code, so we can check it inside the real game. The replacement code is our cross-compiled module
     code behind a thin adapter. Our modules must not depend on the original's memory layouts.

   Rendering, the object model and other layout-heavy subsystems are **not** swapped in-process.
   Doing so would tie the new code to 32-bit MSVC layouts and D3D9.

## Process model and threading (target)

- Main thread: OS events (SDL3), input, game simulation tick, UI (Lua is single-threaded, like the original).
- Render thread: records Vulkan command buffers from a per-frame immutable snapshot.
- Loader pool: async file I/O plus decode (MPQ → BLP/M2/WMO/ADT parse → GPU upload staging).
- Network thread: socket I/O, header crypto; delivers decoded packets to the main thread through a queue.
- Audio: SDL3 audio stream fed by our mixer.

## Module map

| Module | Path | Purpose | Original counterpart |
|---|---|---|---|
| core | `src/core` | logging, asserts, memory, time, threading, CVars, config (`WTF/Config.wtf`) | Storm (S*), `CVar`, `OsTime` |
| vfs | `src/vfs` | MPQ chain, path normalisation | `SFile*` (Storm) |
| db | `src/db` | DBC/DB2 loading, typed record schemas for 12340 | `WowClientDB<T>` |
| formats | `src/formats` | BLP, M2/skin/anim, WMO, ADT/WDT/WDL, ZMP, LIT … parsers | `CMap`, `CM2Model`, … |
| net | `src/net` | auth (SRP6 / grunt), realm list, world socket, packet buffers | `ClientConnection`, `NetClient`, `CDataStore` |
| gx | `src/gx` | rendering abstraction plus Vulkan backend, shaders | `CGxDevice` |
| world | `src/world` | map streaming, terrain, liquids, sky/lighting, culling; what units walk on (`world::WmoCollision`, `M2Collision`, `TerrainCollision` in `scene_collision.hpp`: no GPU, so tests load real models) | `CWorld`, `CMap`, `CMapArea`, `CMapChunk` |
| model | `src/model` | M2 animation, particles, ribbons, attachments | `CM2Model`, `CM2Shared` |
| object | `src/object` | object manager, update fields, units/players/gameobjects | `ClntObjMgr`, `CGObject_C`, `CGUnit_C`, … |
| ui | `src/ui` | widget engine (frames, textures, fontstrings …), FrameXML/GlueXML loader, layout; plus the interim `Draw2d`/`Font`/`TextField` 2D layer (`ow::gx` + FreeType) the front end uses | `CSimpleFrame`, `CLayoutFrame`, `CSimpleTop` |
| script | `src/script` | Lua 5.1 (WoW-patched) VM, Lua API bindings, events, taint/secure | `FrameScript_*` |
| audio | `src/audio` | sound kits, music, ambience, 3D positional mixing | `SI3` (FMOD wrapper) |
| game | `src/game` | spells, movement, camera, input bindings, combat log, chat … | `CGGameUI`, `CGPlayer_C`, `Spell_C`, … |
| app | `src/app` | the `openwow` executable: glue screens → world; its testable parts (`ow::app::LookResolver`: appearance resolution; `ow::app::targeting`: pick ray, Tab targeting) are the `ow_app` library | `ClientServices`, `CGlueMgr` |
| tools | `src/tools` | `owtool` and other developer tools | |

Each module is a static library `ow_<module>`, alias `ow::<module>`, with public headers in
`src/<module>/include/ow/<module>/`. A module may only depend on modules above it in this table,
roughly speaking. Keep the graph acyclic.

## Dependencies

| Library | Use | Source |
|---|---|---|
| SDL3 | window, input, audio device, gamepad | system |
| Vulkan (Vulkan-Headers incl. Vulkan-Hpp `vk::raii`, VMA) | renderer; the loader is loaded at runtime, nothing links libvulkan | `openwow_fetch` (pinned) |
| StormLib | MPQ reading | FetchContent (pinned) |
| Lua 5.1.5 | UI scripting; WoW modifies it (taint, `bit` lib, extra string functions) | vendored in `third_party/lua51` (patched) |
| FreeType | font rendering (the original also uses FreeType) | system |
| Expat | UI XML (FrameXML/GlueXML); the original parses with Expat too, so XML errors match | system |
| zlib, bzip2 | MPQ decompression | system |
| OpenSSL (libcrypto) | SRP6 bignums, SHA1, HMAC, RC4 | system |
| doctest | unit tests | FetchContent |

Pinned dependencies go through `openwow_fetch(name url tag)` (`cmake/FetchShared.cmake`). Sources are cloned once into
`~/.cache/openwow-deps/src/<name>-<tag>` and shared by all worktrees, while **builds stay in each build directory**
(sharing FetchContent build dirs made concurrent builds race).

Policy: prefer small, well-maintained, permissively licensed libraries. Ask the user before adding a
heavyweight one. No license has been chosen for openwow yet, so **don't copy code from other
projects**. Using libraries is fine.

## Error policy

**Nothing throws across a module boundary.** A function that can fail returns `std::expected<T, E>`
(or `std::optional` where the reason doesn't matter), and the caller decides. Two reasons, both
learned the hard way:

- A throw that escapes a frame is `std::terminate`. `world::detail` constructs a `gx::Buffer`
  *inside draw submission* (`detail.cpp`, the per-frame ground-clutter instance buffer), and VRAM
  exhaustion is reachable — the texture and model caches do not release anything yet (T-0053).
  A client that dies mid-frame because it ran out of VRAM is a much worse outcome than a frame that
  logs an error and skips a doodad.
- Exception-based control flow through the tile loader thread and the network thread turns one bad
  packet into a crash rather than a rejected parse.

Concretely:

| Case | Rule |
|---|---|
| Our own failures (allocation, parse, malformed input) | `std::expected`. A constructor that can fail becomes `static create(...) -> std::expected<Self, std::string>`. **A failing constructor is a factory, never a `log::error` + `return`**: the object would survive half-built and be indexed out of bounds on the next frame (that was T-0086). |
| Bad command-line or config text | `std::from_chars` via the `ow::core` argument helpers. **Never `std::stoi`/`stof`/`sscanf`/`atoi`**: they throw on bad input, and a typo in `--pos` should print usage, not abort. |
| Vulkan (`vk::raii::*`, driver errors) | Still throws `vk::SystemError` — the exception carries the full `VkResult` and the alternative is a checked result at every Vulkan call, which is a far larger and riskier change. Caught at the **documented boundaries** below. |
| Unrecoverable | `std::abort` with a message is better than unwinding through a frame. Reserve it for invariant violations. |

**The three boundaries where `vk::SystemError` is caught**, and nowhere else:

1. Device/instance creation (`gx::Device::create`) — returns `std::expected`, already the case.
2. `gx::Renderer::renderFrame` — returns `std::expected`, already the case.
3. The frame loop in `app` / `ow::client` — one catch around `World::update()` and the render call,
   so a driver-level failure ends the run with a message instead of an unhandled exception.

Everything below those boundaries propagates `std::expected`. A mesh upload that runs out of VRAM
returns an error to the tile loader, which logs it and leaves the tile unloaded; it does not throw.

`tools/lint.py` enforces the mechanical part (`throw`, `throwing-parse`).

## Renderer conventions (gx)

- Vulkan 1.3 core: dynamic rendering (no render passes), synchronization2, descriptor indexing, timeline semaphores.
- All Vulkan objects are `vk::raii::*` (RAII), and memory goes through VMA (`Device::allocator()`). Include Vulkan only via `ow/gx/vk.hpp`.
- World pipelines share descriptor sets: set 0 = scene uniforms (`world::FrameUniforms`: viewProj, sun, fog),
  set 1 = the bindless texture table (`world::TextureCache`, 4096 slots, update-after-bind). Draws pass texture
  *slots* in push constants. Geometry is camera-relative (double-precision offsets on the CPU).
- Cached GPU data is held, not kept forever: a slot is held by a `world::TextureRef` (terrain tiles, WMO/M2/detail
  models, appearances), a model by its placements and units. What nobody holds idles for `kIdleGraceFrames` (~30 s)
  so a respawn or a tile on the unload boundary takes it back without a reload, then goes once no frame in flight
  can use it (`world::Residency`; low on slots, the oldest idle ones go at once). A freed slot shows the fallback.
- Post-processing: with `RendererOptions::glow` (default; `openwow --no-glow` turns it off) the scene renders
  into `gx::Glow`'s offscreen image instead of the swapchain, and the glow passes write the swapchain image
  (docs/re/glow.md). The scene sets the frame's strength through `FrameContext::glow`.
- Shaders are GLSL in each module's `shaders/` (shared code in `src/world/shaders/scene.glsl`), compiled with `glslc` at build time and embedded as `kName<Stage>` arrays
  (`#include "shaders/<name>_<stage>.hpp"`).
- Debug builds enable the Khronos validation layer. `openwow` exits with code 3 if any validation warning or error occurred,
  so treat validation output as a test failure.
- `openwow --frames N --screenshot out.ppm` renders N frames and saves the last one, which is how agents look at our own output.

## Performance principles

- Never block the main thread on I/O; stream everything. A tile's worker thread (`World::Streamer`) reads and parses
  everything the tile needs - ADT, terrain mesh and alpha layers, ground-clutter chunks, WMO/M2 models with their
  vertex arrays (`model_prep.hpp`), BLP decodes, new liquid frames - skipping what is loaded (`ResidentKeys`); the
  main thread only uploads (T-0202). A world object's model, attachments, textures and composited body are
  prepared the same way by `World::requestUnit`'s worker, and the object shows from the frame they are ready
  (T-0398; the original handles a unit's model in a loaded callback, docs/re/character.md). A unit's first `.anim` is read by `M2Renderer`'s reader thread and the unit
  keeps its current animation until the keys are in. `-v` logs anything still prepared on the main thread.
- Batch draws: the original is draw-call-bound under D3D9, so we bin by pipeline/material and use instancing
  for doodads and M2s, plus bindless or descriptor-indexed textures.
- Avoid per-frame heap allocations; use frame arenas and pooled objects.
- Measure with the same scenes in the original (Dalaran, Orgrimmar, Wintergrasp) and keep a perf log in
  `docs/perf.md`.
