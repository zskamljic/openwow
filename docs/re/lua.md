# WoW's Lua: what the client changed, and what we implemented

Recovered from `Wow.exe` (12340) by decompiling the registration tables and the functions behind
them. Everything here is evidence from the binary; no behaviour was taken from another project.

## What we ship

`third_party/lua51` is stock **Lua 5.1.5**, byte for byte, from <https://www.lua.org/ftp/lua-5.1.5.tar.gz>
(SHA-256 `2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333`). It is vendored
because `cmake/Dependencies.cmake` puts anything we patch in `third_party/`. Our additions are in
`src/ow_*.c` next to the untouched sources, so re-vendoring upstream is a clean overwrite.

Implemented so far: the `bit` library, and `strsplit` and `strtrim`. Not yet: `strjoin`,
`strreplace`, `strconcat`, `strlenutf8`, and the taint-tracking surface.

## The `bit` library

A `{name, function}` pair table at `0x00A475A0`, registered as the global `bit` by
`FUN_00851010` @ `0x00851010` (`luaL_register(L, "bit", table)`).

| Lua name | function | address |
|---|---|---|
| `bnot` | `Script_bnot` | 0x00850CC0 |
| `band` | `Script_band` | 0x00850D00 |
| `bor` | `Script_bor` | 0x00850D80 |
| `bxor` | `Script_bxor` | 0x00850E00 |
| `lshift` | `Script_lshift` | 0x00850E80 |
| `rshift` | `Script_rshift` | 0x00850EE0 |
| `arshift` | `Script_arshift` | 0x00850F40 |
| `mod` | `Script_mod` | 0x00850F90 |

A reduced set: no `btest`, no `rol`/`ror`, no `tobit`/`tohex`. `mod` really is in this table — it
is not the `mod = math.fmod` alias seen in the client's Lua shim, which is a separate global.

### Numeric representation

Values are read with `FUN_0088B9F6` (Lua number → x87 round-to-nearest → integer, low 32 bits)
and pushed as doubles. `_DAT_009e56B8` is the double `0x41F0000000000000` = **4294967296.0 = 2^32**.

Every function except `arshift` ends with the same normalisation:

```c
dVar1 = (double)(int)result;
if ((int)result < 0) dVar1 = dVar1 + 2.0^32;   /* _DAT_009e56B8 */
lua_pushnumber(L, dVar1);
```

so results lie in **[0, 2^32)** and never come back negative.

| function | body | notes |
|---|---|---|
| `bnot` | `~a` | normalised |
| `band` | folds `&=` over every argument | **variadic**; `bit.band()` is 0xFFFFFFFF |
| `bor` | folds `\|=` over every argument | `bit.bor()` is 0 |
| `bxor` | folds `^=` over every argument | `bit.bxor()` is 0 |
| `lshift` | `(int)a << (b & 0x1f)` | **shift count masked to 5 bits** |
| `rshift` | `(uint)a >> (b & 0x1f)` | **logical** |
| `arshift` | `(int)a >> (b & 0x1f)` | **not normalised** — stays signed |
| `mod` | `a % b`, or `1/b` when `b == 0` | the zero case divides by zero and yields infinity |

Three things that are easy to get wrong, all pinned by tests in `tests/lua_test.cpp`:

1. `bit.lshift(1, 32)` is **1**, not 0 — the shift count is masked.
2. `bit.arshift(-1, 1)` is **-1**, while `bit.rshift(-1, 1)` is **2147483647**.
3. `bit.band()` is **0xFFFFFFFF**, the identity, not an error.

## String helpers

`strsplit` and `strtrim` are implemented in `third_party/lua51/src/ow_strlib.c` and tested in
`tests/lua_str_test.cpp`. The rest are decoded or located as follows.

Registration table at `0x00A443A8`, following `strtrim` and `getglobal`:

| Lua name | function | address |
|---|---|---|
| `strtrim` | `Script_strtrim` | 0x00816960 |
| `strsplit` | `Script_strsplit` | 0x00816A60 |
| `strjoin` | `Script_strjoin` | 0x00816B60 |
| `strreplace` | `Script_strreplace` | 0x00816C40 |
| `strconcat` | `Script_strconcat` | 0x00816D80 |
| `strlenutf8` | `Script_strlenutf8` | 0x00817C70 |

### `strsplit(delim, str, maxsplits)` — implemented

**The delimiter is a set of characters, not a substring.** The outer loop walks `str`; the inner
loop walks `delim` and splits when any delimiter character matches the current string character.

Argument order is **delimiter first**, string second, and the third argument is the maximum
number of splits (0 = unlimited).

