# GameTooltip RE notes (T-0333)

Addresses are for the 3.3.5a 12340 build (LAA-patched `Wow.exe`).

## Frame layout

GameTooltip is a Frame subtype: `0x00AD2AE0` is its vtable / method table, and it registers its methods
through that. It owns `TextLeft1`/`TextRight1`, `TextLeft2`/`TextRight2`, … `TextLeft10`/`TextRight10`
(laid out in the XML) and creates more pairs on demand when all pre-built ones are in use.

The layout constants (measured against `GetWidth`/`GetHeight` calls on the original):

| Constant         | Address     | Value  | Meaning                               |
|------------------|-------------|--------|---------------------------------------|
| border           | 0x00A246D0  | 10.24  | on each of the four sides             |
| kDoubleLineGap   | 0x00A246CC  | 38.4   | gap from left-text's left to right-text's left when both shown |
| lineSpacing      | 0x00A246D8  | 2.0    | vertical gap between adjacent lines   |
| wrapWidth        | 0x00A246DC  | 230.4  | max width of a wrapping line before it wraps |
| newLineOffset    | 0x009E8D00  | −2.0   | Y offset of a dynamically created line under the previous one |
| newRightOffset   | 0x00A0FF3C  | 40.0   | dynamic right text's X from its left's LEFT |

## Core methods

| Method               | Address     | Notes |
|----------------------|-------------|-------|
| `bindTooltipLines`   | 0x0061FB30  | Discovers TextLeftN/TextRightN pairs after XML load |
| `ClearLines`         | 0x0061C620  | Hides used lines, fires OnTooltipCleared |
| `AddLine`            | 0x0061FEC0  | Appends a line; makes a new pair when all taken |
| `layoutTooltip`      | 0x0061CAF0  | Sizes and positions all lines/frame |
| `showTooltip`        | 0x0061CFF0  | Lays out then shows; hides when no owner or no lines |
| `anchorTooltip`      | 0x0061B040  | Places the tooltip on its owner per anchor |
| `SetOwner`           | 0x0061EB40 → 0x0061EA00 | Hides+clears, then places on owner |
| `GetOwner`           | (small stub) | Returns the owning frame |
| `IsOwned`            | 0x0061D210  | 1 when frame owns the tooltip |
| `GetAnchorType`      | (small stub) | Returns the anchor string |
| `SetPadding`         | 0x0061D150  | Extra right margin; `GetPadding` reads it |
| `AppendText`         | 0x0061EE90 → 0x0061EAB0 | Appends to first line's left text |
| `NumLines`           | (small stub) | Returns `tooltip.numLines` |
| `SetMinimumWidth`    | (small stub) | Floor for the layout's computed width |
| `GetMinimumWidth`    | (small stub) | Reads it |

## Anchors (`SetOwner` / `anchorTooltip`)

Anchor names are at `0x0061EB40`, index stored as `+0x2A0` on the frame:

```
0  ANCHOR_LEFT         → tooltip BOTTOMRIGHT on owner TOPLEFT
1  ANCHOR_RIGHT        → tooltip BOTTOMLEFT  on owner TOPRIGHT
2  ANCHOR_BOTTOMLEFT   → tooltip TOPRIGHT    on owner BOTTOMLEFT
3  ANCHOR_BOTTOM       → tooltip TOP         on owner BOTTOM
4  ANCHOR_BOTTOMRIGHT  → tooltip TOPLEFT     on owner BOTTOMRIGHT
5  ANCHOR_TOPLEFT      → tooltip BOTTOMLEFT  on owner TOPLEFT
6  ANCHOR_TOP          → tooltip BOTTOM      on owner TOP
7  ANCHOR_TOPRIGHT     → tooltip BOTTOMRIGHT on owner TOPRIGHT
8  ANCHOR_CURSOR       → cursor follow each frame (not done yet)
9  ANCHOR_NONE         → clears points only when SetOwner sets it
10 ANCHOR_PRESERVE     → keeps existing points
11 ANCHOR_CURSOR_RIGHT → cursor follow each frame (not done yet)
```

## Spell tooltip (orig: `0x006238A0`)

Lines in order:
1. Name (left), Rank if `showRank` (right, grey `0xFF808080`)
2. Cost (left) + range (right), or range alone
3. Cast time (left) + cooldown (right) — omitted for passive spells, trade skills (`effect0 == 0x4E`), `attr0 & 0x20`
4. Required item kind (white if worn, red if not) — only when `Targets & 0x10 == 0`
5. Required forms (white if in form, red if not) — skipped when `AttributesEx2 & 0x80000`
6. Crit/Dodge/Parry/Block% from player fields (Auto Attack, or passive dodge/parry/block/block)
7. "Uses 100% of …" — `AttributesEx & 0x2`
8. Description (gold, wrapping) via `formatSpellText`

Power-type → GlobalStrings key: `kCostFormats` array (`MANA_COST` … `RUNIC_POWER_COST`; type 5 = runes uses
`SpellRuneCost.dbc`, type 6 = runic power).

