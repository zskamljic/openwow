# Character and creature appearance

Implementation:
- `src/world/src/character.cpp` (`CharacterLibrary`, `compositeBody`, `realizeLook`);
- `src/world/include/ow/world/appearance.hpp` (`GeosetSelection`, `ModelAppearance`);
- `M2Renderer` applies them per unit instance.

Original counterpart: `CCharacterComponent` (`..\..\Common\ComponentCore\CharacterComponent.cpp`).

## Body texture (texture type 1)
The client composites one body texture per character. It is 512×512 at `componentTextureLevel` 9, and
smaller levels shift the region table right. The 10 regions are fixed in the binary: a static initialiser
at 0x9C8F30 fills `g_componentRegions` @ 0xB6B928.

| Region | x, y, w, h |
|---|---|
| ArmUpper | 0, 0, 256, 128 |
| ArmLower | 0, 128, 256, 128 |
| Hand | 0, 256, 256, 64 |
| TorsoUpper | 256, 0, 256, 128 |
| TorsoLower | 256, 128, 256, 64 |
| LegUpper | 256, 192, 256, 128 |
| LegLower | 256, 320, 256, 128 |
| Foot | 256, 448, 256, 64 |
| FaceUpper | 0, 320, 256, 64 |
| FaceLower | 0, 384, 256, 128 |

There are no CharComponentTexture*.dbc files in 3.3.5; they were added later. Item textures come from
`Item\TextureComponents\<Region>Texture\<name>_<U|M|F>.blp`: `CCharacterComponent_ItemTexturePath`
(0x004E6FB0, region names @ 0xAC4680) tries the **unisex** file first and only then the gendered one
(letters @ 0xAC46A0, indexed by gender: M, F).

## CharSections.dbc
| Offset | Field |
|---|---|
| 0 | id |
| 4 | race |
| 8 | sex |
| 12 | section |
| 16, 20, 24 | texture 0..2 |
| 28 | flags |
| 32 | variation |
| 36 | colour |

| Section | Variation / colour | Textures |
|---|---|---|
| 0 skin | 0 / skin | base (whole texture), skin extra (type 8, e.g. fur) |
| 1 face | face / skin | FaceLower, FaceUpper |
| 2 facial hair | style / hair colour | FaceLower, FaceUpper |
| 3 hair | style / hair colour | hair texture (type 6), scalp FaceLower, scalp FaceUpper |
| 4 underwear | 0 / skin | LegUpper (pelvis), TorsoUpper (female top) |

openwow composites in this order:
1. skin;
2. underwear;
3. face;
4. facial hair;
5. scalp.

Each overlay is scaled bilinearly to its region and alpha-blended. Facial hair and scalp images are
128×64, half the size of their regions.

## Geosets
A skin section id is `group * 100 + value`. For a naked character, each group shows:

| Group | Shows |
|---|---|
| 0 | 0 (body) plus the hair geoset |
| 1, 2, 3 | the facial values (0 = nothing) |
| 7 | 702 (ears) |
| 16, 17 | nothing |
| every other group | x01 |

Several of those x01 ids don't exist in the model, which simply means nothing is drawn: no sleeves, cuffs
or cape.
- **Hair geoset:** CharHairGeosets (`id, race, sex, variation, geoset, showScalp`). Geoset 0 (bald) shows
  section 1, the scalp cap.
- **Facial geosets:** CharacterFacialHairStyles (`race, sex, variation, geoset[5]`; no id column). The five
  values go to groups 1, 3, 2, 16, 17, in that order.
- **Not RE'd yet:** these defaults were checked visually against the original's character select (Owbot,
  human female 9/12/9/4/3: hair, colour and skin match). The client's own geoset code is not RE'd yet.

## Creatures
CreatureDisplayInfo:
- `model` → CreatureModelData `modelName` (.mdx → .m2).
- Texture variations 0..2 → texture types 11..13, as `<model dir><name>.blp`.
- `scale` @16.