```c
delim  = luaL_checklstring(L, 1, NULL);   /* argument 1 = delimiter set */
str    = luaL_checklstring(L, 2, NULL);   /* argument 2 = the string    */
maxsplits = luaL_optint(L, 3, 0);
lua_newtable(L);
n = 0;
if (maxsplits == 0 || maxsplits > 1) {
    for (p = str; *p; p++) {
        for (q = delim; *q; q++) {
            if (*q == *p) {
                if (++n >= 1 && lua_rawgeti(L, n) == 0)
                    goto stack_overflow;
                lua_pushlstring(L, str, p - str);
                str = p + 1;
                if (n == maxsplits - 1) goto done;
                break;
            }
        }
    }
}
done:
if (lua_rawgeti(L, n + 1) != 0) {
    lua_pushstring(L, str);            /* the remainder */
    return n + 1;
}
stack_overflow:
luaL_error(L, "strsplit(): Stack overflow");
```

The `lua_rawgeti` guards are a decompilation artefact of the success test rather than a real
bounds check; the behaviour that matters is the final remainder push and the error string.

### `strjoin(sep, ...)` — not implemented, and the reason is worth recording

Two helper calls in it were unidentified at first and turned out to matter:

- `FUN_0084DAB0(L, n)` is **`lua_checkstack`**, not `lua_rawgeti`. It returns 1 if there is room
  for `n` more slots. This is what raises `"strsplit(): Stack overflow"` - the original refuses to
  grow the stack without limit rather than risking the interpreter.
- `FUN_0084EF90(L, i)` is **`lua_remove`**, not `lua_settop`: it rotates element `i` to the top and
  pops, and `L->top` moves by `-(i-1)` slots.

With that established, `strjoin` interleaves separators on the stack in place rather than using
`luaL_Buffer`:

```c
sep = luaL_checklstring(L, 1, &seplen);
n = lua_gettop(L);
nargs = n - 1;
if (seplen == 0) { lua_remove(L, n); return 1; }
if (nargs != 0) {
    if (lua_checkstack(L, nargs * 2)) {
        for (i = 3; i <= n - 2; i += 2) {
            lua_pushlstring(L, sep, seplen);
            lua_remove(L, i);
        }
        lua_remove(L, nargs * 2 - 1);
        return 1;
    }
    luaL_error(L, "strjoin(): Stack overflow");
}
lua_pushstring(L, "");     /* DAT_009E14FF */
return n;
```

**This is not yet implemented**, and the reason is not that it is hard: tracing the stack
manipulation by hand across every `lua_remove` interleaving did not produce a result I was
confident in (the final `lua_remove(L, nargs*2 - 1)` did not obviously leave the joined string on
top for small `nargs`). Re-deriving it with a Lua stack dump, or comparing against a real session
through the hook, is the way to settle it. Guessing would be worse than leaving it undone.

```c
sep = luaL_checklstring(L, 1, &seplen);
n = lua_gettop(L);
nargs = n - 1;
if (seplen == 0) { push value at index n; return 1; }
if (nargs != 0 && lua_rawgeti(L, nargs * 2) != 0) {
    for (i = 3; n - 2 != 0; i += 2) {
        lua_pushlstring(L, sep, seplen);
        lua_remove(L, i);
    }
    lua_concat(L, nargs * 2 - 1);
}
```

A separator of length zero returns the last argument unchanged. **The tail was not decompiled**, so
the exact handling of non-string arguments is not yet established.

## Taint tracking — located, not yet implemented

Same table, at `0x00A443E8`:

| Lua name | function | address |
|---|---|---|
| `issecure` | `Script_issecure` | 0x00816DA0 |
| `issecurevariable` | `Script_issecurevariable` | 0x00816DE0 |
| `forceinsecure` | `Script_forceinsecure` | 0x00816F00 |
| `securecall` | `Script_securecall` | 0x00816F30 |
| `hooksecurefunc` | `Script_hooksecurefunc` | 0x00817170 |

These are the front end of the secure-environment machinery; the taint bits themselves live in
the VM's variable representation and were not traced. `hooksecurefunc` is the usual suspect for
having altered the client's own `hookfunction`.

## Things that are *not* client modifications

- **Hex integer literals.** Lua 5.1's own `read_numeral` handles `0x`. I assumed otherwise when
  first writing the bit tests, rewrote every literal in decimal, and was wrong; the test now
  asserts they are accepted so the mistake does not recur.
- The `bit` table's `mod` is not the `mod = math.fmod` global alias. That alias lives in the
  client's own Lua shim (visible in the binary as a Lua source string) and is a separate thing.