# Mail information (MailInfo.cpp) — stationery queries at login (T-0520)

The original loads `DBFilesClient\Stationery.dbc` into `DAT_00AD4AF8` / `DAT_00AD4B0C` and, in
`FUN_00572210` (`Mail_LoadStationery`), copies its rows into seven 0x18-byte `MailStationeryInfo`
records at `DAT_00BEB1F8` (count `DAT_00BEB1F4`). Field `+4` of each DBC row is the stationery item's
entry; `+8` is a display flag. `FUN_0056FC80` finds the player's owned stationery through
`Inventory_FindByEntry` (`0x00754A20`) and sorts the list for the send-mail popup.

`GameUI_EnterWorld` (`0x00528010`) calls `FUN_00571530`, which clears the mail state, calls
`FUN_0056FC80`, then walks **every** stationery row and calls `DBCache_ItemStats_GetRecord`
(`0x0067CA30`) for its item entry, with no callback. As with any item cache get, a record missing
from WDB sends `CMSG_ITEM_QUERY_SINGLE`; one already cached does not. The send-mail popup's
`GetStationeryInfo` (`0x0056DF80`) reads the same array and the item cache for its name and icon.

In the empty-WDB Lakeshire login capture (`captures/2026-11-23-170059.owpk`) the seven queries go out
at 4.377–4.378 s, after the 19 item queries from created objects and before
`MSG_QUERY_NEXT_MAIL_TIME`, in DBC row order:

| DBC ID | ItemID | Name |
|---:|---:|---|
| 1 | 8164 | STATIONERYTEST |
| 41 | 9311 | STATIONERYTEST |
| 61 | 18154 | GMSTATIONERY |
| 62 | 21140 | AUCTIONSTATIONERY |
| 64 | 22058 | STATIONERY_VAL |
| 65 | 34171 | STATIONERY_CHR |
| 67 | 46830 | Stationery_Orp |

Our `HudWorld` constructor reads those DBC field `+4` values in file order into
`Session::setStationeryItems`; `setGameUiInWorld()` then asks `Session::itemStats` for each, giving
the same set once. `tests/query_cache_test.cpp` covers the order and the no-resend on a second
enter-world.