Humanoid NPCs have `extendedDisplayInfo` → CreatureDisplayInfoExtra:
- Race, sex, skin, face, hair style/colour and facial hair are used for hair and geosets.
- `bakeName` @80 is a pre-composited body texture under `Textures\BakedNpcTextures\`, used instead of
  compositing.

### NPC item displays (T-0077)
`CGUnit_C_ResolveDisplay` (0x0072D940) looks up `CreatureDisplayInfo +0xC` and stores the resulting
CreatureDisplayInfoExtra record on the unit at `+0x96C`. When that unit has a character component at
`+0xB4C` and no player visible-item path, `CGUnit_C_ApplyCreatureDisplayItems @ 0x00730100` loops from **0x00730207** (head **0x00730210**,
call **0x00730227**):

```
uVar3 = 0x20; i = 0;
do {
  id = *(uint*)(extra + uVar3);
  if (id != 0) CCharacterComponent_SetItemByDisplay(i, id, 0);  // 0x004F2830
  uVar3 += 4; i += 1;
} while (uVar3 < 0x4C);
```

The identical loop is in the creature-cached packet handler `FUN_00730290` (init **0x007303F6**, head
**0x00730400**, call **0x00730417**, `CMP EDI,0x4C` at 0x00730422).
So the 11 ids at `CreatureDisplayInfoExtra +0x20` are component slots 0..10 in order: head, shoulder,
shirt, chest, belt, legs, feet, wrist, hands, tabard, cape (the client's component-slot array at +0x428).
`0x004F2830` ignores id 0, copies the ItemDisplayInfo record with `0x004CFD90`, and passes it to
`CCharacterComponent_SetItem` 0x004F2640, so an NPC head id takes the same helm-model and
HelmetGeosetVisData path as a player's (see "Equipment" below).

A real row: `CreatureDisplayInfo` id 1278 -> extra id 46 (Scourge male): NPCItemDisplay0 15911, bake
`CreatureDisplayExtra-00046.blp`. ItemDisplayInfo 15911 has model `Helm_Robe_C_01.mdx`, texture
`Helm_Robe_C_01Purple`, and helmet vis ids 265/265. The model and texture exist in the client MPQs as
`Item\ObjectComponents\Head\Helm_Robe_C_01_ScM.m2` and `...\Helm_Robe_C_01Purple.blp`.

In `0x004F2640` component slots 2..9 run the body-region handlers (`g_itemRegionHandlers`) only while
component `+0x3C` bit 0 is clear; `0x0071D010` sets that bit when the extra row has a bake name, so a baked NPC's
shirt/chest/belt/legs/feet/wrist/hands/tabard put **no** texture layers on the body, and region 1's layer mask
stays 0 for `0x004ED900`'s sleeve test (the shirt's sleeves win). Slot 3 still copies `ItemDisplayInfo` flag 0x4
into component flag 0x20 before the region step. Geosets of all eleven slots apply either way (`0x004EFED0`).

Then, for every unit that is not `TYPEMASK_PLAYER` (`*(this+8)+8` bit 4, OBJECT_FIELD_TYPE; a player takes
`Player_ApplyVisibleItems` instead), `0x00730100` calls `Player_RefreshWeaponSlot(0..2)`, with or without a
character component, so monsters get their virtual weapons on the model itself (T-0551).

openwow (T-0551): `CharacterLibrary::creature(display, virtualWeapons, sheathState)` applies all eleven ids
through the player dressing path; with a bake name the body layers are skipped (`Dressed::baked`, also in the
sleeve test) and the baked texture replaces the body. A real row for the other slots: display 16024 -> extra 11015
(human male, baked): shoulders 52736 (`L/RShoulder_Robe_RaidMage_G_01.mdx` on points 6/5) and cape 53263
(`Cape_Robe_Sunwell_D_02Purple`). Tests: `tests/character_test.cpp` "NPCItemDisplay shoulders and cape" and
"a creature's virtual weapons".

### Creature virtual weapons (T-0551)
- `UNIT_VIRTUAL_ITEM_SLOT_ID` (0x38, three dwords: main hand, off hand, ranged) are item entries. `CGUnit_C_Ctor`
  0x0073F660 and the field callback `0x00728E20 -> 0x00725010` resolve them through **Item.dbc only** (never the
  item cache): the display id goes to unit `+0x998 + 4*slot`, an 8-byte record (class, subclass, sound override,
  material, inventory type, sheathe type) to `+0x9A4 + 8*slot`.
- The creature's record getter `0x0071F440` (CGUnit_C vtable +0x12C) returns no record for the main hand while
  disarmed with a class-2 main hand, for the off hand on the same disarm edge as 0x0072DBC0 or on
  `UNIT_FIELD_FLAGS_2` 0x80, and for the ranged slot on `UNIT_FIELD_FLAGS_2` 0x400.
- `Player_RefreshWeaponSlot` returns at once when `CreatureModelData` flag 0x10 is set (the record at unit
  `+0x970`, `+4`): wolves, tigers, bears and 36 other models never show weapons.
- openwow: `LookResolver::virtualEquipment` builds the `Equipment` from Item.dbc and the unit flags (clearing the
  ranged slot on 0x400); `Look::sheathState` is byte 0 of `UNIT_FIELD_BYTES_2` for creatures too;
  `CharacterLibrary::creature` drops the weapons for model flag 0x10 and otherwise hands them to
  `equipmentModels`, which applies the disarm and two-hander rules below.
- **Live check (T-0629, 2026-12-08):** the original under Wine and ours (`openwow --size 1920x1200`, Owcastbar) at
  the same `.go xyz` spots in Northshire. Deputy Willem (display 2072, extra 675: helm, shoulders, tabard, sword
  1896) and Northshire Guard 79926 (display 3167: the same plus shield 143 and crossbow 2551) look the same in both:
  plumed helm, shoulder pads, tabard, sword drawn in the right hand, shield on the left arm, and no crossbow at
  sheath state 1. Kobold Vermin (display 10913, Kobold.mdx, no extra row) holds its staff 5276 in both. Not
  checked: a player's off hand beside a two-hander (setting up Titan's Grip on Owshield stalled: the server never
  answered the equip, the cursor kept the item).

## Equipment (T-0056)
Implementation: `src/world/src/equipment.cpp`, used by `CharacterLibrary::character(appearance, equipment)`.

**Slots.** `CCharacterComponent` keeps one ItemDisplayInfo id per *component slot* in an array at +0x428:
0 head, 1 shoulder, 2 shirt, 3 chest, 4 belt, 5 legs, 6 feet, 7 wrist, 8 hands, 9 tabard, 10 cape, 11 (an
attachment-only slot). `FUN_004EE6D0` maps the protocol's equipment slots onto them: 0→head, 2→shoulder,
3→shirt, 4→chest, 5→belt, 6→legs, 7→feet, 8→wrist, 9→hands, 14→cape, 18→tabard; neck, rings, trinkets and
weapons have none. ItemDisplayInfo records are 25 dwords (`FUN_004CFD90` copies 100 bytes): geoset groups
@28/32/36, region textures @60.

**Body textures.** Each body region has 7 item layers (component +0x1D0 handles, +0x1EC display ids,
stride 0x3C), composited from layer 0 up (`FUN_004ED6D0`) over the skin. Eight region handlers, installed by
`CCharacterComponent_Initialize` (0x004F1A20) in the table at 0x00B6B80C, take the layer from the table at
0x009F6A00 (10 ints per component slot; -1 = none):

| Slot | ArmUpper | ArmLower | Hand | TorsoUpper | TorsoLower | LegUpper | LegLower | Foot |
|---|---|---|---|---|---|---|---|---|
| shirt | 0 | 0 | | 0 | 0 | | | |
| chest | 1 | 1 | | 1 | 1 | 1 | 1 | |
| belt | | | | | 5 | 2 | | |
| legs | | | | | | 0 | 0 | |
| feet | | | | | | | 2 | 0 |
| wrist | | 2 | | | | | | |
| hands | | 3 | 0 | | | | | |
| tabard | | | | 4 | 4 | | | |

Exceptions (`FUN_004EFFA0`): ArmLower - a chest / gloves with geoset group 0 takes layer 5 / 6. LegLower - a
chest with group 2 (robe) takes 4; legs with group 2 take 4, or 3 when the chest is a robe too; boots with
group 0 take 3. Foot is skipped while component flag 0x10 is set (below).

**Geosets** (`FUN_004ED900`; `FUN_0082C7C0(min, max, show)` shows/hides a range of skin section ids; the
customisation defaults per group are at +0x144). With g = an item's geoset groups:
- hands g0 → 401+g0; otherwise chest g0 → 801+g0 (sleeves); shirt g0 → 801+g0 only when no other item has an
  ArmLower texture (region 1, layers 1..6).
- robe: chest g2, else legs g2 → hide 501-599, 901-999, 1100-1199, 1300-1399; show 1301+g2.
- otherwise boots g0 → 501+g0 and 901; else legs g1 → 901+g1 (901 without); tabard g0 → 1201+g0.
- unless the chest is a robe: shirt g1 → 1001+g1 (no tabard); legs g0 → 1101+g0 (g0 ≥ 3 hides 13xx;
  skipped for g0 < 3 under a tabard).
- cape g0 → 1501+g0; belt g0 → 1801+g0.
- Component flags 0x20 and 0x40 change some of this (below).

**Component flags** (`CCharacterComponent` +8; T-0078). Bits 0x1/0x4/0x8 are dirty/rebuild state.
- **0x10, bare feet:** `0x004F24D0` (the model's setup from the customisation, called by the glue, the world's
  players, corpses and the dressing room) copies ChrRaces flag **0x2** into it: Tauren, Troll and Draenei in 12340.
  `FUN_004EFFA0` then removes the Foot region's texture instead of adding it: boots dress the leg but not the foot.
- **0x20, the chest hides the legs:** `CCharacterComponent_SetItem` (`0x004F2640`) sets it, for component slot 3
  (chest) only, to the chest's ItemDisplayInfo flags (@40) bit **0x4** (15 rows in 12340); `RemoveSlotItem`
  clears it. Under it `FUN_004ED900` skips the legs' robe (g2), takes the plain kneepads (901) instead of 901+g1,
  and skips the trousers (1101+g0).
- **0x40:** `FUN_004ED900` shows 1201 and, without a robe from the chest or the legs, 1202; `0x006DB510` (the
  player's tabard, equipment slot 18) does not apply the tabard item while it is set. Only clears were found:
  `0x004F24D0` and `0x004EC510`, which `0x006DB5F0` calls (the tabard frame's close `0x00598EC0`, and
  GameUI_EnterWorld) before reapplying the equipped tabard. No setter in the binary (searched for every `or`/`xor`
  of 0x40 into a +8 field); ours keeps it clear.

**Which display a player's visible item has** (T-0078). The PLAYER_VISIBLE_ITEM_n_ENTRYID callback (`0x006E1E10`,
slot 0..18) and the model build (`0x006E09E0`) apply a slot with `0x006E08C0`, which reads the entry through
`0x00758E50` (display id), `0x00758DD0` (inventory type) and `0x00758F50` (sheath type): each asks the item
DBCache (`0x0067CA30`, record +0x10 display, +0x28 inventory type, +0x198 sheath) and, on a miss, takes Item.dbc's
row (+0x14, +0x18, +0x1C). The miss queues CMSG_ITEM_QUERY_SINGLE with the callback `0x005EEB70`, which does
nothing: the answer redraws nothing by itself; the slot reads the record the next time it is applied. Ours:
`app::LookResolver::visibleEquipment`; the presenter reads a look again on any update of the object's fields, and
`LookResolver::keepAppliedItems` keeps each slot whose entry did not change as it was applied. Checked 2026-11-17 with
two openwow clients: Owdk wearing entry 17 (Martin Fury, a shirt; the only equippable item of the server's
item_template that Item.dbc lacks) was drawn by Owbot with the cache's display 7016, without it after
`PickupInventoryItem(4) PutItemInBackpack()`, and with 7016 again after equipping it back.
Weapons (15, 16, 17) and the tabard (18, `0x006DB510`: guild emblem textures through `0x004EC1C0` when its
ItemDisplayInfo flag 0x1 is set) take their own paths there.

**Cape** texture (type 2): `"Item\ObjectComponents\Cape\" + modelTexture[0]` (`FUN_004F21E0`).

