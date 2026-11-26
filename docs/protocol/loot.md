# Interacting and looting

What a right-click on a unit, a corpse or a game object sends, and the loot window that follows. All of it
read out of Wow.exe (build 12340); the symbol rows are in `re/symbols/functions.tsv` (T-0330). Code:
`ow/net/loot.hpp` (packets), `ow/client/interact.hpp` (the decision), `Session::interact` / `lootWindow`
(`src/client/src/loot.cpp`).

## Interacting

Lua's `InteractUnit` and the right-click both reach `GameUI_InteractUnit` (`0x005277B0`): it targets the
object and calls its vtable `+0xB0`.

| Object | `+0xB0` | What it does |
|---|---|---|
| unit, player | `0x00731260` | see below |
| corpse | `0x00706010` | loots a lootable corpse (bones, insignia) through `0x006DAC40` |
| game object | the type handler's slot 9; `0x007116C0` for the plain types | lock and spell checks, else `CMSG_GAMEOBJ_USE` (u64 guid) |

A successful use also sends `CMSG_GAMEOBJ_REPORT_USE` `0x481` (u64 guid) right after `0xB1` (`0x0070F680`,
T-0374). The type handler's reach test (slot `+0x1C`) says `ERR_USE_TOO_FAR` `0xF0` when we are outside the
model box expanded by its per-type range: chests (and herbs and mines, type 4) 10 yards, buttons/traps 5,
type 7 3, others no test. With `autoInteract` the walk to it is click-to-move action 7 (T-0372).

Live check (T-0374, `OWUSE` from the hook, `docs/re/hook.md`): a chest 1 yard away produced only the
type-handler's use packet (`0x12E` cast spell here) and `0x481`; one 14.4 yards away started action 7
and wrote `0x00CA11E8 = 4.5` (0.9 × its 5-yard reach), while a chest 84 yards away was refused by the
80-yard click-to-move limit. Poking `g_mouseoverGuid` and calling `InteractUnit("mouseover")` does *not*
reproduce a game-object right-click: the object's vtable `+0xB0` type-handler slot `+0x18` returns 0.

The game-object type handlers are separate vtables from `0x00A33618`, `0xC8` bytes apart; the corpse vtable
starts at `0x00A331C8` (after the string `.\Corpse_C.cpp`), the unit and player ones were found through
their `+0x4C` slot (`CGUnit_C_IsQuestGiver 0x007192C0`).

**A unit** (`0x00731260`), in the client's order (`ow::client::unitInteraction`):

1. Dead (`UNIT_FIELD_HEALTH` < 1) and not showing `UNIT_DYNAMIC_FLAGS` `0x20` (the feign-death look):
   - lootable (`CGUnit_C_CanBeLooted 0x00717B60`: dead, a per-unit loot delay at `+0xAC0` passed,
     `UNIT_DYNAMIC_FLAGS & 0x1`): stand up if sitting, then `CMSG_LOOT` (`0x006DAD90`);
   - else skinnable (`UNIT_FIELD_FLAGS & 0x04000000`): the skinning spell, after a skill check;
   - else nothing.
2. An NPC we may talk to (`0x00729530`: any `UNIT_NPC_FLAGS`, no `UNIT_FIELD_FLAGS 0x02000000`, both
   reactions above unfriendly, or `UNIT_FIELD_FLAGS_2 & 0x4000`): the NPC chooser `0x006DDBB0`, first match
   wins: `0x1` gossip (`CMSG_GOSSIP_HELLO`, u64 guid, `0x006D1E20`); a quest giver whose status is not 0 or 1
   (`CMSG_QUESTGIVER_HELLO`, u64 guid, `0x006D1EA0`); then `0x2000` taxi, `0x80` vendor, `0x10` trainer,
   `0x4000`, `0x8000`, `0x10000`, `0x20000`, petition/tabard/battlemaster/auctioneer/stable (`0x40000` ..
   `0x400000`), `0x800000`, and two vtable tests. The vendor (`CMSG_LIST_INVENTORY`) and the trainer
   (`CMSG_TRAINER_LIST`) are `Interaction::Vendor` / `Trainer` (T-0336, docs/protocol/merchant.md);
   `Interaction::OtherNpc` stands for the rest until their tasks.
