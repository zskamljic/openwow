# Power ticks, experience and the small logs

The small server messages around the character: a power tick between update blocks, the experience a
kill, a quest or a discovery gave, the world's own damage (falling, drowning, lava, ...), a spell's power
gain, an item pushed into our bags and an enchantment. Layouts **read from the client's handlers**
(build 12340, addresses below), cross-checked against AzerothCore's writers and real captures (T-0186).

openwow: `ow::net` `logs.hpp` (power, xp, exploration, item push, enchantment) and `combat.hpp`
(environment damage, energize); `client::Session` keeps them for the app: the power goes straight into
the unit's fields, environment damage and energize become `CombatEvent`s (with the swings, flags
`environment` / `energize`), xp and discoveries go to `takeXpEvents()`, items to `takeItemPushes()`; the
chat frame drains both (`HudWorld::takeChatLines` -> `ow::ui` `log_lines.hpp`, T-0281, below). An enchantment
is only logged: the client puts it in the combat log, which we have not (T-0363). The interim HUD draws an
energize as "+N" like a heal.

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
- **Energize** and **enchantment**: combat log and floating text (`0x00752040`). The enchantment log
  (`0x00751050`) looks the spell up in its table (`0x00AD48C0`), skips one with flag 2 at +0x40, and adds a
  combat log entry 0x1F (0x20 without a caster: ENCHANT_APPLIED / ENCHANT_REMOVED, unchecked) with the row's
  +0x38 and the item entry; no chat line. openwow queues the parsed packet in `Session`, turns it into the
  11-argument `ENCHANT_APPLIED`/`ENCHANT_REMOVED` entry in `ow::app::enchantmentLogEntry`, and fires
  `COMBAT_LOG_EVENT`/`COMBAT_LOG_EVENT_UNFILTERED` (T-0363, docs/re/combat-log.md).

## What the client prints (T-0281)

Every text is a GlobalStrings key filled by `0x00819D40`; openwow builds a `ChatLineView` of origin
`Formatted` (key + arguments, chat type) or `ChatError`, and the chat events fill it (`ow::ui` `log_lines.cpp`,
tests in `tests/ui_log_lines_test.cpp`).

