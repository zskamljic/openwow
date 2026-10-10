# VFS / MPQ (original client)

## Archive load order

Status: **unverified**. `ow::vfs::clientArchiveOrder()` uses the commonly documented 3.3.5a order
(common → common-2 → expansion → lichking → locale/speech → patch → patch-2 → patch-3 → locale patches).
TODO: find the archive list and the `patch-?.MPQ` wildcard handling in Wow.exe, and record addresses here and in
`re/symbols/functions.tsv`. Open questions:
- Are `Data/patch-[A-Z0-9].MPQ` custom patches loaded, and in what order relative to `patch-3.MPQ`?
- Are `base-enUS.MPQ` and `backup-enUS.MPQ` loaded at all?
- How are MPQ "delete marker" files handled?
