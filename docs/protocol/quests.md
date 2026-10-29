# Quest givers: the "!" and "?" over NPCs

The marker over an NPC whose quests the player can take, is doing, or can hand in. The server sends
one status byte per NPC (or quest-giver game object); the client stores it on the object and the UI
decides which marker that byte means. openwow keeps the byte per NPC for now (`client::Session::questGiverStatus`), the drawing
(T-0191's later task) turns it into a marker.

## Packets

Both go to one dispatcher, `NetClient_HandleQuestGiver` @ `0x006D7F10` (build 12340), the handler the
opcode table registers for `0x183`, `0x185`, `0x188`, `0x18B`, `0x18D`, `0x18F`, `0x191`, `0x192` and
`0x418`. It first checks that the active player object exists and then branches on the opcode.

| Opcode | Handler | Layout |
|---|---|---|
| `0x183` SMSG_QUESTGIVER_STATUS | `0x006D7F10` -> `0x006D11C0` | guid npc, u8 status - 9 bytes |
| `0x418` SMSG_QUESTGIVER_STATUS_MULTIPLE | `0x006D7F10` -> `0x006D1230` | u32 count, count x (guid npc, u8 status) |
| `0x417` CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY | - | nothing |
| `0x182` CMSG_QUESTGIVER_STATUS_QUERY | - | guid npc (8 bytes) |

Both readers do the same thing per entry: `GetGuid64`, `GetUInt8`, `ObjectManager_FindByGuid`, then the
object's vtable slot `+0x4C`, "is a quest giver", before calling `0x00744400`:

- units and players (`0x007192C0`): `UNIT_NPC_FLAGS & 0x2` (read as `+0xD0` -> `+0x130`, field 0x52);
- game objects (`0x0070F7B0`): `GAMEOBJECT_BYTES_1` byte 1 (the type) `== 2`, a quest-giver object.

A guid the object manager does not have, or an object that is no quest giver, is silently dropped.
openwow: `object::isQuestGiver`, `Session::setQuestGiverStatus`.

### Who asks

The original asks per object with `0x182` as it is made: vtable slot `+0x50` (`0x00729F40` for units,
`0x007111A0` for game objects) checks our reaction to it (below 3, hostile: the status is cleared instead) and
`+0x4C`, then `0x006D5080` -> `0x006D5000` sends the guid. In the captures that is one `0x182` per giver right
after the first update in the world (13 at 664 s in `captures/2026-10-13-165914.owpk`, 8 at 326 s in
`2026-10-11-185601.owpk`). openwow sends it for every quest giver created; the hostile filter is T-0276
(AzerothCore answers a hostile giver with status 0 anyway).

`0x417` is **not** sent at world entry: its senders `0x006D50C0` and `0x006DC5A0` are reached from event paths
(585, 663, 797, 1102 s in `2026-10-11-185601.owpk`, while playing; T-0276). AzerothCore pushes an empty `0x418`
by itself right after login.

## The status byte

`0x00744400` (CGObject_C's setter, units and game objects alike) stores the byte at `+0x90` and compares
the marker "kind" of the new status with the old one (`0x00A34F5C + status * 4`); when it changes it fires the unit's vtable
`+0x54`. The table it reads has ten entries, `0x00A34F5C .. 0x00A34F80`:

| status | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
|---|---|---|---|---|---|---|---|---|---|---|
| marker kind | 0 | 6 | 1 | 2 | 3 | 5 | 10 | 11 | 4 | 9 |

So the byte is not the marker: statuses 6 and 7 map to kinds 10 and 11. The server names in
AzerothCore's `QuestGiverStatus` (`src/server/game/Quests/QuestDef.h`, read for reference) are 0 none,
1 unavailable, 2 low-level available, 3 low-level reward/rep, 4 low-level available/rep, 5 incomplete,
6 reward/rep, 7 available/rep, 8 available, 9 reward2, 10 reward. **Status 10 has no entry in the
client's table** (the dword after it is a float constant), so a `10` from the server is out of the range
the client's marker lookup covers - worth checking when the markers get drawn. The bytes seen in the
captures are 0 (nothing for us), 1 (unavailable) and 8 (available).

## What the captures look like

AzerothCore answers the query with an empty list (4 zero bytes, count 0) when no quest giver is in
range, and otherwise with one `0x418`: the 13-entry, 121-byte one in
`captures/2026-10-13-165914.owpk` has three statuses of 1 and ten of 0. It also pushes `0x183` on its
own when a giver's status changes (creature 0xF130000337000325 got status 8 that way).

## To do

- The markers themselves: font string or texture over each NPC, taking the status through the table
  above (and the `"!"`/`"?"` textures in Interface).
- T-0276: the event-driven `0x417` and the hostile-giver filter of the per-object query.
- The quest dialogs (`0x185` gossip list, `0x188` details, ...) - the other opcodes on the dispatcher,
  still in `docs/protocol/pending.md`.
