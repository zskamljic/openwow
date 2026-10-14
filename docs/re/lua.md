# WoW's Lua: what the client changed, and what we implemented

Recovered from `Wow.exe` (12340) by decompiling the registration tables and the functions behind
them, and by *asking the running client* (see below). Everything here is evidence from the binary or
from the client itself; no behaviour was taken from another project.

## What we ship

`third_party/lua51` is stock **Lua 5.1.5**, byte for byte, from <https://www.lua.org/ftp/lua-5.1.5.tar.gz>
(SHA-256 `2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333`). It is vendored
because `cmake/Dependencies.cmake` puts anything we patch in `third_party/`. Our additions are in
`src/ow_*.c` next to the untouched sources, so re-vendoring upstream is a clean overwrite.

Implemented so far: the `bit` library, all six string helpers (`strsplit`, `strtrim`, `strjoin`,
`strreplace`, `strconcat`, `strlenutf8`) and `table.wipe`. Not yet: the taint-tracking surface,
which needs a change to the VM's own value representation (T-0083).

## How the behaviour was settled

Two sources, used together, because either alone would have got these wrong:

1. **The binary** — the registration tables and the decompiled bodies (below).
2. **The client itself** — `tools/orig-lua.sh` runs a Lua snippet inside the original client's
   FrameScript VM and prints what it returns, so every helper can simply be asked what it does,
   including its return counts and its error text:

   ```sh
   tools/orig-lua.sh 'OwPrint(tostring(strreplace("a.b", ".", "/")), select(2, strreplace("a.b", ".", "/")))'
   ```

   No game server is needed for this — the glue screen is enough — and it does not write to the
   game directory. See `docs/re/hook.md` for the channel itself.

This matters more than it sounds. The first reading of `strjoin` in this file was wrong (see
below), and the wrongness survived a careful hand-trace. One call to the running client settled it,
plus every edge case, in a minute.

**Trap when writing probe snippets: Lua 5.1 has no `\xNN` escape.** It is not an error — the
backslash is dropped, so `"\xc3\xa9"` is the five characters `xc3xa9`, not the two bytes of `é`.
A whole round of UTF-8 probes silently measured ASCII because of it. Use Lua's decimal escapes
(`"\195\169"`), or emit real bytes from the calling side.

### The Lua C API in this binary

Our `ow_*.c` sit on the same C API the client calls, so knowing which address is which function is
what turns a decompilation into a reading. Each of these was confirmed by decompiling it and
comparing the body against the vendored `third_party/lua51/src`:

| address | function | how it shows |
|---|---|---|
| `0x0084DAB0` | `lua_checkstack` | `(top - base) / 16 + n > 0x800` returns 0, else grows and updates `ci->top` |
| `0x0084DBD0` | `lua_gettop` | `(top - base) >> 4` (the shift is why a `TValue` is 16 bytes) |
| `0x0084DCC0` | `lua_insert` | shifts the values *up* out of the way, then copies into the index |
| `0x0084DF60` | `lua_isstring` | `tt == 4 \|\| tt == 3`, with a `&luaO_nilobject` check first |
| `0x0084EF50` | `lua_next` | `top += 0x10` when there is a next pair, `top -= 0x10` when the traversal ends |
| `0x0084EF90` | `lua_concat` | `n >= 2` concatenates and pops `n-1`; `n == 0` pushes `""` |
| `0x0084F960` | `luaL_checktype` | `lua_type != t`, then the `"%s expected, got %s"` error |
| `0x0084F9F0` | `luaL_checklstring` | the same error path, with a third argument (the length out-parameter) |
| `0x0084FBD0` | `luaL_optint` | returns the default when the argument is absent or nil |
| `0x0076EEA0` | `String_Utf8Length` | counts bytes with `(b & 0xC0) != 0x80`, stops at the NUL |

A mis-assignment in exactly this area (`FUN_0084EF90` read as `lua_remove`) is what made `strjoin`
look unimplementable, so when a helper is unidentified, check its body against
`third_party/lua51/src` before trusting a reading of its caller.

