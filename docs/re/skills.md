# The Skills and Currency tabs, the pet paper doll leftovers (T-0617)

CharacterFrame's Skills tab (SkillFrame) and Currency tab (TokenFrame) read two lists the client keeps in globals and
rebuilds when the game state changes. Ours: `ow::ui::SkillLines` (`src/ui/src/skill_lines.cpp`), `ow::ui::CurrencyList`
(`src/ui/src/currency_list.cpp`), both held in `FrameScript::Environment`, and their Lua functions in `stat_api.cpp`
and `inventory_api.cpp`. Every address below is build 12340.

## The skill list (SkillInfo.cpp)

| Global | Contents |
|---|---|
| `0x00C22B0C` | line records, 0x14 bytes each: skill id (0 for a header), category id, visible (+8), unlearned (+0xC: the slot's step is 0), pending points (+0x10). SkillLines_Init (`0x005CE880`) allocates SkillLine count + 0x80 of them |
| `0x00C22B18` | categories met, 0xC bytes: category id, expanded (+4) |
| `0x00C22AE8` / `AEC` / `AF0` | line count, category count, visible line count (GetNumSkillLines) |
| `0x00C22AF4` | the selected skill: a skill id, not an index |
| `0x00C22AF8` | collapse mask: a bit per category position, set = expanded; -1 after every build |
| `0x00C22AFC` | "hide unlearned lines": tested by the refresh, never set in this build |
| `0x00C22B00` | the pending points' cost |

**Build** (`0x005CD9B0`): for each of the 128 skill slots (PLAYER_SKILL_INFO: +0x7A0 id u16, +0x7A2 step u16, +0x7A4
value | max << 16, +0x7A8 temporary | permanent bonus; stride 0xC) whose SkillLine row, SkillRaceClassInfo row
(`0x00810ED0`: race and class masks) and SkillLineCategory row exist: SRCI flag 2 hides the skill; flag 1 shows it;
otherwise it shows once its value is not 0, or with flag 4 from SRCI.minLevel (+0x14) on. The first line of a
category pushes the category and a header line `{0, category}` first. The mask resets to -1, the pending points to 0,
then the refresh runs.

**Refresh** (`0x005CD5E0`): each category's expanded flag from its mask bit; headers are visible, a line is visible
when its category is expanded. Then the client's `_qsort` (`0x0040BE50`, VS2005 CRT, unstable) sorts the categories by
SkillLineCategory.sortIndex (`0x005CD430`, which never returns 0: `b <= a` gives 1) and the lines (`0x005CD4A0`):
visible first, by their category's position, the header before its lines, learned (step != 0) before unlearned, then
by name. It fires SKILL_LINES_CHANGED (event 0xF7). Because the sort is unstable and the hidden lines compare equal,
**the order of the hidden lines past GetNumSkillLines is qsort's**: FrameXML reads them (the selection and the
scroll frame do), so ours sorts with a copy of the CRT's algorithm (`ow::core::clientQsort`, `tests/client_qsort_test.cpp`).

**Rebuild triggers**: the slot's value field (+0x7A4, Player_OnSkillValueChanged `0x006DA4A0`) and temporary-bonus
field (+0x7A8, `0x006D1BC0`), both registered at `0x006E5BAD`. Ours: `SkillLines::sync` snapshots both for all 128
slots each frame and rebuilds on a difference; `fireListEvents` in `game_ui.cpp` fires the event.

