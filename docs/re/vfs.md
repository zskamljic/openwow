# VFS / MPQ (original client)

## Archive load order

Status: **resolved (T-0026, 2026-10-14)**. `ow::vfs::clientArchiveOrder()` — common → common-2 →
expansion → lichking → locale/speech → patch → patch-2 → patch-3 → patch-4 → locale patches, later wins —
is what the original does. Verified by direct observation:

- **Which archive serves a file.** `SFileOpenFileEx` (`0x004609B0`) resolves names through
  `SFile_LookupFile` (`0x0045FA10`, cdecl, 9 arguments; the 6th receives the archive it picked; the
  archive's path is stored inline at archive `+0x84`). The hook logs that archive for every name matching
  `OW_TRACE_FILE` (docs/re/hook.md). Through login, character select and entering the world, the client
  served **8566 files that exist in more than one archive, every one from the archive this order ranks
  highest — 0 mismatches**. Observed pairs (files): patch-2 > patch (1045), patch-3 > patch (421),
  patch-3 > patch-2 (477), patch* > common/common-2/expansion/lichking, patch-enUS > locale-enUS (199),
  patch-enUS-2 > patch-enUS (170), patch-enUS-3 > patch-enUS-2 (194), and so on.
- **Visible confirmation.** `Azeroth_36_48.adt` chunk (1,5): ground at (−8730, −2175) is 207 in
  patch.MPQ (= common-2) and 239 in patch-2/patch-3. From the original's exact camera (view matrix via
  `OWPEEK`), the original matches openwow's render and not one with patch.MPQ forced on top.
- Pairs that never overlap in this install (base archives among themselves, locale vs non-locale) can't
  change any lookup. The locale base archives (speech, expansion-locale, …) vs patch-enUS do overlap and
  were not exercised separately; they follow the same "patch above its base" rule.
- `tests/vfs_test.cpp` ("the archive that wins…") pins three of the observed winners by file size.

The `-stricmp` qsort described below is real, but it is **not** the lookup priority (it would put
patch.MPQ on top). How the sorted table feeds the archive chain is still undecoded and no longer matters.
Open questions:
- Are `base-enUS.MPQ` and `backup-enUS.MPQ` loaded at all? **Answered: no** (hook log — never opened).
- How are MPQ "delete marker" files handled? **Answered (T-0147):** a marker hides the file. See
  "Delete markers" below.

### History: why the order looked unconfirmed (superseded)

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

Settled on 2026-10-14 by exactly that kind of direct observation (see the status above).
Trap found on the way: a doodad near a tile border is listed by *every* tile it overlaps (same uid), so
an object present in only one archive's copy of a tile can still appear via the neighbouring tile;
terrain heights are tile-local and make a clean discriminator.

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

## Delete markers (T-0147)

A patch archive can carry an empty entry with block flag `MPQ_FILE_DELETE_MARKER` (0x02000000; the
3.3.5a archives show flags `0x82000000`) over a file that a lower-priority archive still holds. The
client's per-archive probe `FUN_0045F7D0` returns 4 when the entry's flags have bit 25, and
`SFile_LookupFile` (0x0045FA10) ends its walk down the archive chain at the first non-zero result but
treats only 1 and 2 as found. So **a marker means the file does not exist**, whatever lies beneath it.

The shipped set has 4911 markers: patch.MPQ 3610, patch-2.MPQ 1234, patch-3.MPQ 39, patch-enUS.MPQ 26,
patch-enUS-2.MPQ 2 (mostly old minimap tiles and shaders, also 15 replaced FrameXML options/combat-log
files, `World\Detail\*` (detail doodads load from `World\NoDXT\Detail`), `Creature\Nefarian\*`
(now `Creature\Dragon`), `DBFilesClient\CharVariations.dbc`, and the 30 old Hyjal tiles
`Kalimdor_45..50_12..16.adt`, which Kalimdor.wdt's MAIN does not list either). None of them is
referenced by anything the client loads.

`ow::vfs` matches it: the index marks a name whose highest-priority listing is a marker as removed, and
`exists`, `read` and `list` treat it as absent; an unlisted name's archive walk stops at a marker. Before
this, StormLib's empty entry was served as a 0-byte file. Looking up each listed name's flags adds about
230 ms to the debug index build (705 → 937 ms). Not handled: a marker in an archive whose listfile does
not name the file while a lower one does (none in the shipped set; the index trusts the listing archive).

## Loose files shadow archives for the UI's reads (T-0413)

Static decompiles (2026-11-22; `tools/ghidra.sh q 'decompile ...'`, saved in /tmp/opencode/t0413-sfile.txt and
t0413-{callers,loadfile,uiread}.txt) settle the order that the comment in `src/ui/src/interface.cpp` left open:

- `SFile_OpenFile` (0x00424B50) passes its flags straight to `FUN_00424780`. There, `(flags & 3) == 0` skips
  the disk path and goes to `FUN_00460EA0` -> `SFile_LookupFile` (0x0045FA10), i.e. archives only. For
  `flags & 3 == 1` it first normalises the name (0x0041D930), looks it up in the critical-section-protected
  disk index (0x004229E0 snapshot, 0x00422250 find), joins the index root `DAT_00b324d8/00b324dc` to the
  name and tries that disk file again (0x00428670/0x004286C0, 0x00422250); only on a miss does it reach
  `FUN_00460EA0`. The index is built by `FUN_00424690` from the roots at `DAT_00b32360`, `DAT_00b32258`
  and `DAT_00b32150`. Flags with bit 1 take the separate basename/direct-disk branch (`FUN_00428500` ->
  0x00421CC0), not the UI's path.
- The UI reads use **flags 1**: `FrameXML_LoadToc` (0x00814340), `FrameScript_RunFile` (0x00818F60),
  `FrameXML_ParseFile` (0x00812530) and `Script_GetCreditsText` (0x004DCD60) all call the read-whole-file
  helper `FUN_00424E80(0, name, ..., flags=1, ...)`; `CSimpleHTML_LoadXML`'s `file=` (0x0096DA40) calls that
  helper with 1 as well. The texture path at 0x0087EE60 calls `SFile_OpenFile(0, name, 1, ...)` directly.
  So a loose file under the client's disk roots takes precedence over an MPQ entry of the same name.
- `ow::ui::Interface`'s shared text reader now tries `vfs::FileSystem::readLoose` (Data/<locale>, then Data)
  before `read` (the MPQ chain), matching this order. The other `Interface` reads (DBC tables, WTF bindings,
  BLP/M2 metadata for imageSize/modelInfo) are separate paths and were not changed by T-0413. This is a
  static result: no live shadowing test was run against the original client.

## The client's own directory is a loose root too (T-0577)

`FUN_00424690` builds the disk index from `DAT_00B32048`, else `"."` (0x009E39C8): Wow.exe's directory. So a loose
file is also found relative to the install itself; that is where a player's `Interface\AddOns\<name>\` lives.
`vfs::FileSystem`'s loose roots are now `Data/<locale>`, `Data` and the client directory, in that order, and
`listLoose` lists a loose directory under each (the add-on scan, docs/re/addons.md).