One thing that is *not* upstream: the `0x800` in `lua_checkstack` is 2048 stack slots, where stock
Lua 5.1 uses `LUAI_MAXCSTACK` = 8000. So the client raises `"(): Stack overflow"` sooner than ours
does. It is a compiled-in constant, so matching it means building the vendored Lua with
`-DLUAI_MAXCSTACK=2048`; noted here rather than done, because it changes every embedder's limits at
once.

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

### `strjoin(sep, ...)` — implemented

Joins everything after the separator with the separator. The earlier reading of this function on
this page was **wrong**, and how it was wrong is worth keeping: it had `FUN_0084EF90` as
`lua_remove`. It is **`lua_concat`** — its body matches Lua 5.1's `lua_concat` exactly, the
empty-string case included. The function `FUN_0084DCC0` does have `lua_remove`'s shape but is
**`lua_insert`** (it shifts elements *up* out of the way, not down), and `FUN_0084DAB0` is
**`lua_checkstack`**, `FUN_0084F9F0` is **`luaL_checklstring`**, `FUN_0084DBD0` is **`lua_gettop`**.
With those right, `Script_strjoin` is short, and its behaviour is exactly what the client does:

```c
sep = luaL_checklstring(L, 1, &seplen);
n = lua_gettop(L);
nargs = n - 1;
if (seplen == 0) { lua_concat(L, n); return 1; }     /* empty separator: concat the lot */
if (nargs != 0) {
    if (lua_checkstack(L, nargs * 2)) {
        for (i = 3; n - 2 != 0; i += 2) {            /* insert sep before v2..vN */
            lua_pushlstring(L, sep, seplen);
            lua_insert(L, i);
        }
        lua_concat(L, nargs * 2 - 1);
        return 1;
    }
    luaL_error(L, "strjoin(): Stack overflow");
}
lua_pushstring(L, "");                               /* DAT_009E14FF: no values at all */
return 1;
```

Every observable consequence was confirmed against the running client:

| call | result |
|---|---|
| `strjoin(",", "a", "b", "c")` | `"a,b,c"` — one result |
| `strjoin(",", "a")` | `"a"` |
| `strjoin(",", 42)` | the **number** `42`, not `"42"` |
| `strjoin(",", nil)` | `nil`; `strjoin(",", true)` is `true` |
| `strjoin(",", 42, 43)` | `"42,43"` |
| `strjoin(",", "a", nil, "b")` | error `attempt to concatenate a nil value` |
| `strjoin(",")` | `""` |
| `strjoin("", "a", "b")` | `"ab"` |
| `strjoin(nil, "a")` | error `bad argument #1 to 'strjoin' (string expected, got nil)` |

The single-value case is the interesting one: `lua_concat` with `n == 1` does nothing, so there is
no coercion and no type check at all — a lone value is handed back untouched, whatever it is. With
two or more values the concatenation rules apply instead. And an empty separator is *not* "return
the last argument" as the earlier reading claimed: it takes the client's other branch, which
concatenates the whole stack, which for `("", "a", "b")` is `"ab"`.

`strjoin` is implemented in `ow_strlib.c` in that shape (the insertion index walks 3, 5, 7, ...).
The `Stack overflow` error is kept for parity; reaching it takes thousands of arguments.

### `strconcat(...)` — implemented

One line: `lua_concat(L, lua_gettop(L)); return 1;`. Every quirk follows from that:

| call | result |
|---|---|
| `strconcat()` | `""` (`lua_concat` with `n == 0` pushes an empty string) |
| `strconcat("a", "b", "c")` | `"abc"` |
| `strconcat("a", 1, "b")` | `"a1b"` |
| `strconcat(42)` | the **number** `42` (`n == 1` does nothing) |
| `strconcat({})` | the **table** itself |
| `strconcat(nil, nil)` | error `attempt to concatenate a nil value` |

