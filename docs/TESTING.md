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

### Transmogrification and the death knight gear vendor (T-0525)

Added at the user's request (2026-11-23); the AzerothCore build and restart are the user's.
- **mod-transmog** (upstream azerothcore/mod-transmog, cloned into `modules/`), config
  `build/install/etc/modules/transmog.conf`: the collection system is on, **per account** (the user's choice): every
  weapon or armour piece a character of the account stores, creates, buys or equips from the install on is collected;
  `RetroActiveAppearances = 0`, so quest rewards nobody took are not added. The NPC (entry 190010, "Warpweaver") stands
  4 yards in front of a banker in Stormwind, Ironforge, Darnassus, the Exodar, Orgrimmar, Undercity, Thunder Bluff,
  Silvermoon, Shattrath (both banks) and Dalaran (both banks).
- **Quartermaster Vexilla** (entry 190100, "Death Knight Gear") in Acherus over the Eastern Plaguelands, by Fester
  (2406.2, -5566.8, 420.7): the DK starting outfit (CharStartOutfit.dbc, class 6) and the weapons and armour the
  starting chain rewards. A death knight reaches that Acherus (map 0) only after the chain; before, the Ebon Hold is
  map 609.
- The spawns and the vendor: `data/sql/custom/db_world/transmog_npcs_and_dk_gear_vendor.sql` (guids 5400001-5400021),
  applied by the worldserver's updater at start like the other custom files there.
- "Any model ever owned": besides the defaults, `AllowPoor = 1` and `AllowCommon = 1` (grey and white items too: the
  starting gear is), and `AllowMixedArmorTypes`, `AllowMixedOffhandArmorTypes` and `AllowMixedWeaponTypes = 1` (any
  armour type; weapons "modern": one-handed for one-handed, two-handed for two-handed; handedness and fishing poles
  stay off). The module's options are read again with `.transmog reload` (GM 3), not `.reload config`.
- A transmog costs money (the module's price from the item's sell price, about 1 gold at level 10): with too little
  the Warpweaver says "You don't have enough money."
- Checked 2026-11-24 in the original (Owcastbar, owtest): items equipped were collected for the account
  (`acore_characters.custom_unlocked_appearances`); at the Stormwind Warpweaver, Feet listed the Soft Fur-lined Shoes
  for the Apprentice's Boots, and picking it said "Item successfully transmogrified."; Quartermaster Vexilla in
  map 0 Acherus sells her 33 items. Note `.additem` adds nothing when the bags are full.

## Native client (openwow)

What a run does on its own - logging in, pressing keys, waiting, taking screenshots, quitting - is a Lua test script
(`--script FILE.lua` or `--script-string 'CODE'`, "Test scripts" below); the command line only sets the run up.

```sh
build/debug/src/app/openwow                                   # no flags: the GlueXML login screen (type, Tab,
                                                              # Enter), the character screen, the world (T-0361)
build/debug/src/app/openwow --script-string \
    'wait_frames(1) type("owtest") key("TAB") type("owtest") key("ENTER") wait_frames(119) screenshot("cs.ppm") quit()'
                                                              # unattended: log in at the glue screens, capture
                                                              # the character screen (frame() counts once the
                                                              # login is done; the screens exist from frame 1)
build/debug/src/app/openwow -v --script-string \
    'login("openwow", "openwow", "Owshield") sleep(4) tab() wait_frames(300) screenshot("t.ppm") quit()'
                                                              # in the world: press Tab once after 4 s (the HUD,
                                                              # T-0122); -v logs the target and the server's copy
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
                                                              # T-0446). Being in the background it runs at
                                                              # maxFPSBk (30) with vsync
build/debug/src/app/openwow --map Azeroth --pos -8950 -132 90 --frame-ms 16 \
    --script-string 'wait_frames(119) screenshot("a.ppm") quit()'
                                                              # --frame-ms N: a synthetic clock (N ms per
                                                              # frame). Two runs write identical files: the
                                                              # wall clock makes the idle animation and the
                                                              # flame particles differ between runs (T-0102)
magick out.ppm out.png                                        # PNG for viewing (ImageMagick is installed)
build/release/src/app/openwow --map Azeroth --pos X Y Z --novsync --no-validate --stats \
    --script-string 'wait_frames(599) quit()'                 # frame time avg/p50/p99/max at exit, and each
                                                              # frame over 33 ms by phase (docs/perf.md)
build/release/src/app/openwow -v --map Azeroth --pos -8950 -132 200 --yaw 90 --fly 400 --stats \
    --script-string 'wait_frames(2999) quit()'                # fly west at 400 yd/s: logs each streamed tile
build/debug/src/app/openwow --map Azeroth --pos -8950 -132.5 85.6 --pitch -12 \
    --character 1,1,9,12,9,4,3 --unit-at -8946.5 -132.5 84 180   # race,gender,skin,face,hair,colour,facial
    # add --unit-anim 69 (an AnimationData.dbc id: 69 dance) to loop an animation on it; -v logs an .anim read
# movement keys on a schedule: a test script's hold()/unhold(); with --capture F.owpk it replays what the original
# was put through (docs/protocol/movement.md "In the air"). Hold jump 0.3 s: a debug build runs ~4 fps online, and a
# shorter press can fall between frames.

build/debug/src/app/openwow --map Azeroth --pos -8950 -132.5 85.6 --pitch -12 --creature 176   # CreatureDisplayInfo id
build/debug/src/app/openwow --map Azeroth --pos -8950 -132.5 120 --character 1,0,2,3,4,2,3 --player
    # offline player: W/S forward/back, A/D turn, Q/E strafe, Space jump, / walk, left drag orbits the
    # camera, right drag steers (both buttons run), wheel zooms. A test script's hold() for automation;
    # -v logs the player position and animation every 2 s.
```
Tiles stream around the camera: everything within `--radius N` tile sizes (default 1 = 533 yards) is loaded
before the first frame, later tiles are parsed on a loader thread and added one per frame, and tiles more
than 200 yards beyond that are dropped. Screenshots stay deterministic as long as the camera doesn't move.

Exit code 1 = a failed run (a test script's error or refused login, a world that could not load); 3 = Vulkan
validation issues (debug builds validate by default). RenderDoc is installed (`qrenderdoc`).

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

A test script's calls go to the UI directly; they skip SDL's event loop, the X keyboard's autorepeat and the input
method (they do go through `feedUi`'s translation, `src/app/ui_input.cpp`). To send real events without touching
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

T-0391, saved settings: a run driven by hand at the glue screens (no `--script`, no `--map`) loads and saves
`WTF/Config.wtf` beside the executable (`build/debug/src/app/WTF/`, T-0393; delete it to start from the defaults). The
login goes to the local server (127.0.0.1:3724) unless `--server`; the client's realmlist.wtf and the `realmList` CVar
are not used (user, 2026-11-12). Observed on 2026-11-12 with the recipe above: run 1 typed `owtest`, ticked Remember
Account Name (428,604), logged in and entered the world as Owmage (Config.wtf written at Enter World); run 2 showed
`owtest` in the account box with the box ticked and the password box focused, and the character screen started on
Owmage.

## Test scripts (--script, T-0444)

A test script is Lua 5.1: `--script FILE.lua` or `--script-string 'CODE'`. It runs in a Lua state of its own (not
FrameXML's; `ui(code)` reaches that one; the standard libraries are there, so `io.open(f):read("*a")` reads a Lua file
to hand to `ui`) as a coroutine from the first frame. `sleep(s)` waits s seconds of frame time (`--frame-ms` makes
that reproducible), `wait_frames(n)` n frames. Each other call acts on the frame it is made in, and a frame's calls
reach the UI in the order they were made (T-0448).

- **Logging in.** `login(user, password[, character])` logs in straight to the world (`--server`/`--realm` say
  where) and returns once the world UI is up, so what follows counts from there; a refused login ends the run with
  exit code 1 (T-0445). Without `--map` the GlueXML screens come up on the first frame unless the script's first step
  logged in; while they are up `click`, `key`, `type` and `ui` go to them (a scripted glue login:
  `type("owtest") key("TAB") type("owtest") key("ENTER")`), and a later `login()` closes them (T-0448).
- **Input.** A script starts without the keyboard and mouse; `input(true)` turns them on (and lets the window take
  the focus), `input(false)` off again (T-0446).
- **Ending.** `quit()` ends the run after its frame. A Lua error, a bad argument or a loop that runs 50 million
  instructions without waiting ends it with exit code 1; a script that ends without `quit()` leaves the run going
  until the window is closed.

| Function | What it does |
|---|---|
| `login(user, password[, character])` | log in and enter the world with that character (the account's first without one); once per run (T-0445) |
| `sleep(s)`, `time()` | wait s seconds (`sleep(0)`: the next frame); seconds since the script started |
| `wait_frames(n)`, `frame()` | wait n frames (at least to the next); the run's frame count, 1 on the first frame (at the glue screens counted only while no login step runs) (T-0447) |
| `click(x, y)`, `right_click(x, y)`, `hover(x, y)` | the mouse at fractions of the window: the frames first, then the world (a right click: a unit, else a place to walk to); hover moves it (the frames' mouse and GetCursorPosition too) and leaves it |
| `wheel(n)` | n mouse-wheel steps through the event queue at the pointer (`hover` it off the frames first, and `input(true)`): positive zooms the camera in, one yard a step |
| `key(name)` | a key pressed and released through the frames and the bindings (`"1"`, `"SHIFT-2"`, `"ENTER"`, `"TAB"`, `"ESCAPE"`, `"F1"`, `"UP"`, `"SPACE"`, `"BACKSPACE"`) |
| `type(text)` | typed into the edit box that has the focus (after `key("ENTER")` opened chat) |
| `ui(code)` | Lua run in the UI's VM: FrameXML's in the world, GlueXML's at the glue screens. In the world `print` writes to the chat frame, so a dump raises its lines with `error()` and they appear in the log (`game ui: lua: ...`) |
| `say(text)`, `yell(text)`, `whisper(name, text)` | chat lines as the box sends them; `say(".revive")` is a GM command; any number of them |
| `cast(id)`, `slot(n)`, `pet(n)` | a spell from the spellbook; action button 1..12; pet button 1..10 (Ctrl+N) |
| `set_action(slot, type, id)` | CMSG_SET_ACTION_BUTTON: slot 0..143, type 0 spell, 64 macro, 128 item |
| `tab()`, `attack()`, `loot()`, `release()`, `sit()` | Tab; attack the nearest hostile; loot/skin the nearest corpse; release the spirit (R); sit/stand (X) |
| `interact(name)` | right-click the nearest unit so named (`.go xyz` next to it first when out of reach: a GM account) |
| `face(deg)` | turn the character to a heading |
| `hold(key)`, `unhold(key)` | movement keys: forward backward turnleft turnright strafeleft straferight jump sink walk |
| `input(on)` | the keyboard and mouse on (`true`) or off (`false`, how a script starts) (T-0446) |
| `addons(on)` | the add-ons installed beside the client (Interface/AddOns on disk) load at the next world entry; a script starts without them so its recipe does not depend on what the player installed (a run a person drives always loads them; the archives' Blizzard add-ons load either way). Call it before `login()` (T-0577) |
| `screenshot(path)` | write this frame (binary PPM); one per frame |
| `shot_every(n, path)` | from now on a numbered screenshot on every n-th frame (`path-NNNNN.ppm`, NNNNN = frame()); `shot_every(0)` stops (T-0449) |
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
`--frames 120 --screenshot` (both at 1.92 s). T-0448: the glue login line above reached the character screen; a
script whose first step is `login()` never created the glue screens; `sleep(2) login(...)` closed them and entered
the world. T-0449: `shot_every(10, 's.ppm') wait_frames(30) quit()` on that map wrote s-00010, s-00020, s-00030. Re-run in this form on
2026-11-16: the glue login and the Tab recipe in "Native client", the xp recorder (`OWL 5` with the quest's five
system lines; no xp line this time, Owcastbar having had the quest before) and the bags clicks (the character frame
and the backpack open, 13 numbered screenshots).

**The flags scripts replaced (T-0444..T-0448).** Recipes in the other docs (docs/re, docs/protocol, docs/perf.md)
from before then use flags that are gone. They translate one to one; their times were seconds after the world UI
came up, as `sleep` counts after `login()`, and `--frames N` counted from the run's start:

| Old flag | Script |
|---|---|
| `--login USER:PASS [--char NAME]` | `login(USER, PASS, NAME)` first (T-0445); `--server`/`--realm`/`--capture` stay flags |
| `--frames N --screenshot F` (`--screenshot` alone: N = 60) | `wait_frames(N - 1) screenshot(F) quit()`: the same frame, pixel for pixel (T-0447) |
| `--frames N` alone | `wait_frames(N - 1) quit()`, or after other waits `wait_frames(N - frame()) quit()` |
| `--shot-every K` with `--screenshot out.ppm` | `shot_every(K, "out.ppm")` first (T-0449) |
| `--input`, `--no-input` | `input(true)`, `input(false)` (T-0446) |
| `--glue-type 'owtest{TAB}owtest{ENTER}'`, `--glue` | `wait_frames(1) type("owtest") key("TAB") type("owtest") key("ENTER")`; the screens show without `--map` unless the script logs in first (T-0448) |
| `--bootstrap` | gone (T-0448) |
| `--tab-after S`, `--attack-after S`, `--loot-after S` | `sleep(..) tab()`, `attack()`, `loot()` |
| `--release-after S`, `--sit-after S` | `release()`, `sit()` |
| `--interact-after S NAME`, `--command-after S TEXT` | `interact(NAME)`, `say(TEXT)` |
| `--cast-spell-after S ID`, `--pet-action-after S N` | `cast(ID)`, `pet(N)` |
| `--cast-every S [--cast-slot N]` | `while true do sleep(S) slot(N) end` |
| `--click-after`/`--right-click-after`/`--hover-after S X Y` | `click(X, Y)`, `right_click(X, Y)`, `hover(X, Y)` |
| `--press-key-after S KEY`, `--type-after S TEXT`, `--lua-after S CODE` | `key(KEY)`, `type(TEXT)`, `ui(CODE)` |
| `--say`/`--yell TEXT`, `--whisper NAME TEXT`, `--set-action SLOT TYPE ID` | `say`, `yell`, `whisper`, `set_action` (they ran at `--autorun-delay`) |
| `--face DEG` | `face(DEG)` (it ran on the first world frame) |
| `--autorun`/`--autojump`/`--autosink [--autorun-delay S]` | `sleep(S) hold("forward")` / `"jump"` / `"sink"` (S counted from the run's start, not the world UI) |
| `--keys "T+KEY T-KEY"` | `hold(KEY)` / `unhold(KEY)` at those times (they counted from the run's start, not the world UI) |

The recipes below were converted to scripts in T-0449; unless a recipe says it was run again in this form, it is the
translation of what was run (same calls, same seconds after the world UI), and the observations are those runs'.

## Playing online (login() in a script)

```sh
tools/server.sh testing on && tools/server.sh start && tools/server.sh wait
build/debug/src/app/openwow -v --script-string 'login("owtest", "owtest", "Owtwo") input(true)'
    # --server HOST[:PORT] (or [IPv6]:PORT), --realm NAME; or no script: the glue screens.
    # same controls as the offline player; -v logs every 2 s the object count and each other player's
    # estimated position. --capture FILE.owpk records the packets.
```

**The UI in the world** (T-0326) is FrameXML (`ow::app::GameUi`, docs/re/ui.md "The world's input"): the frames
take the mouse and keys first and the world gets the rest. It loads once the player's object is in; PlayerFrame and
TargetFrame show names, health, power and levels from the objects (T-0327, docs/re/ui.md "Units"), not portraits yet.
**`--interim-hud`** draws the interim HUD (hud.hpp: unit frames, chat box, spell bar, damage text) instead and skips
loading FrameXML; use it for captures that need to *see* combat, chat or casts. Without it the HUD still targets,
attacks and takes the action keys and a test script's presses (`tab()`, `slot()`, `say()`, ...), but draws nothing and
has no chat box. To compare with the original at the same size (T-0326's check; the original's overlay runs maximised
at 1920x1200):

```sh
openwow --size 1920x1200 --script-string 'login("owtest", "owtest", "Owtwo") wait_frames(300 - frame()) screenshot("ours.ppm") quit()'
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
openwow -v --map Azeroth --pos 1600 240 -38.3 --yaw 0 --pitch -15 --size 960x600 \
  --script-string 'wait_frames(19) screenshot("ours.ppm") quit()'
owtool wmo near 'World\wmo\Lorderon\Undercity\Undercity.wmo' -47.7 -0.25 -100.8 3   # faces around a model-space point
```

Offline runs draw no server objects (signposts, mailboxes) or creatures; the original does.

Test accounts: `openwow`/`openwow` (GM 3, characters **Owbot**, a rogue, and **Owshield**, a human warrior with the
starting sword and shield) and `owtest`/`owtest` (character **Owtwo**, human warrior, made with `owbot --create`). Two
accounts let the original client watch `openwow`: log the original in as Owbot (see below), put both characters
together with `tools/server.sh cmd "tele name <char> NorthshireValley"` (works offline too), then compare what each side
draws and what the original's capture received (`MSG_MOVE_*` with Owtwo's GUID 0x3EB). Drive the original's own
movement with `tools/orig-lua.sh 'MoveForwardStart()'` etc. (docs/protocol/movement.md).

**Seeing another player online** (T-0087): keep one character in the world headless and look at it from
openwow. `tele name Owtwo $home` puts Owtwo at the Northshire start facing north, and
`tele name Owshield NorthshireValley` puts Owshield about 32 yards ahead of it (both work offline); then
`owbot --user openwow --pass openwow --enter Owshield --seconds 120 &`, and
`openwow --script-string 'login("owtest", "owtest", "Owtwo") wait_frames(600 - frame()) screenshot("out.ppm") quit()'`.
Owshield is the figure on the road, left of centre: crop and enlarge it. The window is clamped to the screen size.

A character that does not show up at all may be a **ghost** (owbot prints "we are a ghost" and health 1): living
players do not see ghosts, and openwow draws its own ghost translucent. `tools/server.sh cmd "revive NAME"` offline
leaves it saved at 0,0,0, so `tele name` it after. A server just started still loads for about 30 s after
`tools/server.sh wait` (owbot: "world: receive timed out").

**Follow (T-0371)**, with the release build (the debug one drew about 4 frames a second, and its Lua call at 12 s
had not run 70 s in): Owshield at NorthshireValley under `owbot --seconds 70`, then

```sh
openwow -v --script-string 'login("owtest", "owtest", "Owcastbar")
  sleep(6) say(".go xyz -8940 -128 85 0")
  sleep(3) ui([[FollowUnit("Owshield")]])
  sleep(2) ui([[FollowUnit("Owshield")]])
  wait_frames(1200 - frame()) quit()'
```

(from `$home` the leader is 31.8 yards away, beyond the follow's 30; a `.go` Z under the ground drops us through it;
the first FollowUnit only asks for the name, docs/re/click-to-move.md "Follow"). The log's `hud: follow runs/stands at
N yards` lines are the follow. For a moving leader, log the original in as Owshield instead (`tools/run-original.sh
--hook`, `DefaultServerLogin("openwow", "openwow")`, character 2) and drive it with `tools/orig-lua.sh
'MoveForwardStart()'`; for the original as the follower, `tools/orig-lua.sh 'FollowUnit("Owcastbar")'` while openwow
walks with `ui("MoveForwardStart()")` in its script and `--capture F.owpk`, then
`owtool pkt dump F.owpk --hex | tools/pkt_moves.py --received` prints the original's moves.

**Action keys through FrameXML (T-0328)**: `key(name)` presses and releases a key the way SDL delivers it (the
frames, then Bindings.xml), e.g.
`openwow -v --script-string 'login("owtest", "owtest", "Owcastbar") shot_every(5, "out.ppm") sleep(6) tab() sleep(4) key("2") wait_frames(300 - frame()) quit()'`.
Owcastbar is a level-1 human mage made for this, with Fireball on `2` and Frost Armor on `3` (self-cast, so it shows
the global-cooldown sweep without a target).

**Chat through ChatFrame1 (T-0329)**: `type(text)` types text into the edit box that has the focus (after a
`key("ENTER")`, which runs the OPENCHAT binding), as SDL's text input. What was run, with an original client of our
own logged in as owtest/Owtwo beside it (docs/re/chat-frame.md "How it was measured"):

```sh
cat > chat.lua <<'LUA'
login("openwow", "openwow", "Owshield")
shot_every(250, "chat.ppm")
local function line(text) key("ENTER") sleep(1) type(text) sleep(1) key("ENTER") end
sleep(10) line("hello from framexml")
sleep(2)  line("/w Owtwo psst from framexml")
sleep(2)  line("/join OwChatTest")
sleep(4)  line("/1 channel line")
wait_frames(1500 - frame()) quit()
LUA
openwow -v --script chat.lua
# meanwhile, 45 s in: tools/orig-lua.sh 'SendChatMessage("hi back from the original", "WHISPER", nil, "Owshield")
#   SendChatMessage("orig in channel", "CHANNEL", nil, tostring((GetChannelName("OwChatTest"))))'
```

ChatFrame1 showed the MOTD lines in the system colour, `[Owshield] says: hello from framexml`, `To [Owtwo]: psst
from framexml`, `Joined Channel: [1. OwChatTest]`, `[1. OwChatTest] [Owshield]: channel line`, the whisper and the
channel line from the original; the original's trace had Owshield's whisper, channel join and channel line. The
debug build runs at ~4 fps there (world collision, not the UI), so the timings are generous.

**Typing immediately after Return (T-0394)**: `type(text)` is gated on SDL text input being active, as a real
keystroke is; `handle()` now syncs that state on every event, not only in `update()` at the end of the frame, so
OPENCHAT's focus change takes effect before the rest of the poll loop. A deterministic repro (all three script
actions in one step, with no `sleep()` between them):

```sh
DISPLAY=:0 OPENWOW_CLIENT_DIR=/mnt/big_media/Downloads/WarmaneLocal build/debug/src/app/openwow -v \
  --capture /tmp/t0394-chat.owpk \
  --script-string 'login("owtest","owtest","Owtwo") wait_frames(700 - frame()) key("ENTER") type("fourth line") key("ENTER") sleep(2) key("ENTER") type("history two") key("ENTER") wait_frames(900 - frame()) quit()'
build/debug/src/tools/owtool/owtool pkt dump /tmp/t0394-chat.owpk --hex | grep -A2 'C>S 0x095'
```

Before the fix both `type()` calls logged `no edit box has the focus` and no `CMSG_MESSAGECHAT` was sent. After it
both lines were sent whole (`01 00 00 00 07 ... fourth line` / `... history two`). No X11 input automation was
used; the script drives the same event path as SDL.

**The logs' chat lines (T-0281)**: xp and item pushes as CHAT_MSG_COMBAT_XP_GAIN / CHAT_MSG_LOOT. `print` in `ui()`
goes to the chat frame, so the recorded events come out through `error()` in the log. What was run (it printed `You
gain 170 experience.` and `You receive item: [Tough Wolf Meat]x8.`):

```sh
cat > xp.lua <<'LUA'
SETUP = [[OwL = {}; local f = CreateFrame("Frame"); for _, e in ipairs({"CHAT_MSG_COMBAT_XP_GAIN", "CHAT_MSG_LOOT",
  "CHAT_MSG_SYSTEM", "UI_INFO_MESSAGE"}) do f:RegisterEvent(e) end; f:SetScript("OnEvent", function(self, e, a1)
  table.insert(OwL, e .. "|" .. tostring(a1)) end)]]
DUMP = [[error("OWL " .. #OwL .. "\n" .. table.concat(OwL, "\n"))]]
login("owtest", "owtest", "Owcastbar")
sleep(4) ui(SETUP)
sleep(2) say(".quest add 33")
sleep(3) say(".quest complete 33")
sleep(3) say(".quest reward 33")
sleep(10) ui(DUMP)
wait_frames(110 - frame()) quit()
LUA
openwow --frame-ms 250 --script xp.lua 2>&1 | grep -A12 OWL
```

**Channels (T-0350)**: the same recorder with the UNIT_SPELLCAST_* events and `UnitChannelInfo(unit)` in the
handler; Evocation is a channel that needs no target. What was run (both clients: SUCCEEDED, CHANNEL_START, and
CHANNEL_STOP 8.0 s later, the bar reading "Channeling"; docs/re/action-bar.md "Events"), with SETUP and DUMP as
above:

```sh
# evo.lua: SETUP and DUMP, then
login("owtest", "owtest", "Owcastbar") shot_every(44, "evo.ppm")
sleep(4) ui(SETUP)
sleep(1) say(".learn 12051")
sleep(3) ui("CastSpellByName('Evocation')")
sleep(3) ui(DUMP)
sleep(9) ui(DUMP)
wait_frames(90 - frame()) quit()
# run: openwow -v --frame-ms 250 --script evo.lua
# the original (tools/run-original.sh --hook, logged in as Owcastbar): tools/orig-lua.sh -f setup.lua, then
tools/orig-lua.sh 'SendChatMessage(".cooldown", "SAY")'; tools/orig-lua.sh 'CastSpellByName("Evocation")'
tools/orig-lua.sh 'OwPrint(UnitChannelInfo("player"))'               # 3 s in
tools/orig-lua.sh 'for i = 1, #OwL do OwPrint(OwL[i]) end'           # after the 8 s
```

**Gossip (T-0334)**: `interact(name)` right-clicks the nearest unit with that name (teleporting next to it first
with `.go xyz` when it is out of reach, so a GM account). The check against the original (docs/re/gossip.md):

```sh
S=.re-cache/T-0334   # our-setup.lua records the GOSSIP_* events into OwG; DUMP prints them and the state
cat > gossip.lua <<LUA
local function file(f) return io.open("$S/" .. f):read("*a") end
DUMP = file("dump.lua")
login("owtest", "owtest", "Owcastbar")
sleep(3) say(".tele goldshire")
sleep(5) ui(file("our-setup.lua"))
sleep(12) interact("Innkeeper Farley")
sleep(20) ui(DUMP)
sleep(2) ui("SelectGossipOption(2)")
sleep(13) ui(DUMP)
sleep(2) say(".go xyz -9459 45 57")
sleep(18) ui(DUMP)
wait_frames(330 - frame()) quit()
LUA
openwow --script gossip.lua
# the original, Owcastbar in the inn: tools/orig-lua.sh -f $S/oracle-setup.lua, then
#   tools/orig-lua.sh 'TargetUnit("Innkeeper Farley") InteractUnit("target")' and tools/orig-lua.sh -f $S/oracle-dump.lua
```

(DUMP is the error-dump of the tooltip check below with `GetGossipText()`, `GetGossipOptions()` and the recorded
events.) Both showed GOSSIP_SHOW with Farley's text and three options, `GOSSIP_CONFIRM_CANCEL GOSSIP_SHOW` after
option 2, and one GOSSIP_CLOSED after the teleport (debug build, 2026-11-09).

**Quests (T-0335)**: a script calls `interact`, `tab` and `attack` as often as it likes. The live check of
docs/re/quests.md, with a recorder of the quest events (`setup.lua`: a frame registered for QUEST_*, GOSSIP_*,
UI_INFO_MESSAGE and CHAT_MSG_SYSTEM appending to a global) and a dump that raises the dialog's and the log's answers
as one Lua error (`dump.lua`, read back with `sed -n '/QDUMP/,/QEND/p'`), debug build, each script its own run
(`openwow --script X.lua 2>run.err`):

```lua
-- common head of each: login("owtest", "owtest", "Owcastbar")
--   local function file(f) return io.open(f):read("*a") end
-- take A Threat Within from Deputy Willem (end: wait_frames(800 - frame()) quit())
sleep(3) say(".tele northshire") sleep(3) ui(file("setup.lua")) sleep(9) interact("Deputy Willem")
sleep(15) ui("SelectGossipAvailableQuest(1)") sleep(8) ui(file("dump.lua")) sleep(2) ui("AcceptQuest()")
sleep(10) ui(file("dump.lua"))
-- hand it in at Marshal McBride (the chain shows Kobold Camp Cleanup's details next; end at frame 900)
sleep(3) say(".tele northshire") sleep(3) ui(file("setup.lua")) sleep(9) interact("Marshal McBride")
sleep(15) ui("if GossipFrame:IsShown() then SelectGossipActiveQuest(1) else SelectActiveQuest(1) end")
sleep(10) ui("GetQuestReward()") sleep(10) ui(file("dump.lua"))
-- (accept Kobold Camp Cleanup the same way) one kill at the kobold camp: "Kobold Vermin slain: 1/10" (end at 700)
sleep(3) say(".go xyz -8772 -112 85") sleep(3) ui(file("setup.lua")) sleep(8) attack()
sleep(3) say(".damage 100000") sleep(23) ui(file("dump.lua"))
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
# ours: Willem's auras as first seen, then put on one by one (the dumps are the "OWL" lines of the log)
cat > $S/auras.lua <<LUA
DUMPT = "local U = 'target' " .. io.open("$S/dumpu.lua"):read("*a") ..
  " error('OWL ' .. #t .. ' ' .. tostring(UnitName(U)) .. '\\\\n' .. table.concat(t, '\\\\n'))"
login("owtest", "owtest", "Owcastbar")
sleep(5) interact("Deputy Willem")
sleep(3) ui(DUMPT)
sleep(1) say(".unaura all")
for _, spell in ipairs({21562, 168, 467, 6136}) do sleep(2) say(".aura " .. spell) end
sleep(2) ui(DUMPT)
wait_frames(90 - frame()) quit()
LUA
openwow --frame-ms 250 --script $S/auras.lua 2>&1 | grep -A5 OWL
# the original (tools/run-original.sh --hook, logged in as Owcastbar): the same, a command at a time
tools/orig-lua.sh 'TargetUnit("Deputy Willem") SendChatMessage(".unaura all", "SAY")'
tools/orig-lua.sh 'SendChatMessage(".aura 21562", "SAY")'      # then 168, 467, 6136
(echo 'TargetUnit("Deputy Willem") local U = "target"'; cat $S/dumpu.lua;
 echo 'OwPrint("N", #t, tostring(UnitName(U))) for _, l in ipairs(t) do OwPrint(l) end') > $S/orig-dump.lua
tools/orig-lua.sh -f $S/orig-dump.lua
```

**Vendors and trainers (T-0336)**: the scripts are in `.re-cache/T-0336` (local): `setup.lua` records the MERCHANT_*,
TRAINER_*, GOSSIP_*, UI_ERROR_MESSAGE, PLAYER_MONEY and LEARNED_SPELL_IN_TAB events into `OwSeen`, `dump.lua` (the
vendor: money, rows, buyback, repair cost, durabilities, bags) and `tdump.lua` (the trainer: services, filters, the
spellbook's size) raise the state as one Lua error, read back with `sed -n '/MDUMP/,/MEND/p'`; `train.lua` buys the
first available service. Debug build, Owcastbar at Northshire, each script its own run:

```lua
-- common head: R = ".re-cache/T-0336/" local function file(f) return io.open(R .. f):read("*a") end
--   login("owtest", "owtest", "Owcastbar")
-- buy row 3 at Godric Rothgar (35c), sell it from the bags (+7c, one buyback row), buy it back (-7c); end at 1300
sleep(6) ui(file("setup.lua")) sleep(4) say(".modify money 1000") sleep(5) interact("Godric Rothgar")
sleep(15) ui(file("dump.lua")) sleep(2) ui("BuyMerchantItem(3)") sleep(8) ui(file("dump.lua"))
sleep(2) ui([[local want = GetMerchantItemLink(3):match('item:(%d+)') for b=0,4 do for s=1,GetContainerNumSlots(b) do local l=GetContainerItemLink(b,s) if l and l:match('item:(%d+)')==want then UseContainerItem(b,s) return end end end]])
sleep(8) ui(file("dump.lua")) sleep(2) ui("BuybackItem(1)") sleep(8) ui(file("dump.lua"))
-- wear the gear down (spell 45317, 10% durability), repair the robe with the repair cursor, then everything; end 1000
sleep(3) say(".tele northshire") sleep(3) ui(file("setup.lua")) sleep(3) say(".cast self 45317")
sleep(6) interact("Godric Rothgar") sleep(15) ui(file("dump.lua"))
sleep(2) ui("ShowRepairCursor() PickupInventoryItem(5) HideRepairCursor()") sleep(8) ui(file("dump.lua"))
sleep(2) ui("RepairAllItems()") sleep(8) ui(file("dump.lua"))
-- learn Arcane Intellect at Khelden Bremen through his gossip (unlearned first), then the used services, close; 1100
sleep(3) say(".tele northshire") sleep(3) ui(file("setup.lua")) sleep(2) say(".unlearn 1459")
sleep(7) interact("Khelden Bremen")
sleep(13) ui([[local o={GetGossipOptions()} for i=1,#o,2 do if o[i+1]=='trainer' then SelectGossipOption((i+1)/2) return end end]])
sleep(12) ui(file("tdump.lua")) sleep(2) ui(file("train.lua")) sleep(10) ui(file("tdump.lua"))
sleep(2) ui("SetTrainerServiceTypeFilter('used', 1)") sleep(4) ui(file("tdump.lua"))
sleep(2) ui("CloseTrainer()") sleep(4) ui(file("tdump.lua"))
```

The money after each step matched the characters table (`mariadb ... acore_characters`, read-only), and the spell was in
character_spell. The repair cost the client shows is higher than AzerothCore charges (docs/re/server-quirks.md).

**Lua in the game UI (T-0333)**: `ui(code)` runs code in FrameXML's VM. `print` there does not reach stdout, but a
Lua error is logged whole (`game ui: lua: ...`), so a dump collects its lines and raises them. The tooltip check
(docs/re/tooltip.md), compared with the original's `tt-orig.txt` from `tools/orig-lua.sh` running the same script:

```sh
S=.re-cache/T-0333
cat > tt.lua <<LUA
CODE = [[local B={} OwPrint=function(...) local t={} for i=1,select('#',...) do t[#t+1]=tostring((select(i,...))) end B[#B+1]=table.concat(t,'\t') end ]]
  .. io.open("$S/ttdump.lua"):read("*a") .. [[ error('\nTTDUMP\n'..table.concat(B,'\n')..'\nTTEND', 0)]]
login("owtest", "owtest", "Owcastbar") sleep(5) ui(CODE) wait_frames(20000 - frame()) quit()
LUA
timeout 90 build/release/src/app/openwow --script tt.lua 2>err.txt >/dev/null
sed -n '/^TTDUMP/,/^TTEND/p' err.txt | sed '1d;$d' > tt-ours.txt   # then diff with $S/tt-orig.txt
```

**Macros (T-0195)**: Owbot (account openwow) has a character macro "OwTest" on slot 12 (`=`): `/say macro works`,
`/cast Sinister Strike`.
`openwow -v --script-string 'login("openwow", "openwow", "Owbot") while true do sleep(6) slot(12) end'` logs
`session: 1 character macro(s)`, `hud: running macro 16777217 "OwTest"` and the say. A new macro has to come from the
original client (CreateMacro + PickupMacro + PlaceAction, then a logout uploads it) - **start your own original; a
running one may be the user's**.

**Pets (T-0196)**: the warlock **Owlock** (account owtest) did not start with Summon Imp on this server; teach it
from the console, then summon and press the pet bar unattended:
`tools/server.sh cmd "player learn Owlock 688"`, then
`openwow --novsync -v --script-string 'login("owtest", "owtest", "Owlock") sleep(2) cast(688) sleep(18) pet(3)'`
(`cast(id)` casts a spell that is not on the bar, `pet(n)` presses pet slot n; by hand Ctrl+1..0). `-v` logs
`session: pet 0x... (family 23)` and `session: pet action 0x7000000`.

**Ground spells (T-0201)**: the mage **Owmage** (account owtest) was levelled to 20 and taught Blizzard from the
console (`character level Owmage 20`; `player learn Owmage 10` needs it online, e.g. under `owbot --enter Owmage`;
`revive Owmage` and `tele name Owmage NorthshireValley` if it died to the mobs where it stood). Then, in a release
build (the debug build runs the player at about 1 fps):
`openwow -v --capture F.owpk --script-string 'login("owtest", "owtest", "Owmage") sleep(6) cast(10) sleep(2) click(0.5, 0.6)'`
(`click(x, y)` left-clicks at fractions of the window). `-v` logs `spellbar: Blizzard waits for a place`, the ray
(`world: ray from ...`) and `spellbar: Blizzard at (x, y, z)`; the capture holds SMSG_SPELL_GO with that destination
and the waves (spell 42208) after MSG_CHANNEL_START. The ground circle under that cursor (T-0259): circle.lua above.

**Sitting (T-0166)**: X sits down and stands up (in water it sinks, like C). `sit()` presses it; moving stands the
character up again, as in the client. Another player's sitting shows the same way: run a second `openwow` as
Owshield whose script calls `sit()` and watch it from Owtwo (`-v` logs `unit 0x...: stand state 0 -> 1`).

**Melee (T-0123)**: `attack()` makes the client attack the nearest hostile (the right mouse button does it by hand,
and releasing it stops again), so a fight can be recorded unattended. It walks to what it picks, asks for swings when
close enough, and moves on when the server refuses one (a rabbit or a turkey looks hostile to us but is not to the
server, T-0122):

```sh
build/debug/src/app/openwow -v --script-string \
    'login("owtest", "owtest", "Owtwo") sleep(3) attack() wait_frames(900 - frame()) screenshot("fight.ppm") quit()'
```

Look for `hud: attacking 0x…`, `session: 0x3eb attacks 0x…` (ours) and the other way round, then
`hud: 0x3eb -> 0x…: 7 at 12.3s` for every swing. The server's own view: `tools/server.sh cmd "pinfo
Owtwo"` shows the level and xp (a kill raises them), and
`owtool pkt dump <capture> --hex | grep -A1 0x14` shows the state updates. Wolf packs can kill a
fresh character within a minute, so `tools/server.sh cmd "revive Owtwo"` between runs.

**Death and the ghost (T-0075)**: `release()` presses R (`CMSG_REPOP_REQUEST`), so an unattended run can walk its
ghost out of the graveyard. Northshire is a safe zone, so the test character has to meet something: put it somewhere
hostile first (`tools/server.sh cmd "tele name Owtwo WestfallLighthouse"`) and then
`openwow -v --script-string 'login("owtest", "owtest", "Owtwo") sleep(3) attack() sleep(40) release() wait_frames(3000 - frame()) screenshot("ghost.ppm") quit()'`
(the old `--release-after` counted from the attack). The log should say `session: we died`, `our corpse is 0xf101…`,
`released our spirit` and `we are a ghost`, and the screenshot shows the translucent spirit with "You are a spirit"
on the HUD. `tools/server.sh cmd "revive Owtwo"` brings the character back while the client runs, which the client
reports as the ghost bit going away.

**Bags and the character frame (T-0332)**: at 1920x1200 the backpack button is (0.857, 0.967), the character button
(0.537, 0.972), the backpack's slots 1 and 3 (0.884, 0.697) and (0.946, 0.697), the main-hand slot (0.101, 0.592).
Unequip the sword into the backpack and put it back on:

```sh
openwow -v --size 1920x1200 --script-string 'login("owtest", "owtest", "Owtwo") shot_every(100, "eq.ppm")
  sleep(12) click(0.537, 0.972) sleep(3) click(0.101, 0.592) sleep(2) click(0.857, 0.967) sleep(3) click(0.857, 0.967)
  sleep(3) click(0.946, 0.697) sleep(3) click(0.101, 0.592) wait_frames(1300 - frame()) quit()'
```

**LootFrame (T-0331)** in our client: right-click a lootable corpse (or `loot()`: the nearest one; a GM account
teleports onto it with `.go xyz` when it is out of reach) and LootFrame opens; `click(x, y)` clicks the frames first.
Kobolds at Fargodeep Mine, killed with a GM command, with the release build (the debug one is too slow for the
timings):

```sh
openwow -v --size 1920x1200 --script-string 'login("owtest", "owtest", "Owtwo") shot_every(150, "loot.ppm")
  sleep(8) say(".gm off") yell(".tele FargodeepMine") sleep(17) attack() sleep(20) say(".damage 100000")
  sleep(7) loot() sleep(12) click(0.01, 0.705) wait_frames(3000 - frame()) quit()'
```

**LootFrame against the original (T-0503)**: one corpse in both clients. A corpse lasts about 60 s, so the order is
fixed: ours kills and loots as the non-GM Owplain (GM kills drop no loot), captures and quits at once; the hooked
original (already running) logs in as Owplain next to the corpse and loots it by GUID through the mouseover poke
(`docs/re/hook.md`; Lua `InteractUnit` does not walk to a hostile, so the original cannot make the kill this way);
then ours logs in again and takes the item. What was run (`ours8.lua` loops `interact("Young Wolf") sleep(3)`, and
once `GetNumLootItems() > 0 and LootFrame:IsShown()` it dumps the slots with `error("OWLOOT ...")`, takes
`screenshot()`, `sleep(0.3)`, then `CloseLoot() ForceQuit()` in `ui()`; the screenshot must come before the close):

```sh
G=$(grep -o -E 'loot window 0x[0-9a-f]+' ours8.log | tail -1 | awk '{print $3}')   # the corpse
tools/orig-lua.sh -q 'DefaultServerLogin("owplain", "owplain")'; sleep 6
tools/orig-lua.sh -q 'CharacterSelect_SelectCharacter(1) CharSelectEnterWorldButton:Click()'; sleep 9
tools/orig-lua.sh "SetCVar('autoInteract','1') ConsoleExec('OWPOKE 0x00BD07A0 $G') InteractUnit('mouseover')"
tools/orig-capture.sh orig8-loot.png 20
openwow -v --size 1920x1200 --script-string "CORPSE='$G' login('owplain', 'owplain', 'Owplain') sleep(3)
  interact_guid(CORPSE) sleep(2) ui([[LootSlot(1)]]) sleep(2) ui([[OpenBackpack()]]) ... quit()"
```

Ours ran under `gamescope --backend headless -W 1920 -H 1200 -w 1920 -h 1200`; ours kills at level 10 (`tools/server.sh
cmd "character level Owplain 10"`; at level 1 the kills were too slow and a Timber Wolf killed it after the script
quit, `revive Owplain` from the console). Results: docs/re/ui.md "Live comparison (T-0503)".

**Group loot (T-0338)**: two clients through the client's own Lua: B accepts the group with `AcceptGroup()`, A
invites with `InviteUnit("Owbot")`, kills creatures in Loch Modan and summons B to each corpse; a frame in each UI
answers START_LOOT_ROLL with `RollOnLoot` (A need, B pass) and logs the roll events and CHAT_MSG_LOOT lines with
`error()` (`game ui: lua: ... OWROLL ...` in the log). Characters the zone does not kill (Owdk 55, Owbot 21); a green
drop is random. Two windows for about five minutes, release build. On 2026-11-17 both logged START_LOOT_ROLL 0 for
Malachite (GetLootRollItemInfo `... Malachite 1 2 nil 1 1 nil 0 0 3 -1`), CANCEL_LOOT_ROLL 0, then A "You have
selected Need for", "Owbot passed on", "Need Roll - 19 for [Malachite] by Owdk", "You won"; B the same as "Owdk has
selected Need for", "You passed on", ..., "Owdk won".

```lua
-- roll.lua, put into both scripts as ROLL below
OwRoll = CreateFrame("Frame")
for _, e in ipairs({"START_LOOT_ROLL", "CANCEL_LOOT_ROLL", "CHAT_MSG_LOOT", "CONFIRM_LOOT_ROLL"}) do OwRoll:RegisterEvent(e) end
OwRoll:SetScript("OnEvent", function(_, e, a, b)
  local text = e .. " " .. tostring(a) .. " " .. tostring(b)
  if e == "START_LOOT_ROLL" then
    local t = {GetLootRollItemInfo(a)}
    for i = 1, 12 do text = text .. " " .. tostring(t[i]) end
    RollOnLoot(a, ROLLTYPE)
  elseif e == "CONFIRM_LOOT_ROLL" then ConfirmLootRoll(a, b) end
  error("OWROLL " .. text)
end)
-- B: login("openwow", "openwow", "Owbot") sleep(6) ui([[ROLLTYPE = 0]]) ui(ROLL)
--    sleep(14) ui([[AcceptGroup()]]) sleep(280) quit()
-- A: login("owtest", "owtest", "Owdk") sleep(6) ui([[ROLLTYPE = 1]]) ui(ROLL)
--    say(".go xyz -5718.85 -3519.08 302.76 0") sleep(5) ui([[InviteUnit("Owbot")]]) sleep(8)
--    for i = 1, 25 do attack() sleep(1) say(".damage 100000") sleep(2) say(".summon Owbot") loot() sleep(5) end
--    sleep(20) quit()
```

Run B with `openwow --size 800x600 --script B.lua &`, then A four seconds later.

**Click-to-move (T-0339)**: with `autoInteract` on, `loot()` and `interact(name)` walk to a target out of reach
instead of teleporting. What was run (release build; the log said `click-to-move to ... (action 6), 20.00 yards away,
stopping 3.67 yards from it`, `arrived`, `loot window ...: 7 copper, 1 items`, and LootFrame was on the screenshots).
The kobold picked varies: one that dies on a ledge is refused by the server (we arrive in the plane), and a walk into
the mine mouth's timbers gives up, as there is no path finding.

```sh
openwow -v --size 1280x800 --script-string 'login("owtest", "owtest", "Owcastbar") shot_every(100, "ctm.ppm")
  sleep(4) ui([[SetCVar("autoInteract","1")]]) say(".tele FargodeepMine") sleep(10) attack()
  sleep(16) say(".damage 100000") sleep(3) say(".go xyz -9888 215.5") sleep(5) loot()
  wait_frames(2700 - frame()) screenshot("ctm.ppm") quit()'
```

**A place and the attack walk (T-0372)**: `right_click(x, y)` right-clicks at fractions of the window (a unit there
takes it; else, with `autoInteract` on, the ground is a place to walk to: 0.5 0.5 is a few yards ahead).
`interact(name)` on a hostile unit is the attack right-click. What was run (release build; Owcastbar had died and
logged in as a ghost, so it is revived first; the log said `click-to-move to attack ..., 21.22 yards away, stopping
5.50 yards from where it stood`, `0x432 attacks ...`, and the capture's last `MSG_MOVE_STOP` was 5.27 yards from the
dummy):

```sh
openwow -v --size 1280x800 --capture ours.owpk --script-string 'login("owtest", "owtest", "Owcastbar")
  sleep(3) say(".revive") sleep(2) ui([[SetCVar("autoInteract","1")]]) say(".go xyz -9880 205")
  sleep(4) say(".npc add temp 12385") sleep(2) say(".go xyz -9895 220")
  sleep(5) interact("Mortar Team Advanced Target Dummy") sleep(10) ui("StopAttack()")
  wait_frames(1100 - frame()) quit()'
owtool pkt dump ours.owpk --hex | tools/pkt_moves.py
```

The original did the same as Owshield (`tools/run-original.sh --hook`, character 2): `.go xyz` and `.npc add temp`
through `SendChatMessage`, then `tools/orig-lua.sh 'SetCVar("autoInteract","1") TargetUnit("Mortar Team Advanced
Target Dummy")'` and `tools/orig-lua.sh 'InteractUnit("target")'` (InteractUnit is the right-click); its own moves
are in the hook's capture under `captures/` (`tools/pkt_moves.py` without `--received`). Kobold Tunnelers wander
near that spot; something there killed both characters once.

**Skinning (T-0369)**: `loot()` also right-clicks a corpse to skin; `interact(name)` is a whole right-click, so on a
hostile unit it attacks. What was run (release build, Owtwo, which has Skinning 75 and a Skinning Knife from `.learn
8613`, `.setskill 393 75 75`, `.additem 7005`; it stood among Elwynn's wolves at about -9296 93). The log said
`click-to-move ... (action 6)`, `loot window ...: 2 items`, then `click-to-move ... (action 9), 17.14 yards away,
stopping 4.50 yards from it`, `we cast 8613`, `casting Skinning (1500 ms)`, `loot window ...: 0 copper, 1 items`.
Young Wolves are not skinnable on AzerothCore, and a `.npc add temp` creature's corpse vanishes when it dies.

```sh
openwow -v --size 1280x800 --script-string 'login("owtest", "owtest", "Owtwo")
  sleep(4) ui([[SetCVar("autoInteract","1"); SetCVar("autoLootDefault","1")]]) say(".revive")
  sleep(4) interact("Mangy Wolf") sleep(3) say(".damage 100000") sleep(5) loot()
  sleep(11) hold("backward") sleep(3) unhold("backward") sleep(9) loot()
  wait_frames(1800 - frame()) quit()'
```

(The step back was `--keys "32+backward 35-backward"`, counted from the run's start rather than the world UI; here it
is ~27 s after login.) The click at (0.01, 0.705) is LootButton1 at 1920x1200; `tools/server.sh cmd "pinfo Owtwo"`
shows the money taken.

**Looting (T-0330)**: `owbot --loot N` kills the nearest creature with `.damage 100000` (a GM account; `.die`
gives no loot on AzerothCore), teleports onto it with `.go xyz`, right-clicks it, takes everything and checks the
backpack fields for the item; it exits 0 on the first corpse with an item, and tries up to N creatures. Owlooter
(account owtest) is the character made for it; anything goes on it.

```sh
tools/server.sh testing on && tools/server.sh start && tools/server.sh wait
build/debug/src/tools/owbot/owbot --user owtest --pass owtest --enter Owlooter --loot 8 --seconds 120 -q
tools/server.sh stop && tools/server.sh testing off
```

**Chat (T-0124)**: `say(text)`, `yell(text)` and `whisper(name, text)` send one line each (the chat box without a
keyboard; `/y`, `/w name` and `.tele …` work in the box too, and a leading `.` is just chat the server parses).
`owbot` has the same options, so the round trip needs two clients. openwow speaks the character's race's language
(ChrRaces' BaseLanguage, T-0258); owbot has no DBCs and always sends Common, so run it as an **Alliance** character:
the server drops a Horde character's Common without an answer, GM commands (`--loot`'s `.damage`, `.go`) included.

```sh
build/debug/src/tools/owbot/owbot --user openwow --pass openwow --enter Owshield --seconds 130 &
sleep 30   # let owbot reach the world first: whispers to an absent character are dropped
build/debug/src/app/openwow -v --script-string 'login("owtest", "owtest", "Owtwo")
  say("hello Northshire") whisper("Owshield", "psst, meet me here")
  wait_frames(800 - frame()) screenshot("chat.ppm") quit()'
```

The client logs `we say`, `session: chat 0x3eb type 0x1: hello Northshire` (the server echoes our own
line) and `session: chat 0x3ec type 0x9: psst, meet me here` (the whisper-inform echo); owbot prints
`36.5s Whisper #0x3eb: psst, meet me here`. The screenshot shows the chat box with the lines, the
server's own in gold and the whisper in purple. A whisper to a **GM** character is refused with
`SMSG_CHAT_PLAYER_NOT_FOUND` until that character has used `.whispers on` once (log in as `openwow/openwow` and
`say(".whispers on")`), which the chat box then shows as "Player Owshield not found.". `say("/join General")` joins
a channel (the session then logs `we joined [General]`).

### Swimming (T-0125, T-0155)

A script's run takes no keyboard (input(false)), so the character is steered by the script: `face(deg)` points it
that way once (the mouse's stand-in), `hold("forward")` holds forward and `hold("sink")` holds swim-down (the crouch
key).

**`LakeEverstill` puts the character on the Lakeshire bridge**, 15 yards above the water (z 71.6, the
surface is 56.2, the bed 45.5): running along the bridge (`face(-25)` or `face(155)`) never gets wet. The
reliable way in is by hand: jump off the north side of the bridge (turn ~90 degrees left from the
spawn facing). The server saves the position on logout, so after that one jump every later run starts
in the lake:

```sh
tools/server.sh cmd "revive Owtwo"; tools/server.sh cmd "tele name Owtwo LakeEverstill"
build/debug/src/app/openwow -v --script-string 'login("owtest", "owtest", "Owtwo") input(true)'   # jump in, close
# from then on, starting in the water: dive, then slide along the bed
build/debug/src/app/openwow -v --capture swim.owpk --script-string \
    'login("owtest", "owtest", "Owtwo") sleep(3) hold("forward") hold("sink") wait_frames(1200 - frame()) quit()'
owtool pkt dump swim.owpk | grep -E '0x0CA|0x0CB'    # MSG_MOVE_START_SWIM / STOP_SWIM
```

The status line names the state and the heights, so a capture's log is enough:
`player at (-9331.6, -2235.2, 45.90) facing 26 deg, animation 42, terrain at 45.90, water at 56.2, swimming under`
(`animation 42` is `Swim`; on the bed z equals `terrain at`). `characters.position_z` after logout
says the same from the server's side.

Two traps: **the server drowns a character** that stays under for about a minute (the breath bar at the top shows
how long is left; `-v` logs `session: mirror timer 1 started at ...`), and **a window in the background runs at 30
fps** (`maxFPSBk`, T-0254), so `wait_frames` goes by slower than in front - pass `--novsync` to run uncapped, but then
frames go by at ~200 fps (1100 frames is 8 s); `sleep` counts seconds either way.

Which water is where: `-v` logs one `liquid: tile X,Y instance type T at chunk (x, y), heights lo..hi` line per MH2O
instance in the loaded tiles, so the nearest chunk to the character's position is where to face.
`tools/server.sh cmd "tele name <char> <game_tele>"` only takes one word, and
`SELECT name, position_x, position_y, position_z FROM game_tele` (read-only) finds one in a lake.

**`authserver` exits right after `start` with "No valid realms specified"** when it starts before the
worldserver has marked the realm online (seen 2026-10-14; `realmlist.flag` was already 0 afterwards). Run
`tools/server.sh start` again once port 8085 is open: it starts only what isn't running.

On exit openwow asks for a logout, but outside rest areas that is a 20 s countdown it doesn't wait for, and
AzerothCore keeps a disconnected character in the world for a while (docs/re/server-quirks.md); logging in
again attaches to it. A character that died (`pinfo <name>` says "Alive ?: No") comes back with
`tools/server.sh cmd "revive <name>"`.

### Hover, a flier on water, the flight ceiling (T-0081)

What was run (release build, Owcastbar; `tools/server.sh cmd "tele name Owcastbar LakeEverstill"` first). Hover with
`.aura 11010` (Hover, aura 106 alone) on the bridge, then a flight out over the lake and down onto it:

```sh
openwow -v --capture ours.owpk --script-string 'login("owtest", "owtest", "Owcastbar") sleep(4) say(".gm on")
  face(155) sleep(2) say(".aura 11010") sleep(3) hold("forward") sleep(1.5) unhold("forward") sleep(1)
  hold("jump") sleep(0.5) unhold("jump") sleep(1) say(".unaura 11010") sleep(2) quit()'
openwow -v --capture ours2.owpk --script-string 'login("owtest", "owtest", "Owcastbar") sleep(4) say(".gm fly on")
  sleep(1) hold("jump") sleep(1) unhold("jump") face(65) hold("forward") sleep(7) unhold("forward") sleep(1)
  hold("sink") sleep(6) unhold("sink") sleep(2) hold("forward") sleep(2) unhold("forward") sleep(1)
  say(".gm fly off") sleep(3) quit()'
owtool pkt dump ours2.owpk --hex | tools/pkt_moves.py
```

The `player at` lines say it too: 71.64 -> 72.64 hovering, the descent ending at `water at 56.16`. The flight
ceiling: Northrend tile 30_24's MFBO is 1000 flat; teleport first, then turn flying on (a teleport's create block
clears CanFly), then climb:

```sh
openwow -v --capture ours3.owpk --script-string 'login("owtest", "owtest", "Owcastbar") sleep(5)
  say(".go xyz 4000 800 990 571") sleep(1) say(".gm fly on") sleep(0.5) hold("jump") sleep(8) unhold("jump")
  sleep(1) say(".go xyz -9355.14 -2280.93 71.6411 0") sleep(8) say(".gm fly off") sleep(2) quit()'
```

The heartbeats stop at 997.97. The original did the same (`tools/run-original.sh --hook`, character 8), driven with
`tools/orig-lua.sh`: `SendChatMessage(".go xyz -9334.2 -2236.5 66 0")` over the lake, `JumpOrAscendStart()` /
`AscendStop()`, `SitStandOrDescendStart()` / `DescendStop()`, `MoveForwardStart()` / `MoveForwardStop()`; its capture
goes through the same `pkt_moves.py` (docs/re/collision.md "Flying").

### Bones: drown a character and revive it (T-0163)

What worked on 2026-10-21 (Owtwo, level 3), after several tries - each step is its own run, and the server saves
the position at logout, so the next run starts where the last one ended:

```sh
tools/server.sh cmd "tele name Owtwo LakeEverstill"            # the Lakeshire bridge
# 1. into the lake: off the bridge's side, over the rail (ends swimming at about (-9399, -2376))
openwow --script-string 'login("owtest", "owtest", "Owtwo") face(245) sleep(3) hold("forward") hold("jump") wait_frames(560 - frame()) quit()'
# 2. drown and release: sink to the bed and stay (no hold("forward"), or the character swims off), the breath bar
#    runs out after 60 s and the character dies ~10 s later
openwow --novsync -v --script-string 'login("owtest", "owtest", "Owtwo") sleep(2) hold("sink") sleep(98) release() wait_frames(30000 - frame()) quit()'
# 3. revive **while a client is online** (release first: bones are made from a corpse, and there is none before)
openwow --novsync -v --script-string 'login("owtest", "owtest", "Owtwo") wait_frames(6000 - frame()) quit()' &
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
stretches every `wait_frames` count.

**A window in the background runs at 30 fps** (T-0254, docs/re/frame-rate.md). Like the original, the loop is capped
at `maxFPS` (200, `--max-fps N`) and, without keyboard focus or covered, at `maxFPSBk` (30, `--max-fps-bk N`). With
vsync (FIFO) the compositor hands a window it considers hidden a swapchain image about once a second; the loop then
skips drawing and keeps going, and `-v` prints both rates: `30.3 fps, 1.0 drawn`. (Before T-0254 the whole client
waited in `vkAcquireNextImageKHR` and ran at 1 fps, T-0220.) `--novsync` lifts both caps unless they are given, for
`--stats` and fast unattended runs (~200 fps online, ~1500 in a dead or quiet scene).

**A death knight (T-0255).** The server allows one on an account with a level 55 character, so raise one first
(owtest is a GM): a script as Owmage with `say(".character level Owtwo 55")`, then
`owbot --user owtest --pass owtest --create Owdk --race 1 --class 6`. It starts in Ebon Hold (map 609), which a
death knight may only leave in GM mode: `say(".gm on") yell(".go xyz -4932 -1143 501.6 0")` (the yell's teleport
lands as the session ends), then `say(".gm off")` once there - Ironforge's training dummies (level 60-83), which
never die. `attack()`'s debug line names the nearest attackable unit with its position, for `.go xyz`.
**Item slots (T-0194).** Owdwarf (a level-10 dwarf hunter, account owtest) starts with water and jerky on buttons
11/12. `set_action(slot, type, id)` puts an action on bar slot SLOT (0..143; type 0 spell, 64 macro, 128 item); the
server keeps it, but the login's own SMSG_ACTION_BUTTONS may overwrite our copy that session, so press it in the next
run: `openwow --script-string 'login("owtest", "owtest", "Owdwarf") set_action(11, 128, 6948) sleep(5) quit()'` (the
Hearthstone on button 12), then
`openwow -v --script-string 'login("owtest", "owtest", "Owdwarf") while true do sleep(5) slot(12) end'` logs
`session: we use item ... (bag 0xff slot 25) for 8690` and `spellbar: casting Hearthstone (10000 ms)`.

Runes: `openwow --novsync -v --script-string 'login("owtest", "owtest", "Owdk") while true do sleep(1.2) slot(3) end'`
(slot 3: Icy Touch) logs `runes: 45477 spent 0x3f -> 0x2f (ours had 0x3f)` per rune list and `spellbar: Not enough
runes` for our own refusals.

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

**Headless and beside another original (T-0474, 2026-11-18):** under `gamescope --backend headless` the original dies
with an X `BadWindow` (X_UnmapWindow) error, and so does a second Wow.exe in the same Wine prefix on another
display. Run it normally (`tools/run-original.sh --hook`, a window on the desktop; the user allows it, 2026-11-18),
beside the user's own client if one is running, and stop yours by its pid, not `pkill`.

**Screenshots:** the desktop is GNOME on Wayland, so `grim`, `import` and `xdotool` cannot capture other
windows. Use the hook (`tools/orig-capture.sh`).

## Comparing against the original

- **Packets:** the hook packet logger writes both directions to `captures/` (gitignored).
  The native client should produce byte-identical client packets for the same actions.
- **Visuals:** capture the same camera position in both clients and diff the images. Record known
  differences in the relevant `docs/re/*.md`.
- **Logic:** for pure functions, the hook can call the original and our implementation with the same
  inputs and log mismatches.

**Spells (T-0126)**: `slot(n)` presses an action key (slot 1 is Auto Attack on every starting bar; a mage's Fireball
is slot 2), turning to the target first and, with nothing targeted, taking the nearest attackable unit.
`shot_every(n, path)` writes a numbered series, which is how a cast is watched from precast to impact. Make a mage with
`owbot --user owtest --pass owtest --create Owmage --race 1 --class 8` and put it next to something
weak (`tools/server.sh cmd "tele name Owmage EchoRidgeMine"` has kobolds; the Northshire vineyards'
Defias kill a level 1 mage in seconds):

```sh
build/debug/src/app/openwow -v --script-string 'login("owtest", "owtest", "Owmage") shot_every(3, "shots/c.ppm")
  while frame() < 420 do sleep(4) slot(2) end quit()'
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
