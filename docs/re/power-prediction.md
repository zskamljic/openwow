# Predicted power: the client's local regeneration

How 3.3.5a (12340) moves the player's and the pet's power bar between the server's updates (T-0608, from the
user's "energy refills in blocks", T-0587). Static RE of the functions below; no live comparison yet.

## Where the value lives

`CGUnit_C+0xFB0` is the predicted health, `+0xFB4 + type * 4` the predicted power of each of the seven types
(int). Health is copied on every change (`0x0073F330`, docs/re/ui.md). `+0xFD0` is a uint accumulator of
thousandths of a power point; `+0xFD4` the client time (`0x00CD76AC`, ms) until which mana regeneration is
interrupted (the five-second rule).

- `0x0071C2E0` (thiscall, type): the value UnitPower reads. With the `predictedPower` CVar on
  (`*(0x00BD0A08) + 0x30`, default 1) it answers `+0xFB4[type]`; off, the field: `UNIT_FIELD_HEALTH` for -2, else
  `UNIT_FIELD_POWER1 + type`.
- `0x0071C320`: copies all seven `UNIT_FIELD_POWERn` into `+0xFB4..+0xFCC`. Called from `CGUnit_C_Ctor` and
  `0x007237F0` (the unit's create/reset).
- `CGUnit_C_SetPower` `0x00722C50` (type, value): clamps to the maximum (`UNIT_FIELD_MAXHEALTH` for -2, else
  `UNIT_FIELD_MAXPOWER1 + type`), and only if the value changes stores it, fires the unit event `type + 0x13`
  (`UNIT_MANA` .. `UNIT_RUNIC_POWER`, see the event ids in docs/re/ui.md) **only when the new value equals the
  maximum**, and refreshes the spell book's usability (`SpellBook_UpdatePower`) for the player or the pet. FrameXML
  polls UnitPower in the bars' OnUpdate while `predictedPower` is on, so the event is not what moves the bar.

## Field updates do not lower the prediction

The field mirrors call these on a change of the unit's fields (offsets are of the unit block):

- `0x007234D0`, `UNIT_FIELD_POWERn` (offset `0x4C + type * 4`): if `predictedPower` is on **and** the unit is the
  player or the pet, a field value **not above** the current prediction (`0x0071C2E0`) is ignored; otherwise the
  prediction becomes the field (`SetPower(type, field)`). Other units always take the field.
- `0x007235C0`, `UNIT_FIELD_MAXPOWERn` (offset `0x6C + type * 4`): `SetPower(type, UNIT_FIELD_POWERn)`.
- `0x00723620`, `UNIT_FIELD_BYTES_0` (power type, byte 3): `SetPower(newType, UNIT_FIELD_POWER1 + newType)`.
- `SMSG_POWER_UPDATE` (`0x007236C0`): `SetPower(type, value)` directly, whatever the prediction.
- `SMSG_SPELL_START` (`0x00806700`) and `SMSG_SPELL_GO` (`0x0080E1B0`) with cast flag `0x800` (power left): for
  the caster, unless its `UNIT_FIELD_FLAGS_2 & 0x100` (`UNIT_FLAG2_DISABLE_PRED_STATS`): the spell's
  `powerType` (Spell.dbc field 41, record `+0xA4`) -2 goes to the health setter `0x00716050`, 5 (runes) to
  `Runes_SetReadyMask` (player only), anything else `SetPower(powerType, powerLeft)`. In SPELL_GO, when the
  powerType is 0 (mana) the client then starts the five-second rule: `0x0071C390` sets `+0xFD4 = now + 5000`
  (this also runs with `DISABLE_PRED_STATS` set). SPELL_GO's block runs only when `0x007FD830` answers true (not
  decoded; its input is the cast's `+0x50/+0x54` guid) and the caster object exists.
- Damage text `Combat_ShowDamageText` `0x007512B0` and `0x00752040`/`0x00752100` add a delta through
  `0x00722CF0` (type, delta): only for the unit's own power type, a negative delta not with `DISABLE_PRED_STATS`;
  result below 0 sets 0, above the maximum sets the maximum.

## The tick

`0x005196F0`, called from `CGGameUI_UpdateTimers` (`0x0052AF40`) every frame: `elapsed = OsGetAsyncTimeMs() -
last` (unsigned). The first call only stores `last`. When `elapsed > 99` it stores `last = now` and, **only with
`predictedPower` on**, calls `Unit_UpdateRunesReady` `0x00728A20` (thiscall, elapsed) on the player and then on
the pet (each if the object exists). With the CVar off, `last` still advances.

`0x00728A20` (per unit): when the unit's vfunc `+0x128` answers false and `UNIT_FIELD_FLAGS_2 & 0x800`
(`UNIT_FLAG2_REGENERATE_POWER`) is set: tick its own power type (`UNIT_FIELD_BYTES_0` byte 3); if its class
(`UNIT_FIELD_BYTES_0` byte 1) is 11 (druid), also tick mana (0) unless that is the own type, and energy (3)
unless that is the own type. Then the runes (docs/re/spell-rules.md).

`0x00722D80` (thiscall, type, elapsed ms):

1. The player skips a type whose bit is set in `PLAYER_FIELD_BYTES2` byte 2
   (`PLAYER_FIELD_BYTES_2_OFFSET_IGNORE_POWER_REGEN_PREDICTION_MASK`, `CGPlayer_C+0x1008` block `+0x10E6`):
   `mask & (1 << type)`. Pets have no such mask.
2. `interrupted` (bool):
   - type 0 (mana): true while `+0xFD4 != 0 && now - +0xFD4 < 0` (signed); once the time has passed, `+0xFD4`
     is set to 0. Also true when the unit channels (`UNIT_CHANNEL_SPELL != 0`) a spell whose record exists, has
     no `AttributesEx2 & 0x02000000` (`SPELL_ATTR2_DONT_BLOCK_MANA_REGEN`), has powerType 0 and a power cost
     `Spell_C_GetPowerCost` (`0x008012F0`) above 0.
   - any other type: true when `UNIT_FIELD_FLAGS & 0x80000` (`UNIT_FLAG_IN_COMBAT`) or the unit has an aura of
     type 94 (`SPELL_AURA_INTERRUPT_REGEN`; bit 94 of the aura-type set at `+0xF20`, `CGUnit_C_RebuildAuraTypes`).
3. `rate = Unit_GetPowerRegen(type, interrupted)` (`0x004F5390`, per second: `Unit_GetBaseRegen` `0x004F5300`
   plus `UNIT_FIELD_POWER_REGEN_FLAT_MODIFIER[type]`, or `..._INTERRUPTED_FLAT_MODIFIER[type]` when
   interrupted; docs/re/paperdoll.md). If `|rate| < 2.3841858e-7` (float `0x34800000` at `0x009EA27C`), stop.
4. In x87 extended precision: `p = (double)elapsed * rate` and `delta = p * 0.001f` (`0x3A83126F`).
5. **`delta >= 0`** (rising: mana, energy, focus): `max` is the maximum (int), `cur = 0x0071C2E0(type)`. Only if
   `cur < max`: `acc += low32(trunc64(delta * 1000.0f))` (x87 `fistp qword` with the rounding control set to
   truncate; thousandths of a point), then `SetPower(type, acc / 1000 + cur)` (unsigned division, SetPower
   clamps to the maximum) and `acc %= 1000`. At the maximum nothing changes, `acc` is kept.
6. **`delta < 0`** (falling: rage, runic power out of combat): only if `cur > 0` and not
   `UNIT_FLAG2_DISABLE_PRED_STATS`: `x = cur + acc * 0.001f + delta` (acc as unsigned), stored as float `xf`;
   below 0 it is 0. `n = 0x00577370(xf)` (`(int)rint(2 * xf + 0.5f) >> 1` for `xf >= 0`, the default
   round-to-nearest-even of `fistp`); `SetPower(type, n)`; then
   `acc = rint((float)(xf * 1000.0f - (uint32)(n * 1000)) - 0.5f)`: the difference in extended precision, stored
   to a float, then `fsub 0.5f` and `fistp dword` (round-to-nearest-even again).

So between two server updates the bar moves in steps of at least 100 ms, each step the whole points earned in
`elapsed`, with the remainder carried; a server value at or below the prediction does not pull it back.
