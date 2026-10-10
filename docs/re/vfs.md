# VFS / MPQ (original client)

## Archive load order

Status: **unverified**. `ow::vfs::clientArchiveOrder()` uses the commonly documented 3.3.5a order
(common → common-2 → expansion → lichking → locale/speech → patch → patch-2 → patch-3 → locale patches).
TODO: find the archive list and the `patch-?.MPQ` wildcard handling in Wow.exe, and record addresses here and in
`re/symbols/functions.tsv`. Open questions:
- Are `Data/patch-[A-Z0-9].MPQ` custom patches loaded, and in what order relative to `patch-3.MPQ`?
- Are `base-enUS.MPQ` and `backup-enUS.MPQ` loaded at all?
- How are MPQ "delete marker" files handled?

## Evidence

- **Open order (hook log, 2026-10-10):** patch-enUS, patch, patch-enUS-2, patch-enUS-3, patch-2, patch-3,
  expansion, lichking, common, common-2, locale-enUS, speech-enUS, expansion-locale-enUS,
  lichking-locale-enUS, expansion-speech-enUS, lichking-speech-enUS (see docs/re/hook.md). This is the
  order of `CreateFileA` calls. It doesn't necessarily match lookup priority, but the patches being opened
  first suggests the list is ordered by priority. No `patch-?.MPQ` probes appear through `CreateFileA`
  (a wildcard search would go through `FindFirstFile`, which isn't hooked yet).
  `base-enUS.MPQ` and `backup-enUS.MPQ` are **not** opened.

- **Patch table (static analysis, 2026-10-10):** `FUN_00405ab0` (near the `WowServices/PatchFiles.h` assert string at
  `0x009E2638`) builds a table of `{dir, pattern, flags…}` entries: `Data\patch-?.MPQ`, `Data\%s\patch-%s-?.MPQ`,
  `patch.MPQ`, `patch-%s.MPQ`, `patch-4.MPQ`, `patch-%s-4.MPQ`, `patch-3`, `patch-%s-3`, `patch-2`, `patch-%s-2`, plus
  `..\Data\` variants. Name strings start at `0x009E26A0`. The base archives use `****\<name>-****.MPQ` templates at
  `0x009E0B60`–`0x009E0BF8` (locale substituted for `****`).
- **Implemented order** (`ow::vfs`, lowest → highest): common, common-2, expansion, lichking, locale/speech MPQs,
  patch, patch-2, patch-3, patch-4, patch-enUS, patch-enUS-2, patch-enUS-3, patch-enUS-4, then custom
  `patch-[A-Z].MPQ` and `patch-enUS-[A-Z].MPQ` (alphabetical). Still to confirm: T-0026 (hook Storm's archive open
  and log its priority argument).
- **Performance:** archives are opened with `MPQ_OPEN_NO_LISTFILE | MPQ_OPEN_NO_ATTRIBUTES`, and ow::vfs builds its
  own merged listfile index (204,187 files, ~170 ms in release). `owtool mpq ls` went from 5.4 s to 0.25 s in release,
  and from 31 s to 1.0 s in debug.
