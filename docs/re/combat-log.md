# The combat log (`COMBAT_LOG_EVENT`)

How the 3.3.5a client (build 12340) stores a combat-log entry, what it pushes to Lua, and how FrameXML walks
the history. T-0363. Everything below is from the original binary (`tools/ghidra.sh q`) plus the cached FrameXML
in `.re-cache/framexml`; where the two disagree, the binary is the authority.

Our code: `ow::ui::CombatLog` (`src/ui/src/combat_log.cpp`), the Lua functions in `src/ui/src/game_api.cpp`,
the packet-to-entry builder `ow::app::enchantmentLogEntry` (`src/app/combat_log.cpp`), and the queue in
`client::Session::takeEnchantmentLogs()`.

## The entry

`FUN_00750400(type, 0)` allocates an entry and fills the common fields:

| offset | field |
|---|---|
| `+8` | `DAT_00cd76ac - retentionParam` (the client clock, converted to the log's age) |
| `+0xC` | event type (an index into the name table below) |
| `+0x18` / `+0x20` / `+0x24` | source GUID (low/high), name, object flags |
| `+0x30` / `+0x38` / `+0x40` | destination GUID, name, object flags |
| `+0x44` | spell id (when the event has one) |
| `+0x50` | zone id |
| `+0x54` | payload-present flag bits: `0x200` item, `0x400` buff/debuff, `0x1000` enchant, … |
| `+0x58` / `+0x5C` | item id / item name (flag `0x200`) |
| `+0x60` | enchant name (flag `0x1000`) |

`FUN_0074FF20` inserts the entry (`FUN_0086e200`), resolves the names once (`FUN_0074D210`), and calls
`FUN_0074F910` to fire the events. The client keeps a linked list; the global `DAT_00adb97c` is its head and
`DAT_00ca1394` its sentinel. `CombatLogGetNumEntries` (`0x0074FA70`) counts only entries that pass a filter.

The 50 event names live at `0x00ADB758` (through `0x00ADB81C`). The two enchantment types are
`0x1F` = `ENCHANT_APPLIED` and `0x20` = `ENCHANT_REMOVED`.

## `SMSG_ENCHANTMENTLOG`

`NetClient_HandleEnchantmentLog` (`0x00751050`) reads packed target GUID, packed caster GUID, u32 item entry
and u32 enchant spell. It drops the packet unless the spell has a `SpellItemEnchantment.dbc` row in
`0x00AD48C0..0x00AD48BC` (pointer table `0x00AD48D0 + (spell - base) * 4`) and the row's byte `+0x40` does not
have bit 2. The type is `ENCHANT_REMOVED` when both halves of the caster GUID are zero, otherwise
`ENCHANT_APPLIED`. Then it sets flag `0x1000` and the name from row `+0x38` (DBC column 14, byte offset 56),
calls `FUN_00750210(itemEntry)` for flag `0x200`, and posts the entry. It never makes a chat line. We queue the
parsed packet in `Session`; `ow::app::acceptsEnchantmentLog` drops it unless the same DBC row exists and its
byte `+0x40` has bit 2 clear, as the gate above does.

## Lua payload

`FUN_0074E290` pushes the base eight arguments and then the ones named by the flag bits at `+0x54`, in flag
order. `0x0074D0D0` formats GUIDs as `0x` and 16 upper-case hex digits (a digit over 9 is digit + 0x37; the original
printed Owdk as `0x000000000000042E`, T-0522). The flags go out signed (`0x0084E2D0`): a missing source's
`COMBATLOG_OBJECT_NONE` reads `-2147483648`. The flag order puts the enchant name before the item id:

| # | argument | note |
|---|---|---|
| 1 | timestamp | Unix seconds: `(entry +8 - 0x00CA1388) * 0.001 + 0x00CA138C`, `time()` and the client clock kept at the combat log's start (`0x007538A0`); ours `GameWorld::combatLogTime` from the world UI's start |
| 2 | event name | `ENCHANT_APPLIED` or `ENCHANT_REMOVED` |
| 3, 4, 5 | source GUID, name, flags | entry `+0x18`, `+0x20` (with `+0x24` a realm: `"%s-%s"`), `+0x28`; name is nil when the client found none; an `ENCHANT_REMOVED` has none: `0x0000000000000000`, nil, `-2147483648` |
| 6, 7, 8 | destination GUID, name, flags | |
| 9 | enchant name | flag `0x1000`; `SpellItemEnchantment` column 14 |
| 10 | item id | flag `0x200` |
| 11 | item name | flag `0x200`; `UNKNOWNOBJECT` when unknown |

FrameXML agrees: `Blizzard_CombatLog_CombatLog_OnEvent(filterSettings, timestamp, event, sourceGUID, sourceName,
sourceFlags, destGUID, destName, destFlags, ...)` reads `spellName, itemId, itemName = ...` for the enchantment
events, and the refilter calls it as `CombatLog_OnEvent(settings, CombatLogGetCurrentEntry())`.

`FUN_0074F910` fires event id `0x236` (`COMBAT_LOG_EVENT`) only when an entry passes the filters, then id
`0x237` (`COMBAT_LOG_EVENT_UNFILTERED`) when a frame registered it, with the same argument list. Both are
ordinary `EventArg` payloads; a name the client could not resolve is nil, not an empty string.

## The cast entries (T-0523)

- **SPELL_CAST_START** (5): `Spell_C_HandleSpellStart` (0x00806700), when the packet's cast flags lack 0x1
  (pending), calls 0x00751920(caster, target, spell): the caster object must exist, the spell not hidden
  (0x0074D3F0) and its cast time (the caster's vtable +0x148, 0x0071AD20) above 0. Source the caster, no
  destination.
- **SPELL_CAST_SUCCESS** (6): `Spell_C_HandleSpellGo` (0x0080E1B0), when the flags lack 0x1 or an unidentified
  value has bit 0x80000000 (0x0080EC5F; not done), calls 0x007519E0(caster, cast+0x30, spell): as above, but only
  a cast time of 0, and not an OPEN_LOCK spell (effect 33, 0x0074D3D0). The destination is the packet's target
  unit.
- **SPELL_CAST_FAILED** (7): `Spell_C_CancelCast` (0x00808200) shows the refusal and calls 0x00751AD0 with the same
  text (an empty one takes 0x00513DF0's): only for Attributes & 0x180 clear and a named spell; the text goes to
  entry +0x58 with flag 0x2 (0x0074D1E0) and out as the last argument.
- Hidden spells (0x0074D3F0): Attributes & 0x180, no name, an effect of 36 (LEARN_SPELL), or AttributesEx4 & 0x1.
  The entry (0x00750400) leaves out the source for AttributesEx4 & 0x2000. Payload: spell id, name, school mask
  (Spell.dbc +0x88).
- The cast time (0x0071AD20): SpellCastTimes' base plus per-level, at least its minimum, times the unit's cast speed
  unless Attributes 0x30 or AttributesEx3 0x20000000; Attributes 0x2 makes it 0x7FFFFFFF.

Verified (Owcastbar, ours next to the original): Frost Nova `SPELL_CAST_SUCCESS` with no destination, Arcane
Intellect on ourselves with the destination flags 66833 (our target), Fireball without a target `SPELL_CAST_FAILED`
"No target"; Owdk's Minor Wizard Oil `SPELL_CAST_START` then the two enchant entries. Ours: `app::spellCastEntry`,
`HudWorld::takeCastLogEntries`, `SpellBar::castFailed`. The other spell entries (SPELL_DAMAGE, SPELL_AURA_*,
PARTY_KILL, UNIT_DIED, SWING_*, ...) are not built yet.

## Filters and object flags

`Script_CombatLogAddFilter` (`0x0074FF70`) takes an event list (nil = every event, `""` = none, `", "` is the
delimiter from `0x009EB7EC`, so a single name works), a source mask **or** GUID, a destination mask or GUID,
and optional zone id/name. An incomplete numeric mask raises
`CombatLogAddFilter(): incomplete filter for srcMask` (or `dstMask`). `FUN_0074F6C0` tests an entry against the
list; no filters means everything passes. `CombatLogResetFilter` (`0x0074FA60`) clears them, and
`CombatLogClearEntries` (`0x00751120`) empties the history.

`FUN_0074DCB0` writes the object flags, matching FrameXML's `Constants.lua`: affiliation `0x1/0x2/0x4/0x8`,
reaction `0x10/0x20/0x40`, control `0x100/0x200`, type `0x400/0x800/0x1000/0x2000/0x4000`, target `0x10000`,
focus `0x20000`, none `0x80000000`. `CombatLog_Object_IsA` (`0x0074D600`) tests the mask as the Lua API says.

## Cursor direction

`CombatLogSetCurrentEntry` (`0x0074FAE0`) and `CombatLogAdvanceEntry` (`0x0074FC20`) both return one Lua value:
`1` when an entry was selected, nil otherwise. Their index walks are not symmetric:

- index `0` starts at the **newest** entry (the decompiled zero/negative branch begins past the sentinel);
- a positive index counts from the **oldest** (`1` is the oldest);
- a negative index counts back from the newest (`-1` is the second newest);
- `AdvanceEntry(-1)` moves one entry **older**, `AdvanceEntry(1)` one entry **newer**. This is what
  `Blizzard_CombatLog_RefilterUpdate` expects: it calls `SetCurrentEntry(0)` and then `AdvanceEntry(-1)` to walk
  the history newest to oldest, and its own comment says negative means "newest to oldest".

Our store is therefore newest-first. The earlier assumption that index 0 was the oldest was wrong; the
decompiled list insertion and the FrameXML comment agree on the direction above.

## Scope and gaps

Implemented: the enchantment case end to end, the entry store/cursor/filters, the Lua entry and filter
functions, and both events. Other log packets still only fill their existing chat/hud purposes. The client's
retention-time functions (`0x0074D5B0`, `0x0074D9E0`) remain no-ops; FrameXML's 300-line limit is a display
limit, not a verified retention value. The source/destination flags are the documented subset (affiliation,
reaction by a known object, control/type by GUID high bits, target/focus); the client's full flag builder also
reads unit state we do not mirror yet. Filter masks are stored as numeric bitmasks; GUID strings of 16 hex
digits are accepted for the GUID form.