3. Anything else: a melee attack when the client can attack it.

**Ranges.** `CMSG_LOOT` for a creature: within the melee range `max(5, our combat reach + its combat reach +
4/3)` (`0x004F5F40`, `ow::client::lootRange`); a corpse: 5 yards (dist² > 25). An NPC: its combat reach + 4
(`npcInteractRange`). Out of range, with the `autoInteract` cvar on, the client walks there with click-to-move
(action 6 for loot, 5 for an NPC; `docs/re/click-to-move.md`) and acts on arrival. Without the cvar, or when the
walk does not start, the loot request goes out anyway and an NPC says error `0x2C9` (`ERR_TOO_FAR_TO_INTERACT`).

**Moving.** The loot senders send nothing while we move (`MovementFlags & 0xC010FF`); a loot window that arrives
while `& 0xC000FF` is closed at once; starting to walk, strafe, turn or jump closes an open one (set-facing does
not). `Session::interact`, `onLootResponse`, `updateMover`.

The per-unit time at `+0xAC0` that `CanBeLooted` tests is the unit's time of death, so it never holds a loot back
(`docs/re/click-to-move.md`).

The dead-player gate (`0x006DD060`), skinning and `ERR_LOOT_NOTSTANDING` are in `docs/re/click-to-move.md`
("Skinning", "Before the right-click does anything").

## Loot packets

All server loot packets go through `NetClient_HandleLoot` (`0x006D84F0`), which drops them while there is
no active player. The client never checks the end of a loot packet, so trailing bytes are fine; a short
packet is refused here, since the client would act on fields it did not get.

**Player `+0x18E0`** is the guid we loot: the `CMSG_LOOT` senders set it right after sending, the release
response clears it.

| Opcode | Dir | Layout | Client |
|---|---|---|---|
| `0x15D` CMSG_LOOT | C>S | u64 guid | `0x006DAD90` / `0x006DAC40` |
| `0x15E` CMSG_LOOT_MONEY | C>S | — | `0x006D4B90` |
| `0x15F` CMSG_LOOT_RELEASE | C>S | u64 guid | `LootFrame_Close 0x00523640` |
| `0x108` CMSG_AUTOSTORE_LOOT_ITEM | C>S | u8 slot | `0x006D2C20` |
| `0x2A0` CMSG_LOOT_ROLL | C>S | u64 guid, u32 slot, u8 roll type | `0x006FAFD0` |
| `0x160` SMSG_LOOT_RESPONSE | S>C | u64 guid, u8 type; type 0: [u8 error]; else u32 money, u8 count, count × {u8 slot, u32 itemId, count, displayId, randomSuffix, randomPropertyId, u8 slot type} | `0x006D53B0` |
| `0x161` SMSG_LOOT_RELEASE_RESPONSE | S>C | u64 guid, u8 | `0x006D59E0` |
| `0x162` SMSG_LOOT_REMOVED | S>C | u8 slot | `0x006D5860` |
| `0x163` SMSG_LOOT_MONEY_NOTIFY | S>C | u32 copper, u8 sole looter | `0x006CECA0` |
| `0x164` SMSG_LOOT_ITEM_NOTIFY | S>C | u64, u8, u8, u32 — read and ignored | `0x006CED80` |
| `0x165` SMSG_LOOT_CLEAR_MONEY | S>C | — | `0x00589100` |
| `0x4FD` SMSG_LOOT_SLOT_CHANGED | S>C | u64 guid, u8 slot, [u32 itemId, displayId, randomSuffix, randomPropertyId, count] | `0x006D58D0` |
| `0x2A1` SMSG_LOOT_START_ROLL | S>C | u64 guid, u32 map, slot, itemId, randomSuffix, randomPropertyId, count, countdown ms, u8 vote mask | `0x006FB2C0` |
| `0x2A2` SMSG_LOOT_ROLL | S>C | u64 guid, u32 slot, u64 roller, u32 itemId, randomSuffix, randomPropertyId, u8 number, u8 type, u8 auto-pass | `0x006FAE40` |
| `0x29F` SMSG_LOOT_ROLL_WON | S>C | u64 guid, u32 slot, itemId, randomSuffix, randomPropertyId, u64 winner, u8 number, u8 type | `0x006FBB10` |
| `0x29E` SMSG_LOOT_ALL_PASSED | S>C | u64 guid, u32 slot, itemId, randomPropertyId, randomSuffix (this order) | `0x006FB600` |
| `0x2A4` SMSG_LOOT_MASTER_LIST | S>C | u8 count, count × u64 | `0x006FA690` |
| `0x2A3` CMSG_LOOT_MASTER_GIVE | C>S | u64 loot guid, u8 table slot, u64 target | `0x005893A0` |
| `0x3F9` SMSG_LOOT_LIST | S>C | u64 creature, packed guid master looter, packed guid looter | `0x0071CA50` |
| `0x06E` CMSG_GROUP_INVITE | C>S | CString name, u32 flags | `0x006D4300` (InviteUnit) |
| `0x072` CMSG_GROUP_ACCEPT | C>S | u32 flags | `0x006D4450` (AcceptGroup) |
| `0x07A` CMSG_LOOT_METHOD | C>S | u32 method, u64 master, u32 threshold (2..6) | `0x006D46D0` (not sent yet) |

