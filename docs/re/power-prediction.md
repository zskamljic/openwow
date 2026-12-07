# Power Prediction (T-0608)

Reverse-engineered from the original 3.3.5a client (build 12340).

## Overview
Between server updates, the client predicts resource regeneration locally so bars (energy, rage, focus, mana, runic power) animate smoothly rather than jumping in server packets.

## Key Addresses & Functions
- **`CGUnit_C_SetPower` (@ `0x00722C50`)**: Clamps power to max (`UNIT_FIELD_MAXPOWER1+type`), stores into `CGUnit_C + 0xFB4 + type * 4` only on change, fires event `type + 0x13` at max, and updates spellbook/pet UI if local player or pet.
- **`CGUnit_C_RegenPower` (@ `0x00722D80`)**: Local regen tick step. Checks IGNORE_POWER_REGEN_PREDICTION mask, active interrupts (5-second mana rule, channelled spells, combat/aura states), calculates `Unit_GetPowerRegen * elapsed`, accumulates thousandths in `+0xFD0`, and invokes `CGUnit_C_SetPower`.
- **`Unit_UpdateRunesReady` / per-unit regen update (@ `0x00728A20`)**: Iterates unit update loop, invoking `CGUnit_C_RegenPower` for active power types on units with `UNIT_FLAG2_REGENERATE_POWER` (`0x800`).
- **`CGUnit_C_GetPredictedPower` (@ `0x0071C2E0`)**: Returns predicted power (`+0xFB4[type]`) when prediction CVar is active, or falls back to descriptor fields (`UNIT_FIELD_HEALTH` / `UNIT_FIELD_POWER1+type`).
- **`CGUnit_C_OnPowerFieldChanged` (@ `0x007234D0`)**: Mirror handler when server updates power field. Preserves prediction if prediction is higher/equal for player/pet.
- **`CGUnit_C_OnMaxPowerFieldChanged` (@ `0x007235C0`)**: Mirror handler for max power updates.
- **`CGUnit_C_OnPowerTypeChanged` (@ `0x00723620`)**: Mirror handler when unit power type changes (`UNIT_FIELD_BYTES_0`).

## Symbol Database Entries (`re/symbols/functions.tsv`)
- `CGUnit_C_SetPower` @ `0x00722C50` -> `reimpl`
- `CGUnit_C_RegenPower` @ `0x00722D80` -> `understood`
- `CGUnit_C_GetPredictedPower` @ `0x0071C2E0` -> `understood`
- `CGUnit_C_OnPowerFieldChanged` @ `0x007234D0` -> `understood`
- `CGUnit_C_OnMaxPowerFieldChanged` @ `0x007235C0` -> `understood`
- `CGUnit_C_OnPowerTypeChanged` @ `0x00723620` -> `understood`

## Implementation Spec for T-0587 (Opencode)
1. **Per Unit State**: Add `predicted[7]` (int), `acc` (uint32 thousandths), and `manaInterruptUntil` (client ms, 0 = none) to `CGUnit_C` / unit wrapper. Initialize `predicted` from `UNIT_FIELD_POWER1..7` on unit creation (`0x0071C320`).
2. **`setPredictedPower(type, value)`**: Clamps to MAXPOWER, stores on change (`0x00722C50`). Hook SMSG_POWER_UPDATE, power field changes (`0x007234D0`), max power changes (`0x007235C0`), power type changes (`0x00723620`), and `SPELL_START`/`SPELL_GO` power costs (setting `manaInterruptUntil = now + 5000` for type 0). Skip runes (5) and health (-2); skip if `UNIT_FIELD_FLAGS_2 & 0x100`.
3. **Per-Frame Regen Tick**: Run per-unit step (`0x00728A20`) when elapsed time > 99 ms and prediction CVar is on. Apply regen rate (`Unit_GetPowerRegen`) and thousandths carry (`+0xFD0`) exactly as in `0x00722D80`.
4. **UnitPower API**: Return `predicted[type]` when prediction CVar is active (`0x0071C2E0`).
