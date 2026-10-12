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
`Item\TextureComponents\<Region>Texture\<name>_<M|F|U>.blp` (0x4E6FB0, region names @ 0xAC4680).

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
- The 11 NPCItemDisplay ids @32 are not applied yet (equipment geosets and attachments: T-0056).