All guids are full u64s (`GetGuid64`), none packed.

**SMSG_LOOT_RESPONSE** (`0x006D53B0`). The answer is taken when its guid is `+0x18E0`, or, with nothing
asked, when its type is one a spell opens: 2 pickpocketing, 3 fishing, 4 disenchanting, 6 skinning, 7
prospecting, 8 milling (AzerothCore's `LootType` names). Otherwise the client sends `CMSG_LOOT_RELEASE` for
it (type ≠ 0) and clears `+0x18E0`. Type 0 is a refusal with an error byte (AzerothCore's `LootError`):
for the loot we asked for it is always read and shown (4, 5, 6, 8, 9, 0xB -> game errors `0x8B`, `0x8D`, `0x8A`,
`0x8E`, `0x8F`, `0x1E9`; 0xA, 0xC, 0xD, 0xE, 0x10 -> `0x1BC`, `0x1FC`, `0x1FD`, `0x1FE`, `0x1C1`, which leave
`+0x18E0` set; the rest `0x8C`); for any other guid only when the packet has one, and only `0x0F` shows
anything (error `0x255`). The item count is clamped to 18; each row goes into `g_lootTable 0x00C9D340` at the
row its slot byte names, unchecked (we drop a slot ≥ 18 rather than corrupt anything). The rows are stored
`itemId +0, displayId +4, count +8, suffix +0xC, propId +0x10, slot type +0x14`; which of `+4`/`+8` is the
count follows the AzerothCore writer's order (itemId, count, displayId), the only two that one cannot tell
apart from the reads. A missing loot object: error `0x8C` and a release, `+0x18E0` unchanged. Then
`LootFrame_Open` (`0x005896B0`) copies the rows into the window; when every item is in the item cache it
fires `LOOT_OPENED` or, with auto-loot (`+0x18E8`), takes everything (`0x00588F90`). A moving player closes
the window at once.

Slot types (0x00589140): 0 free for all, 1 must be rolled for (error `0x1BB`), 2 the master looter gives it
(opens the candidate list), 3 locked (error `0x252`), 4 ours (the owner).

**Taking things.** `LootSlot` (`0x00589140`): the money row sends `CMSG_LOOT_MONEY`, sets the money to −1 and
closes an emptied window (`LootFrame_HasLootLeft 0x00588EB0`); an item sends `CMSG_AUTOSTORE_LOOT_ITEM` with
its table slot, after a bind-on-pickup confirmation for quality > 1 bind-on-pickup items. The row goes only
when `SMSG_LOOT_REMOVED` arrives. `SMSG_LOOT_CLEAR_MONEY` is the server's side of the money row.

**Closing.** `LootFrame_Close` (`0x00523640`) sends `CMSG_LOOT_RELEASE` for the window's guid and empties the
window; `+0x18E0` stays until `SMSG_LOOT_RELEASE_RESPONSE` with a non-zero byte for that guid.

## Group loot

The client's `LootRoll.cpp` (openwow: `client::LootRolls`, `Session` in `loot.cpp`, the Lua in `ui/loot_api.cpp`).

**Pending rolls.** `SMSG_LOOT_START_ROLL` (`0x006FB2C0`) for another map is skipped. Otherwise a 0x58-byte
`PendingLootRoll` goes at the end of the list (`0x00ADA7B8`) at once: id `+8` from a counter (`0x00CA0690`, from 0,
never reset; the Lua `rollID`), guid `+0x10`, slot `+0x18`, item `+0x1C`, random property `+0x20`, suffix `+0x24`,
count `+0x28`, expiry `+0x2C` (now + countdown), answered `+0x30`, roller/winner `+0x38`, number `+0x40`, queued
`+0x41`, done `+0x42`, countdown `+0x44`, vote mask `+0x48` (bit `1 << type` may be sent), type `+0x4C`, auto-pass
`+0x50`, reasons `+0x52..+0x54`. Once the item cache has the item (callback `0x006FB1F0`; an unknown item deletes the
record) the reasons are set (`0x006FA7A0`) and `START_LOOT_ROLL(id, countdown)` fires while fewer than **four** windows
are shown (`0x00CA0694`), else the record is queued. `0x006FB180` shows queued records in list order whenever a window
frees.

**Answering.** `RollOnLoot(id, type)` / `ConfirmLootRoll(id, type)` (`0x006FBC70`): nothing for a done record. Not
confirmed, a type other than pass, with the item cached: disenchant of an item above uncommon asks
`CONFIRM_DISENCHANT_ROLL(id, 3)`; any other type of a bind-on-pickup item asks `CONFIRM_LOOT_ROLL(id, type)`. Then,
only if the vote mask has the type's bit: `CMSG_LOOT_ROLL`, `CANCEL_LOOT_ROLL(id)`, one window fewer (even for a
queued record), done, and the queued ones are shown.

**Results.** `SMSG_LOOT_ROLL` (`0x006FAE40`) only prints: a temporary record waits for the item and the roller's name,
then `0x006FA840` writes a `CHAT_MSG_LOOT` line, unless `showLootSpam` (`0x00BD0950`) is 0 and it is not our own
automatic pass. The text: a number below 0 is a choice (type 2 `LOOT_ROLL_GREED`, 3 `LOOT_ROLL_DISENCHANT`, else
`LOOT_ROLL_PASSED`, or `LOOT_ROLL_PASSED_AUTO(_FEMALE)` by the name's sex); 0 or more with type 0 `LOOT_ROLL_NEED`
(the need choice), else `LOOT_ROLL_ROLLED_NEED/GREED/DE` ("Need Roll - %d for %s by %s"); ours use the `_SELF`
texts, except the rolled ones. AzerothCore's choices are number 128 (-128) with types 0, 2, 3, and need as 0/0
(`Group::CountRollVote`). `SMSG_LOOT_ROLL_WON` (`0x006FBB10`) and `SMSG_LOOT_ALL_PASSED` (`0x006FB600`) find the
record by guid and slot (`0x006FB100`; else a done stand-in), wait for the item (and the winner's name), print
`LOOT_ROLL_(YOU_)WON` (with `showLootSpam` 0: `_NO_SPAM_NEED/GREED/DE` by type 1/2/3, nothing else) or
`LOOT_ROLL_ALL_PASSED`, then a record not done gets `CANCEL_LOOT_ROLL` and frees its window, and the record goes. At
once, both also set the loot table row's slot type to 0 when the guid is the loot we have open (`0x006DC770`).

**Worlds.** A new world (`World_LoadPending` -> `0x006FAFD0`, openwow: `SMSG_NEW_WORLD`) passes on every roll not done
(`CMSG_LOOT_ROLL` 0), cancels those not queued, and frees all; leaving the world (`0x006FAFB0`) frees them silently.

**The master looter.** `SMSG_LOOT_MASTER_LIST` (`0x006FA690`) empties the 40-guid table (`0x00CA0550`) and, outside a
raid, writes the n-th guid at entry n (unchecked: openwow drops past 40); in a raid each goes to the first free entry
of the member's subgroup × 5 (not done: no raid roster yet). `GetMasterLootCandidate(i)` gives the name from the name
cache, nil until it arrives, then `UPDATE_MASTER_LOOT_LIST` (`0x00588150`). `GiveMasterLoot(slot, i)` sends
`CMSG_LOOT_MASTER_GIVE` for a window row (the money row skipped) whose loot table slot type is 2.

**Looters.** `SMSG_LOOT_LIST` (`0x0071CA50`) for a unit we know keeps the master looter at unit `+0xC40` and the looter
at `+0xC48` (`0x0071BC00`; zeroed by the `CGUnit_C` constructor `0x0073F660`). The unit tooltip (`0x00621070`) shows
them on a dead unit as "MASTER_LOOTER: name" and "LOOTER: name".

**Events** (table `0x00C24EB0`): `0x1B8` OPEN_MASTER_LOOT_LIST, `0x1B9` UPDATE_MASTER_LOOT_LIST, `0x1BA`
START_LOOT_ROLL, `0x1BB` CANCEL_LOOT_ROLL, `0x1BC` CONFIRM_LOOT_ROLL, `0x1BD` CONFIRM_DISENCHANT_ROLL.

**Not done.** The need reason's ItemLimitCategory half (`0x00754DD0`); the raid filing of the master list;
SetLootMethod/SetLootThreshold and the group itself (SMSG_GROUP_LIST); the tooltip's rebuild when a looter's name
arrives. GetLootRollItemInfo's name carries the random property's suffix like the link (T-0503).

## Verified

`owbot --user owtest --pass owtest --enter Owlooter --loot 8 --seconds 120 -q` (a GM account; server with
`tools/server.sh testing on`), 2026-11-03: it killed a Young Wolf with `.damage 100000`, teleported onto it
with `.go xyz`, sent `CMSG_LOOT`, got a window with three items (slot type 4), took them, and item 1367
appeared in backpack slot 2 (`PLAYER_FIELD_PACK_SLOT_1` + 4); the stream was `SMSG_LOOT_RESPONSE`,
`SMSG_LOOT_REMOVED`, `SMSG_ITEM_PUSH_RESULT`, `SMSG_LOOT_RELEASE_RESPONSE`. `.die` does not work for this:
AzerothCore's `Unit::Kill` credits no player damage, so the corpse has no loot.

Group loot (T-0338), 2026-11-17: two openwow clients driven by test scripts through InviteUnit, AcceptGroup and
RollOnLoot (docs/TESTING.md "Group loot"): both got START_LOOT_ROLL 0 for Malachite (vote mask need/greed), A needed,
B passed, and both printed the client's lines for the two choices, "Need Roll - 19 for [Malachite] by Owdk" and the
win ("You won" / "Owdk won"). An earlier run with headless clients saw the same packets for item 1210.