| Lua | Address | What |
|---|---|---|
| GetNumSkillLines | `0x005CD1B0` | the visible count |
| GetSkillLineInfo(i) | `0x005CDE20` | a header: name, 1, expanded, then 0s and nils (12 values); a line: name, nil, nil, rank, pending points, modifier, max, abandonable (SkillLine flags 0x20 with a step), stepCost, rankCost, minLevel, costType, description (13); past the list: 13 nils/0s. The modifier is the temporary bonus plus the weapon ratings (`Script_GetSkillLineInfo @ 0x005CDE20`: the first weapon slot whose skill matches, common rating + that hand's) |
| Collapse/ExpandSkillHeader(i) | `0x005CE3A0` / `0x005CE400` -> `0x005CD760` / `0x005CD7C0` | the line's category bit; i < 1: every bit |
| Set/GetSelectedSkill | `0x005CD860` / `0x005CD8F0` (`0x005CD360`) | the line's skill id; Get answers its visible index + 1, 0 when hidden |
| AbandonSkill(i) | `0x005CE2C0` | CMSG_UNLEARN_SKILL with the line's skill (0 for a header: the client sends it) |
| Add/RemoveSkillUp(i) | `0x005CE460` / `0x005CE4D0` -> `0x005CDBF0` / `0x005CDD20` | a pending point within max and PLAYER_CHARACTER_POINTS2; the event when it changed |
| CancelSkillUps | `0x005CD820` | every line's points and the cost cleared; the event, always |
| GetAdjustedSkillPoints | `0x005CE540` | PLAYER_CHARACTER_POINTS2 (descriptor +0xDA4) - cost; 0 without a player |
| AcceptSkillUps | `0x005CE5D0` | with a cost, CMSG_SKILL_BUY_RANK with the visible lines' points; no event |
| BuySkillTier(i) | `0x005CE6F0` | SRCI flag 8, or flag 4 before the first step; cost (`0x00810460`: SkillTiers row SRCI.skillTierId, cost[step]) not 0 and <= the points (signed): CMSG_SKILL_BUY_STEP |

A rank's cost (`0x00810F50`) comes from the SkillCostsData rows grouped by SkillLine.skillCostsID; in 3.3.5a's data
only SkillLine 769 has any, so every point costs 0 and AcceptSkillUps sends nothing.

## The currency list (CurrencyTypes.cpp)

| Global | Contents |
|---|---|
| `0x00C1F248` (count `0x00C1F448`) | categories, 0x10 bytes: id, expanded, name, flags; CurrencyCategory.dbc loaded by `0x005AFD90`, sorted by `0x005AFC40` (flag 1 last, then name). The last one ("Unused") holds the currencies marked unused |
| `0x00C1E960` (count `0x00C1F44C`) | entries, 0x18 bytes: name, item id, category, header, expanded, watched; 0x8E8 bytes = 95 entries, unbounded by the client |
| `0x00BD09F4` / `F8` | CVars currencyTokensUnused1/2: a bit per CurrencyTypes.dbc bit index (1..64) |
| | CVars currencyTokensBackpack1/2: the same for "show on backpack" |

**Rebuild** (`0x005B0030`): for each category with entries (`0x005AFE30`: a known currency of the category, or for the
last category one marked unused) a header, then, when expanded, the category's currencies the player has, sorted by
item name (`0x005AFF10`: an entry whose ItemStats record has not arrived goes after those whose has). A currency
marked unused moves to the last category. A missing record is asked for, and its arrival (`0x005B0660`) fires
CURRENCY_DISPLAY_UPDATE (0x25D).

The list is also rebuilt and the event fired on entering the world (`0x00528299`), when an inventory slot changes
whose old or new item is class 10 or that is a token slot 118..149 (Player_OnInvSlotFieldChanged `0x005D9790`, the
test at `0x005D98F0`), and when our class-10 item's stack changes (Item_OnStackCountChanged `0x00707720`).

| Lua | Address | What |
|---|---|---|
| GetCurrencyListSize | `0x005AFD10` | the entry count, headers included |
| GetCurrencyListInfo(i) | `0x005B0680` | name, isHeader, isExpanded, isUnused (`0x005B04F0`), isWatched, count, extraCurrencyType, icon, itemID; without a player the type is a boolean false |
| ExpandCurrencyList(i, e) | `0x005B0940` -> `0x005AFCB0` | the header's category, a rebuild, no event |
| SetCurrencyUnused(i, u) | `0x005B09B0` -> `0x005B0440` | the entry's bit (`0x005AFFD0`) in the unused CVars, a rebuild |
| SetCurrencyBackpack(i, b) | `0x005B0A20` -> `0x005B0590` | the same in the backpack CVars |

## The pet paper doll and the rest

| Lua | Address | What |
|---|---|---|
| GetPetExperience | `0x005D3A20` | the hunter pet's UNIT_FIELD_PETEXPERIENCE, PETNEXTLEVELEXP; 0, 0 without one |
| GetPetFoodTypes | `0x005D3BD0` | the names of the ItemPetFood.dbc rows, in record order, whose bit (id - 1) is in the pet family's petFoodMask |
| UnitCreatureFamily(unit) | `0x00611820` -> `0x007153E0` | the creature record's (CGUnit_C+0x964) family (+0x14) name in CreatureFamily.dbc; nil without |
| GetTimeToWellRested | `0x00510B90` | IsMacClient's function, registered twice: nil |

## Packets

| Opcode | Direction | Body | Sent by |
|---|---|---|---|
| `0x202` CMSG_UNLEARN_SKILL | C>S | u32 skill | `0x005CE2C0` |
| `0x21F` CMSG_SKILL_BUY_STEP | C>S | u32 skill | `0x005CE6F0` |
| `0x220` CMSG_SKILL_BUY_RANK | C>S | u32 n, n x (u32 skill, u32 points) | `0x005CE5D0` |

## Checked against the original (2026-12-09)

Owcastbar (mage 10, account owtest) with three Emblems of Heroism (`.additem 40752 3`). The original under Wine with
the hook (`tools/run-original.sh --hook`, logged in by hand to Owcastbar), then the dump:

```sh
tools/orig-lua.sh -f origdump.lua 2>&1 | tail -12 > orig-out.txt
```

`origdump.lua` (its `OwPrint` prints through the hook):

```lua
local function skills()
  local t = {} for i = 1, GetNumSkillLines() do local n, h, e, r, tp, m, mx, ab, sc, rc, ml, ct, d = GetSkillLineInfo(i)
  t[#t + 1] = tostring(n) .. (h and '[H' .. (e and '+' or '-') .. ']' or ('=' .. r .. '/' .. mx .. ',' .. m .. ',' .. tostring(ab) .. ',' .. tostring(sc) .. ',' .. tostring(rc) .. ',' .. ml .. ',' .. ct)) end
  return 'SKILLS ' .. GetNumSkillLines() .. ': ' .. table.concat(t, ';')
end
local function currency()
  local t = {} for i = 1, GetCurrencyListSize() do
  local n, h, e, u, w, c, x, icon, id = GetCurrencyListInfo(i)
  t[#t + 1] = table.concat({tostring(n), tostring(h), tostring(e), tostring(u), tostring(w), tostring(c), tostring(x), tostring(icon), tostring(id)}, ',') end
  return 'CURRENCY ' .. GetCurrencyListSize() .. ': ' .. table.concat(t, ' | ')
end
OwPrint(skills())
CollapseSkillHeader(1) OwPrint(skills())
ExpandSkillHeader(0) OwPrint(skills())
CollapseSkillHeader(0) OwPrint(skills())
ExpandSkillHeader(0)
SetSelectedSkill(9) OwPrint('SEL ' .. GetSelectedSkill())
CollapseSkillHeader(7) OwPrint('SEL after collapse ' .. GetSelectedSkill() .. ' n=' .. GetNumSkillLines() .. ' 17=' .. tostring(GetSkillLineInfo(17)) .. ' 18=' .. tostring(GetSkillLineInfo(18)))
ExpandSkillHeader(0)
OwPrint(currency())
OwPrint('INFO1 ' .. select('#', GetSkillLineInfo(1)) .. ' INFO99 ' .. select('#', GetSkillLineInfo(99)) .. ' ' .. tostring(GetSkillLineInfo(99)) .. ' C99 ' .. select('#', GetCurrencyListInfo(99)))
OwPrint('PET ' .. table.concat({GetPetExperience()}, ',') .. ' food=' .. table.concat({GetPetFoodTypes()}, ',') .. ' rested=' .. tostring(GetTimeToWellRested()) .. ' fam=' .. tostring(UnitCreatureFamily('player')))
```

Ours ran the same body in a test script (`pane2.lua`: `login("owtest", "owtest", "Owcastbar")`, `sleep(8)`,
`ui([[ToggleCharacter("SkillFrame")]])`, then the body above inside `ui([==[ ... ]==])` with
`OUT = {} local function OwPrint(s) OUT[#OUT+1] = s end` before it and `error('DUMP##' .. table.concat(OUT, '##'))`
after, then `ui([[CharacterFrameTab5:Click()]])`, screenshots, `quit()`):

```sh
OPENWOW_CLIENT_DIR=/mnt/big_media/Downloads/WarmaneLocal timeout 400 gamescope --backend headless -W 1920 -H 1200 \
  -w 1920 -h 1200 -- build/debug/src/app/openwow --size 1920x1200 --script pane2.lua > run2.log 2>&1
grep -o "DUMP##.*" run2.log | sed 's/^DUMP##//; s/##/\n/g' > ours-out.txt
diff ours-out.txt <(grep -v "^$" orig-out.txt) && echo IDENTICAL
```

Result: IDENTICAL. The original's lines:

```
SKILLS 18: Class Skills[H+];Arcane=1/1,0,nil,nil,nil,0,1;...;Languages[H+];Language: Common=300/300,0,nil,nil,nil,0,1
SKILLS 15: Class Skills[H-];Professions[H+];...
SKILLS 18: (as the first)
SKILLS 6: Class Skills[H-];Professions[H-];Secondary Skills[H-];Weapon Skills[H-];Armor Proficiencies[H-];Languages[H-]
SEL 9
SEL after collapse 0 n=16 17=First Aid 18=Cooking
CURRENCY 2: Dungeon and Raid,true,true,false,false,0,0,nil,0 | Emblem of Heroism,false,false,false,false,3,0,Interface\Icons\Spell_Holy_ProclaimChampion,40752
INFO1 12 INFO99 13 nil C99 9
PET 0,0 food= rested=nil fam=nil
```

"17=First Aid 18=Cooking" is the hidden lines' qsort order (a stable sort gives Cooking first). In ours, all five
CharacterFrame tabs click with no Lua error. CancelSkillUps and GetAdjustedSkillPoints were added after this run and
are covered by `tests/ui_stat_api_test.cpp` only.
