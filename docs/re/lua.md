# WoW's Lua: what the client changed, and what we implemented

Recovered from `Wow.exe` (12340) by decompiling the registration tables and the functions behind
them, and by *asking the running client* (see below). Everything here is evidence from the binary or
from the client itself; no behaviour was taken from another project.

## What we ship

`third_party/lua51` is stock **Lua 5.1.5**, essentially byte for byte, from
<https://www.lua.org/ftp/lua-5.1.5.tar.gz> (SHA-256
`2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333`). It is vendored because
`cmake/Dependencies.cmake` puts anything we patch in `third_party/`. Our additions are in
`src/ow_*.c` next to the untouched sources, so re-vendoring upstream is a clean overwrite — with the
one deliberate exception described under taint tracking below (a per-value field cannot be added from
outside the struct).

Implemented so far: the `bit` library, all six string helpers (`strsplit`, `strtrim`, `strjoin`,
`strreplace`, `strconcat`, `strlenutf8`), `table.wipe`, and the whole taint-tracking surface
(`issecure`, `issecurevariable`, `forceinsecure`, `securecall`, `hooksecurefunc`) with the VM's
per-value taint behind it.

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
| `0x0084EF30` | `lua_error` | one call to `luaG_errormsg` (`0x00850830`), `return 0` |
| `0x0084F210` | `luaL_where` | `lua_getstack` + `"Sl"` info, then `"%s:%d: "` or an empty string |
| `0x0084F280` | `luaL_error` | `luaL_where(L, 1)`, `lua_pushvfstring`, `lua_concat(L, 2)`, `lua_error`; every `Script_*` message |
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

**Correction (T-0433):** the pieces are returned as separate values on the stack (`return n + 1`), not in a
table: the `lua_newtable` above is a misnamed call (the guards are `lua_checkstack`, 0x0084DAB0). Checked in the
original: `strsplit(",", "a, b,c")` gives three strings `a`, ` b`, `c`, and with a cap of 2 `a`, `b,c`. Ours
returned a table until then, which broke FrameXML's `local a, b = strsplit(...)` callers (QueryCastSequence,
ItemRef.lua, SecureTemplates.lua).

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
`ow_open_table_lib()` adds `table.wipe` and `table.removemulti` (below) and no globals.

The client's `table` library also has `foreach`, `foreachi`, `getn`, `maxn` and `setn`, which stock Lua
5.1.5's `ltablib.c` still carries. The one entry that is the client's own is **`removemulti`**
(`Script_removemulti` @ `0x00851B20`, T-0084):

`table.removemulti(t [, pos [, count]])` is `table.remove` for `count` elements: it returns
`t[pos] .. t[pos + count - 1]` and moves the rest down. `pos` defaults to the length (`lua_objlen`, as
`getn`), `count` to 1. An empty table returns nothing, before any bounds check (but after the argument
type checks, so `"x"` as `pos` is still "number expected"). Otherwise `pos` must be in `1..length`,
`count >= 0`, and `pos + count - 1 <= length`, else `luaL_error` "parameters out of bounds". Reads and
writes are raw; the slots `length .. length + count - 1` are set to nil afterwards. The client calls
`lua_checkstack` without looking at the result; ours raises an error for a count the stack cannot hold.

Checked by running 14 cases in the original through `tools/orig-lua.sh -f`; `tests/lua_table_test.cpp`
runs the same script in ours and compares line by line (defaults, a run in the middle, a run to the end,
count 0, an empty table, the four out-of-bounds cases, a non-table, a numeric-string and a non-numeric
`pos`, and a table with a hole).

## The client's Lua shim (`compat.lua`)

The exe embeds Lua source, visible with `strings Wow.exe` around the entries `str.split = strsplit`,
`str.join = strjoin`, `str.replace = strreplace`, `trim = strtrim` and `wipe = tab.wipe`. That shim,
not any C code, is what creates the `str` table and the global `wipe`. It is an input to the UI work
(T-0041), and it is the thing to check when a name exists in the client but has no entry in a C
registration table. `ow::ui::ScriptVm` registers the same aliases (list in docs/re/ui.md).

Also absent, and worth knowing before assuming a helper is there: there is **no global `print`**
(`tostring(print)` is `"nil"`) and no `debug` table exposed.


## Taint tracking — implemented (T-0083)

Same table, at `0x00A443E8`:

| Lua name | function | address |
|---|---|---|
| `issecure` | `Script_issecure` | 0x00816DA0 |
| `issecurevariable` | `Script_issecurevariable` | 0x00816DE0 |
| `forceinsecure` | `Script_forceinsecure` | 0x00816F00 |
| `securecall` | `Script_securecall` | 0x00816F30 |
| `hooksecurefunc` | `Script_hooksecurefunc` | 0x00817170 |
| (the wrapper `hooksecurefunc` installs) | — | 0x00817050 |

This is the machinery behind protected addon code: insecure code marks what it produced, every script
starts with a clean context, and `issecurevariable()` tells a later script whether a value it is
about to trust was touched. It is not a C front end that can sit on top of stock Lua — the taint
lives in the VM's own value representation — so it is the one place we deviate from the vendored
upstream:

| where | what |
|---|---|
| `src/ow_taint.c` | the five functions, the execution bracket, each state's context and id → name table (in its registry), the C API |
| `src/lobject.h` | **one marked block**: the word in `TValue`, the context type and the pointer to the active one, and the copy rule in the value setters |
| `src/ltable.c` | **one marked line**: keys never carry a taint |
| `tests/lua_taint_test.cpp` | the measured behaviour, case by case |

### The model

- **Where it lives.** A `TValue` in the client is 16 bytes: the value union at `+0x0`, the 4-byte
  type tag at `+0x8`, and **the taint at `+0xC`**. The client keeps a pointer to the taint *source*
  (a name) there; we keep a small id, and each state holds its own copies of the names in its registry (T-0090: no fixed limit, and an addon name built in a temporary string stays valid). `0` is secure, and the id
  lands in padding stock Lua already has on a 64-bit build, so `TValue` stays 16 bytes.
  `Script_forceinsecure`'s source is the literal `"*** TaintForced ***"` (id 1).
- **Two pieces of state** (`lobject.h`): `DAT_00d4139c` is the *current context* taint, `0` meaning
  secure; `DAT_00d413a0` is the nesting depth of the tracking sections (`ow_TaintContext::section`). The
  client has a second flag, `DAT_00d413a4`, that suppresses the value → context direction while the
  VM shuffles values around; we do not model it (it was never observable through the API).
- **The copy rule**, read off the client's own copy sites and inlined in every value setter:

  ```
  copying an untainted value -> the target takes the current context's taint
  copying a tainted value    -> the target keeps it, and in a section the context becomes tainted too
  ```

  Both directions are measured. The first is why a value read out of a table in a tainted context is
  itself tainted; the second is why `issecurevariable` can *see* a stored value's taint at all: it
  zeroes the context, does the lookup, and reads the context back.
- **Keys are never tainted** (the one `ltable.c` line). Otherwise a stale key taint would leak into a
  *value* through `luaH_next` and taint an unrelated execution.
- **The execution bracket.** `FrameScript_Execute(code, chunkName, taint)` @ `0x00819210` wraps every
  script: it saves the caller's context, zeroes it, runs the chunk, and restores it. That is why
  `forceinsecure()` only lasts for the current execution (nested Lua calls included) while the taints
  of the *values* it stored outlive it — and that persistence is the whole point.
  `ow_taint_begin(L)` / `ow_taint_end(L, scope)` are that bracket; the frame-script executor must call them.
  The client's two words are globals because it has one Lua state. Ours are per `lua_State`
  (`ow_TaintContext`), and the bracket also points the VM's setters at the running state's context
  (`ow_taint_active`), so two states never share a context (T-0090).
- **`lua_nilobject`/fresh values.** A value created from nothing (a push, a new table, the result of a
  C function) is as tainted as the context that created it.

### Measured behaviour, function by function

Settled by asking the running client (`tools/orig-lua.sh -f`, one execution per invocation; the
globals of one invocation survive into the next because it is the same process).

- **`issecure()`** → the *number* `1`, or `nil` when the context is tainted. Exactly one value.
  A new execution starts secure again.
- **`forceinsecure()`** → no values. Taints the rest of the current execution, nested Lua functions
  included; the taint is gone in the next execution.
- **`issecurevariable([table,] "name")`** → 2 values: `(1, nil)`, or `(nil, "<source>")`. It reports
  the **value's** taint, not the context's: a value stored while secure stays secure, a missing name
  is always secure, and numbers are accepted as names (Lua string coercion). A table first argument is
  used as-is; any non-table first argument gets the globals table inserted at 1. Otherwise
  `Usage: issecurevariable([table,] "variable")`.
- **`securecall([name,] f, ...)`** → all of `f`'s results, in order, or **nothing** on error (the
  error is swallowed). The `[name,]` form resolves a global function *name*; a missing name gives no
  results. It makes the *caller* secure, not the callee: `issecure()` inside a `securecall` in tainted
  code is still `nil`. The client pushes its error handler from `DAT_00af576c`; ours is an equivalent
  C handler. Two implementation traps: `lua_pcall` leaves the handler **on the stack below the
  results** (remove it), and the pcall arguments are counted as `top - 2`.
- **`hooksecurefunc([table,] "name", hook)`** → no values. Replaces `table[name]` with a C closure
  over (original, hook): the original runs first with the caller's arguments, the hook runs afterwards
  with the same arguments, the hook's result is dropped and the original's are returned unchanged.
  Hooking twice runs both, in installation order (the second wraps the first). Errors:
  `Usage: hooksecurefunc([table,] "function", hookfunc)` (name not string-like, or hook not a
  function) and `hooksecurefunc(): <name> is not a function`. Numbers are stringified in the message,
  e.g. `hooksecurefunc(): 7 is not a function`.