**Item models** hang on M2 attachment points (header 0xF0: 40-byte records `id, bone, u16, position, M2Track`;
lookup by id at 0xF8), attached with `FUN_004EAA70(model, point, modelPath, texturePath, ...)`; their texture
is texture type 2.
- Helm (point 11): `Item\ObjectComponents\Head\<model 0 without extension>_<ChrRaces clientPrefix><M|F>.mdx`
  (`FUN_004E7800`), texture `Head\<model texture 0>.blp` (`FUN_004EF0D0`). Then `HelmetGeosetVisData`
  id = ItemDisplayInfo @52 + gender × 4; its seven fields are bitmasks by race id: hide hair (hair → 1, the
  scalp cap), facial groups 1/2/3 (→ x01), ears (→ 701), groups 16/17 (→ x01).
- Shoulders (`FUN_004EF4B0`, attached by `FUN_004EF840`): model 0 + texture 0 on point **6**, model 1 +
  texture 1 on point **5**, under `Shoulder\`.
- Weapons (`FUN_004EACD0` 0x004EACD0, `Weapon\`; a shield uses `Shield\` and point 0). In hand: main hand point 1,
  off hand 2. Sheathed, by sheathe type (the visible item's `+5`, from the item cache via 0x00758F50, else
  Item.dbc `+0x1C`): main hand 1→26, 2→30, 3→32, 4→28; off hand 1→27, 2→31, 3→33, 4→28; any other type (0, 7, …)
  gives −1, which `FUN_008273D0` cannot find on a loaded model, so nothing is attached (a sheathed torch or
  blacksmith hammer vanishes). A shield keeps `Shield\` when sheathed and takes the off-hand table (type 4 → 28).
  Slot 17 uses the off-hand branch unless `param_7` is set, which `Player_RefreshRangedWeapon` 0x0072B7F0 and
  `Player_RefreshWeaponSlot` 0x0072DBC0 compute as inventory type **25 (thrown) or 26 (guns, crossbows, wands)**;
  those take the main-hand branch (hand 1; 26/30/32/28). A **bow (inventory type 15) is held in hand 2**. (T-0076's
  "a bow or gun in hand hangs on point 1" was wrong for bows, T-0550.)
- **Sheath state** (`UNIT_FIELD_BYTES_2` byte 0, unit-field block `+0x1D0`): 0 sheathed, 1 melee drawn, 2 ranged
  drawn. `CGUnit_C_Ctor` 0x0073F660 copies the byte into `CGUnit_C +0x2D7`; the field callback at `0x00741D00`
  (`0x00737AA0`) sends it through `0x00736D30`, which sets `+0x2D7` and calls the weapon refresh `0x0072DBC0`
  (slots 15/16/17 through `Player_ApplyVisibleItem` 0x006E08C0). The client's field block starts after
  the six object dwords, so update-field index `0x7A` maps to `0x7A*4 - 0x18 = 0x1D0` (byte 1 `+0x1D1` is PvP,
  byte 3 `+0x1D3` the shapeshift form).
- **What a refresh draws** (`Player_RefreshWeaponSlot` 0x0072DBC0, T-0550/T-0602): for the main and off hand
  "sheathed" is `state == 0`, or true at state 2. The ranged slot at state 0/1 only clears hand point 2
  (`FUN_004EB070(model, 0x11, 0, 0)`): **no ranged weapon is shown unless it is drawn**; at state 2
  `0x0072B7F0(sheathed = 0)` detaches points 1/2/0 and draws it in its hand, never as a shield.
  The disarm and two-hander checks are reimplemented in `equipmentModels` (T-0602): `UNIT_FIELD_FLAGS` 0x200000
  hides a main-hand weapon (class 2); it also hides an off-hand weapon if the main slot is not class 2. The off hand
  is hidden by `UNIT_FIELD_FLAGS_2` 0x80 or behind a main-hand class 2 subclass 1/5/6/8/10/12/17/20 item. The
  two-hander check runs only when `*(this+8)+8` bit 4 is clear: that is OBJECT_FIELD_TYPE's TYPEMASK_PLAYER
  (the same test picks `Player_ApplyVisibleItems` in 0x00730100 and the player-only `0x006E1290` call at the end of
  0x0072DBC0), so **a player's off hand is never hidden behind a two-hander**, a creature's is (T-0551;
  `Equipment::player`). The off hand's
  state override while an unarmed or weaponless combat animation plays is in "The stored sheath state" below
  (T-0601). Still not reimplemented: the ranged weapon put on its sheath point by `0x00731F40` on a 2 → 1 change (it
  stays there until the next refresh of slot 17).
- **openwow:** `LookResolver::visibleEquipment` reads the item entry of every visible slot, including 17, and
  `Look::sheathState` carries byte 0 (T-0076). `equipmentModels` places every case above as a fresh refresh
  leaves it (T-0550): tested with real Item.dbc rows in `tests/character_test.cpp` ("sheathed weapons hang on
  the client's points by sheathe type"), whose points all exist on `HumanMale.m2`.

### The stored sheath state (T-0601)

The client draws from its own `CGUnit_C +0x2D7` (byte `+0xB5C`; the old one in `+0x2D6`), not from the field.
`CGUnit_C_SetSheathState 0x00736D30(state, animate, fromServer)` first passes the state through the override
(`0x00721ED0`: the **current animation**, against the unarmed list 16/20/25/117/118 at `0x0071D450`, or the combat
list at `0x0071D590` with an empty main hand; then `Unit_AdjustSheathForAnim 0x00715D00` by what the hands hold),
stores it when it differs, and for the active player with fromServer 0 sends `CMSG_SETSHEATHED` (0x1E0). The
refresh after it reads `+0x2D7` for the main hand and the ranged slot; only slot 1 at a state other than 2 goes
through `0x00715D00` again (`0x0072DBC0`), which is idempotent, so the off hand differs from the stored state only
when it is refreshed alone (an item change) while an override animation plays.

The current animation (`CGUnit_C_CurrentAnimation 0x00717260`, inlined) is the animation on the unit's **key bone**
(`+0xB84`, 4 = SpineLow for characters), else on bone 0: `CGUnit_C_PlayAnimation 0x007385C0` can play an animation
on the upper body alone. EmoteEat (0x3D) of an unmounted unit always goes there (`0x00738B84`): the potion's eating
plays from the waist up while the legs keep ReadyUnarmed/AttackUnarmed, for the sequence's length (2.6 s), and the
key bone reads -1 again when it ends (the end callback `0x0073BBD0` with the key bone runs `0x00737BD0`).

Who calls SetSheathState (state; all animate 1, fromServer 0 unless said):
- the field callback `CGUnit_C_OnSheathStateChanged 0x00737AA0` (field byte, fromServer 1);
- `FUN_00738180`, the last call of every PlayAnimation start (`keepWeapons` = flags & 0x20): over the current
  animation's AnimationData row: WeaponFlags 4 → 0 unless kept; at stored 2: (a remote unit: 2, no-op) unless the
  animation is 0x69/0x6A/0x70 or a ranged behaviour (`0x0071D2E0`), 0x10 → 0, 0x20 → 1; casting (`+0xA60`): 0 unless
  the spell has SPELL_ATTR0_DO_NOT_SHEATH 0x40000, and nothing else; a melee target (`+0xA20/+0xA24`) and a combat
  animation (`0x0071D590`, ReadyUnarmed 25 not among them) → 1; 0x10 → 0 unless kept, 0x20 → 1; a melee target → 1;
  another unit whose stored state differs from its field → the field; (aura-state kits, `+0xA30 0x10000`);
- `NetClient_HandleCombat 0x00756800` on SMSG_ATTACKERSTATEUPDATE when the attacker's `+0xB5C` is not 1 → 1, then
  `CGUnit_C_PlayMeleeSwingAnimation 0x00755130` → PlayAnimation → `FUN_00738180` in the same frame;
- `SendAttackSwing 0x006E2610` → 1 after CMSG_ATTACKSWING; the kit's weapon effects `0x0073A6C0` → 0 (before the
  kit's animation `0x0073B140`; fromServer 0, so **our own sends CMSG_SETSHEATHED**); the precast kit `0x007FA2E0`
  and `0x0073B140` → 2 for a spell with Attributes & 2; `DoTextEmote 0x006DD9E0` → 0; `OnStandStateChanged
  0x0073F060` → 0; the fishing bobber `0x0073A520` → 1; `OnModelAnimationEnd 0x0073BBD0` → `+0x2D6` after an emote
  chain (`+0xA38 & 0x8000`, set only by `0x0073ADC0`); ToggleSheath `0x006E23A0`.

A shield-only warrior's potion mid-fight (live, 2026-12-08, `.re-cache/t0601/orig7.txt`, Owshield auto-attacking a
training dummy, `.cast 439` three times): the kit sheathe's 0 is overridden to 1 (the current animation is 16 or
25); EmoteEat's start stores 0; every start and swing under the emote stores 0 again (the key bone reads 61, flags
0x10, no override); 0.4 s after the emote ends, the next ReadyUnarmed start's 0 is overridden to 1. The shield sits
on the back for the ~3 s of the emote, then is in hand again.

**openwow** (`ObjectPresenter::applySheath/setSheathState/driveSheath`, `world::sheathAnimOverride`,
`adjustSheathForAnimation`, `animationSheathState`): per unit the stored state, primed from the field at first
sight; a field change, the kit sheathe, each swing (`swingsOf`, our `attackSwingsSent`) and each animation start
(`UnitAnimator::starts`, counted for the upper body's too) go through the client's paths; a change swaps the held
items in place (`World::setUnitAttachments`) and our own change sends CMSG_SETSHEATHED. The upper body:
`UnitAnimator::playUpper` / `M2Renderer::playUnitUpperAnimation` (bones under key bone 4 on their own sequence,
`BoneLayer`), started by `SpellVisuals::startKit` for EmoteEat; `unitAnimationBehavior` and `unitAnimationStart`
read the key bone's animation. Since T-0630/T-0631/T-0632 (log `.agentwork/log/2026-12-08-1100-claude-opus-5.5-T-0632.md`):
swings start from SMSG_ATTACKERSTATEUPDATE (`Session::takeMeleeSwings`), so their own start is read like any other;
PlayAnimation's split is docs/re/unit-animation.md; the other callers are modelled: a queue of SheathCalls per unit
(`m_sheathCalls`) fed by the precast kit, the stand state (`takeStandStatesAsked`, the at-once rule after
CMSG_STANDSTATECHANGE), DoTextEmote (`takeSelfSheath`, with `0x004F5410`'s guards), ToggleSheath (the Lua function,
its guards and the animated change: 0x59/0x5A on key bones 3/2 via `0x00736B60`, the swap at the `$SHR`/`$SHL` events
`0x00732500`, a second draw chained at the key bone end `0x00737BD0`), the fishing bobber `0x0073A520`, the emote
chain (`EmoteChain`: `0x0071A260` sets it from the quest and gossip packets, `0x0073ADC0` steps it, `0x0073BBD0`
restores `+0x2D6` at the next whole-model end) and the aura-state kits (`0x00720400`/`0x00726090`, `+0xA30` 0x10000
allowed, 0x4000 shown, 0x2000 any; `world::animationAuraStateKits`). Not modelled: the fishing line itself
(`0x007221D0` / `0x006F9D70`), the upper body's cross-fade. Live comparisons: the same sequence for all three potions
(log `.agentwork/log/2026-12-02-1244-claude-opus-5.5-T-0601.md`).

Verified against the original's character select (Owbot): the rogue starting gear (shirt 9906, legs 9913,
feet 9915, daggers 6442 in both hands), and with a hood (15339), shoulders (20715) and a cape (23061) added
by GM: same models in the same places, the hood hiding the hair, the same short cape seen from behind.

## Loading a unit's model (T-0398)

The original loads an object's model asynchronously and handles it only once it is in. `0x00717910`
(`CGObject_C_SetModel`, a guess) stores the CM2Model at object `+0x98C` and, for a non-null model, sets its
loaded callback with `0x008251B0` (`CM2Model_SetLoadedCallback`: function at model `+0x20`, argument at `+0x24`)
to `0x00743110`, which calls the object's vtable slot `+0x80` with the model. For units and players that slot is
`CGUnit_C_OnModelLoaded` (`0x0073E840`; CGUnit_C vtable `0x00A34D90`, CGPlayer_C `0x00A326C8`), which reads the
model's key bones (docs/re/unit-motion.md). `0x00824F00` (`CM2Model_IsLoaded`) tests model `+0x10` bit 0 and can
start the load. Not checked: what the original draws for the object before the callback (nothing is assumed;
openwow draws nothing), and how many loads complete per frame.

openwow: `ObjectPresenter::sync` asks `World::requestUnit` for each new look; a worker thread prepares the model,
the attached item models, every texture and the composited body (`prepareLook`), and `World::takeUnit` adds the
unit on the first frame after, so the main thread only uploads. A look that changes or an object that leaves
cancels the request (`World::cancelUnit`).

## A unit's display changing (T-0474)

Shapeshifts (druid forms), morphs and the night elf ghost's wisp are a new `UNIT_FIELD_DISPLAYID`; the client rebuilds
the unit's model from it. The unit update-field callbacks are registered in `0x00741D00` (`0x004D5BA0`: type index
3, the field's byte offset within the unit block, its size): `DISPLAYID` (byte `0xF4`) calls `0x00716860`, which
calls vtable `+0x1C` (`0x0073E410`, the same for CGUnit_C and CGPlayer_C). Unless forced, that rebuilds only when
`0x0072A480` says the display differs from the one built in its model, its extra info or its sound; it then resolves
the display (`CGUnit_C_ResolveDisplay`), creates the model from vtable `+0x60`'s path (`0x00717B20`: the
CreatureModelData path, `Spells\ErrorCube.mdx` without one), keeps the current animation and takes the collision size
from the new model data. `NATIVEDISPLAYID` has no callback. A player whose display is its native one is drawn as its
character (race, customisation, visible items); any other display is drawn as that creature (`LookResolver::unitLook`).

openwow: other units relook on any field change (`ObjectPresenter::syncObject`). Our own unit is built by
`Scene::load` from the character list; `ObjectPresenter::syncSelf` reads our look the same way and, when it draws
otherwise (a form, a morph, other visible items), loads the new model on the worker and `Scene::replacePlayerUnit`
swaps it in with its scale, collision size, attack animations and the ghost look. Differences: the old model stays
drawn until the new one has loaded (what the original draws meanwhile is not checked), and visible-item changes
rebuild the whole model where the client re-applies the slot (`0x006E1E10`). Checked on 2026-11-18 against the original (Wine,
hooked, captures) both ways: the original playing Owdruid (night elf druid, owtest) through cat, bear and travel form
and back, watched by openwow as Owshield, and openwow playing Owdruid watched by the original as Owshield; each form
drew the same model (dark blue panther, bear, cheetah) in both clients, mover and observer. Not compared: the
original's smoke kit at the moment of the shift.
