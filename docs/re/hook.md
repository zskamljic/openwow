# Hook track: injecting into the original client

## Build and run

```sh
cmake --preset hook && cmake --build --preset hook   # → build/hook/hook/{owlaunch.exe,openwow_hook.dll}
tools/run-original.sh --hook                        # uses this checkout's build
tail -f .re-cache/client-run/openwow-hook.log       # in the main checkout
```

The `hook` preset cross-compiles with `i686-w64-mingw32` (GCC 16, C++23). Runtimes are linked statically,
so nothing has to be copied next to Wow.exe. `std::print` needs `libstdc++exp` on mingw (linked globally in
`hook/CMakeLists.txt`). MinHook v1.3.4 (BSD-2) is fetched into `~/.cache/openwow-deps/hook-mingw32`.

## How injection works (`hook/launcher/main.cpp`)

1. Map the DLL locally with `DONT_RESOLVE_DLL_REFERENCES` to find the offset of the `OwHookInit` export.
2. `CreateProcessW(Wow.exe, CREATE_SUSPENDED)` with the launcher's working directory (the overlay).
3. Remote thread #1: `LoadLibraryW(dllPath)`. Its exit code is the remote module base (32-bit).
4. Remote thread #2: `OwHookInit(mainThreadId)` at base + offset. It runs **outside the loader lock**, before the game's
   main thread executes. A return value of 0 means success. Anything else terminates the game (launcher exit code 108).
5. Resume the main thread and wait. The launcher's exit code is the game's.

This works under Wine 11.18. The export is undecorated thanks to `-Wl,--kill-at` (otherwise stdcall gives `OwHookInit@4`).

## DLL structure (`hook/dll/`)

| File | Role |
|---|---|
| `dllmain.cpp` | `OwHookInit`: log → verify module → MinHook init → run installers → enable all |
| `module_check.cpp` | refuses to hook anything but 12340: image base, PE timestamp `0x4C2452FE`, FNV-1a-64 of `.text` (`0xAE7982DD29DB4D5A`) |
| `hooks.cpp` | named detour registry over MinHook: `hooks::attach(name, address, detour, &original)`, `hooks::attachApi(...)` |
| `log.cpp` | thread-safe log with ms timestamps and thread ids; `$OW_HOOK_LOG` or `./openwow-hook.log` |
| `hooks/*.cpp` | one file per hook group, each exposing `bool installXxxHooks()`, listed in `kInstallers` in `dllmain.cpp` |
| `game_types.hpp` | layouts of original types the hook reads (mirror of `re/types/*.h`) |

### Writing a detour for a game function

The game uses MSVC conventions. For `__thiscall` member functions, use `__fastcall` with a dummy `edx`
parameter both for the detour and for the pointer to the original. The stack layout and callee cleanup are
identical to `__thiscall`, and GCC doesn't reliably apply `__thiscall` to free-function pointer types:

```cpp
using Fn = int(__fastcall*)(void* self, void* edx, int arg);   // == __thiscall(self, arg)
Fn s_original = nullptr;
int __fastcall detour(void* self, void* edx, int arg) { return s_original(self, edx, arg); }
// in installXxxHooks():
hooks::attach("CFoo::Bar", 0x00412340, &detour, &s_original);
```