- **The wrapper spreads the taint.** The client looks the original up with the context **zeroed**,
  stamps the original with its own taint, the hook with the *caller's* saved taint and the wrapper
  with the original's. That is observable: an addon that hooks a Blizzard function while tainted leaves
  a wrapper that taints whoever calls it later — a fresh, secure execution that calls the hooked
  function ends up insecure (measured), while the original itself stays as secure as it was.

### The one knowing divergence

The client does **not** taint a value written from a bare constant: `x = 1` in a tainted context
leaves `x` secure (`issecurevariable` → `(1, nil)`), while `y = x` (a read) is tainted
(`(nil, "*** TaintForced ***")`). Their constant-load path does not run the copy rule, and a value
copy cannot tell a constant from a read. Ours is tainted, which is the conservative direction — more
taint, never less. Measured both ways; the case is pinned in a test with this comment.


## Protected calls — implemented (T-0101)

Taint without enforcement would only let addons *ask* whether they touched a value. The other half is
that certain C entry points refuse to run from tainted code. There is **no per-function flag** in the
client: each protected entry calls `Script_CheckProtected` `0x005191C0` itself, with a `kind` that
says how serious the protection is. `xrefs 0x005191C0` lists the callers — movement, spell targeting
and stopping, chat, macros, action bars, mail, auctions, GM tickets, and so on.

`Script_CheckProtected(kind)` first tests `Script_taintCurrent`. In a secure execution it always
returns 1. With a taint it switches on the kind:

| kinds | refusal condition | signal |
|---|---|---|
| `0..5`, `0x10`, `0x11` | always | 0 |
| `6..9`, `0xF`, `0x12..0x15`, `0x17` | `*(CSimpleTop 0x00B499A8 + 0x1250) == 0` | 1 |
| `0xB..0xE`, `0x16` | `+0x124C == 0` (combat lockdown, `InCombatLockdown`) | 2 |
| anything else | never (the switch falls through) | — |

When it refuses, it calls `Script_SignalBlockedAction` `0x00513530(0, signal)`. That function has a
reentry guard at `0x00BD0C68`: a second blocked call while an event is being signalled is still
refused but fires nothing. It names the running script with `Script_GetFunctionName` `0x00817EE0`
and appends `"()"` (`0x009E3E90`), then fires (names from `FrameScript_InitGameEventNames`
`0x00608880`, table `0x00C24EB0 + 4*id`):

| signal | macro source (`*0x00AC804C`, an empty string at `0x009E14FF`) | addon source |
|---|---|---|
| 0 | `MACRO_ACTION_FORBIDDEN` `0x1A9`, args `("Name()")` | `ADDON_ACTION_FORBIDDEN` `0x1AA`, args `("<source>", "Name()")` |
| 1, 2 | `MACRO_ACTION_BLOCKED` `0x1AB`, args `("Name()")` | `ADDON_ACTION_BLOCKED` `0x1AC`, args `("<source>", "Name()")` |

The source and action are *separate* event arguments: the addon format string is `"%s%s"`
(`0x009E1AD0`) and the macro one `"%s"` (`0x009E0E50`). The event dispatcher zeroed the taint
context while pushing those arguments (`FrameScript_SignalEvent` `0x0081B530` → `0x0081AC90`), so
the handler runs secure.

Movement functions all call kind 0 (`docs/re/bindings.md`); `SpellStopCasting` `0x00809EA0` and
`SpellStopTargeting` `0x00809E30` also call 0. `SpellTargetItem` `0x008007E0` calls 2,
`SendChatMessage` `0x0050D170` calls 0xA, and `Bindings_CopySet` `0x00562B80` calls 0xD.

**Our model.** `ow_taint_check_protected` in `third_party/lua51/src/ow_taint.c` is the C half of the
check: it takes the client's kind plus the two game-state answers (the VM has no world to inspect),
returns allow/refuse/silent-refuse, and owns the per-state reentry guard that used to be
`0x00BD0C68`. `src/ui/src/lua_helpers.hpp` maps registration names to kinds and wraps those C
entries before any argument validation or side effect; a refusal fires the four events above
through `FrameScript::fireEvent`, which now pushes event arguments inside the taint bracket as the
client's dispatcher does. Both conditional groups are passed the "allowed" answers because our
client has no combat lockdown (`InCombatLockdown` is nil) and `CanChangeProtectedState` always
answers 1. `tests/lua_taint_enforcement_test.cpp` drives the real registrations through `forceinsecure()`
and checks the event name, both arguments, the untouched input flag, and the silent second refusal;
`tests/lua_taint_test.cpp` pins the kind table and reuse of the guard.


## Things that are *not* client modifications

- **Hex integer literals.** Lua 5.1's own `read_numeral` handles `0x`. I assumed otherwise when
  first writing the bit tests, rewrote every literal in decimal, and was wrong; the test now
  asserts they are accepted so the mistake does not recur.
- The `bit` table's `mod` is not the `mod = math.fmod` global alias. That alias lives in the
  client's own Lua shim (visible in the binary as a Lua source string) and is a separate thing.