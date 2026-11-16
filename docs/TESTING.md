# Testing

## Pre-landing check

```sh
tools/check.sh            # -Werror debug build (clang), clang-tidy on changed files, all tests
                          # (data tests if the client exists), then a -Werror gcc build
tools/check.sh --hook     # plus the mingw hook build
tools/check.sh --quick    # only lint, clang-format and clang-tidy on changed files, in seconds; run it until
                          # clean before the full check (not a landing check: land.sh wants the full one)
tools/check.sh --no-format # skip the clang-format pass (whole files, never CMake files)
```

**Compilers (T-0207)**: the presets pick the compiler, whatever `CC`/`CXX` say. clang is the primary one
(`debug`, `relwithdebinfo`, `release`, `asan`), so clang-tidy and clangd see what it compiles; the `gcc` preset
(`build/gcc`) is the second one, built with `-Werror` by check.sh so the code stays standard C++ both accept.
`coverage` stays on gcc (tools/coverage.sh reads gcov's output) and `hook` on its mingw toolchain. A build
directory first configured with another compiler is reconfigured by CMake itself (it deletes the stale cache).

**clang-tidy and the hook DLL**: `tools/tidy.py` runs from the debug preset's compile database
(`build/debug/compile_commands.json`). The hook DLL is built by mingw for a 32-bit Windows process
against Windows headers, and is not in that database; clang-tidy does not run on `hook/`, which
`tools/lint.py` still covers.

**Diffing the UI against the original (T-0146)**: `owtool ui load '<toc>' --list-frames` prints every
frame and region name (tagged `frame`/`region`), and the original's list comes from the Lua channel at
the login screen - a frame or region is a global *table* with `[0]` set, named by `GetObjectType()`:

```sh
tools/run-original.sh --hook &                       # wait for the login screen
tools/orig-lua.sh 'local n = {} for k,v in pairs(_G) do if type(v)=="table" and v[0] ~= nil then n[#n+1] = k end end table.sort(n) for i=1,#n,40 do OwPrint("F", i, table.concat(n, ",", i, math.min(i+39,#n))) end'
pkill -f '[W]ow\.exe'
```

The result and the breakdown of what we are missing are in docs/re/ui.md ("How many frames?").

## Unit tests under a sanitizer

```sh
cmake --preset asan && cmake --build build/asan --target ow_tests
ASAN_OPTIONS=detect_leaks=0 ./build/asan/tests/ow_tests
```

**Run it without `ulimit -v`**: ASan reserves ~20 TB of shadow address space and refuses to start under
one. What it has caught so far: the BLP tests' use-after-free (`BlpFile` borrowing a temporary vector,
T-0131), `memcpy` with a null argument in `M2`'s `readArray` and in `ByteReader::cstring` (both were
`memcpy(nullptr, …, 0)` from an empty container, which is UB even for length 0). The suite is clean
as of 2026-10-19 (316 cases, 1 044 490 assertions with client data).

## Build speed: ccache and mold

When they are installed, the build compiles through ccache and links with mold (`cmake/BuildCache.cmake`, T-0353);
`-DOPENWOW_CCACHE=OFF` / `-DOPENWOW_MOLD=OFF` turn either off. The cache is shared by every worktree (ccache's
base_dir is the checkout's root), so a new worktree's first build mostly hits. `ccache -s` shows the hits, `ccache -z`
zeroes the counters. Measured 2026-11-10 (debug, clang, -j12): a cold build 118 s without the cache; a second
worktree's first build 3 s (537/537 hits); linking ow_tests + openwow 0.3 s with mold, 3.0 s with GNU ld. A hit's
debug info names the directory of the build that compiled it first, so gdb may show another worktree's paths.

## Unit tests

```sh
cmake --build --preset debug && ctest --preset debug
OPENWOW_CLIENT_DIR=/mnt/big_media/Downloads/WarmaneLocal ctest --preset debug   # plus data-backed tests
```

Data-backed tests use `ow::test::clientDir()` (`tests/test_env.hpp`) and skip when the variable is unset.

**`client::Session` without a server** (T-0169): `tests/session_fixture.hpp` gives Session a fake
`client::Transport`, logs in through the real steps and creates our player; `deliver(opcode, payload)` hands it a
packet and runs `update()` until it is handled, `create`/`setValues` write update blocks, `sent(opcode)` returns
what Session sent. Session's network thread runs as in the client. `tests/session_test.cpp` shows one case per
handler group.

## Local server (AzerothCore)

Installed at `~/git/cpp/azerothcore-wotlk/build/install`, with MariaDB running as a system service.
It includes the playerbots module (about 100 bot accounts), which adds roughly 45 s to world startup.

```sh
tools/server.sh testing on                        # Warden off + playerbots off while you test
tools/server.sh start && tools/server.sh wait     # auth :3724, world :8085, realm "Paradise"
tools/server.sh status                            # also shows Warden/bots state, worldserver RSS, free memory
tools/server.sh cmd "account create NAME PASS"    # run a console command
tools/server.sh log world 50                      # last 50 console lines
tools/server.sh stop
tools/server.sh testing off                       # Warden and playerbots back on
```

- Test account: **`openwow` / `openwow`**, GM level 3, with one character, **Owbot** (created 2026-10-10 through the
  original client). Create more accounts with `cmd` if you need parallel sessions.
- Do not change server config or the databases (beyond test accounts and characters) without the user's approval.
- **Warden** is enabled by default (`Warden.Enabled = 1`, `ClientCheckFailAction = 0` = log only,
  `ClientResponseDelay = 600`). A client that never answers Warden may be kicked after the response delay.
  The user allows agents to **disable it while actively testing** openwow:
  `tools/server.sh warden off`, then restart the server. **Turn it back on when you're done**
  (`tools/server.sh warden on`, then restart). Note in your session log while it's off. openwow must
  implement Warden eventually (roadmap M2).
- **Playerbots:** the server runs mod-playerbots with 500 random bots. With them the worldserver takes **~7.5 GB**
  (1.5 GB without); on 2026-10-12 it was OOM-killed in the middle of a test while other agents were building.
  The user allows **turning bots off while testing** (`tools/server.sh bots off`, or `testing on` for both
  toggles), and back on afterwards. `start` refuses to start with bots on when less than 12 GB is available
  (`OW_SERVER_MIN_GB`, `OW_FORCE=1` to override).
- **The server is shared** by every agent. Before you stop or restart it, or flip a toggle, check
  `tools/server.sh status` and the "In flight" table in `.agentwork/HANDOFF.md`; while you test, note
  "server in use" there. If the world server dies, look at `journalctl -k | grep -i oom` before anything else.

## Native client (openwow)

```sh
build/debug/src/app/openwow                                   # no flags: the GlueXML login screen (type, Tab,
                                                              # Enter), the character screen, the world (T-0361)
build/debug/src/app/openwow --glue --glue-type 'owtest{TAB}owtest{ENTER}' \
    --script-string 'wait_frames(119) screenshot("cs.ppm") quit()'
                                                              # unattended: log in, capture the character screen
                                                              # (frame() counts once the login is done)
build/debug/src/app/openwow -v --script-string \
    'login("openwow", "openwow", "Owshield") sleep(4) tab() wait_frames(300) screenshot("t.ppm") quit()'
                                                              # in the world: press Tab once after 4 s (the HUD,
                                                              # T-0122); -v logs the target and the server's copy
build/debug/src/app/openwow --bootstrap                       # no client data: the gx test triangle
build/debug/src/app/openwow --map Azeroth --pos -8950 -132 90 # window; Esc quits
                                                              # --map takes Map.dbc's directory (any case), its
                                                              # id or its English name (T-0145): Azeroth = 0 =
                                                              # "Eastern Kingdoms", Kalimdor = 1, Expansion01 =
                                                              # 530 = Outland, Northrend = 571; an unknown one
                                                              # lists every directory
build/debug/src/app/openwow --map Azeroth --pos -8950 -132 90 \
    --script-string 'wait_frames(119) screenshot("out.ppm") quit()'
                                                              # automation: save frame 120 and exit (the script's
                                                              # first step is frame 1). A script takes no input
                                                              # (T-0272): the window takes no focus and ignores
                                                              # the keyboard and mouse, so typing elsewhere does
                                                              # not steer the run (input(true) turns them on,
                                                              # T-0446). Being
                                                              # in the background it runs at maxFPSBk (30) with
                                                              # vsync
build/debug/src/app/openwow --map Azeroth --pos -8950 -132 90 --frame-ms 16 \
    --script-string 'wait_frames(119) screenshot("a.ppm") quit()'
                                                              # --frame-ms N: a synthetic clock (N ms per
                                                              # frame). Two runs write identical files: the
                                                              # wall clock makes the idle animation and the
                                                              # flame particles differ between runs (T-0102)
magick out.ppm out.png                                        # PNG for viewing (ImageMagick is installed)
build/release/src/app/openwow --map Azeroth --pos X Y Z --novsync --no-validate --stats --frames 600
                                                              # frame time avg/p50/p99/max at exit, and each
                                                              # frame over 33 ms by phase (docs/perf.md)
build/release/src/app/openwow -v --map Azeroth --pos -8950 -132 200 --yaw 90 --fly 400 --stats --frames 3000
                                                              # fly west at 400 yd/s: logs each streamed tile
build/debug/src/app/openwow --map Azeroth --pos -8950 -132.5 85.6 --pitch -12 \
    --character 1,1,9,12,9,4,3 --unit-at -8946.5 -132.5 84 180   # race,gender,skin,face,hair,colour,facial
    # add --unit-anim 69 (an AnimationData.dbc id: 69 dance) to loop an animation on it; -v logs an .anim read
# movement keys on a schedule: a test script's hold()/unhold() ("Test scripts" below); with --login --capture
# F.owpk it replays what the original was put through (docs/protocol/movement.md "In the air"). Hold jump 0.3 s: a
# debug build runs ~4 fps online, and a shorter press can fall between frames.

build/debug/src/app/openwow --map Azeroth --pos -8950 -132.5 85.6 --pitch -12 --creature 176   # CreatureDisplayInfo id
build/debug/src/app/openwow --map Azeroth --pos -8950 -132.5 120 --character 1,0,2,3,4,2,3 --player
    # offline player: W/S forward/back, A/D turn, Q/E strafe, Space jump, / walk, left drag orbits the
    # camera, right drag steers (both buttons run), wheel zooms. A test script's hold() for automation;
    # -v logs the player position and animation every 2 s.
```
Tiles stream around the camera: everything within `--radius N` tile sizes (default 1 = 533 yards) is loaded
before the first frame, later tiles are parsed on a loader thread and added one per frame, and tiles more
than 200 yards beyond that are dropped. Screenshots stay deterministic as long as the camera doesn't move.

Exit code 3 = Vulkan validation issues (debug builds validate by default). RenderDoc is installed (`qrenderdoc`).

### Forcing a world-creation failure

The bindless texture table, the scene uniforms and the M2 bone buffers allocate GPU memory in
`world::World::create`; a real failure needs VRAM exhaustion, so the error path is exercised with
`OW_FORCE_WORLD_FAILURE=<stage>` instead (`textures`, `uniforms` or `m2`): the factory then returns the
same kind of error without allocating, which must end in a logged error and exit 1, with nothing drawn.

```sh
OW_FORCE_WORLD_FAILURE=m2 build/debug/src/app/openwow --map Azeroth --pos -8950 -132.5 95
# [ERROR] m2: forced failure at 'm2' (OW_FORCE_WORLD_FAILURE)   -> exit 1
```

Unset, the seam is inert (any other value is ignored), so it costs one `getenv` per world creation.

### Real mouse and keyboard input (a nested X server and xdotool)

`--glue-type` and the scripted flags call the UI directly; they skip SDL's event translation (`feedUi` in
`src/app/ui_input.cpp`), the X keyboard's autorepeat and the input method. To send real events without touching
the user's desktop, run openwow in its own rootful Xwayland (one window on the desktop) and drive it with xdotool
over XTEST, which stays inside that server. **Never use ydotool** (uinput): it types into whatever the user has
focused. The desktop is GNOME on Wayland, where xdotool cannot reach a native window. Run Xwayland and openwow as
background jobs: a process started with `&` from a one-shot shell is killed when that shell ends. Recipe from T-0291:

