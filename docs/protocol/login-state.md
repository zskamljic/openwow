# Login-time player state

The server sends this state as the character enters the world. Layouts below are from the build 12340 packet handlers; where available they are cross-checked against `captures/2026-10-10-123511.owpk` (the cinematic is in `captures/2026-10-10-095620.owpk`). `Session` keeps the values for later app/UI consumers. There is no login-state UI yet.

| Opcode | Handler | Payload |
|---|---|---|
| `0x127` `SMSG_SET_PROFICIENCY` | `0x006CDEB0` | u8 item class (2 weapon, 4 armour), u32 subclass bit mask |
| `0x122` `SMSG_INITIALIZE_FACTIONS` | `0x005D2E30` | u32 count (128), then count × (u8 flags, i32 standing); array index is `Faction.dbc` `reputationListID`. A smaller count overwrites only the first records |
| `0x124` `SMSG_SET_FACTION_STANDING` | `0x005D20A0` | f32 refer-a-friend bonus, u8 show the "increased" message, u32 count, count × (u32 reputation index, i32 standing) |
| `0x313` `SMSG_SET_FACTION_ATWAR` | `0x005D0850` | u32 reputation index, u8 flags (bit `0x2` at war) |
| `0x2A5` `SMSG_SET_FORCED_REACTIONS` | `0x005D15D0` | u32 count, then count × (u32 `Faction.dbc` id, u32 reaction level); replaces the table |
| `0x155` `SMSG_BINDPOINTUPDATE` | `0x006E2E90` case `0x155` → `0x006CEEC0` | f32 x/y/z, u32 map, u32 area |
| `0x0FD` `SMSG_TUTORIAL_FLAGS` | `0x00530920` | 32 bytes (eight little-endian u32 masks); the client takes any size as its bit array |
| `0x33D` `SMSG_MOTD` | `0x00551660` | u32 line count, then that many NUL-terminated lines, each read into a 100-byte buffer |
| `0x3C9` `SMSG_FEATURE_SYSTEM_STATUS` | `0x006E2E90` case `0x3C9` | u8 complaint-system state, u8 voice-chat state |
| `0x0FA` `SMSG_TRIGGER_CINEMATIC` | `0x006E2E90` case `0x0FA` | u32 `CinematicSequences.dbc` id |

`Session::proficiencies()` maps item class to subclass mask. `factionStandings()` is the fixed 128-entry table; flags and signed standing are kept for each reputation-list index. `forcedReactions()` retains the server's current list. `bindPoint()` is the hearthstone destination, `tutorialFlags()` contains 256 bits, `motd()` keeps the current lines, and `featureSystemStatus()` keeps the two feature states. MOTD lines are also queued as `ChatType::System` lines for the interim HUD. `takeCinematic()` returns and clears the last requested cinematic id, allowing the app to play it when that feature is available.

All eight layouts have parser tests. The packet tests use captured payload bytes as well as `core::ByteWriter` cases; Session handlers are exercised through `tests/session_fixture.hpp`. Where the client is lenient, the parsers are too (T-0185 review, from the handlers above):

- `SMSG_INITIALIZE_FACTIONS` with fewer than 128 records overwrites only those, and `Session` keeps the rest. The client does not bound the count and writes past its table above 128; we refuse that packet.
- `SMSG_TUTORIAL_FLAGS` of any size is taken: we keep the first 32 bytes and a shorter packet's missing bits are 0.
- `SMSG_MOTD`: the line reader (`0x0047B480`) fills at most 100 bytes. A line of 100 characters or more has no room for its terminator, so the reader moves past the end of the packet, and that line and all later ones read as empty. The packet is still taken. The same happens when the count is larger than the packet. We keep the lines before that point and drop the empty ones.

Forced-reaction and MOTD counts are bounded by the remaining payload before allocation.

### Faction standings after login (T-0457)

The client's record per reputation index (16 bytes at `0x00C22B70`): the `Faction.dbc` id, the flags (`0x1`
visible, `0x2` at war, `0x4` hidden, ...), the base reputation and the standing. `0x005D2BC0` fills the id and the
base from `Faction.dbc` when the factions arrive and when the game UI enters the world (it needs our player): rows
from the last to the first, each of the four (race mask, class mask) pairs matching when one mask is set and each
set mask has our race's/class's bit, the matching pair's `ReputationBase` taken (later ones overwrite; openwow:
`app::reputationBase`, checked on Faction.dbc against a separate decode). The rank (`0x005D0600`) is base + standing:
42000 exalted (7), 21000 revered, 9000 honored, 3000 friendly, 0 neutral (3), -3000 unfriendly, -6000 hostile,
below hated (0); an index without a row is neutral.

`SMSG_SET_FACTION_STANDING` per entry: the rank before, the new standing, the rank after; a faction neither visible
nor hidden becomes visible; a rank below unfriendly sets at war, a rank that rose clears it. When an entry's at-war
bit or rank changed, our player's reaction changes once after the entries (`0x0071F8F0`, which asks the quest givers
again: docs/protocol/quests.md "Who asks"). `SMSG_SET_FACTION_ATWAR` sets or clears the bit from the packet's `0x2`
and always changes our reaction. Both index the table without a bound: an index of 128 or more is refused (an
entry of the standing packet, the whole at-war packet). The standing packet's count is not bounded either; a read
past the end keeps the last entry's values, which changes nothing, so we keep the whole entries. T-0466: the
standing handler records the delta/rank message flags, quest-log rebuild, rank-up visual flag and newly set
tutorial bit; `Session::takeFactionStandingNotices()` passes them to `ui::factionStandingLines` and `GameUi`,
which also fires `UPDATE_FACTION`. `ui::ReputationState` builds the visible list from Faction.dbc, with
collapse/expand, watched and at-war state. `Factions::reactionFromPlayer` and `reactionToPlayer` apply forced
reactions, at war and reputation ranks; the template test remains the fallback.

T-0498 decompile of `0x005D20A0`: the delta line (`FUN_0050B8C0`) and rank line (`FUN_0050BA10`) are added per
entry, then `QuestLog_Rebuild(0)`, the rank effect and `Tutorial_Trigger(0xf)`; `FrameScript_SignalEvent(0x16A, 0)`
is the handler's **last** call. `UPDATE_FACTION` therefore follows the standing chat lines in the same frame;
`HudWorld::syncReputation()` now runs once at the start of `GameUi::fireWorldEvents` and the flag is read after
the chat pump (`app::orderFactionEvents`).
