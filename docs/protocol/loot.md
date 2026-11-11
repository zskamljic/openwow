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

**Group loot.** The roll packets are parsed and logged; the roll window (a `PendingLootRoll` per item,
`LootRoll.cpp`) is not built yet (T-0338). `SMSG_LOOT_LIST` (`0x3F9`, `0x0071CA50`) arrives with every kill on
AzerothCore and is still in `pending.md`.

## Verified

`owbot --user owtest --pass owtest --enter Owlooter --loot 8 --seconds 120 -q` (a GM account; server with
`tools/server.sh testing on`), 2026-11-03: it killed a Young Wolf with `.damage 100000`, teleported onto it
with `.go xyz`, sent `CMSG_LOOT`, got a window with three items (slot type 4), took them, and item 1367
appeared in backpack slot 2 (`PLAYER_FIELD_PACK_SLOT_1` + 4); the stream was `SMSG_LOOT_RESPONSE`,
`SMSG_LOOT_REMOVED`, `SMSG_ITEM_PUSH_RESULT`, `SMSG_LOOT_RELEASE_RESPONSE`. `.die` does not work for this:
AzerothCore's `Unit::Kill` credits no player damage, so the corpse has no loot.