The dummy `edx` is **not** a stack argument: every explicit argument starts at `[EBP+8]`. A detour for
`__thiscall(void* self, int id, ...)` must take `(void* self, void* edx, int id, ...)`; omitting `id` shifts every
later read and crashes the game (T-0046: `CDetailDoodad_AddInstance` detoured without the id faulted at
`0x007B335A` on the first instance). Get the argument count right (check the `RET n` / the caller's pushes).

Every address you hook must also be in `re/symbols/functions.tsv`.

## Hook groups

| Group | Hooks | Purpose |
|---|---|---|
| file_io | `kernel32!CreateFileA` | logs every file the client opens (MPQs, WTF, Cache, logs) |
| packets | `NetClient::Send` `0x632B50`, `NetClient::ProcessMessage` `0x631FE0`, `ClientServices::SendPacket` `0x6B0B50` | writes every world packet (both directions, unencrypted) to `$OW_CAPTURE_DIR/<time>.owpk` (docs/protocol/capture-format.md). `OW_RECV_LOG=<hex list>` also logs each of those received opcodes as `packets: recv <op> t=<GetTickCount> body=...`, the same clock as `anim start` (T-0631: `OW_TRACE_ANIM=1 OW_RECV_LOG=0x14a tools/run-original.sh --hook`). Misses `SMSG_AUTH_CHALLENGE` (docs/re/network.md). The `SendPacket` detour logs opcode, `CDataStore` layout and connection state when `$OW_SEND_LOG` is set; it is *not* on the auth-session path — see docs/re/network.md |
| command | `user32!PeekMessageA` (main thread only), `ConsoleExec` @ `0x007658A0` | every ≤200 ms, runs `ow-cmd.lua` from the overlay dir through `FrameScript_Execute`. Use `tools/orig-lua.sh`, which also collects results via `OwPrint` (see below), and reads memory with `OWPEEK` (see below). Also keeps `g_lastInputEventTime` fresh so the client doesn't **idle-logout** (see below); disable with `OW_ALLOW_IDLE=1` |
| capture | `IDirect3DDevice9::Present` (vtable slot 17 of a throwaway device; DXVK 1.10.3 in the prefix) | on `ow-capture.req`, writes the back buffer as PPM. Use `tools/orig-capture.sh out.png` |
| trajectory | `Spell_C_WatermarkTrajectory` `0x7FE520`, the solve `0x6FCD60` (only with `OW_TRACE_TRAJECTORY`) | logs the missile-trajectory casts (T-0260) |
| movement | `CMovement_GroundStep` `0x7620F0`, `CMovement_FallStep` `0x7618B0` (only with `OW_TRACE_MOVE`), `CMovement_Sweep` `0x75F9D0` (also needs `OW_TRACE_SWEEP`), `CMovement_IsWalkable` `0x75D1C0` (also needs `OW_TRACE_SWEEP_GROUND`) | logs each ground and fall step of every unit the client moves (T-0317), and the sweeps of one fall (T-0548; see the switches below) |
| detail | `CDetailDoodad_AddInstance` `0x7B31E0`, `CDetailDoodad_BuildVertices` `0x7B1B50`, `CDetailDoodad_BuildTerrainMatrix` `0x7B1000` (only with `OW_TRACE_DETAIL`) | logs one `detail` line per generated ground clutter instance: batch, chunk, seed coords, density, id, position, rotation, scale, normal, tri and colour (T-0046); one `detail-build` line the first time a batch is built (batch, instance array, count) and a `detail-matrix` line per terrain-aligned matrix built inside it (rotation, basis, result) (T-0555) |
| anim | `CM2Model_ChooseSequenceVariation` `0x826E60` (only with `OW_TRACE_ANIM` or `OW_TRACE_ANIM_EVAL`), `CGUnit_C_StartAnimation` `0x737EF0` (only with `OW_TRACE_ANIM`) | logs one `anim pick` line per animation request: model, its file, asked and picked sequence, id/variation, links walked, caller (T-0099; docs/re/animation-variations.md); with `OW_TRACE_ANIM_EVAL` runs the track-evaluator oracle (T-0549). `anim start t=<GetTickCount> guid= part= anim= current=`: each part a unit's PlayAnimation starts (part 0 the whole model, 1 the key bone set; docs/re/unit-animation.md, T-0630) |

## Driving the original client without a GUI

```sh
tools/server.sh start && tools/server.sh wait
tools/run-original.sh --hook &              # wait ~15 s for the login screen
tools/orig-lua.sh 'DefaultServerLogin("openwow", "openwow")'
tools/orig-lua.sh 'CharSelectEnterWorldButton:Click()' # character "Owbot" exists on this account
tools/orig-capture.sh /tmp/world.png                  # look at it
owtool pkt dump captures/<latest>.owpk
```

The three update readers of the same capture: `pkt dump` prints one line per packet (`--hex` adds the
body), `pkt updates` parses every update object and reports the failures, `pkt gameobjects` lists what
the server hands the client to place them, and `pkt objects` prints **one line per object the capture
creates** - guid, type, position, and for a unit its display id, health and stand state, for a player
race/class, for a gameobject display id and state, for a corpse owner, display id and
`CORPSE_FIELD_FLAGS` (with `bones` when 0x1 is set) - **plus one line per later values update of
exactly those fields**:

```sh
owtool pkt objects captures/<latest>.owpk
# 0x00000000000003ec create player at (-8921.1, -119.1, 82.2) display=49 health=79 stand=stand race/class=1/1
# 0xf13000012b000d70 create unit at (-8856.5, -131.6, 81.3) display=447 health=42 stand=stand
# 0x00000000000003ec update health=231
```

The formatting is `ow::object::ObjectReport` (src/object/src/update_report.cpp) so a test can drive
it; `tests/update_report_test.cpp` builds a capture with `CaptureFileWriter` and checks every line.
Objects created before the capture started are not in it, so their value updates add nothing.

### Getting values back out (`OwPrint`)

`tools/orig-lua.sh` wraps the snippet and defines a global `OwPrint(...)`, which sends its arguments
back to the shell, tab-separated per call:

```sh
tools/orig-lua.sh 'OwPrint("hello", 1+1, 2/3, GetTime())'   # hello  2  0.666..  623.851
tools/orig-lua.sh 'for i=1,3 do OwPrint("row", i) end'       # three lines
tools/orig-lua.sh 'OwPrint(GetSpellInfo(133))'              # only once in the world
```

**How the bridge works (no Lua registration needed).** `ConsoleExec` is already a console command the
client exposes to Lua — `Script_ConsoleExec` @ `0x00608270` pushes its argument and calls
`ConsoleExec` @ `FUN_007658A0` (`0x007658A0`, cdecl, arg at `[EBP+8]`). The `command` hook group
detours that function; any line beginning with `OWRES ` is appended to `ow-result.txt` in the overlay
dir and **not** passed on, so the console does not print an "unknown command" error to the chat
frame. The hook deletes `ow-result.txt` when it picks a command up, and `tools/orig-lua.sh` deletes
it before queueing one, so a run can never read the previous run's output.

### Which archive serves a file (`OW_TRACE_FILE`)

Start the client with `OW_TRACE_FILE=<substring>` (case-insensitive; `.` matches everything) and the
`file_io` group also detours `SFile_LookupFile` (`0x0045FA10`), logging one line per lookup:

```
file: lookup CHARACTER\HUMAN\Female\HumanFemale.M2 -> 1 archive 0xf1fb80 Data\patch-3.MPQ (inline +0x84)
```

Each name is usually looked up twice; the first lookup reports `archive 0x0 ?` (a different scope), the
second the MPQ that serves it. Some callers pass a non-pointer (−1) as the name; the detour checks the
pointer before reading it. This is how T-0026 settled the archive order (docs/re/vfs.md).

### Reading memory (`OWPEEK`)

The same detour also answers `OWPEEK <address> [count]`: it appends `count` dwords from that address to
`ow-result.txt`, one per line as `address  hex  float`, after checking with `VirtualQuery` that every page
is committed and readable. It is the way to check static RE against live values; reading
`/proc/<pid>/mem` from outside is blocked by Yama (`ptrace_scope` 1).

```sh
tools/orig-lua.sh 'ConsoleExec("OWPEEK 0xD38B04 1")'    # DayNight time of day
tools/orig-lua.sh 'ConsoleExec("OWPEEK 0xD250A0 32")'   # terrain VS constants c0..c7: view, projection
```

`OWUNIT <guid> <offset> [count]` (T-0543) peeks the same way relative to the unit with that GUID
(`ObjectManager_FindByGuid` `0x004D4DB0`, type mask 8), so a Lua OnUpdate can sample a unit's fields every frame
(`tools/orig-lua.sh -q`, then wait for a marker line in `ow-result.txt`; docs/re/unit-motion.md):

```sh
tools/orig-lua.sh -q 'local f, n = CreateFrame("Frame"), 0 f:SetScript("OnUpdate", function() n = n + 1
  if n <= 600 then ConsoleExec("OWUNIT 0xF1500072AE0044D3 0xA94 4") else ConsoleExec("OWRES DONE") f:SetScript("OnUpdate", nil) end end)'
```

`OWNAMECOLOR <guid>` (T-0497) calls the unit's vtable +0x78 method `CGUnit_C_GetNameColor`
(`0x00718AC0` -> `0x00521BF0` with name flag 1) and prints the `CImVector` dword it writes, as
`argb=AARRGGBB` plus separate channels. The nameplate FontStrings read white even for NPCs, so this is
the live way to observe the client's party/friend name colours:

```sh
tools/orig-lua.sh 'ConsoleExec("OWNAMECOLOR " .. UnitGUID("party1"))'
```

### Sampling transports (`OWGO`, `OWGOAT`, T-0356)

`OWGO <guid> [<offset> <count>]` (`ObjectManager_FindByGuid`, type mask `0x20`) reports a game object's
time base at `GO+0x200`, the type handler at `GO+0x1A0`, the exact time its last pose used at
`handler+0x30`, `OsGetAsyncTimeMs()` (`0x0086AE20`) and the 16 dwords of the world matrix at `GO+0x1A8`
(translation at `GO+0x1D8/+0x1DC/+0x1E0`). The reported `now` can be ~1 s ahead of the frame's pose, so
use the handler's `used` time when comparing a matrix with a sampled pose.

`OWGOAT <guid> <time>` reads the pose without waiting for a frame: `MoTransport_Place` (`0x007134A0`)
keeps its `TransportPath` **embedded at handler+0x40** (`0x007134F6: LEA ECX,[EDI+0x40]`), so the command
calls `TransportPath_Evaluate` (`0x007F82B0`) on that object at the given time and prints its map,
animation, xyz, facing, segment and period. A pose on another map is returned normally; the early
return in `MoTransport_Place` is not involved. The second argument to `Evaluate` (passed 0, as
`MoTransport_Place` does) is the stoppable-transport halt window, not a map. `roll` and `pitch` are the x and y
rotations of the TransportPhysics rock (T-0360; before it the two were printed under each other's names).

```sh
tools/orig-lua.sh 'ConsoleExec("OWGOAT 0x1fc000000000000b 103610"); OwPrint("X")'
# goat ... t=103610 map=0 ... x=2306.9377 y=554.0907 z=134.0596 ... period=214543
```

This is how T-0356 settled path 737: the original changes map at 103610 ms, not the server's 103290 ms.
`tests/transport_motion_test.cpp` holds the sampled poses (docs/re/transports.md).

### Reproducing game-object right-clicks (`OWPOKE`, `OWUSE`, `OWCTM`, T-0374)

The detour also answers three commands, so world interactions can be driven from the bridge without
moving the pointer (which may belong to the user):

```sh
tools/orig-lua.sh 'SetCVar("autoInteract",1); ConsoleExec("OWUSE 0xf110000e87000ffb"); ConsoleExec("OWRES OWEND")'
tools/orig-lua.sh 'ConsoleExec("OWCTM 0xf110000e4a000ffc 4.5"); ConsoleExec("OWPEEK 0xCA11F4 1"); ConsoleExec("OWRES OWEND")'
```

- `OWPOKE <address> <u64>` writes eight bytes after a `VirtualQuery` check (e.g. `g_mouseoverGuid` at
  `0x00BD07A0`). Poking the mouseover GUID alone is not enough to right-click: `GameUI_InteractUnit`
  (`0x005277B0`) calls the object's vtable `+0xB0`, whose type-handler `+0x18` returns 0 for game objects.
- `OWUSE <guid>` looks the object up with `ObjectManager_FindByGuid` (`0x004D4DB0`, type mask `0x20`) and
  calls `CGGameObject_C_Use` (`0x0070F680`) with the pointer in ECX — the same call the right-click and
  click-to-move arrival paths make. It sends the use packets when in range, otherwise starts action 7
  when `autoInteract` is on; an object beyond the 80-yard click-to-move limit does nothing.
- `OWCTM <guid> <range>` calls `ClickToMove_ToGameObject` (`0x0072B730`) directly to start that walk
  without the use-range check, then writes `range × 0.9` to `0x00CA11E8` (the previous walk's reach).
  Check the action at `0x00CA11F4` (`7` = game object, `0xD` = none).

**Matching openwow's camera to the original** (T-0103): `c0..c3` at `0x00D250A0` are the world-to-view
rows (view = x·c0 + y·c1 + z·c2 + c3) and `c4..c7` the projection. With `A` = the 3×3 of c0..c2 and `t` = c3:
camera = −A·t, forward = A's third column, yaw = atan2(fwd.y, fwd.x), pitch = asin(fwd.z),
fovY = 2·atan(1 / c5.y). Then `openwow --pos X Y Z --yaw Y --pitch P --fov F --time HH:MM`. The
third-person default measured 54° at 1920×1200.

This was chosen over registering a new native Lua function (the original plan for T-0009), which
would have meant locating `lua_pushcclosure` and `lua_setfield`. For reference, the client's own
registration path is now understood and recorded in the symbol DB:

- `FUN_00614FD0` walks the registration tables and calls `FUN_00817FD0(namePtr)` per entry.
- Each table is an array of `{const char* name, void* fn}` pairs — e.g. `0x00AD2184` starts
  `{"GetTime", Script_GetTime @ 0x006081F0}, {"GetGameTime", 0x00608230}, …`.
- `FUN_00817FD0` is `lua_settop(L,0)`-ish → `FUN_0084E350(L, name)` (push the name via the
  `strlen` + `FUN_0084E300` = `lua_pushlstring` path) → `FUN_0084DCC0(L,-2)` →
  `FUN_0084E970(L, LUA_GLOBALSINDEX)` with `LUA_GLOBALSINDEX == 0xFFFFD8EE`. `FUN_0084DCC0`/`FUN_0084E970`
  are the closure/set-field pair, but Ghidra decompiles both with the wrong arity, so neither is
  identified to API level.

**Lua gotcha worth remembering:** this is Lua 5.1, so `select("#")` counts the arguments passed to
*`select`* and returns **0** — the working form is `select("#", ...)`. The 5.2+ shorthand fails
silently (empty output) rather than raising.

The snippet is wrapped in `pcall`, and a thrown error comes back as an `ERROR: …` line. Without that
a bare error aborts the chunk and looks exactly like "no result" — and the client only reports Lua
errors in its own on-screen dialog, never in the hook log. Glue and game have different Lua APIs
(e.g. `StopCinematic` exists only in game).

### Pitfall: idle logout (found 2026-10-10)
Without real input, the client logged out ~0.15 s after every world login (it sent `CMSG_LOGOUT_REQUEST` itself).
Cause: `CGGameUI_UpdateTimers` (`0x0052AF40`) logs out with `IDLE_MESSAGE` when
`OsGetAsyncTimeMs()` (`0x0086AE20`, counts from OS boot) minus `g_lastInputEventTime` (`0x00B499A4`, set only by
input events) exceeds 30 minutes, which is immediately true when nothing has ever been typed. The command hook
now refreshes `g_lastInputEventTime` on every poll. It was found by logging a stack scan for an outgoing opcode:
`OW_TRACE_OPCODES=4B` (hex list) makes the packets hook log likely return addresses when that opcode is sent.

## Environment switches

| Variable | Effect |
|---|---|
| `OW_HOOK_DISABLE=a,b` | skip hook groups (`file_io`, `packets`, `capture`, `movement`, `command`) |
| `OW_TRACE_OPCODES=4B,…` | log a stack scan whenever these client opcodes are sent. This is the cheap way to find *who* sends a packet — see the pitfall below |
| `OW_SEND_LOG=1` | log every `ClientServices::SendPacket` call: opcode, body size, `CDataStore` fields and the connection state. A hex list (`OW_SEND_LOG=4B,95`) narrows it to those opcodes (before T-0091 only the list's *first* entry was honoured). Not every send goes through `SendPacket`: `CMSG_CHAR_ENUM`, `CMSG_PLAYER_LOGIN` and `CMSG_LOGOUT_REQUEST` go straight to `NetClient::Send` (seen 2026-10-14; they are in the capture but never in this log), `CMSG_MESSAGECHAT` does pass it. Both variables are read once, when the first packet passes the hook |
| `OW_ALLOW_IDLE=1` | let the client idle-logout normally |
| `OW_FRAMEXML_DEBUG=n` | start with the FrameXML debug level (`0x00D3F6BC`) at n, so `Logs/GlueXML.log` lists every file, template and frame of the glue load - the oracle for `owtool ui load` (docs/re/ui.md). The in-game `FrameXML_Debug(n)` only exists after login |
| `OW_CAPTURE_DIR` | where `.owpk` captures go (run-original.sh sets `<repo>/captures`) |
| `OW_TRACE_TRAJECTORY=1` | the `trajectory` group detours `Spell_C_WatermarkTrajectory` (0x007FE520: a `wmark` line with the counter and the raw bits of pitch, speed, source, destination before and after) and the solve 0x006FCD60 (a `tsolve` line: spell, noRandom, the caster's CMovement position, pitch, speed, source, destination, time; while an aiming vehicle is driven it runs every frame with noRandom 1). T-0260 |
| `OW_TRACE_MOVE=1` | the `movement` group detours `CMovement_GroundStep` (0x007620F0) and `CMovement_FallStep` (0x007618B0) and logs one `gstep`/`fstep` line per call: the CMovement pointer, ms, length, position, flags (+0x44) and climb start (+0x88) before and after (fall: the fall time +0x80). Every unit the client moves goes through them: pick the player's pointer by its run speed (T-0317) |
| `OW_TRACE_SWEEP="x y [r]"` | with `OW_TRACE_MOVE`, also detours `CMovement_Sweep` (0x0075F9D0) and logs every sweep made inside a `CMovement_FallStep` that starts within r yards (3 by default, T-0600) of world (x, y): a `sweep` line (CMovement, position, unit dir, length, return, distance, triangle out-param, contact count), one `plane` line per contact plane (the shape face, n and d), and the reported triangle from the collision cache (plane, 3 world vertices, owner GUID: 0 static, a game object's GUID for its model). Remember the triangle is the *last* face's best, not the earliest contact's (docs/re/collision.md "The sweep"). T-0548's abbey trace: `OW_TRACE_MOVE=1 OW_TRACE_SWEEP="-8848.54 -189.90"` |
| (with `OW_TRACE_SWEEP`) | also detours `CMovement_FallSlide` (0x0075E9C0) and `CMovement_GatherMoveCollision` (0x0075FF90) for the traced unit: a `fallslide` line per slide (its direction, moved, length, the triangle, the contact plane count and the x, y offset it returns, as hex) and a `gather` line per gather (its position, the move direction and length it was handed, the box it stored at 0x00CA1660 and the triangle count at 0x00ADBA38, as hex). The gather's direction and length are ExecuteMove's: comparing them frame by frame shows a move chain that differs even where no sweep is traced (T-0600) |
| `OW_TRACE_SWEEP_CACHE=1` | with `OW_TRACE_SWEEP`: every traced sweep also logs its start, unit direction and length and the whole collision cache (plane, three world vertices, owner GUID per triangle) as exact hex floats (`exact at`, `cache N` lines), and each traced FallStep its inputs and the CMovement fields its motion comes from (`fexact`: +0x10 position, +0x64/+0x70 directions, +0x8C speed, +0xB8 zSpeed, +0x84 fall start, +0x4C/+0x60 move start and time). A replay through ours reproduces the original bit for bit (T-0568) |
| `OW_TRACE_SWEEP_FACES=1` | with `OW_TRACE_MOVE` and `OW_TRACE_SWEEP`: detours `Collide_SweepFace` (0x0075C5A0) inside a traced fall and logs each face's prism planes, its shape plane and its result (distance, triangle) as hex: where two sweeps differ, which plane first does (T-0568) |
| `OW_TRACE_SWEEP_GROUND=1` | with `OW_TRACE_MOVE` and `OW_TRACE_SWEEP`: the ground steps (`CMovement_GroundStep`) that start within 3 yards of the point trace their sweeps too (and their caches with `OW_TRACE_SWEEP_CACHE`), and each `CMovement_IsWalkable` (0x0075D1C0) call inside them logs a `walkable` line: triangle, result, stopped-climb flag, position (hex) and +0x44 before and after (T-0553) |
| `OW_TRACE_DETAIL=1` | the `detail` group detours `CDetailDoodad_AddInstance` (0x007B31E0) and logs one `detail` line per generated ground clutter instance: batch and chunk pointers, the chunk's seed coords (+0x34/+0x38), `groundEffectDensity`, id, position, rotation, scale, terrain normal, triangle index and colour (a D3DCOLOR word: `00ffffff` is white with alpha 0, not RGBA bytes) (T-0046). It also logs `detail-build`/`detail-matrix` lines for the terrain-aligned (GroundEffectDoodad flags & 1) matrices; 0x007B1000 is `__stdcall` (`RET 0x14`): a `__cdecl` detour corrupts the stack and crashes the client (ERROR #132) (T-0555). It changes no game state |
| `OW_TRACE_ANIM=1` | the `anim` group detours `CM2Model_ChooseSequenceVariation` (0x00826E60) and logs `anim pick model=… path=… asked=… picked=… id=… variation=… links=… caller=…` for every pick (T-0099). It changes no game state |
| `OW_TRACE_ANIM_EVAL=1` | calls the client's samplers 0x00828680/0x0082B460 and Quaternion_Slerp/NormalizeApprox on fixed synthetic tracks and logs `animeval <where> …` lines of hex floats: at init, at the first `CM2Model_ChooseSequenceVariation` (main thread) and 20 s later, each with the x87 control word. `tests/m2_oracle_test.cpp` holds the expected values (T-0549; docs/re/m2-animation.md "Live oracle"). It changes no game state |
| `OW_HOOK_LOG` | hook log path (default `./openwow-hook.log` in the overlay) |

### Pitfall: the stack scan used to crash the client (fixed 2026-10-13)

`OW_TRACE_OPCODES` finds the sender of a packet by scanning the stack for values inside `.text`, and
that scan used to read **2048 words (8 KB) above the current frame unconditionally**. On a shallow
call chain — the auth path, where the send happens two frames deep — that runs off the top of the
thread's committed stack and takes an `ACCESS_VIOLATION` inside the hook, killing the client with
`ERROR #132` before logging anything. It had been failing silently since 2026-10-10: the one recorded
success (`OW_TRACE_OPCODES=4B`) came from the deep idle-logout chain, which has enough stack.

The scan is now clamped to `TEB.StackBase`/`StackLimit` (`fs:[4]`/`fs:[8]`) and bails out entirely if
the frame address is not inside that range. If a traced opcode produces no output, suspect this
rather than concluding the packet is not sent.

## Observations

- Startup file-open sequence (2026-10-10): `WTF\Config.wtf`, then the MPQs in this order:
  `enUS/patch-enUS`, `patch`, `enUS/patch-enUS-2`, `enUS/patch-enUS-3`, `patch-2`, `patch-3`, `expansion`,
  `lichking`, `common`, `common-2`, `enUS/locale-enUS`, `enUS/speech-enUS`, `enUS/expansion-locale-enUS`,
  `enUS/lichking-locale-enUS`, `enUS/expansion-speech-enUS`, `enUS/lichking-speech-enUS`.
  After that come `realmlistbn.wtf` probes (4 paths, all missing), then `data\enUS\realmlist.wtf`, then
  `Logs\*.log`, then the `Cache\WDB\enUS\*.wdb` files, then `.\Scan.dll`. See docs/re/vfs.md.