Range flag `1` in `SpellRange.dbc` → "Melee Range"; `maxRange ≥ 50000` → "Unlimited"; else yards formatted
with `SPELL_RANGE`.  Range line omitted for `attr0 & 0x404` or `attr3 & 0x40000000`.

## Spell description tokens (`spell_text.cpp`)

`formatSpellText` expands `$`-tokens in the description string:
- `$s1`, `$s2`, `$s3` — `EffectBasePoints[n] + 1` (truncated to int)
- `$S1`, `$S2`, `$S3` — same but as a range when `EffectDieSides > 0`
- `$d1` / `$D1` — duration in seconds / minutes (from DurationIndex)
- `$t1` — period from `EffectAmplitude` (÷ 1000)
- `$m1` / `$M1` — `EffectBasePoints` without the +1 (or with scaled max)
- `$e1` — EffectMultipleValue
- `$a1` — EffectRadius
- `$o1` — total damage over duration
- `$r` — range
- `$i` — max targets
- `$l` — player level
- `$g` — female/male choice (`$g<female>:<male>;`)
- `$b` — newline `\n`
- `$n` — player name
- `$z` — player home
- `$V` — `attackPower` (melee)
- `$RAP` — `rangedAttackPower`
- `$SPH` — spell power (healing coefficient; `EffectBonusCoefficient`)
- `$SPS` — spell power (damage coefficient)
- `$AP` — attack power for abilities
- `$mw` — min weapon damage
- `$MW` — max weapon damage
- `$WS` — weapon speed
- `${…}` — nested expansion of a sub-description string (the same spell or another); `${?}` conditional
- `$?c[…][…]` — conditional on caster class bitmask
- `$?a[…][…]` — conditional on aura ID on the caster

Regen "per 5 sec" / "every X sec" and similar are from the period field; `1.50 sec` has two decimal places
(`%.2f`).

## Item tooltip (orig: `0x006277F0`)

Lines in order: name (quality colour), Conjured, binding/soulbound, Unique(-Equippable/-N), "Begins a Quest",
slot+kind, damage+speed+DPS, armor, block value, stats, durability, required level, spell triggers (Use/Equip/
Chance on hit), rating stats as Equip: lines, flavour text in quotes (gold, wrapping).

Quality colours from `0x00AD2A84`:
- 0 poor → `0x9d9d9d`, 1 common → `0xffffff`, 2 uncommon → `0x1eff00`, 3 rare → `0x0070dd`
- 4 epic → `0xa335ee`, 5 legendary → `0xff8000`, 6+ heirloom → `0xe6cc80`

Stat types ≥ 12 → rating stat; shown as `Equip: <GlobalString>` after the spell triggers. Stat types < 12 →
primary stats with `+`/`−` sign prefix.

**Not done yet** (from code comment): sockets, sets, random enchants, class/race/skill/reputation requirements,
charges, cooldowns left, "Item Level", red when requirement not met.

**Layout metrics differ slightly** (T-0333 check, 2026-11-09, release build, Owcastbar, script and original capture in
`.re-cache/T-0333/`): every line's text, colour and count match the original, but line heights come out ~0.35 px
shorter (14.22 → 13.87 for the title, 12.09 → 11.73 for the body), string widths differ by up to ~5 px either way,
and the blank `" "` line ends at width 0.00 where the original measures 3.56 (a trailing space counted by its
advance). These are font-metric differences in `FontString` (GetStringWidth/GetHeight), not the tooltip layout.

## Unit tooltip (orig: `0x006259E0` → `0x00621070`)

Lines: name (gold), creature sub-name `<…>`, level + race/class/type text, PvP flag.

Level shows `??` for a hostile creature ≥ 10 levels above the player (the check is `canAttack` +
`reaction < 2`). Creature type name from `CreatureType.dbc`. Rank BOSS from `typeFlags & 4`, ELITE from
`rank == 1 or 2`.

## Content-setter Lua methods

| Method            | Orig         | Notes |
|-------------------|--------------|-------|
| `SetSpell`        | 0x006259E0   | index in spell book, rank shown |
| `SetSpellByID`    | 0x00625B90   | id directly |
| `SetAction`       | 0x00631000   | action bar slot; spell or item |
| `SetHyperlink`    | 0x0062DAE0   | `"spell:ID"` or `"item:ID:…"`, rank hidden |
| `SetInventoryItem`| 0x0062E050   | player's worn slot |
| `SetBagItem`      | 0x0062F420   | bag + slot |
| `SetLootItem`     | 0x0062E520   | loot row |
| `SetUnit`         | 0x00625E10 → 0x00621070 | unit token |
| `GetUnit`         | 0x0061DAD0   | name + token |
| `IsUnit`          | 0x0061DA20   | 1 when tooltip shows that unit |
| `GetSpell`        | 0x0061F0F0   | name, rank, id |
| `GetItem`         | 0x0061EF10   | name, link |
