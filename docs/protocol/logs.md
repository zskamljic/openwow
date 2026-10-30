# Power ticks, experience and the small logs

The small server messages around the character: a power tick between update blocks, the experience a
kill, a quest or a discovery gave, the world's own damage (falling, drowning, lava, ...), a spell's power
gain, an item pushed into our bags and an enchantment. Layouts **read from the client's handlers**
(build 12340, addresses below), cross-checked against AzerothCore's writers and real captures (T-0186).

openwow: `ow::net` `logs.hpp` (power, xp, exploration, item push, enchantment) and `combat.hpp`
(environment damage, energize); `client::Session` keeps them for the app: the power goes straight into
the unit's fields, environment damage and energize become `CombatEvent`s (with the swings, flags
`environment` / `energize`), xp and discoveries go to `takeXpEvents()`, items to `takeItemPushes()`,
enchantments to `takeEnchantmentLogs()`. No UI yet: the interim HUD draws an energize as "+N" like a heal.

## Packets

| Opcode | Handler | Layout |
|---|---|---|
| `0x480` SMSG_POWER_UPDATE | `0x007236C0` | pguid unit, u8 power type, u32 value |
| `0x1D0` SMSG_LOG_XPGAIN | `0x0050C720` | guid victim (0 for quest/explore XP), u32 total xp, u8 type (0 kill, 1 non-kill); **only for type 0**: u32 base xp, f32 group bonus rate; then u8 recruit-a-friend bonus |
| `0x1F8` SMSG_EXPLORATION_EXPERIENCE | `0x006E2E90` case 0x1F8 | u32 AreaTable id, u32 xp |
| `0x1FC` SMSG_ENVIRONMENTAL_DAMAGE_LOG | `0x00756800` case 0x1FC | guid victim, u8 type, u32 damage, u32 absorbed, u32 resisted (21 bytes) |
| `0x151` SMSG_SPELLENERGIZELOG | `0x006D3EF0` -> `0x006D3DF0` | pguid target, pguid caster, u32 spell, u32 power type, u32 amount |
| `0x166` SMSG_ITEM_PUSH_RESULT | `0x006E2E90` case 0x166 | guid player, u32 received (0 looted, 1 from an NPC), u32 created, u32 show in chat, u8 bag (0xFF backpack), u32 slot, u32 item entry, u32 suffix factor, u32 random property, u32 count, u32 count in inventory (45 bytes) |
| `0x1D7` SMSG_ENCHANTMENTLOG | `0x00751050` | pguid target, pguid caster, u32 item entry, u32 enchant spell |

Power types with a `UNIT_FIELD_POWER1 + type` field: 0 mana, 1 rage, 2 focus, 3 energy, 4 happiness,
5 runes, 6 runic power. Environment types: 0 exhausted (fatigue), 1 drowning, 2 fall, 3 lava, 4 slime, 5 fire.

## What the client does with them

- **Power update**: finds the unit (type mask 8, a unit) and calls `CGUnit_C::SetPower` (`0x00722C50`),
  which clamps the value to the max-power field of that type (`descriptor + 0x6C + type*4`, i.e.
  `UNIT_FIELD_MAXPOWER1 + type`; type -2 is health), stores it only when it changed, and fires an
  event when it reaches the maximum. An unknown unit is ignored. openwow writes the clamped value into
  `UNIT_FIELD_POWER1 + type` (`Object::setField`, bumping `valuesVersion` on a change) and drops a type
  above 6.
- **XP gain**: the base xp starts at 0 and the group rate at 1.0f, and only a kill (type 0) reads them.
  A victim that is not the active player goes to the chat line builder (`0x0050B300`: victim, total,
  type, base, rate, RaF), otherwise `0x0050B660`.
- **Environment damage**: drops the log of a unit it does not have (openwow too), else
  `0x00755270(type, damage, absorbed, resisted)`: combat text with hit flags 0x20 if absorbed and 0x80
  if resisted, and the type's spell visual. The flags pin the order down: absorbed before resisted.
- **Energize** and **enchantment**: combat log and floating text (`0x00752040`), and the enchant
  message.

## Seen live

From the captures (`owtool pkt dump <file> --hex`), all in `tests/logs_test.cpp`:

- power: `01 fc 00 70 0c 00 00` (unit 0xFC, mana 3184); `d9 02 34 01 40 f1 04 d8 ff 0e 00` (a pet's
  happiness);
- xp: a non-kill 45 (14 bytes) followed by exploration `57 00 00 00 2d 00 00 00` (area 87, 45 xp);
- environment: a fall of 55 and a fire tick of 10, absorbed and resisted 0;
- energize: 90 rage from spell 34846, target and caster ourselves;
- item push: one item 3732 created into backpack slot 24; enchantment: spell 3616 on item 11750.

AzerothCore writes the environment damage's last two fields the other way round (`server-quirks.md`).
