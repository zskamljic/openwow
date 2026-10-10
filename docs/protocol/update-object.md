# SMSG_UPDATE_OBJECT (3.3.5a / 12340)

Implementation: `src/net/src/update_object.cpp` (parser) and `src/object/src/object_manager.cpp` (state).
Check a capture with `owtool pkt updates <file.owpk>`. Every update packet in the original client's capture and
in a 60 s owbot session parses with zero leftover bytes. References: AzerothCore `Object::BuildMovementUpdate`,
`Unit::BuildMovementPacket`, `MoveSpline PacketBuilder::WriteCreate` (read, not copied). Field layout: from
Wow.exe itself (docs/protocol/update-fields.md).

`SMSG_COMPRESSED_UPDATE_OBJECT` (0x1F6) = `u32 inflatedSize` + zlib stream of an `SMSG_UPDATE_OBJECT` (0x0A9) payload.

## Payload

`u32 blockCount`, then blocks. Each block starts with `u8 updateType`:

| Type | Name | Contents |
|---|---|---|
| 0 | VALUES | `packedGuid, values` |
| 1 | MOVEMENT | `packedGuid, movement` |
| 2 | CREATE_OBJECT | `packedGuid, u8 objectTypeId, movement, values` |
| 3 | CREATE_OBJECT2 | same as 2 (used for objects newly spawned/created, as opposed to coming into range) |
| 4 | OUT_OF_RANGE_OBJECTS | `u32 count, packedGuid[count]` |
| 5 | NEAR_OBJECTS | `u32 count, packedGuid[count]` |

Object type ids: 0 object, 1 item, 2 container, 3 unit, 4 player, 5 gameobject, 6 dynamicobject, 7 corpse.

**Packed GUID:** a `u8 mask`, then one byte for every set bit, from the low byte to the high byte.

**Values:** `u8 maskBlocks`, `u32 mask[maskBlocks]`, then one `u32` for every set mask bit, in increasing field index.
For GUID fields, the low word comes first.

## Movement block

`u16 updateFlags`, then:

| Flag | Value | Data |
|---|---|---|
| LIVING | `0x0020` | MovementInfo (below), 9 × `f32` speeds (walk, run, runBack, swim, swimBack, flight, flightBack, turn rate, pitch rate), and the spline (below) if `movementFlags & 0x08000000` |
| else POSITION | `0x0100` | `packedGuid transport, f32 x, y, z, f32 tx, ty, tz (transport offset or the position again), f32 o, f32 corpseO` |
| else STATIONARY_POSITION | `0x0040` | `f32 x, y, z, o` |
| UNKNOWN | `0x0008` | `u32` |
| LOWGUID | `0x0010` | `u32` |
| HAS_TARGET | `0x0004` | `packedGuid` |
| TRANSPORT | `0x0002` | `u32 pathProgress` |
| VEHICLE | `0x0080` | `u32 vehicleId, f32 facing` |
| ROTATION | `0x0200` | `u64 packed rotation` |

`SELF` (`0x0001`) marks the active player.

**MovementInfo:** `u32 flags, u16 flags2, u32 time, f32 x, y, z, o`;
if `flags & 0x200` (on transport): `packedGuid, f32 x, y, z, o, u32 time, u8 seat`, plus `u32 time2` if `flags2 & 0x400`;
if `flags & (0x200000 swimming | 0x2000000 flying)` or `flags2 & 0x20`: `f32 pitch`;
`u32 fallTime`; if `flags & 0x1000` (falling): `f32 zSpeed, sin, cos, xySpeed`;
if `flags & 0x4000000`: `f32 splineElevation`.

**Spline:** `u32 splineFlags`; then `f32 angle` if `0x20000`, else `u64 targetGuid` if `0x10000`, else
`f32 x, y, z` if `0x8000`; then `u32 timePassed, u32 duration, u32 id, f32 durationMod, f32 durationModNext,
f32 verticalAccel, u32 effectStartTime, u32 count, count × (f32 x, y, z), u8 mode, f32 x, y, z (final destination)`.

## Open questions

- Confirm the movement-block parsing order against the client's own reader (find `CGObject_C`/`ClntObjMgr`
  update handlers in Wow.exe and add them to the symbol DB).
- The meaning of the UNKNOWN (0x8) and LOWGUID (0x10) values AzerothCore sends (it uses guessed constants).