```sh
Xwayland :99 -geometry 1024x768 -decorate -noreset          # job 1, background
DISPLAY=:99 SDL_VIDEO_DRIVER=x11 OPENWOW_CLIENT_DIR=/mnt/big_media/Downloads/WarmaneLocal \
  build/debug/src/app/openwow --size 1024x768 -v            # job 2, background; 1 px = 1 UI unit
export DISPLAY=:99
xdotool mousemove 940 491                                    # hover: Options highlights
xdotool type --delay 80 owtest                               # into the auto-focused account box
xdotool mousemove 510 472 click 1; xdotool type owtest       # focus the password box by clicking
xdotool keydown BackSpace; sleep 0.9; xdotool keyup BackSpace   # X autorepeat: about 7 characters go
xdotool key Tab Return                                       # log in (needs the server)
import -window root shot.png                                 # ImageMagick reads the nested server
```

Observed on 2026-11-12 (T-0291): hover highlights, the pushed texture, clicks on buttons and the check box, focus by
click, Tab, Enter, Home/End/arrows, held BackSpace repeating, Latin-1 text (`é`), a press begun on an edit box not
clicking the button it ends on, and the login reaching the character screen.

T-0361, the screens by default (no flags), same setup: from the character screen click Back (940,722) to the login
screen and log in again by mouse (account box 510,400, password 510,472, Login 510,572); pick a character by
clicking it (Owmage at 830,160) or with Up/Down (they wrap), then Enter World (510,705) or Return. Observed on
2026-11-12: Owmage and Owcastbar each entered the world, FrameXML up.

T-0391, saved settings: a run driven at the glue screens (no `--glue-type`, `--frames`, `--screenshot`,
`--script`) loads and saves `WTF/Config.wtf` beside the executable (`build/debug/src/app/WTF/`, T-0393;
delete it to start from the defaults). The login goes to the local server (127.0.0.1:3724) unless `--server`; the
client's realmlist.wtf and the `realmList` CVar are not used (user, 2026-11-12). Observed on 2026-11-12 with the recipe above: run 1 typed `owtest`, ticked Remember Account Name
(428,604), logged in and entered the world as Owmage (Config.wtf written at Enter World); run 2 showed `owtest` in
the account box with the box ticked and the password box focused, and the character screen started on Owmage.

## Test scripts (--script, T-0444)

