# Quest givers: the "!" and "?" over NPCs

The marker over an NPC whose quests the player can take, is doing, or can hand in. The server sends
one status byte per NPC; the client stores it on the unit and the UI decides which marker that byte
means. openwow keeps the byte per NPC for now (`client::Session::questGiverStatus`), the drawing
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
unit's vtable slot `+0x4C` (an is-a-unit check) before calling `0x00744400`. A guid the object manager
does not have is silently dropped, so the status of an npc that is not in range never arrives.

The query is how the client asks about everything nearby at once; it also asks per NPC with `0x182`
when one appears. The original sends `0x417` (empty) after entering the world and again as units come
into range (captures: `0x417` at 585 s, 663 s, 797 s ... in `captures/2026-10-11-185601.owpk`, each
followed a second later by a `0x418`). openwow sends it once, in its first `update()` in the world.

## The status byte

`0x00744400` (CGUnit_C's setter) stores the byte at unit `+0x90` and compares the marker "kind" of the
new status with the old one (`0x00A34F5C + status * 4`); when it changes it fires the unit's vtable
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
- The per-NPC query (`0x182`) when an NPC appears, if the once-in-the-world `0x417` turns out to leave
  gaps (the original asks again on every create).
- The quest dialogs (`0x185` gossip list, `0x188` details, ...) - the other opcodes on the dispatcher,
  still in `docs/protocol/pending.md`.