- **XP** (`0x0050B300`, chat type 0x21 COMBAT_XP_GAIN; it first calls `0x007191A0` on the player, an "XP: %d"
  text over it that we do not draw). A victim guid equal to the player's is a loss (`0x0050B660`):
  COMBATLOG_XPLOSS_FIRSTPERSON_UNNAMED with -total.
  - No victim object or type != 0: with RaF and type 1 or 6, COMBATLOG_XPGAIN_QUEST(total, "+"
    round(total * 2/3) (`0x009FC830` 0.6666667f), Exhaustion row 6's name); else the plain line.
  - A kill with the player there: the rest state is PLAYER_BYTES_2's top byte (6 with RaF); its Exhaustion.dbc
    row (+8 factor, +0x14 name) with a factor other than 0 and 1 gives COMBATLOG_XPGAIN_EXHAUSTIONn (keys
    `0x00AC7FB4` by state: -, 1, 2, "", 4, 5, 1; a state past 6 stops the client, we print the plain line)
    with (victim's name, total, "+"(total - base) (`"%s%d"` `0x009F9894`), the row's name), and `_GROUP` /
    `_RAID` with abs(base - alone) when alone = trunc(base / rate) differs. No player: nothing.
  - The plain line (`0x0050B1D0`): alone = trunc(total / rate) (`0x0088B9C0`, CVTTSD2SI on the x87 quotient;
    0x80000000 for inf); COMBATLOG_XPGAIN_FIRSTPERSON(name, total) for a unit victim (type mask 8),
    _UNNAMED(total) otherwise; more than alone is `_GROUP`, less `_RAID`, with abs(total - alone) last. Since
    1.2f is 1.20000005, a 120 xp kill at rate 1.2 shows "+21 group bonus" (99 alone).
- **Exploration** (`0x006E2E90` case 0x1F8): nothing for an area without an AreaTable row; else game error
  0x14D ERR_ZONE_EXPLORED (kind 1, UI_INFO_MESSAGE) with the name (+0x2C), then for xp > 0 (signed) and the
  player there without PLAYER_FLAGS_NO_XP_GAIN (0x02000000) 0x14E ERR_ZONE_EXPLORED_XP (kind 0, a SYSTEM line)
  with name and xp. Then a sound from the player's area (`0x004C6A40`), not played.
- **Item push** (`0x00523900`, chat type 0x1B LOOT): without the item's cache record it asks for it and runs
  the same with the record later (callback `0x00512B60`); openwow keeps the push until the record comes and
  drops it when the server has none. Needs the player object. Ours, with show in chat:
  LOOT_ITEM_CREATED_SELF if created, else LOOT_ITEM_SELF if not received from an NPC, else
  LOOT_ITEM_PUSHED_SELF, `_MULTIPLE` with the count for a count of 2 or more; the item link is
  `0x0061E360` (property, suffix factor). Another player's: only when looted or created, with show in chat,
  LOOT_ITEM / CREATED_ITEM(_MULTIPLE) with their name first. With the record in, and only for the player, the
  client also signals ITEM_PUSH (event 0xF8) with bag + 1 (bag 0xFF is the backpack, except slots 0x56..0x75,
  the keyring, at -2) and the icon path `0x00634910(3)` + "\" + `0x0070A910(displayId)`, flags tutorials
  `0x00530840` (7; 8 for an untriggered spell unless class 0's subclass is 4 or 5; 0x17 for the inventory-type
  mask at `DAT_00A2D288` when tutorial 0x37 is set; 9 for class 1; 0x31 for the keyring; 0x1E for entry 0x1B24;
  10/11 for a consumable when `*(player + 0xD0 + 0xC0) > 1`), plays the item's sound (`0x004D0090`, Item
  DisplayInfo's `groupSoundIndex`), then asks the quest log about the item (`0x006D7DE0`). The 0x2B tutorial is
  flagged for class 2/subclass 0x13 regardless of the player, or for inventory type 0xF/0x1A and
  `*(player + 0xD0 + 0x45) != 3`.
  openwow uses the conventional `Interface\Icons\` prefix for the icon (the directory table is filled at runtime)
  and omits tutorials 10/11 and the inventory-type arm of 0x2B because neither player byte exists. The client
  signals ITEM_PUSH before Chat_AddLine; its 0x00523900 then flags tutorials, plays the sound and asks the quest
  log, so openwow fires ITEM_PUSH before the chat pump and the other effects after it (T-0519). A stacked create
  arrives in two update-object rounds; the original fires BAG_UPDATE 0/-2/-4, UNIT_INVENTORY_CHANGED(player),
  ITEM_PUSH, the chat line, then BAG_UPDATE 0/-2/-4 again. openwow compares the fields once a frame, so it adds
  the watched-unit event for a self push and replays the second bag round after the line.
  The sound has no audio backend: only its display id is recorded in `ItemPushEffects`. A tutorial with
  `showTutorials` off sets the bit and sends CMSG_TUTORIAL (0xFE, u32 index) instead of firing
  TUTORIAL_TRIGGER(index + 1); both happen only after SMSG_TUTORIAL_FLAGS (the client's `DAT_00BD1AE0`).
  The client shows a TutorialPopup before the event and sets the bit after it; openwow has no such frame, so
  only the event fires, but the bit is still set afterwards.

## Seen live

From the captures (`owtool pkt dump <file> --hex`), all in `tests/logs_test.cpp`:

- power: `01 fc 00 70 0c 00 00` (unit 0xFC, mana 3184); `d9 02 34 01 40 f1 04 d8 ff 0e 00` (a pet's
  happiness);
- xp: a non-kill 45 (14 bytes) followed by exploration `57 00 00 00 2d 00 00 00` (area 87, 45 xp);
- environment: a fall of 55 and a fire tick of 10, absorbed and resisted 0;
- energize: 90 rage from spell 34846, target and caster ourselves;
- item push: one item 3732 created into backpack slot 24; enchantment: spell 3616 on item 11750.

AzerothCore writes the environment damage's last two fields the other way round (`server-quirks.md`).
