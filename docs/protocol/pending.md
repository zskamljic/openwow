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

## Query responses (T-0189)

**`0x058` SMSG_ITEM_QUERY_SINGLE_RESPONSE**: done in T-0189, see docs/protocol/items.md.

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

**Done in T-0191, see docs/protocol/quests.md** (`0x183` SMSG_QUESTGIVER_STATUS and `0x418`
SMSG_QUESTGIVER_STATUS_MULTIPLE, handlers `0x006D7F10` -> `0x006D11C0` / `0x006D1230`). The quest dialogs
(`0x185` gossip list, `0x188` details, `0x18B` request items, `0x18D` offer reward, `0x18F` invalid,
`0x191` complete, `0x192` failed) are the same dispatcher and still open.

## Seen, not laid out yet

Login bookkeeping the prototype does not need, or packets whose layout depends on more RE: SMSG_TALENTS_INFO
(`0x006CD770`), SMSG_ALL_ACHIEVEMENT_DATA / SMSG_CRITERIA_UPDATE, the LFG updates (`0x0055BDC0`),
SMSG_CALENDAR_SEND_NUM_PENDING, SMSG_CONTACT_LIST, SMSG_EQUIPMENT_SET_LIST, SMSG_ACCOUNT_DATA_TIMES /
SMSG_UPDATE_ACCOUNT_DATA(_COMPLETE), SMSG_RAID_INSTANCE_INFO, SMSG_UPDATE_INSTANCE_OWNERSHIP, SMSG_GMTICKET_GETTICKET,
MSG_QUERY_NEXT_MAIL_TIME, SMSG_LEARNED_DANCE_MOVES, SMSG_SEND_UNLEARN_SPELLS, SMSG_REALM_SPLIT, SMSG_CLIENTCACHE_VERSION,
SMSG_ADDON_INFO, SMSG_SPELLLOGEXECUTE (per-effect payloads, `0x006D3220`), SMSG_LOOT_LIST (`0x0071CA50`, guid then
`0x0071BC00`), SMSG_WARDEN_DATA (T-0023). SMSG_STANDSTATE_UPDATE (0x29D) is deliberately ignored: the field update
carries the same state (docs/re/stand-state.md).