### `strreplace(str, find, replace [, maxcount])` — implemented

Returns **two** values: the new string and the number of replacements. `find` is a plain substring,
not a Lua pattern (`strreplace("a.b.c", ".", "/")` is `"a/b/c"`, and `"("`, `"%"` and `"["` are
literal). The scan is left to right and non-overlapping (`strreplace("aaa", "aa", "b")` is `"ba"`,
count 1) and the replacement is never rescanned (`strreplace("aaa", "a", "aa")` is `"aaaaaa"`).

`maxcount` caps the replacements: `0` (the default) means all of them, and a **negative** value means
none at all — the loop tests `maxcount == 0 || count < maxcount`.

Two things about the original are bugs, and we deliberately do not copy them:

1. The result is assembled in a **fixed 4096-byte stack buffer**, so anything longer is silently
   truncated *while the count still reports every replacement*. Measured: replacing 5000 `"a"` with
   `"bb"` gives a 4096-byte string and a count of 5000.
2. Worse, the replacement is copied with `memcpy(dst, repl, replen)` at the current output position
   **without clamping it to the space left**, so an oversized result writes past the end of that
   buffer. (The source bytes are clamped; only the replacement is not.)

As for an empty needle, that is undefined behaviour there rather than a specification: the search
matches at once, the cursor advances by `find`'s length (zero), and the loop therefore never leaves
that position — it fills the buffer and keeps writing. Measured: `strreplace("abc", "", "x")`
returns 4096 filler bytes and a count of **4097**, having corrupted its own stack. It does *not*
hang, which is what the loop looks like it should do. We build the result with `luaL_Buffer` and
define an empty needle as "nothing to replace".

### `strlenutf8(str)` — implemented

The number of UTF-8 **characters**, which the client computes as *the number of bytes that are not
continuation bytes* (`0x80..0xBF` while walking a C string, so it stops at the first NUL). That one
rule also reproduces its behaviour on malformed input, which a "proper" decoder would be tempted to
improve on:

| input | result | why |
|---|---|---|
| `"hello"` | 5 | |
| `"é"` (`C3 A9`) | 1 | one lead byte |
| `"你好"` (`E4 BD A0 E5 A5 BD`) | 2 | two lead bytes |
| `"h\xc3\xa9llo"` (6 bytes) | 5 | |
| `"\xa9"` | **0** | a lone continuation byte is not counted |
| `"\xc3"` | **1** | a lone lead byte is |
| `"\xff\xff"` | **2** | `0xFF` is not a continuation byte |
| `"\xe2abc"` | **4** | no length fix-up: every byte is considered |
| `"\xc0\x80"` | **1** | an overlong encoding is not detected |
| `"ab\0cd"` | 2 | stops at the NUL |

A non-string-like argument raises the client's own message rather than the usual one:
`Usage: strlenutf8(string)`. Numbers are accepted, because its check is `lua_isstring`, which is true
for them; `nil`, booleans and tables are not. The count is pushed as a number.

### `table.wipe(t)` — implemented

Registered **inside the standard `table` library** (`0x00A47798`, which is `ltablib`'s own function
table), not as a table of its own. It empties `t` in place and returns it; only keys are removed, so
a metatable survives, and wiping an empty table is fine. A non-table gives the usual
`bad argument #1 to 'wipe' (table expected, ...)`.

The global `wipe` is **not** C — the client's Lua shim does `wipe = tab.wipe` — so
`ow_open_table_lib()` adds `table.wipe` and nothing else.

Our `table` library is otherwise stock Lua 5.1, but the client's is not: it still carries the
**Lua 5.0** names `foreach`, `foreachi`, `getn`, `maxn`, `setn` and `removemulti` beside `insert`,
`remove`, `sort` and `wipe`. UI code uses them, so they will be needed for T-0041; that is a
licensing question (Lua 5.0 source) and is filed as T-0084.

## The client's Lua shim (`compat.lua`)

