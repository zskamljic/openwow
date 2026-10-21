# Server packets we receive but do not handle yet

T-0183 (2026-10-21) counted the server packets in `captures/*.owpk` (37 captures, 30 274 server packets, most of
them recorded from the original client through the hook) and compared them with `Session::handlers()`: 85 opcodes
arrive and are dropped. This page has the layouts of the ones worth having, **read from the client's own handler**
(the address in each heading; `docs/protocol/opcodes.md` lists them all) with the field names from AzerothCore's
writer. Widths and order come from the binary; where the two disagree the binary wins.

Conventions: `u8/u32/u64/f32` little-endian, `pguid` a packed guid (`net::readPackedGuid`), `guid` a full u64,
`cstring` zero-terminated. "Loop n" means the block repeats n times.

When a task implements a section, move it into the area's own page (combat.md, movement.md, ...) and delete it
here.

## World state, weather and time (T-0184)

| Opcode | Handler | Layout |
|---|---|---|
| `0x2C2` SMSG_INIT_WORLD_STATES | `0x00526530` case 0x2C2 | u32 map, u32 zone, u32 area, u16 count, loop count: (u32 stateId, u32 value) |
| `0x2C3` SMSG_UPDATE_WORLD_STATE | `0x00526530` case 0x2C3 | u32 stateId, u32 value |
| `0x4F7` SMSG_WORLD_STATE_UI_TIMER_UPDATE | `0x00526530` case 0x4F7 -> `0x0050F420` | u32 server time (unix seconds); the read is in the callee, AzerothCore sends `uint32(GameTime)`. The client asks with CMSG_WORLD_STATE_UI_TIMER_UPDATE (no payload) |
| `0x2F4` SMSG_WEATHER | `0x00526530` case 0x2F4 | u32 weatherState, f32 intensity, u8 abrupt (the client logs "Weather changed to %d, intensity %f") |
| `0x042` SMSG_LOGIN_SETTIMESPEED | `0x007E28E0` | u32 packed game time (the bit-packed date AzerothCore's `secsToTimeBitFields` makes), f32 speed (minutes per second: 0.01666667), u32 holiday offset; the handler logs "Malformed message" when the size is off |
| `0x1CF` SMSG_QUERY_TIME_RESPONSE | `0x005E08A0` | u32 server time (unix seconds), u32 seconds until the daily quest reset |
| `0x1CD` SMSG_PLAYED_TIME | `0x00401390` | u32 total played (s), u32 played this level (s), u8 show in chat |
| `0x33B` SMSG_INSTANCE_DIFFICULTY | `0x00526530` case 0x33B | u32 difficulty, u32 dynamic (stored to 0x00BD1980 / 0x00BD0894) |
| `0x329` MSG_SET_DUNGEON_DIFFICULTY | `0x00526530` case 0x329 | u32 difficulty, u32 unknown (1), u32 in a group |
| `0x47C` SMSG_SET_PHASE_SHIFT | `0x00526530` case 0x47C | u32 phase mask |
| `0x278` SMSG_PLAY_OBJECT_SOUND | `0x00526530` case 0x278 | u32 SoundEntries id, guid source |

## Login-time player state (T-0185)

| Opcode | Handler | Layout |
|---|---|---|
| `0x127` SMSG_SET_PROFICIENCY | `0x006CDEB0` | u8 item class (2 weapon, 4 armour), u32 subclass mask |
| `0x122` SMSG_INITIALIZE_FACTIONS | `0x005D2E30` | u32 count (128), loop count: (u8 flags, u32 standing) - index = Faction.dbc reputationListID |
| `0x2A5` SMSG_SET_FORCED_REACTIONS | `0x005D15D0` | u32 count, loop count: (u32 faction, u32 reaction) into the table at 0x00C23494; ow::app::Factions has a forced-reaction hook (CGUnit_C_ReactionByTemplate's 0x005D06A0) |
| `0x155` SMSG_BINDPOINTUPDATE | `0x006E2E90` case 0x155 -> `0x006CEEC0` | f32 x, f32 y, f32 z, u32 map, u32 area (the hearthstone) |
| `0x0FD` SMSG_TUTORIAL_FLAGS | `0x00530920` | 32 bytes (8 x u32 bit masks), read in one piece (GetDataInSitu 0x20) |
| `0x33D` SMSG_MOTD | `0x00551660` | u32 line count, loop count: cstring (the client copies at most 100 bytes of each) |
| `0x3C9` SMSG_FEATURE_SYSTEM_STATUS | `0x006E2E90` case 0x3C9 | u8 complaint system, u8 voice chat (stored to 0x00BCEFFC / 0x00BCF004) |
| `0x0FA` SMSG_TRIGGER_CINEMATIC | `0x006E2E90` case 0xFA | u32 CinematicSequences id (played at once, or kept in 0x00C9EAAC until the world is up) |

## Power, experience and the small logs (T-0186)

| Opcode | Handler | Layout |
|---|---|---|
| `0x480` SMSG_POWER_UPDATE | `0x007236C0` | pguid unit, u8 power type, u32 value (between update blocks: mana/rage/energy ticks) |
| `0x1D0` SMSG_LOG_XPGAIN | `0x0050C720` | guid victim (0 for quest/explore XP), u32 total xp, u8 type (0 kill, 1 non-kill); **only for type 0**: u32 base xp, f32 group bonus rate; then u8 recruit-a-friend bonus |
| `0x1F8` SMSG_EXPLORATION_EXPERIENCE | `0x006E2E90` case 0x1F8 | u32 AreaTable id, u32 xp (message 0x14D "Discovered %s", plus 0x14E with the xp when > 0) |
| `0x1FC` SMSG_ENVIRONMENTAL_DAMAGE_LOG | `0x00756800` case 0x1FC | guid victim, u8 type (0 exhausted/fatigue, 1 drowning, 2 fall, 3 lava, 4 slime, 5 fire), u32 damage, u32 absorbed, u32 resisted |
| `0x151` SMSG_SPELLENERGIZELOG | `0x006D3EF0` -> `0x006D3DF0` | pguid target, pguid caster, u32 spell, u32 power type, u32 amount |
| `0x166` SMSG_ITEM_PUSH_RESULT | `0x006E2E90` case 0x166 | guid player, u32 received (0 looted, 1 from an NPC), u32 created, u32 show in chat, u8 bag, u32 slot, u32 item entry, u32 suffix factor, u32 random property, u32 count, u32 count in inventory |
| `0x1D7` SMSG_ENCHANTMENTLOG | `0x00751050` | pguid target, pguid caster, u32 item entry, u32 enchant spell |

## Threat, AI reactions and emotes (T-0187)

| Opcode | Handler | Layout |
|---|---|---|
| `0x483` SMSG_THREAT_UPDATE | `0x00741C90` -> `0x007417A0` | pguid unit, u32 count, loop count: (pguid victim, u32 threat) |
| `0x482` SMSG_HIGHEST_THREAT_UPDATE | `0x00741C90` -> `0x007417A0` | pguid unit, **pguid new highest**, u32 count, loop count: (pguid victim, u32 threat) |
| `0x485` SMSG_THREAT_CLEAR | `0x00734B00` | pguid unit |
| `0x484` SMSG_THREAT_REMOVE | `0x00737B20` | pguid unit, pguid victim |
| `0x13C` SMSG_AI_REACTION | `0x00716B10` | guid unit, u32 reaction (2 = hostile: the creature noticed us, the client plays its aggro sound) |
| `0x103` SMSG_EMOTE | `0x006CFE70` | u32 Emotes.dbc id, guid unit (the unit plays the emote's animation once, or holds a state emote) |

## Query responses (T-0188, T-0189)

The client sends the query (CMSG_*_QUERY with the entry and, for gameobjects/creatures, the guid) and keeps the
answers in its WDB caches. All four are read by the same cache reader (`0x0067BEE0`/`0x0067CBD0`): **u32 entry
first; the high bit set (`entry | 0x80000000`) means "no such entry" and nothing follows.** Then the record:

**`0x05F` SMSG_GAMEOBJECT_QUERY_RESPONSE** - record `GameObjectStats::Read` @ `0x0098D750`:
u32 type, u32 displayId, 4 x cstring name, cstring icon, cstring cast bar caption, cstring unused,
24 x u32 data (meaning by type), f32 size, 6 x u32 quest items.

**`0x058` SMSG_ITEM_QUERY_SINGLE_RESPONSE** - record `ItemStats::Read` @ `0x0098D910`:
u32 class, u32 subclass, i32 sound override subclass, 4 x cstring name, u32 displayId, u32 quality, u32 flags,
u32 flags2, u32 buy price, u32 sell price, u32 inventory type, u32 allowable class, u32 allowable race, u32 item
level, u32 required level, u32 required skill, u32 required skill rank, u32 required spell, u32 required honor rank,
u32 required city rank, u32 required reputation faction, u32 required reputation rank, i32 max count, i32 stackable,
u32 container slots, u32 stats count, loop stats count (at most 10; the client sets the rest to -1): (u32 stat type,
i32 value), u32 scaling stat distribution, u32 scaling stat value, loop 2: (f32 damage min, f32 damage max, u32
damage school), 7 x u32 (armor, holy/fire/nature/frost/shadow/arcane resistance), u32 delay (ms), u32 ammo type, f32
ranged range modifier, loop 5: (u32 spell, u32 trigger, i32 charges, i32 cooldown, u32 category, i32 category
cooldown), u32 bonding, cstring description, u32 page text, u32 language, u32 page material, u32 start quest, u32
lock, u32 material, u32 sheath, u32 random property, u32 random suffix, u32 block, u32 item set, u32 max durability,
u32 area, u32 map, u32 bag family, u32 totem category, loop 3: (u32 socket colour, u32 socket content), u32 socket
bonus, u32 gem properties, u32 required disenchant skill, f32 armor damage modifier, u32 duration, u32 item limit
category, u32 holiday. (AzerothCore sends no BuyCount, and the client reads none.)

**`0x055` SMSG_GUILD_QUERY_RESPONSE** - `0x006359E0` -> `0x0075B3E0`: u32 guild id, cstring name (<= 0x60), 10 x
cstring rank name (<= 0x40 each), u32 emblem style, u32 emblem colour, u32 border style, u32 border colour, u32
background colour, u32 rank count.

**`0x053` SMSG_PET_NAME_QUERY_RESPONSE** - `0x006352C0`: u32 pet number, cstring name (<= 0x50), u32 name timestamp,
u8 declined; **if declined**: 5 x cstring declined names (<= 0x60 each).

## Movement state from the server (T-0190)

**Our own mover**: `0x00732450` NetClient_HandleForcedMove -> `0x007307A0` Unit_HandleForcedMove, the path
SMSG_FORCE_MOVE_ROOT already takes (Session::onForcedRoot): pguid, u32 movement counter, and an ack the client
sends back with its MovementInfo. Captured from the original (`owtool pkt dump captures/*.owpk`): SMSG_MOVE_SET_CAN_FLY
is answered with CMSG_MOVE_SET_CAN_FLY_ACK.

| Opcode | Ack (AzerothCore's handler; confirm in a capture) |
|---|---|
| `0x343` SMSG_MOVE_SET_CAN_FLY / `0x344` SMSG_MOVE_UNSET_CAN_FLY | `0x345` CMSG_MOVE_SET_CAN_FLY_ACK (both) |
| `0x0DE` SMSG_MOVE_WATER_WALK / `0x0DF` SMSG_MOVE_LAND_WALK | `0x2D0` CMSG_MOVE_WATER_WALK_ACK (both) |
| `0x0F4` SMSG_MOVE_SET_HOVER / `0x0F5` SMSG_MOVE_UNSET_HOVER | `0x0F6` CMSG_MOVE_HOVER_ACK (both) |

**Everyone else** (`0x00741C30` -> `0x00740BA0`): SMSG_SPLINE_MOVE_ROOT/UNROOT (0x31A/0x304), _SET/UNSET_HOVER,
_WATER_WALK/_LAND_WALK, _START/STOP_SWIM (0x30B/0x30C), _SET_RUN_MODE/_SET_WALK_MODE, _GRAVITY_ENABLE/DISABLE
(0x4D4/0x4D3), ... carry **only the pguid**: the client sets or clears the matching MovementInfo flag on that unit.
`0x3AC` SMSG_DISMOUNT (`0x00741A40`): pguid.

## Quest givers (T-0191)

| Opcode | Handler | Layout |
|---|---|---|
| `0x183` SMSG_QUESTGIVER_STATUS | `0x006D7F10` -> `0x006D11C0` | guid npc, u8 status (the "!"/"?" over its head; AzerothCore's QuestGiverStatus: 0 none ... 8 available, 10 reward) |
| `0x418` SMSG_QUESTGIVER_STATUS_MULTIPLE | `0x006D7F10` -> `0x006D1230` | u32 count, loop count: (guid npc, u8 status) |

The original asks with CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY (no payload) after entering the world (seen in the
captures); AzerothCore then answers for every quest giver in range.

## Death extras (T-0192)

| Opcode | Handler | Layout |
|---|---|---|
| `0x378` SMSG_DEATH_RELEASE_LOC | `0x006E2E90` case 0x378 | u32 map, f32 x, f32 y, f32 z (the graveyard the ghost goes to; the client stores -1 when not on a map) |
| `0x269` SMSG_CORPSE_RECLAIM_DELAY | `0x00526530` case 0x269 | u32 delay (ms) before the corpse can be reclaimed |
| `0x216` MSG_CORPSE_QUERY | `0x00526530` case 0x216 | u8 found; **if found**: u32 map, f32 x, f32 y, f32 z, u32 corpse map, u32 unused. Also sent by the client (no payload) to ask where the corpse is |
| `0x494` SMSG_PRE_RESURRECT | `0x00716D80` | pguid player (about to be resurrected: the client hides the ghost) |

## Seen, not laid out yet

Login bookkeeping the prototype does not need, or packets whose layout depends on more RE: SMSG_TALENTS_INFO
(`0x006CD770`), SMSG_ALL_ACHIEVEMENT_DATA / SMSG_CRITERIA_UPDATE, the LFG updates (`0x0055BDC0`),
SMSG_CALENDAR_SEND_NUM_PENDING, SMSG_CONTACT_LIST, SMSG_EQUIPMENT_SET_LIST, SMSG_ACCOUNT_DATA_TIMES /
SMSG_UPDATE_ACCOUNT_DATA(_COMPLETE), SMSG_RAID_INSTANCE_INFO, SMSG_UPDATE_INSTANCE_OWNERSHIP, SMSG_GMTICKET_GETTICKET,
MSG_QUERY_NEXT_MAIL_TIME, SMSG_LEARNED_DANCE_MOVES, SMSG_SEND_UNLEARN_SPELLS, SMSG_REALM_SPLIT, SMSG_CLIENTCACHE_VERSION,
SMSG_ADDON_INFO, SMSG_SPELLLOGEXECUTE (per-effect payloads, `0x006D3220`), SMSG_LOOT_LIST (`0x0071CA50`, guid then
`0x0071BC00`), SMSG_WARDEN_DATA (T-0023). SMSG_STANDSTATE_UPDATE (0x29D) is deliberately ignored: the field update
carries the same state (docs/re/stand-state.md).
