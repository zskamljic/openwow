# VFS / MPQ (original client)

## Archive load order

Status: **partially resolved (T-0026)**. `ow::vfs::clientArchiveOrder()` uses the commonly documented
3.3.5a order (common → common-2 → expansion → lichking → locale/speech → patch → patch-2 → patch-3 →
patch-4 → locale patches). The patch table in the binary is decoded and the *mechanism* that orders it
is now known; what is still missing is confirmation of which end of that order wins. See
[Why the order is still unconfirmed](#why-the-order-is-still-unconfirmed). Open questions:
- Are `base-enUS.MPQ` and `backup-enUS.MPQ` loaded at all? **Answered: no** (hook log — never opened).
- How are MPQ "delete marker" files handled?
- Does `patch.MPQ` outrank `patch-2.MPQ`, or the other way round? This is the one thing left.

### Why the order is still unconfirmed

Two pieces of evidence disagree, and neither can be dismissed:

| Source | Order |
|---|---|
| Static: the table is `qsort`ed with comparator `FUN_00401200` = `-stricmp` (`FUN_0047B800`, called from `FUN_00405AB0`) → **reverse** string order | `patch.MPQ` > `patch-?.MPQ` > `patch-4.MPQ` > `patch-3.MPQ` > `patch-2.MPQ` |
| Hook open log (2026-10-10) | `patch`, `patch-2`, `patch-3` — ascending |

`.` (0x2E) sorts below `-` (0x2D), so a reverse string sort really does put `patch.MPQ` first and
`patch-2.MPQ` last. That is the opposite of the usual "later patch wins" convention, which is why it
was not adopted on the strength of the sort alone.

The board's original plan for this task — "log each archive's name plus priority argument" — **cannot
work**: there is no priority argument. `FUN_00462000(name, path, callback, self, flags)` takes two
strings and no integer, and ordering is therefore purely a function of *insertion* order. Do not go
looking for a priority field.

The insertion path is also not the plain list it looks like. `FUN_00462000` normalises the name and
calls `FUN_00427660`, which dispatches method slot `+0x18` through the vtable of the object at
`PTR_LOOP_00AB90AC`. That global looks like a linked list (its destructor at `FUN_0042CF50` walks
`head = head->4`) and `FUN_0042D440` does prepend to it — but `FUN_0042CFB0` shows the nodes are a
**pooled allocator** with free sub-lists at `+8`/`+0xC`/`+0x10`/`+0x14`, so "the list" is an allocation
pool, not the archive chain. Reading the real chain means decoding the pooled object's own members.

To settle it: log, inside the original, which archive a lookup actually resolves to for a filename
that exists in **both** `patch.MPQ` and `patch-3.MPQ`. That is a direct observation and needs no
address.

## Evidence

- **Open order (hook log, 2026-10-10):** patch-enUS, patch, patch-enUS-2, patch-enUS-3, patch-2, patch-3,
  expansion, lichking, common, common-2, locale-enUS, speech-enUS, expansion-locale-enUS,
  lichking-locale-enUS, expansion-speech-enUS, lichking-speech-enUS (see docs/re/hook.md). This is the
  order of `CreateFileA` calls. Note the base archives are opened *last* yet are the *lowest* priority,
  so open order does **not** track lookup priority — the earlier reading of this log ("the patches
  being opened first suggests the list is ordered by priority") is wrong and has been corrected above.
  No `patch-?.MPQ` probes appear through `CreateFileA` (a wildcard search would go through
  `FindFirstFile`, which isn't hooked yet). `base-enUS.MPQ` and `backup-enUS.MPQ` are **not** opened.

- **Patch table (static analysis, 2026-10-10; ordering mechanism added 2026-10-12):** `FUN_00405ab0`
  (near the `WowServices/PatchFiles.h` assert string at `0x009E2638`) builds a table of
  `{dir, pattern, flags…}` entries: `Data\patch-?.MPQ`, `Data\%s\patch-%s-?.MPQ`,
  `patch.MPQ`, `patch-%s.MPQ`, `patch-4.MPQ`, `patch-%s-4.MPQ`, `patch-3`, `patch-%s-3`, `patch-2`, `patch-%s-2`, plus
  `..\Data\` variants. Name strings start at `0x009E26A0`. The base archives use `****\<name>-****.MPQ` templates at
  `0x009E0B60`–`0x009E0BF8` (locale substituted for `****`). Between the table's two groups it calls
  `FUN_0047B800(entries, count, 4, FUN_00401200, 0)` — a **qsort** whose comparator is
  `FUN_00401200(a,b) = -FUN_0076E780(a, b, 0x7fffffff)`, i.e. reverse case-insensitive string compare.
- **Implemented order** (`ow::vfs`, lowest → highest): common, common-2, expansion, lichking, locale/speech MPQs,
  patch, patch-2, patch-3, patch-4, patch-enUS, patch-enUS-2, patch-enUS-3, patch-enUS-4, then custom
  `patch-[A-Z].MPQ` and `patch-enUS-[A-Z].MPQ` (alphabetical). The patch-number ordering is the open
  question above; it is **not** changed.
- **Performance:** archives are opened with `MPQ_OPEN_NO_LISTFILE | MPQ_OPEN_NO_ATTRIBUTES`, and ow::vfs builds its
  own merged listfile index (204,187 files, ~170 ms in release). `owtool mpq ls` went from 5.4 s to 0.25 s in release,
  and from 31 s to 1.0 s in debug.
