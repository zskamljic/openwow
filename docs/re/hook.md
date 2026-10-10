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

Get the argument count right (check the `RET n` / the caller's pushes). A wrong count corrupts the stack.

Every address you hook must also be in `re/symbols/functions.tsv`.

## Hook groups

| Group | Hooks | Purpose |
|---|---|---|
| file_io | `kernel32!CreateFileA` | logs every file the client opens (MPQs, WTF, Cache, logs) |
| packets | `NetClient::Send` `0x632B50`, `NetClient::ProcessMessage` `0x631FE0` | writes every world packet (both directions, unencrypted) to `$OW_CAPTURE_DIR/<time>.owpk` (docs/protocol/capture-format.md). Misses `SMSG_AUTH_CHALLENGE` (docs/re/network.md) |
| command | `user32!PeekMessageA` (main thread only) | every ≤200 ms, runs `ow-cmd.lua` from the overlay dir through `FrameScript_Execute`. Use `tools/orig-lua.sh` |

## Driving the original client without a GUI

```sh
tools/server.sh start && tools/server.sh wait
tools/run-original.sh --hook &              # wait ~15 s for the login screen
tools/orig-lua.sh 'DefaultServerLogin("openwow", "openwow")'
tools/orig-lua.sh 'SelectCharacter(1); EnterWorld()'   # character "Owbot" exists on this account
owtool pkt dump captures/<latest>.owpk
```

Lua errors from commands show up in the game's own error UI, not in the hook log. There is no result
channel back yet (idea: register an `OwPrint` C function that writes to the hook log).

## Observations

- Startup file-open sequence (2026-10-10): `WTF\Config.wtf`, then the MPQs in this order:
  `enUS/patch-enUS`, `patch`, `enUS/patch-enUS-2`, `enUS/patch-enUS-3`, `patch-2`, `patch-3`, `expansion`,
  `lichking`, `common`, `common-2`, `enUS/locale-enUS`, `enUS/speech-enUS`, `enUS/expansion-locale-enUS`,
  `enUS/lichking-locale-enUS`, `enUS/expansion-speech-enUS`, `enUS/lichking-speech-enUS`.
  After that come `realmlistbn.wtf` probes (4 paths, all missing), then `data\enUS\realmlist.wtf`, then
  `Logs\*.log`, then the `Cache\WDB\enUS\*.wdb` files, then `.\Scan.dll`. See docs/re/vfs.md.