An unattended run's actions are a Lua 5.1 script: `--script FILE.lua` or `--script-string 'CODE'`. It runs in a Lua
state of its own (not FrameXML's; `ui(code)` reaches that one) as a coroutine from the first frame, and `sleep(s)`
waits s seconds of frame time (`--frame-ms` makes that reproducible). `login(user, password, character)` logs in
straight to the world (`--server`/`--realm` say where, as for the glue screens) and returns once the world UI is up,
so what follows counts from there; a refused login ends the run with exit code 1. With a script and no `--map` the
glue screens are not shown (`--glue` brings them back). Each call acts on the frame it is made in. It starts without the keyboard and mouse; `input(true)` turns them on
(and lets the window take the focus), `input(false)` off again (T-0446). A Lua
error, a bad argument or a loop that runs 50 million instructions without `sleep` ends the run with exit code 1;
a script that ends without `quit()` leaves the run going (until `--frames`, or the window is closed).

| Function | What it does |
|---|---|
| `login(user, password[, character])` | log in and enter the world with that character (the account's first without one); once per run (T-0445) |
| `sleep(s)`, `time()` | wait s seconds (`sleep(0)`: the next frame); seconds since the script started |
| `wait_frames(n)`, `frame()` | wait n frames (at least to the next); the run's frame count, 1 on the first frame (at the glue screens counted only while no login step runs) (T-0447) |
| `click(x, y)`, `right_click(x, y)`, `hover(x, y)` | the mouse at fractions of the window: the frames first, then the world (a right click: a unit, else a place to walk to); hover moves it and leaves it |
| `key(name)` | a key pressed and released through the frames and the bindings (`"1"`, `"SHIFT-2"`, `"ENTER"`) |
| `type(text)` | typed into the edit box that has the focus (after `key("ENTER")` opened chat) |
| `ui(code)` | Lua run in FrameXML's VM (its `print` writes to stdout) |
| `say(text)`, `yell(text)`, `whisper(name, text)` | chat lines as the box sends them; `say(".revive")` is a GM command |
| `cast(id)`, `slot(n)`, `pet(n)` | a spell from the spellbook; action button 1..12; pet button 1..10 (Ctrl+N) |
| `set_action(slot, type, id)` | CMSG_SET_ACTION_BUTTON: slot 0..143, type 0 spell, 64 macro, 128 item |
| `tab()`, `attack()`, `loot()`, `release()`, `sit()` | Tab; attack the nearest hostile; loot/skin the nearest corpse; release the spirit (R); sit/stand (X) |
| `interact(name)` | right-click the nearest unit so named (`.go xyz` next to it first when out of reach: a GM account) |
| `face(deg)` | turn the character to a heading |
| `hold(key)`, `unhold(key)` | movement keys: forward backward turnleft turnright strafeleft straferight jump sink walk |
| `input(on)` | the keyboard and mouse on (`true`) or off (`false`, how a script starts) (T-0446) |
| `screenshot(path)` | write this frame (binary PPM); one per frame |
| `quit()` | end the run after this frame |

```sh
cat > circle.lua <<'LUA'
-- T-0259's ground circle: Blizzard aimed below the middle of the window
login("owtest", "owtest", "Owcastbar")
sleep(4)  say(".revive")
sleep(1)  say(".learn 10")
sleep(3)  cast(10)
sleep(1)  hover(0.5, 0.62)
sleep(2)  screenshot("circle.ppm")
sleep(0)  quit()
LUA
build/debug/src/app/openwow --frame-ms 100 --script circle.lua
build/debug/src/app/openwow --script-string \
    'login("owtest", "owtest", "Owcastbar") sleep(6) tab() for i = 1, 12 do slot(1) sleep(2) end quit()'
                                                       # a fight with spells and no keyboard
```

Observed 2026-11-16 (T-0444): the first run drew the circle, `say` reached the server ("You already know that
spell"), and the run quit at 11.5 s with exit code 0; offline (`--map Azeroth --pos -8950 -132 90 --script-string
"sleep(0.5) screenshot(...) sleep(0.5) error('x')"`) the screenshot was written and the run exited 1. With login() in
the script (T-0445): the same circle and exit 0; `login("owtest", "nope", "Owcastbar")` logged "login rejected: unknown
account or wrong password" and exited 1 after one frame. `login(...) input(true) sleep(12) quit()` (T-0446): with W held
through xdotool the player ran ~21 yards; nothing in the script moved it. T-0447: `--map Azeroth --pos -8950 -132 90
--frame-ms 16` with `wait_frames(119) screenshot(...) quit()` gave the same image, pixel for pixel, as the old
`--frames 120 --screenshot` (both at 1.92 s).

**The flags it replaced.** Recipes in these docs from before T-0444 use the timed flags, which are gone. They
translate one to one; times were seconds after the world UI came up, as `sleep` counts after `login()`:

| Old flag | Script |
|---|---|
| `--input`, `--no-input` | `input(true)`, `input(false)` (T-0446) |
| `--frames N --screenshot F` (`--screenshot` alone: N = 60) | `wait_frames(N - 1) screenshot(F) quit()`: the same frame, pixel for pixel (T-0447) |
| `--frames N` alone | `wait_frames(N - 1) quit()` |
| `--shot-every K` with `--screenshot out.ppm` | `while true do wait_frames(1) if frame() % K == 0 then screenshot(string.format("out-%05d.ppm", frame())) end end` |
| `--login USER:PASS [--char NAME]` | `login(USER, PASS, NAME)` first (T-0445); `--server`/`--realm`/`--capture` stay flags |
| `--tab-after S`, `--attack-after S`, `--loot-after S` | `sleep(..) tab()`, `attack()`, `loot()` |
| `--release-after S`, `--sit-after S` | `release()`, `sit()` |
| `--interact-after S NAME`, `--command-after S TEXT` | `interact(NAME)`, `say(TEXT)` |
| `--cast-spell-after S ID`, `--pet-action-after S N` | `cast(ID)`, `pet(N)` |
| `--cast-every S [--cast-slot N]` | `while true do sleep(S) slot(N) end` |
| `--click-after`/`--right-click-after`/`--hover-after S X Y` | `click(X, Y)`, `right_click(X, Y)`, `hover(X, Y)` |
| `--press-key-after S KEY`, `--type-after S TEXT`, `--lua-after S CODE` | `key(KEY)`, `type(TEXT)`, `ui(CODE)` |
| `--say`/`--yell TEXT`, `--whisper NAME TEXT`, `--set-action SLOT TYPE ID` | `say`, `yell`, `whisper`, `set_action` (they ran at `--autorun-delay`) |
| `--face DEG` | `face(DEG)` (it ran on the first world frame) |
| `--autorun`/`--autojump`/`--autosink [--autorun-delay S]` | `sleep(S) hold("forward")` / `"jump"` / `"sink"` |
| `--keys "T+KEY T-KEY"` | `hold(KEY)` / `unhold(KEY)` at those times (they counted from the run's start, not the world UI) |

## Playing online (openwow --login)

```sh
tools/server.sh testing on && tools/server.sh start && tools/server.sh wait
build/debug/src/app/openwow -v --script-string 'login("owtest", "owtest", "Owtwo") input(true)'   # --server HOST[:PORT] (or [IPv6]:PORT), --realm NAME
    # same controls as the offline player; -v logs every 2 s the object count and each other player's
    # estimated position. --script (below) and --capture FILE.owpk for automation.
```

**The UI in the world** (T-0326) is FrameXML (`ow::app::GameUi`, docs/re/ui.md "The world's input"): the frames
take the mouse and keys first and the world gets the rest. It loads once the player's object is in; PlayerFrame and
TargetFrame show names, health, power and levels from the objects (T-0327, docs/re/ui.md "Units"), not portraits yet. **`--interim-hud`** draws the interim HUD (hud.hpp: unit frames, chat box,
spell bar, damage text) instead and skips loading FrameXML; use it for captures that need to *see* combat, chat or
casts. Without it the HUD still targets, attacks and takes the action keys and a test script's presses (`tab()`,
`slot()`, `say()`, ...), but draws nothing and has no chat box. To compare with the original at the same size
(T-0326's check; the original's overlay runs maximised at 1920x1200):

```sh
openwow --login owtest:owtest --char Owtwo --size 1920x1200 --frames 300 --screenshot ours.ppm
tools/run-original.sh --hook &                    # then, once its login screen is up:
tools/orig-lua.sh 'DefaultServerLogin("owtest", "owtest")'
tools/orig-lua.sh 'CharacterSelect_SelectCharacter(1) CharSelectEnterWorldButton:Click()'   # 1 = Owtwo
tools/orig-capture.sh orig.png 20
```

**A world spot side by side** (T-0277): fly the original there and read back where it is, then render ours offline
with the eye 1.7 yards up (`-v` logs the WMO group the camera is in):

```sh
tools/orig-lua.sh 'SendChatMessage(".gm fly on", "SAY")'
tools/orig-lua.sh 'SendChatMessage(".go xyz 1600 240 -40 0 0", "SAY")'    # last: orientation, 0 = north
tools/orig-lua.sh 'CameraZoomIn(50)'                                      # first person; again after every .go
tools/orig-lua.sh 'OWMSG = {} local f = CreateFrame("Frame") f:RegisterEvent("CHAT_MSG_SYSTEM")
  f:SetScript("OnEvent", function(_, _, m) OWMSG[#OWMSG+1] = m end) SendChatMessage(".gps", "SAY")'
tools/orig-lua.sh 'error(table.concat(OWMSG, " | "))'                      # X Y Z, FloorZ
tools/orig-capture.sh orig.png 20
openwow -v --map Azeroth --pos 1600 240 -38.3 --yaw 0 --pitch -15 --size 960x600 --frames 20 --screenshot ours.ppm
owtool wmo near 'World\wmo\Lorderon\Undercity\Undercity.wmo' -47.7 -0.25 -100.8 3   # faces around a model-space point
```

Offline runs draw no server objects (signposts, mailboxes) or creatures; the original does.

Test accounts: `openwow`/`openwow` (GM 3, characters **Owbot**, a rogue, and **Owshield**, a human warrior with the
starting sword and shield) and `owtest`/`owtest` (character **Owtwo**, human warrior, made with `owbot --create`). Two accounts let the original client watch `openwow`: log the
original in as Owbot (see below), put both characters together with `tools/server.sh cmd "tele name <char>
NorthshireValley"` (works offline too), then compare what each side draws and what the original's capture
received (`MSG_MOVE_*` with Owtwo's GUID 0x3EB). Drive the original's own movement with
`tools/orig-lua.sh 'MoveForwardStart()'` etc. (docs/protocol/movement.md).

**Seeing another player online** (T-0087): keep one character in the world headless and look at it from
openwow. `tele name Owtwo $home` puts Owtwo at the Northshire start facing north, and
`tele name Owshield NorthshireValley` puts Owshield about 32 yards ahead of it (both work offline); then
`owbot --user openwow --pass openwow --enter Owshield --seconds 120 &`, and
`openwow --login owtest:owtest --char Owtwo --frames 600 --screenshot out.ppm`. Owshield is the figure on the
road, left of centre: crop and enlarge it. The window is clamped to the screen size.

A character that does not show up at all may be a **ghost** (owbot prints "we are a ghost" and health 1): living
players do not see ghosts, and openwow draws its own ghost translucent. `tools/server.sh cmd "revive NAME"` offline
leaves it saved at 0,0,0, so `tele name` it after. A server just started still loads for about 30 s after
`tools/server.sh wait` (owbot: "world: receive timed out").

**Follow (T-0371)**, with the release build (the debug one drew about 4 frames a second, and its
`--lua-after` at 12 s had not run 70 s in): Owshield at NorthshireValley under `owbot --seconds 70`, then
`openwow -v --login owtest:owtest --char Owcastbar --lua-after 6 'SendChatMessage(".go xyz -8940 -128 85 0", "SAY")'
--lua-after 9 'FollowUnit("Owshield")' --lua-after 11 'FollowUnit("Owshield")' --frames 1200` (from `$home` the
leader is 31.8 yards away, beyond the follow's 30; a `.go` Z under the ground drops us through it; the first
FollowUnit only asks for the name, docs/re/click-to-move.md "Follow"). The log's `hud: follow runs/stands at N
yards` lines are the follow. For a moving leader, log the original in as Owshield instead (`tools/run-original.sh
--hook`, `DefaultServerLogin("openwow", "openwow")`, character 2) and drive it with `tools/orig-lua.sh
'MoveForwardStart()'`; for the original as the follower, `tools/orig-lua.sh 'FollowUnit("Owcastbar")'` while
openwow walks with `--lua-after S 'MoveForwardStart()'` and `--capture F.owpk`, then
`owtool pkt dump F.owpk --hex | tools/pkt_moves.py --received` prints the original's moves.

**Action keys through FrameXML (T-0328)**: `--press-key-after S KEY` presses and releases a key the way SDL
delivers it (the frames, then Bindings.xml), e.g. `openwow -v --login owtest:owtest --char Owcastbar --tab-after 6
--press-key-after 10 2 --frames 300 --shot-every 5 --screenshot out.ppm`. Owcastbar is a level-1 human mage made for
this, with Fireball on `2` and Frost Armor on `3` (self-cast, so it shows the global-cooldown sweep without a target).

**Chat through ChatFrame1 (T-0329)**: `--type-after S TEXT` types text into the edit box that has the focus (after
an `ENTER`, which runs the OPENCHAT binding), as SDL's text input. What was run, with an original client of our own
logged in as owtest/Owtwo beside it (docs/re/chat-frame.md "How it was measured"):

```
openwow -v --login openwow:openwow --char Owshield \
  --press-key-after 10 ENTER --type-after 11 "hello from framexml" --press-key-after 12 ENTER \
  --press-key-after 14 ENTER --type-after 15 "/w Owtwo psst from framexml" --press-key-after 16 ENTER \
  --press-key-after 18 ENTER --type-after 19 "/join OwChatTest" --press-key-after 20 ENTER \
  --press-key-after 24 ENTER --type-after 25 "/1 channel line" --press-key-after 26 ENTER \
  --frames 1500 --shot-every 250 --screenshot chat.ppm
# meanwhile, 45 s in: tools/orig-lua.sh 'SendChatMessage("hi back from the original", "WHISPER", nil, "Owshield")
#   SendChatMessage("orig in channel", "CHANNEL", nil, tostring((GetChannelName("OwChatTest"))))'
```

**The logs' chat lines (T-0281)**: xp and item pushes as CHAT_MSG_COMBAT_XP_GAIN / CHAT_MSG_LOOT. Only the last
`--command-after` is kept, so GM commands go through `SendChatMessage` in `--lua-after`; `print` goes to the chat
frame, so the recorded events come out through `error()` in the log. What was run (it printed `You gain 170
experience.` and `You receive item: [Tough Wolf Meat]x8.`):

```sh
SETUP='OwL = {}; local f = CreateFrame("Frame"); for _, e in ipairs({"CHAT_MSG_COMBAT_XP_GAIN", "CHAT_MSG_LOOT",
  "CHAT_MSG_SYSTEM", "UI_INFO_MESSAGE"}) do f:RegisterEvent(e) end; f:SetScript("OnEvent", function(self, e, a1)
  table.insert(OwL, e .. "|" .. tostring(a1)) end)'
DUMP='error("OWL " .. #OwL .. "\n" .. table.concat(OwL, "\n"))'
openwow --login owtest:owtest --char Owcastbar --frame-ms 250 --lua-after 4 "$SETUP" \
  --lua-after 6 "SendChatMessage('.quest add 33', 'SAY')" --lua-after 9 "SendChatMessage('.quest complete 33', 'SAY')" \
  --lua-after 12 "SendChatMessage('.quest reward 33', 'SAY')" --lua-after 22 "$DUMP" --frames 110 2>&1 | grep -A12 OWL
```

**Channels (T-0350)**: the same recorder with the UNIT_SPELLCAST_* events and `UnitChannelInfo(unit)` in the
handler; Evocation is a channel that needs no target. What was run (both clients: SUCCEEDED, CHANNEL_START, and
CHANNEL_STOP 8.0 s later, the bar reading "Channeling"; docs/re/action-bar.md "Events"):

```sh
openwow -v --login owtest:owtest --char Owcastbar --frame-ms 250 --lua-after 4 "$SETUP" \
  --lua-after 5 "SendChatMessage('.learn 12051', 'SAY')" --lua-after 8 "CastSpellByName('Evocation')" \
  --lua-after 11 "$DUMP" --lua-after 20 "$DUMP" --frames 90 --shot-every 44 --screenshot evo.ppm
# the original (tools/run-original.sh --hook, logged in as Owcastbar): tools/orig-lua.sh -f setup.lua, then
tools/orig-lua.sh 'SendChatMessage(".cooldown", "SAY")'; tools/orig-lua.sh 'CastSpellByName("Evocation")'
tools/orig-lua.sh 'OwPrint(UnitChannelInfo("player"))'               # 3 s in
tools/orig-lua.sh 'for i = 1, #OwL do OwPrint(OwL[i]) end'           # after the 8 s
```

**Gossip (T-0334)**: `--interact-after S NAME` right-clicks the nearest unit with that name once (teleporting next to
it first with `.go xyz` when it is out of reach, so a GM account). The check against the original (docs/re/gossip.md):

```sh
S=.re-cache/T-0334   # our-setup.lua records the GOSSIP_* events into OwG; DUMP prints them and the state
openwow --login owtest:owtest --char Owcastbar --command-after 3 ".tele goldshire" --lua-after 8 "$(cat $S/our-setup.lua)" \
  --interact-after 20 "Innkeeper Farley" --lua-after 40 "$DUMP" --lua-after 42 "SelectGossipOption(2)" \
  --lua-after 55 "$DUMP" --lua-after 57 "SendChatMessage('.go xyz -9459 45 57', 'SAY')" --lua-after 75 "$DUMP" --frames 330
# the original, Owcastbar in the inn: tools/orig-lua.sh -f $S/oracle-setup.lua, then
#   tools/orig-lua.sh 'TargetUnit("Innkeeper Farley") InteractUnit("target")' and tools/orig-lua.sh -f $S/oracle-dump.lua
```

(DUMP is the `--lua-after` error-dump of the tooltip check below with `GetGossipText()`, `GetGossipOptions()` and the
recorded events.) Both showed GOSSIP_SHOW with Farley's text and three options, `GOSSIP_CONFIRM_CANCEL GOSSIP_SHOW`
after option 2, and one GOSSIP_CLOSED after the teleport (debug build, 2026-11-09).

**Quests (T-0335)**: `--interact-after`, `--tab-after` and `--attack-after` can be given more than once. The live
check of docs/re/quests.md, with a recorder of the quest events (`setup.lua`: a frame registered for QUEST_*,
GOSSIP_*, UI_INFO_MESSAGE and CHAT_MSG_SYSTEM appending to a global) and a dump that raises the dialog's and the log's
answers as one Lua error (`dump.lua`, read back with `sed -n '/QDUMP/,/QEND/p'`), debug build:

```sh
export OPENWOW_CLIENT_DIR=/mnt/big_media/Downloads/WarmaneLocal
O="build/debug/src/app/openwow --login owtest:owtest --char Owcastbar"
# take A Threat Within from Deputy Willem
$O --command-after 3 ".tele northshire" --lua-after 6 "$(cat setup.lua)" --interact-after 15 "Deputy Willem" \
  --lua-after 30 "SelectGossipAvailableQuest(1)" --lua-after 38 "$(cat dump.lua)" --lua-after 40 "AcceptQuest()" \
  --lua-after 50 "$(cat dump.lua)" --frames 800 2>run.err
# hand it in at Marshal McBride (the chain shows Kobold Camp Cleanup's details next)
$O --command-after 3 ".tele northshire" --lua-after 6 "$(cat setup.lua)" --interact-after 15 "Marshal McBride" \
  --lua-after 30 "if GossipFrame:IsShown() then SelectGossipActiveQuest(1) else SelectActiveQuest(1) end" \
  --lua-after 40 "GetQuestReward()" --lua-after 50 "$(cat dump.lua)" --frames 900 2>run.err
# (accept Kobold Camp Cleanup the same way) one kill at the kobold camp: "Kobold Vermin slain: 1/10"
$O --command-after 3 ".go xyz -8772 -112 85" --lua-after 6 "$(cat setup.lua)" --attack-after 14 \
  --lua-after 17 "SendChatMessage('.damage 100000', 'SAY')" --lua-after 40 "$(cat dump.lua)" --frames 700 2>run.err
```

Then `.quest complete 7`, `.quest add 18`, `.quest complete 18` (GM chat), McBride's hand-in, and Brotherhood of
Thieves at Deputy Willem with `CompleteQuest()` on its progress page and `GetQuestReward(2)`: "Received item:
[Militia Hammer]", the log empty.

**Auras (T-0345)**: the server's `.aura <spell>` puts an aura on the selected unit (else on oneself), `.unaura all`
takes them off. What was run to compare UnitAura's lists with the original (docs/re/unit-auras.md; `$S` is a
scratch directory, each `openwow` line is its own run, and the two clients cannot be on one account at once -
the second login disconnects the first):

```sh
cat > $S/dumpu.lua <<'LUA'
local t = {} for _, f in ipairs({"HELPFUL", "HARMFUL"}) do for i = 1, 40 do local n, r, ic, c, d, du, ex, ca, st, co, id = UnitAura(U, i, f) if not n then break end t[#t+1] = table.concat({f, i, n, r, tostring(ic), c, tostring(d), du, ex > 0 and "timed" or "0", tostring(ca), tostring(st), tostring(co), id}, "|") end end
LUA
DUMPT="local U = 'target' $(cat $S/dumpu.lua) error('OWL ' .. #t .. ' ' .. tostring(UnitName(U)) .. '\n' .. table.concat(t, '\n'))"
say() { echo "SendChatMessage('$1', 'SAY')"; }
# ours: Willem's auras as first seen, then put on one by one (the dumps are the "OWL" lines of the log)
openwow --login owtest:owtest --char Owcastbar --frame-ms 250 --interact-after 5 "Deputy Willem" \
  --lua-after 8 "$DUMPT" --lua-after 9 "$(say '.unaura all')" --lua-after 11 "$(say '.aura 21562')" \
  --lua-after 13 "$(say '.aura 168')" --lua-after 15 "$(say '.aura 467')" --lua-after 17 "$(say '.aura 6136')" \
  --lua-after 19 "$DUMPT" --frames 90 2>&1 | grep -A5 OWL
# the original (tools/run-original.sh --hook, logged in as Owcastbar): the same, a command at a time
tools/orig-lua.sh 'TargetUnit("Deputy Willem") SendChatMessage(".unaura all", "SAY")'
tools/orig-lua.sh 'SendChatMessage(".aura 21562", "SAY")'      # then 168, 467, 6136
(echo 'TargetUnit("Deputy Willem") local U = "target"'; cat $S/dumpu.lua;
 echo 'OwPrint("N", #t, tostring(UnitName(U))) for _, l in ipairs(t) do OwPrint(l) end') > $S/orig-dump.lua
tools/orig-lua.sh -f $S/orig-dump.lua
```

**Vendors and trainers (T-0336)**: only the last `--command-after` is kept, so further GM commands go through
`--lua-after S "SendChatMessage('.cmd', 'SAY')"`. The scripts are in `.re-cache/T-0336` (local): `setup.lua` records the
MERCHANT_*, TRAINER_*, GOSSIP_*, UI_ERROR_MESSAGE, PLAYER_MONEY and LEARNED_SPELL_IN_TAB events into `OwSeen`, `dump.lua`
(the vendor: money, rows, buyback, repair cost, durabilities, bags) and `tdump.lua` (the trainer: services, filters, the
spellbook's size) raise the state as one Lua error, read back with `sed -n '/MDUMP/,/MEND/p'`; `train.lua` buys the first
available service. Debug build, Owcastbar at Northshire:

```sh
export OPENWOW_CLIENT_DIR=/mnt/big_media/Downloads/WarmaneLocal
R=.re-cache/T-0336; D="$(cat $R/dump.lua)"; O="build/debug/src/app/openwow --login owtest:owtest --char Owcastbar"
# buy row 3 at Godric Rothgar (35c), sell it from the bags (+7c, one buyback row), buy it back (-7c)
$O --command-after 10 ".modify money 1000" --lua-after 6 "$(cat $R/setup.lua)" --interact-after 15 "Godric Rothgar" \
  --lua-after 30 "$D" --lua-after 32 "BuyMerchantItem(3)" --lua-after 40 "$D" \
  --lua-after 42 "local want = GetMerchantItemLink(3):match('item:(%d+)') for b=0,4 do for s=1,GetContainerNumSlots(b) do local l=GetContainerItemLink(b,s) if l and l:match('item:(%d+)')==want then UseContainerItem(b,s) return end end end" \
  --lua-after 50 "$D" --lua-after 52 "BuybackItem(1)" --lua-after 60 "$D" --frames 1300 2>run.err
# wear the gear down (spell 45317, 10% durability), repair the robe with the repair cursor, then everything
$O --command-after 3 ".tele northshire" --lua-after 6 "$(cat $R/setup.lua)" --lua-after 9 "SendChatMessage('.cast self 45317', 'SAY')" \
  --interact-after 15 "Godric Rothgar" --lua-after 30 "$D" \
  --lua-after 32 "ShowRepairCursor() PickupInventoryItem(5) HideRepairCursor()" --lua-after 40 "$D" \
  --lua-after 42 "RepairAllItems()" --lua-after 50 "$D" --frames 1000 2>run.err
# learn Arcane Intellect at Khelden Bremen through his gossip (unlearned first), then show the used services, close
$O --command-after 3 ".tele northshire" --lua-after 6 "$(cat $R/setup.lua)" --lua-after 8 "SendChatMessage('.unlearn 1459', 'SAY')" \
  --interact-after 15 "Khelden Bremen" \
  --lua-after 28 "local o={GetGossipOptions()} for i=1,#o,2 do if o[i+1]=='trainer' then SelectGossipOption((i+1)/2) return end end" \
  --lua-after 40 "$(cat $R/tdump.lua)" --lua-after 42 "$(cat $R/train.lua)" --lua-after 52 "$(cat $R/tdump.lua)" \
  --lua-after 54 "SetTrainerServiceTypeFilter('used', 1)" --lua-after 58 "$(cat $R/tdump.lua)" \
  --lua-after 60 "CloseTrainer()" --lua-after 64 "$(cat $R/tdump.lua)" --frames 1100 2>run.err
```

The money after each step matched the characters table (`mariadb ... acore_characters`, read-only), and the spell was in
character_spell. The repair cost the client shows is higher than AzerothCore charges (docs/re/server-quirks.md).

**Lua in the game UI (T-0333)**: `--lua-after S CODE` runs CODE once in FrameXML's VM S seconds after the UI loaded.
`print` there does not reach stdout, but a Lua error is logged whole (`game ui: lua: ...`), so a dump collects its
lines and raises them. The tooltip check (docs/re/tooltip.md), compared with the original's `tt-orig.txt` from
`tools/orig-lua.sh` running the same script:

```sh
S=.re-cache/T-0333
CODE="local B={} OwPrint=function(...) local t={} for i=1,select('#',...) do t[#t+1]=tostring((select(i,...))) end B[#B+1]=table.concat(t,'\t') end $(cat $S/ttdump.lua)
error('\nTTDUMP\n'..table.concat(B,'\n')..'\nTTEND', 0)"
timeout 90 build/release/src/app/openwow --login owtest:owtest --char Owcastbar --lua-after 5 "$CODE" --frames 20000 \
  2>err.txt >/dev/null
sed -n '/^TTDUMP/,/^TTEND/p' err.txt | sed '1d;$d' > tt-ours.txt   # then diff with $S/tt-orig.txt
```

ChatFrame1 showed the MOTD lines in the system colour, `[Owshield] says: hello from framexml`, `To [Owtwo]: psst
from framexml`, `Joined Channel: [1. OwChatTest]`, `[1. OwChatTest] [Owshield]: channel line`, the whisper and the
channel line from the original; the original's trace had Owshield's whisper, channel join and channel line. The
debug build runs at ~4 fps there (world collision, not the UI), so the timings are generous.

**Macros (T-0195)**: Owbot (account openwow) has a character macro "OwTest" on slot 12 (`=`): `/say macro works`,
`/cast Sinister Strike`. `openwow --login openwow:openwow --char Owbot --cast-every 6 --cast-slot 12 -v` logs
`session: 1 character macro(s)`, `hud: running macro 16777217 "OwTest"` and the say. A new macro has to come from the
original client (CreateMacro + PickupMacro + PlaceAction, then a logout uploads it) - **start your own original; a
running one may be the user's**.

**Pets (T-0196)**: the warlock **Owlock** (account owtest) did not start with Summon Imp on this server; teach it
from the console, then summon and press the pet bar unattended:
`tools/server.sh cmd "player learn Owlock 688"`, then
`openwow --novsync --login owtest:owtest --char Owlock --cast-spell-after 2 688 --pet-action-after 20 3 -v`
(`--cast-spell-after S ID` casts a spell that is not on the bar, `--pet-action-after S N` presses pet slot N; by hand
Ctrl+1..0). `-v` logs `session: pet 0x... (family 23)` and `session: pet action 0x7000000`.

**Ground spells (T-0201)**: the mage **Owmage** (account owtest) was levelled to 20 and taught Blizzard from the
console (`character level Owmage 20`; `player learn Owmage 10` needs it online, e.g. under `owbot --enter Owmage`;
`revive Owmage` and `tele name Owmage NorthshireValley` if it died to the mobs where it stood). Then, in a release
build (the debug build runs the player at about 1 fps):
`openwow -v --login owtest:owtest --char Owmage --cast-spell-after 6 10 --click-after 8 0.5 0.6 --capture F.owpk`
(`--click-after S X Y` left-clicks once at fractions of the window). `-v` logs `spellbar: Blizzard waits for a
place`, the ray (`world: ray from ...`) and `spellbar: Blizzard at (x, y, z)`; the capture holds SMSG_SPELL_GO with
that destination and the waves (spell 42208) after MSG_CHANNEL_START.

**Sitting (T-0166)**: X sits down and stands up (in water it sinks, like C). `--sit-after S` presses it once,
S seconds after the HUD came up; moving stands the character up again, as in the client. Another player's
sitting shows the same way: run a second `openwow` as Owshield with `--sit-after` and watch it from Owtwo
(`-v` logs `unit 0x...: stand state 0 -> 1`).

**Melee (T-0123)**: `--attack-after S` makes the client attack the nearest hostile after S seconds in
the world (the right mouse button does it by hand, and releasing it stops again), so a fight can be
recorded unattended. It walks to what it picks, asks for swings when close enough, and moves on when
the server refuses one (a rabbit or a turkey looks hostile to us but is not to the server, T-0122):

```sh
build/debug/src/app/openwow --login owtest:owtest --char Owtwo --attack-after 3 \
    --frames 900 --screenshot fight.ppm -v
```

Look for `hud: attacking 0x…`, `session: 0x3eb attacks 0x…` (ours) and the other way round, then
`hud: 0x3eb -> 0x…: 7 at 12.3s` for every swing. The server's own view: `tools/server.sh cmd "pinfo
Owtwo"` shows the level and xp (a kill raises them), and
`owtool pkt dump <capture> --hex | grep -A1 0x14` shows the state updates. Wolf packs can kill a
fresh character within a minute, so `tools/server.sh cmd "revive Owtwo"` between runs.

**Death and the ghost (T-0075)**: `--release-after S` presses R for you S seconds in
(`CMSG_REPOP_REQUEST`), so an unattended run can walk its ghost out of the graveyard. Northshire
is a safe zone, so the test character has to meet something: put it somewhere hostile first
(`tools/server.sh cmd "tele name Owtwo WestfallLighthouse"`) and then
`--attack-after 3 --release-after 40 --frames 3000 --screenshot ghost.ppm -v`. The log should say
`session: we died`, `our corpse is 0xf101…`, `released our spirit` and `we are a ghost`, and the
screenshot shows the translucent spirit with "You are a spirit" on the HUD. `tools/server.sh cmd
"revive Owtwo"` brings the character back while the client runs, which the client reports as the
ghost bit going away.

**Bags and the character frame (T-0332)**: `--click-after` may be given several times. At 1920x1200 the backpack
button is (0.857, 0.967), the character button (0.537, 0.972), the backpack's slots 1 and 3 (0.884, 0.697) and
(0.946, 0.697), the main-hand slot (0.101, 0.592). Unequip the sword into the backpack and put it back on:

```sh
openwow -v --login owtest:owtest --char Owtwo --size 1920x1200 --click-after 12 0.537 0.972 \
  --click-after 15 0.101 0.592 --click-after 17 0.857 0.967 --click-after 20 0.857 0.967 \
  --click-after 23 0.946 0.697 --click-after 26 0.101 0.592 --frames 1300 --shot-every 100 --screenshot eq.ppm
```

**LootFrame (T-0331)** in our client: right-click a lootable corpse (or `--loot-after S`: the nearest one; a GM
account teleports onto it with `.go xyz` when it is out of reach) and LootFrame opens; `--click-after S X Y` clicks
the frames first. Kobolds at Fargodeep Mine, killed with a GM command (`--command-after S TEXT`), with the release
build (the debug one is too slow for the timings):

```sh
openwow -v --login owtest:owtest --char Owtwo --size 1920x1200 --autorun-delay 8 --say ".gm off" \
  --yell ".tele FargodeepMine" --attack-after 25 --command-after 45 ".damage 100000" --loot-after 52 \
  --click-after 64 0.01 0.705 --frames 3000 --shot-every 150 --screenshot loot.ppm
```

**Click-to-move (T-0339)**: with `autoInteract` on, `--loot-after` and `--interact-after` walk to a target out of
reach instead of teleporting. What was run (release build; the log said `click-to-move to ... (action 6), 20.00
yards away, stopping 3.67 yards from it`, `arrived`, `loot window ...: 7 copper, 1 items`, and LootFrame was on the
screenshots). The kobold picked varies: one that dies on a ledge is refused by the server (we arrive in the plane),
and a walk into the mine mouth's timbers gives up, as there is no path finding.

```sh
openwow -v --login owtest:owtest --char Owcastbar --size 1280x800 \
  --lua-after 4 'SetCVar("autoInteract","1"); SendChatMessage(".tele FargodeepMine","SAY")' --attack-after 14 \
  --lua-after 30 'SendChatMessage(".damage 100000","SAY")' --lua-after 33 'SendChatMessage(".go xyz -9888 215.5","SAY")' \
  --loot-after 38 --frames 2700 --screenshot ctm.ppm --shot-every 100
```

**A place and the attack walk (T-0372)**: `--right-click-after S X Y` right-clicks once at fractions of the
window (a unit there takes it; else, with `autoInteract` on, the ground is a place to walk to: 0.5 0.5 is a few
yards ahead). `--interact-after S NAME` on a hostile unit is the attack right-click. What was run (release build;
Owcastbar had died and logged in as a ghost, so it is revived first; the log said `click-to-move to attack ...,
21.22 yards away, stopping 5.50 yards from where it stood`, `0x432 attacks ...`, and the capture's last
`MSG_MOVE_STOP` was 5.27 yards from the dummy):

```sh
openwow -v --login owtest:owtest --char Owcastbar --size 1280x800 \
  --lua-after 3 'SendChatMessage(".revive","SAY")' \
  --lua-after 5 'SetCVar("autoInteract","1"); SendChatMessage(".go xyz -9880 205","SAY")' \
  --lua-after 9 'SendChatMessage(".npc add temp 12385","SAY")' --lua-after 11 'SendChatMessage(".go xyz -9895 220","SAY")' \
  --interact-after 16 "Mortar Team Advanced Target Dummy" --lua-after 26 'StopAttack()' --frames 1100 --capture ours.owpk
owtool pkt dump ours.owpk --hex | tools/pkt_moves.py
```

The original did the same as Owshield (`tools/run-original.sh --hook`, character 2): `.go xyz` and `.npc add temp`
through `SendChatMessage`, then `tools/orig-lua.sh 'SetCVar("autoInteract","1") TargetUnit("Mortar Team Advanced
Target Dummy")'` and `tools/orig-lua.sh 'InteractUnit("target")'` (InteractUnit is the right-click); its own moves
are in the hook's capture under `captures/` (`tools/pkt_moves.py` without `--received`). Kobold Tunnelers wander
near that spot; something there killed both characters once.

**Skinning (T-0369)**: `--loot-after` may be given more than once and also right-clicks a corpse to skin;
`--interact-after S NAME` is a whole right-click, so on a hostile unit it attacks. What was run (release build,
Owtwo, which has Skinning 75 and a Skinning Knife from `.learn 8613`, `.setskill 393 75 75`, `.additem 7005`; it
stood among Elwynn's wolves at about -9296 93). The log said `click-to-move ... (action 6)`, `loot window ...: 2
items`, then `click-to-move ... (action 9), 17.14 yards away, stopping 4.50 yards from it`, `we cast 8613`,
`casting Skinning (1500 ms)`, `loot window ...: 0 copper, 1 items`. Young Wolves are not skinnable on AzerothCore,
and a `.npc add temp` creature's corpse vanishes when it dies.

```sh
openwow -v --login owtest:owtest --char Owtwo --size 1280x800 \
  --lua-after 4 'SetCVar("autoInteract","1"); SetCVar("autoLootDefault","1"); SendChatMessage(".revive","SAY")' \
  --interact-after 8 "Mangy Wolf" --lua-after 11 'SendChatMessage(".damage 100000","SAY")' --loot-after 16 \
  --keys "32+backward 35-backward" --loot-after 39 --frames 1800
```

The click at (0.01, 0.705) is LootButton1 at 1920x1200; `tools/server.sh cmd "pinfo Owtwo"` shows the money taken.

**Looting (T-0330)**: `owbot --loot N` kills the nearest creature with `.damage 100000` (a GM account; `.die`
gives no loot on AzerothCore), teleports onto it with `.go xyz`, right-clicks it, takes everything and checks the
backpack fields for the item; it exits 0 on the first corpse with an item, and tries up to N creatures. Owlooter
(account owtest) is the character made for it; anything goes on it.

```sh
tools/server.sh testing on && tools/server.sh start && tools/server.sh wait
build/debug/src/tools/owbot/owbot --user owtest --pass owtest --enter Owlooter --loot 8 --seconds 120 -q
tools/server.sh stop && tools/server.sh testing off
```

**Chat (T-0124)**: `--say TEXT`, `--yell TEXT` and `--whisper NAME TEXT` send one line each once we
are in the world (the chat box without a keyboard; `/y`, `/w name` and `.tele …` work in the box too,
and a leading `.` is just chat the server parses). `owbot` has the same two options, so the round
trip needs two clients. openwow speaks the character's race's language (ChrRaces' BaseLanguage, T-0258); owbot
has no DBCs and always sends Common, so run it as an **Alliance** character: the server drops a Horde
character's Common without an answer, GM commands (`--loot`'s `.damage`, `.go`) included.

```sh
build/debug/src/tools/owbot/owbot --user openwow --pass openwow --enter Owshield --seconds 130 &
sleep 30   # let owbot reach the world first: whispers to an absent character are dropped
build/debug/src/app/openwow --login owtest:owtest --char Owtwo \
    --say "hello Northshire" --whisper Owshield "psst, meet me here" \
    --frames 800 --screenshot chat.ppm -v
```

The client logs `we say`, `session: chat 0x3eb type 0x1: hello Northshire` (the server echoes our own
line) and `session: chat 0x3ec type 0x9: psst, meet me here` (the whisper-inform echo); owbot prints
`36.5s Whisper #0x3eb: psst, meet me here`. The screenshot shows the chat box with the lines, the
server's own in gold and the whisper in purple. A whisper to a **GM** character is refused with
`SMSG_CHAT_PLAYER_NOT_FOUND` until that character has used `.whispers on` once (run the client as
`openwow/openwow` with `--say ".whispers on"`), which the chat box then shows as "Player Owshield
not found.". `--say "/join General"` joins a channel (the session then logs `we joined [General]`).

### Swimming (T-0125, T-0155)

SDL runs offscreen for unattended runs, so a run cannot be steered with the keyboard. `--face DEG`
points the character that way once (the mouse's stand-in), `--autorun` holds forward and `--autosink`
holds swim-down (the crouch key); `--autorun-delay S` starts them S seconds after launch.

**`LakeEverstill` puts the character on the Lakeshire bridge**, 15 yards above the water (z 71.6, the
surface is 56.2, the bed 45.5): running along the bridge (`--face -25` or `155`) never gets wet. The
reliable way in is by hand: jump off the north side of the bridge (turn ~90 degrees left from the
spawn facing). The server saves the position on logout, so after that one jump every later run starts
in the lake:

```sh
tools/server.sh cmd "revive Owtwo"; tools/server.sh cmd "tele name Owtwo LakeEverstill"
build/debug/src/app/openwow --login owtest:owtest --char Owtwo -v      # jump in, close the window
# from then on, starting in the water: dive, then slide along the bed
build/debug/src/app/openwow --login owtest:owtest --char Owtwo \
    --autorun --autosink --autorun-delay 3 --frames 1200 --capture swim.owpk -v
owtool pkt dump swim.owpk | grep -E '0x0CA|0x0CB'    # MSG_MOVE_START_SWIM / STOP_SWIM
```

The status line names the state and the heights, so a capture's log is enough:
`player at (-9331.6, -2235.2, 45.90) facing 26 deg, animation 42, terrain at 45.90, water at 56.2, swimming under`
(`animation 42` is `Swim`; on the bed z equals `terrain at`). `characters.position_z` after logout
says the same from the server's side.

Two traps: **the server drowns a character** that stays under for about a minute (the breath bar at
the top shows how long is left; `-v` logs `session: mirror timer 1 started at ...`), and **a window in the background runs at 30 fps** (`maxFPSBk`, T-0254), so `--frames`
goes by slower than in front - pass `--novsync` to run uncapped, but then `--frames` goes by at ~200 fps
(1100 frames is 8 s).

Which water is where: `--login -v` logs one `liquid: tile X,Y instance type T at chunk (x, y),
heights lo..hi` line per MH2O instance in the loaded tiles, so the nearest chunk to the character's
position is where to face. `tools/server.sh cmd "tele name <char> <game_tele>"` only takes one word,
and `SELECT name, position_x, position_y, position_z FROM game_tele` (read-only) finds one in a lake.

**`authserver` exits right after `start` with "No valid realms specified"** when it starts before the
worldserver has marked the realm online (seen 2026-10-14; `realmlist.flag` was already 0 afterwards). Run
`tools/server.sh start` again once port 8085 is open: it starts only what isn't running.

On exit openwow asks for a logout, but outside rest areas that is a 20 s countdown it doesn't wait for, and
AzerothCore keeps a disconnected character in the world for a while (docs/re/server-quirks.md); logging in
again attaches to it. A character that died (`pinfo <name>` says "Alive ?: No") comes back with
`tools/server.sh cmd "revive <name>"`.

### Bones: drown a character and revive it (T-0163)

What worked on 2026-10-21 (Owtwo, level 3), after several tries - each step is its own run, and the server saves
the position at logout, so the next run starts where the last one ended:

```sh
tools/server.sh cmd "tele name Owtwo LakeEverstill"            # the Lakeshire bridge
# 1. into the lake: off the bridge's side, over the rail (ends swimming at about (-9399, -2376))
build/debug/src/app/openwow --login owtest:owtest --char Owtwo --face 245 --autorun --autojump --autorun-delay 3 --frames 560
# 2. drown and release: sink to the bed and stay (no --autorun, or the character swims off), the breath bar runs out
#    after 60 s and the character dies ~10 s later; --release-after counts from the HUD, so leave it room
build/debug/src/app/openwow --novsync --login owtest:owtest --char Owtwo --autosink --autorun-delay 2 \
    --release-after 100 --frames 30000 -v           # --novsync: ~200 fps, so 30000 frames is ~2.5 minutes
# 3. revive **while a client is online** (release first: bones are made from a corpse, and there is none before)
build/debug/src/app/openwow --novsync --login owtest:owtest --char Owtwo --frames 6000 -v &
sleep 15; tools/server.sh cmd "revive Owtwo"
```

`revive` (AzerothCore's HandleReviveCommand) calls SpawnCorpseBones on the corpse, which stays where the body died,
while the character comes back at the graveyard where its ghost was. An offline `revive` is OfflineResurrect: no
bones until the next login (then the corpse turns into bones at login). Going back to the spot, `-v` logs
`corpse 0x...: World\Generic\PassiveDoodads\DeathSkeletons\<Race><Gender>DeathSkeleton.mdx` per bones in range
(orig: CGCorpse_C_GetModelPath 0x00705670).

Caveats: bones live **60 minutes** (AzerothCore's `Corpse::IsExpired`); the murlocs on the lake bed kill a level 3
that swims around down there; a rock on the bed stops a straight swim, so check the death position in the `-v`
status lines before planning the way back; and without `--novsync` a window in the background runs at 30 fps, which
stretches every `--frames` count.

**A window in the background runs at 30 fps** (T-0254, docs/re/frame-rate.md). Like the original, the loop is capped
at `maxFPS` (200, `--max-fps N`) and, without keyboard focus or covered, at `maxFPSBk` (30, `--max-fps-bk N`). With
vsync (FIFO) the compositor hands a window it considers hidden a swapchain image about once a second; the loop then
skips drawing and keeps going, and `-v` prints both rates: `30.3 fps, 1.0 drawn`. (Before T-0254 the whole client
waited in `vkAcquireNextImageKHR` and ran at 1 fps, T-0220.) `--novsync` lifts both caps unless they are given, for
`--stats` and fast unattended runs (~200 fps online, ~1500 in a dead or quiet scene).

**A death knight (T-0255).** The server allows one on an account with a level 55 character, so raise one first
(owtest is a GM): `openwow ... --char Owmage --say ".character level Owtwo 55"`, then
`owbot --user owtest --pass owtest --create Owdk --race 1 --class 6`. It starts in Ebon Hold (map 609), which a
death knight may only leave in GM mode: `--say ".gm on" --yell ".go xyz -4932 -1143 501.6 0"` (the yell's teleport
lands as the session ends), then `--say ".gm off"` once there - Ironforge's training dummies (level 60-83), which
never die. The `--attack-after` debug line names the nearest attackable unit with its position, for `.go xyz`.
**Item slots (T-0194).** Owdwarf (a level-10 dwarf hunter, account owtest) starts with water and jerky on buttons
11/12. `--set-action SLOT TYPE ID` puts an action on bar slot SLOT (0..143; type 0 spell, 64 macro, 128 item) as
the chat lines go out; the server keeps it, but the login's own SMSG_ACTION_BUTTONS may overwrite our copy that
session, so press it in the next run:
`openwow --login owtest:owtest --char Owdwarf --set-action 11 128 6948` (the Hearthstone on button 12), then
`openwow -v --login owtest:owtest --char Owdwarf --cast-every 5 --cast-slot 12` logs `session: we use item ... (bag
0xff slot 25) for 8690` and `spellbar: casting Hearthstone (10000 ms)`.

Runes: `openwow --login owtest:owtest --char Owdk --novsync --cast-every 1.2 --cast-slot 3 -v` (slot 3: Icy Touch)
logs `runes: 45477 spent 0x3f -> 0x2f (ours had 0x3f)` per rune list and `spellbar: Not enough runes` for our own
refusals.

## Native headless client (owbot)

```sh
build/debug/src/tools/owbot/owbot --user openwow --pass openwow                      # list characters
build/debug/src/tools/owbot/owbot --user openwow --pass openwow --enter Owbot --seconds 20 --capture captures/owbot.owpk
build/debug/src/tools/owbot/owbot --user openwow --pass openwow --enter Owshield --seconds 60 \
    --say "Owshield here" --whisper Owtwo "psst"          # say/whisper once, print what comes in
build/debug/src/tools/owbot/owbot --user owtest --pass owtest --create Newname          # make a test character
build/debug/src/tools/owtool/owtool auth --user openwow --pass openwow               # logon server only
```

Compare `captures/owbot.owpk` with a capture from the original client (`owtool pkt dump`).

## Original client under Wine

```sh
tools/run-original.sh                 # runs from .re-cache/client-run (overlay; install stays untouched)
tools/run-original.sh --hook          # inject this checkout's hook DLL (build preset `hook` first)
```

The overlay symlinks everything from the read-only install, except `WTF Cache Logs Errors Screenshots`, which
are real copies, and `Interface`, which starts empty (vanilla UI, no third-party addons). WTF settings: realmlist `localhost`, account name pre-filled.

**Seeing it:** `tools/orig-capture.sh out.png` saves the next frame (hook `capture` group).

**Driving it without a GUI:** with `--hook`, `tools/orig-lua.sh '<lua>'` runs Lua inside the original client
(e.g. `DefaultServerLogin("openwow", "openwow")`, then `CharSelectEnterWorldButton:Click()`). Verify with a capture
or `mariadb -uacore -pacore -N -e "select online from acore_characters.characters where name='Owbot'"`. See docs/re/hook.md.
World packets are captured to `captures/*.owpk`; read them with `owtool pkt dump`. `owtool pkt gameobjects`
lists the gameobjects a capture creates (display, position, orientation, unpacked rotation, state/type).
`owtool pkt objects` lists every object a capture creates (guid, type, position and a few fields by type)
and each later values update of those fields.

**Automation pitfalls (2026-10-11):**
- **Warden:** with Warden on, the hooked client can hang on the server's Warden module request
  (a 480-byte `SMSG_WARDEN_DATA` that is never answered), and the loading bar stops at 50%.
  Disable Warden for the session (rules above).
- **Slow login:** entering the world can take about 5 minutes under Wine. The client loads locally
  before it sends `CMSG_PLAYER_LOGIN`. Wait on `characters.online = 1`, not on a fixed sleep.
- **Teleports:** `.go xyz` into an area the client hasn't streamed yet can drop the character
  through the world, which kills it. Run `.gm fly on` first.
- **Reviving:** use `RepopMe()`, then `.revive` from chat, then `StaticPopup1Button1:Click()`.
- **Position:** `.gps` prints it into the chat, which you can read from a capture.

**Screenshots:** the desktop is GNOME on Wayland, so `grim`, `import` and `xdotool` cannot capture other
windows. Use the hook (`tools/orig-capture.sh`).

## Comparing against the original

- **Packets:** the hook packet logger writes both directions to `captures/` (gitignored).
  The native client should produce byte-identical client packets for the same actions.
- **Visuals:** capture the same camera position in both clients and diff the images. Record known
  differences in the relevant `docs/re/*.md`.
- **Logic:** for pure functions, the hook can call the original and our implementation with the same
  inputs and log mismatches.

**Spells (T-0126)**: `--cast-every S [--cast-slot N]` presses an action key every S seconds (slot 1
is Auto Attack on every starting bar; a mage's Fireball is slot 2), turning to the target first and,
with nothing targeted, taking the nearest attackable unit. `--shot-every N` with `--screenshot` writes
a numbered series, which is how a cast is watched from precast to impact. Make a mage with
`owbot --user owtest --pass owtest --create Owmage --race 1 --class 8` and put it next to something
weak (`tools/server.sh cmd "tele name Owmage EchoRidgeMine"` has kobolds; the Northshire vineyards'
Defias kill a level 1 mage in seconds):

```sh
build/debug/src/app/openwow --login owtest:owtest --char Owmage --cast-every 4 --cast-slot 2 \
    --frames 420 --shot-every 3 --screenshot shots/c.ppm -v
```

The log says `session: we cast 133 (#n) at 0x…`, `spellbar: casting Fireball (1500 ms)` and `hud: 0x3ee ->
0x…: 14` for the hit, then `: 1` for each DoT tick. The series shows the cast bar filling, the precast
flames, the missile and the impact. The server keeps a character in the world for a while after the
client quits (docs/re/server-quirks.md), so a fight that is still going on can kill it: `revive Owmage`
before the next run.

## Coverage (which code no test runs)

```sh
export OPENWOW_CLIENT_DIR=/path/to/wow-3.3.5a   # the data tests count too
tools/coverage.sh                               # builds the `coverage` preset, runs ow_tests, prints per module
tools/coverage_report.py build/coverage --uncovered --module net   # the functions no test ran, with lines
```

It counts every compiled unit, so a file the test binary never links (session.cpp, hud.cpp) shows as unrun
rather than missing. `gx` and the renderers' Vulkan halves need a device and stay at 0 by design; the
numbers worth watching are the CPU-side modules. A full run takes ~6 minutes. T-0168 filed the first
round of gaps as board tasks.