The exe embeds Lua source, visible with `strings Wow.exe` around the entries `str.split = strsplit`,
`str.join = strjoin`, `str.replace = strreplace`, `trim = strtrim` and `wipe = tab.wipe`. That shim,
not any C code, is what creates the `str` table and the global `wipe`. It is an input to the UI work
(T-0041), and it is the thing to check when a name exists in the client but has no entry in a C
registration table.

Also absent, and worth knowing before assuming a helper is there: there is **no global `print`**
(`tostring(print)` is `"nil"`) and no `debug` table exposed.


## Taint tracking — located, understood, not implemented (T-0083)

Same table, at `0x00A443E8`:

| Lua name | function | address |
|---|---|---|
| `issecure` | `Script_issecure` | 0x00816DA0 |
| `issecurevariable` | `Script_issecurevariable` | 0x00816DE0 |
| `forceinsecure` | `Script_forceinsecure` | 0x00816F00 |
| `securecall` | `Script_securecall` | 0x00816F30 |
| `hooksecurefunc` | `Script_hooksecurefunc` | 0x00817170 |

**This is not a front end that can be reimplemented in C, which is why it is not done.** The taint
lives in the VM's value representation:

- `DAT_00d4139c` is the *current* taint value, and `0` means secure. `Script_issecure` is literally
  `if (taint == 0) lua_pushnumber(L, 1.0); else lua_pushnil(L);` — which is why `issecure()` returns
  the **number** `1` (or `nil`), and why `forceinsecure()` makes a later `issecure()` in the same
  call chain return nil. `forceinsecure` also prints `*** TaintForced ***` in debug builds.
- Value-copy code carries the taint *with the value*, in a word of the `TValue` itself. A `TValue` is
  16 bytes: the value union at `+0x0`, the 4-byte type tag at `+0x8`, and **the taint at `+0xC`**.
  The `n == 0` branch of `lua_concat` is the clearest proof - it stores `DAT_00d4139c` at `+0xC`, the
  tag `4` (`LUA_TSTRING`) at `+0x8` and the new string at `+0x0`, then advances `L->top` by `0x10`.
  In `lua_insert` a copied value with no GC object takes the *current* taint, while a GC value's own
  taint can be written back into `DAT_00d4139c`, guarded by the counters `DAT_00d413a0`/
  `DAT_00d413a4` (which switch propagation off while the interpreter moves values around). Measured
  behaviour matches: `forceinsecure()` taints the rest of the current execution *including nested Lua
  functions it goes on to call*.
- `Script_securecall` saves the current taint, `lua_pcall`s the function with an error handler pushed
  from `DAT_00af576c`, restores the taint onto the results, and **swallows errors**: a function that
  raises returns no values at all rather than propagating (measured). A non-function returns no
  values either.
- `Script_hooksecurefunc` replaces `table[name]` with a wrapper that calls the original, then the
  hook, and returns the original's results (measured: arguments forwarded, the hook's own return
  value ignored, two hooks on one function both fire). Its messages are
  `hooksecurefunc(): %s is not a function` and `Usage: hooksecurefunc([table,] "function", hookfunc)`.
  It is the usual suspect for having altered the client's own `hookfunction`.

Reproducing this faithfully means adding a field to `TValue` and propagating it through the VM
(`lvm.c`, `lapi.c`, the copy macros), which is a large change to vendored upstream code with no
consumer yet. Filed as T-0083 with this note. `issecurevariable` needs more work than the others:
it returned `(1, nil)` for both an existing and a missing name in a secure context.

## Things that are *not* client modifications

- **Hex integer literals.** Lua 5.1's own `read_numeral` handles `0x`. I assumed otherwise when
  first writing the bit tests, rewrote every literal in decimal, and was wrong; the test now
  asserts they are accepted so the mistake does not recur.
- The `bit` table's `mod` is not the `mod = math.fmod` global alias. That alias lives in the
  client's own Lua shim (visible in the binary as a Lua source string) and is a separate thing.