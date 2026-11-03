# Vendored Lua 5.1.5

Upstream **Lua 5.1.5**, unmodified, plus this project's own extensions.

| | |
|---|---|
| Source | <https://www.lua.org/ftp/lua-5.1.5.tar.gz> |
| SHA-256 | `2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333` |
| Licence | MIT, see `COPYRIGHT` |

`src/` is upstream Lua 5.1.5 with two marked exceptions (see "Our additions" below). Re-vendor it
with:

```sh
curl -fsSL -o lua-5.1.5.tar.gz https://www.lua.org/ftp/lua-5.1.5.tar.gz
echo "2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333  lua-5.1.5.tar.gz" | sha256sum -c
tar xzf lua-5.1.5.tar.gz && rm -rf src && cp -r lua-5.1.5/src .
```

## Why this is vendored rather than fetched

`cmake/Dependencies.cmake` puts anything we have to modify in `third_party/`. The client ships a
patched Lua, and reproducing its behaviour means patching ours: see `docs/re/lua.md` for what was
found and which parts are implemented.

Our additions live in `src/ow_*.c` (`ow_format.c` replaces `string.format` with the client's, which takes positional `%1$s` arguments and `%F`), so the difference from stock Lua 5.1.5 stays visible in one
place and upstream can be re-vendored without a merge - with one deliberate exception. Wow's
per-value taint cannot be added from outside the struct, so `src/lobject.h` carries a single marked
"openwow" block (the extra word in `TValue` and the copy rule in its setters) and `src/ltable.c` one
marked line (keys never carry a taint). A re-vendor is therefore: restore upstream, then re-apply
those two marked spots, which are commented in place. `docs/re/lua.md` explains the mechanism.

## Building

Built by `CMakeLists.txt` in this directory as the static library `ow::lua51`. Only
`LUA_USE_LINUX` is defined; the Win32 and macOS loader paths are not built.