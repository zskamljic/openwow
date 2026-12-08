#pragma once

// How worn items change a character: textures composited into body regions, geoset changes
// (sleeves, gloves, boots, robes, ...) and the cape texture. Ported from the client's
// CCharacterComponent (docs/re/character.md, "Equipment"): the geoset rules from FUN_004ED900,
// the per-region layer table at 0x009F6A00 with the exceptions in FUN_004EFFA0, and the texture
// paths from CCharacterComponent_ItemTexturePath (0x004E6FB0).
//
// Helm, shoulder and weapon models hang on M2 attachment points (equipmentModels).

#include "ow/world/appearance.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::world {

struct BodyLayer;

// Equipment slots as the protocol numbers them (CHAR_ENUM, PLAYER_VISIBLE_ITEM_n).
enum class EquipmentSlot : std::uint8_t {
    Head,
    Neck,
    Shoulders,
    Shirt,
    Chest,
    Waist,
    Legs,
    Feet,
    Wrists,
    Hands,
    Finger1,
    Finger2,
    Trinket1,
    Trinket2,
    Back,
    MainHand,
    OffHand,
    Ranged,
    Tabard,
};
inline constexpr std::size_t kEquipmentSlots = 19;

// ItemDisplayInfo.dbc display id worn in each equipment slot (0 = nothing).
struct Equipment {
    std::array<std::uint32_t, kEquipmentSlots> displayIds{};
    std::array<std::uint8_t, kEquipmentSlots> inventoryTypes{}; // 14 = shield (off hand)
    // The item's class and subclass (Item.dbc +4/+8, the item cache record's +4/+8): the client reads
    // these as bytes through its visible-item struct (0x00758D30/0x00758D80) when it chooses a melee
    // swing animation (0x00755130). 0 means the slot has no item record (T-0459).
    std::array<std::uint8_t, kEquipmentSlots> itemClasses{}, itemSubclasses{};
    // Item.dbc sheathe type (@28), or the item cache record's @0x198 (0x00758F50): the client reads it for every
    // visible item, including the ranged slot (17), and passes it to the weapon attachment (0x004EACD0).
    std::array<std::uint8_t, kEquipmentSlots> sheatheTypes{};
    // The four bag slots (19..22); the last whose display has a model hangs on the back as the quiver or ammo
    // pouch (the character screen's, orig: 0x004E3CD0 -> 0x004F2640 component slot 11). Empty in the world.
    std::array<std::uint32_t, 4> bagDisplayIds{};
    // orig: Player_RefreshWeaponSlot 0x0072DBC0 (T-0602): UNIT_FIELD_FLAGS / _FLAGS_2, and OBJECT_FIELD_TYPE's
    // TYPEMASK_PLAYER (the field block at CGObject +8, dword 2, bit 4; T-0551).
    std::uint32_t unitFlags = 0;
    std::uint32_t unitFlags2 = 0;
    bool player = false;

    [[nodiscard]] std::uint32_t displayId(EquipmentSlot s) const { return displayIds[std::to_underlying(s)]; }
    [[nodiscard]] std::uint8_t inventoryType(EquipmentSlot s) const { return inventoryTypes[std::to_underlying(s)]; }
    [[nodiscard]] std::uint8_t itemClass(EquipmentSlot s) const { return itemClasses[std::to_underlying(s)]; }
    [[nodiscard]] std::uint8_t itemSubclass(EquipmentSlot s) const { return itemSubclasses[std::to_underlying(s)]; }
    [[nodiscard]] std::uint8_t sheatheType(EquipmentSlot s) const { return sheatheTypes[std::to_underlying(s)]; }

    bool operator==(const Equipment&) const = default;
};
inline constexpr std::uint8_t kInventoryTypeShield = 14;
inline constexpr std::uint8_t kInventoryTypeThrown = 25;
inline constexpr std::uint8_t kInventoryTypeRangedRight = 26; // guns, crossbows, wands

// The client's own slot order inside CCharacterComponent (its item array at +0x428).
enum class ComponentSlot : std::uint8_t { Head, Shoulder, Shirt, Chest, Belt, Legs, Feet, Wrist, Hands, Tabard, Cape };
inline constexpr std::size_t kComponentSlots = 11;

// orig: FUN_004EE6D0 - neck, rings, trinkets and weapons have no component slot.
std::optional<ComponentSlot> componentSlot(EquipmentSlot slot);

// The fields of an ItemDisplayInfo row the character component uses.
struct ItemDisplay {
    std::array<std::uint32_t, 3> geosetGroups{}; // @28, @32, @36
    std::array<std::string, 8> textures;         // @60: one name per body region ArmUpper..Foot
    std::array<std::string, 2> models;           // @4, @8: helm/shoulder/weapon model names
    std::array<std::string, 2> modelTextures;    // @12, @16: their textures (and the cape's)
    std::array<std::uint32_t, 2> helmetVis{};    // @52, @56: HelmetGeosetVisData id for male, female
    std::uint32_t flags = 0;                     // @40 (kItemDisplayHidesLegs)
};
// ItemDisplayInfo flag 0x4 on the chest: the legs' geosets are not used (no robe, kneepads or trousers from them).
// orig: CCharacterComponent_SetItem (0x004F2640) copies it into component flag 0x20 for component slot 3.
inline constexpr std::uint32_t kItemDisplayHidesLegs = 0x4;
// ChrRaces flag 0x2: the race wears no Foot texture (component flag 0x10, set by 0x004F24D0).
inline constexpr std::uint32_t kRaceBareFeet = 0x2;

// The items worn, by component slot (null = nothing). Non-owning.
struct Dressed {
    std::array<const ItemDisplay*, kComponentSlots> items{};
    bool bareFeet = false; // the race's kRaceBareFeet: boots put no texture on the Foot region
    // Baked NPC texture (CreatureDisplayInfoExtra::bakeName, CCharacterComponent +0x3c bit 0):
    // 0x004F2640 skips body-region compositing, so ArmLower layers 1..6 stay 0 in 0x004ED900.
    bool baked = false;

    const ItemDisplay*& operator[](ComponentSlot s) { return items[std::to_underlying(s)]; }
    const ItemDisplay* operator[](ComponentSlot s) const { return items[std::to_underlying(s)]; }
};

// orig: FUN_004ED900 (the item part; the defaults come from GeosetSelection::naked and the
// customisation). Component flag 0x20 is the chest's kItemDisplayHidesLegs. Flag 0x40 (show tabard geosets 1201,
// and 1202 without a robe; tabard items are then not applied, 0x006DB510) is taken as clear: only the tabard
// frame's close (0x00598EC0 -> 0x004EC510) and the model's setup (0x004F24D0) touch it, both clearing it; no setter
// was found (docs/re/character.md).
void applyEquipmentGeosets(GeosetSelection& geosets, const Dressed& dressed);

// A helm hides hair, facial hair and ears per race: HelmetGeosetVisData's seven race bitmasks (hair,
// facial groups 1/2/3, ears, groups 16/17) put those groups back to their minimal geoset.
// orig: FUN_004EF0D0, after attaching the helm.
void applyHelmGeosets(GeosetSelection& geosets, const std::array<std::uint32_t, 7>& raceMasks, std::uint8_t race);

// The item textures to composite over the skin, in drawing order (per region by the client's layer
// index). `gender` 0 male, 1 female: the unisex file is used when it exists, else the gendered one.
std::vector<BodyLayer> equipmentBodyLayers(const Dressed& dressed, std::uint8_t gender);

// Texture of the cape (texture type 2), empty without one.
std::string capeTexture(const Dressed& dressed);

// M2 attachment point ids (the M2 attachment table's `id`; wowdev names). The sheathed points by sheathe type
// are in docs/re/character.md (orig: FUN_004EACD0 0x004EACD0, FUN_004EB070 0x004EB070).
enum class AttachmentPoint : std::uint8_t {
    Shield = 0,
    HandRight = 1, // main hand
    HandLeft = 2,  // off hand
    ShoulderRight = 5,
    ShoulderLeft = 6,
    Helm = 11,
    Quiver = 26,           // orig: 0x004EF3B0
    SheathMainHand = 26,   // sheathe type 1, main-hand branch (back)
    SheathOffHand = 27,    // sheathe type 1, off-hand branch
    SheathShield = 28,     // sheathe type 4, both branches
    LargeWeaponLeft = 30,  // sheathe type 2, main-hand branch
    LargeWeaponRight = 31, // sheathe type 2, off-hand branch
    HipWeaponLeft = 32,    // sheathe type 3, main-hand branch
    HipWeaponRight = 33,   // sheathe type 3, off-hand branch
};

// A model hung on the character: M2 attachment point, model path, its texture (type 2).
struct ItemModel {
    AttachmentPoint attachment = AttachmentPoint::Shield;
    std::string model;
    std::string texture;
};

// Weapons are not component slots: main hand, off hand (and whether that is a shield), the ranged slot.
// What each hand shows during an animated sheath change (CGUnit_C_SetSheathState 0x00736D30 with instant 0): the items
// move one hand at a time, at the arm animations' $SHR / $SHL events (0x00732500 -> 0x007310A0 for a melee slot,
// Player_RefreshRangedWeapon 0x0072B7F0 for the ranged one), so a hand can show what the stored state does not. A
// ranged weapon put away stays on its own sheath point (0x0072B7F0 with sheathed 1).
struct HandPose {
    bool mainDrawn = false;
    bool offDrawn = false;
    enum class Ranged : std::uint8_t {
        Hidden,
        Sheathed,
        Drawn,
    };
    Ranged ranged = Ranged::Hidden;
    bool operator==(const HandPose&) const = default;
};

struct HeldItems {
    const ItemDisplay* mainHand = nullptr;
    const ItemDisplay* offHand = nullptr;
    bool offHandIsShield = false;
    const ItemDisplay* ranged = nullptr;
    // Inventory type 25 (thrown) or 26 (gun, crossbow, wand): the ranged slot takes the main-hand branch of
    // 0x004EACD0 (`param_7`, 0x0072B7F0); a bow (15) and anything else takes the off-hand one.
    bool rangedInMainHandBranch = false;
    const ItemDisplay* quiver = nullptr; // a bag with a model (Equipment::bagDisplayIds)
    // UNIT_FIELD_BYTES_2 byte 0: 0 sheathed, 1 melee drawn, 2 ranged drawn (0x0073F660, 0x00736D30). 1 is the
    // character screen's: weapons in hand, no ranged weapon.
    std::uint8_t sheathState = 1;
    // The off hand's state when it differs: 0x0072DBC0 passes slot 1's through Unit_AdjustSheathForAnim 0x00715D00
    // while CGUnit_C_SheathAnimOverride 0x00721ED0 holds (offHandSheathState below). Read only below state 2.
    std::optional<std::uint8_t> offHandSheathState = std::nullopt;
    // During an animated change: what each hand shows instead of the states above.
    std::optional<HandPose> hands = std::nullopt;
    std::uint8_t mainHandSheatheType = 0; // Item.dbc @28 / item cache @0x198 (0x00758F50)
    std::uint8_t offHandSheatheType = 0;
    std::uint8_t rangedSheatheType = 0;
    // orig: Player_RefreshWeaponSlot 0x0072DBC0 hides weapons on disarm/2H (T-0602). Flags are
    // UNIT_FIELD_FLAGS / _FLAGS_2; main-hand class/subclass are the record's first bytes (class 2 = weapon).
    std::uint32_t unitFlags = 0;
    std::uint32_t unitFlags2 = 0;
    std::uint8_t mainHandClass = 0;
    std::uint8_t mainHandSubclass = 0;
    std::uint8_t offHandClass = 0;
    bool player = false; // TYPEMASK_PLAYER: a player's off hand is never hidden behind a two-hander
};

// The helm, shoulders (model 0 on the left point, model 1 on the right) and weapons in the hands
// (a shield on its own point) and the quiver on the back as the character select shows them. `racePrefix` is ChrRaces'
// client prefix ("Hu"). orig: helm path FUN_004E7800, shoulders FUN_004EF4B0/FUN_004EF840, quiver 0x004EF250/0x004EF3B0
// ("Quiver\\" + model 0 on point 26, its texture 0), weapons by the sheath state as a fresh refresh of the three
// weapon slots leaves them (Player_RefreshWeaponSlot 0x0072DBC0 -> FUN_004EACD0, docs/re/character.md).
std::vector<ItemModel> equipmentModels(const Dressed& dressed, const HeldItems& held, std::string_view racePrefix,
                                       std::uint8_t gender);

// orig: Anim_IsUnarmedCombat 0x0071D450: the BehaviorID (AnimationData +0x18; a missing row reads 0x1FA) is an
// unarmed attack, parry, ready or special (16, 20, 25, 117, 118).
[[nodiscard]] bool isUnarmedCombatBehavior(std::uint32_t behavior);
// orig: Anim_IsCombat 0x0071D590: the BehaviorID is on its list of attack, parry, ready and block animations.
[[nodiscard]] bool isCombatBehavior(std::uint32_t behavior);
// orig: CGUnit_C_SheathAnimOverride 0x00721ED0: the unit's current animation (CGUnit_C_CurrentAnimation's lookup,
// inlined; no loaded model reads -1, BehaviorID 0x1FA) is an unarmed combat one, or a combat one while the main hand
// holds nothing.
[[nodiscard]] bool sheathAnimOverride(std::uint32_t behavior, bool hasMainHand);
// orig: Unit_AdjustSheathForAnim 0x00715D00, from the main- and off-hand visible-item records (+0 class, +4
// inventory type; an empty slot has none): drawn (1) with nothing in the main hand and nothing or a held-in-off-hand
// item (23) in the off hand is sheathed (0); sheathed with a shield or a weapon (class 2) in either hand is drawn.
[[nodiscard]] std::uint8_t adjustSheathForAnimation(std::uint8_t state, const Equipment& equipment);

// orig: 0x0071D2E0: the BehaviorID of a ranged attack or ready animation (46, 49, 105..112).
[[nodiscard]] bool isRangedBehavior(std::uint32_t behavior);

// What FUN_00738180 0x00738180 reads at the end of CGUnit_C_PlayAnimation 0x007385C0, once the animation started.
struct AnimationSheath {
    std::int32_t animation = -1;                 // CGUnit_C_CurrentAnimation's (inline): -1 without a loaded model
    std::uint32_t behavior = 0x1FA;              // its AnimationData BehaviorID (+0x18)
    std::optional<std::uint32_t> weaponFlags;    // its AnimationData WeaponFlags (+8); nullopt without a row
    bool keepWeapons = false;                    // PlayAnimation's flag 0x20 (a kit's, 0x0073B140)
    std::uint8_t stored = 1;                     // CGUnit_C +0x2D7 (byte +0xB5C)
    bool activePlayer = false;                   // 0x004CEE50
    bool casting = false;                        // +0xA60: the spell it casts (Spell_C_HandleSpellStart 0x00806700)
    std::optional<std::uint32_t> castAttributes; // ... its Spell.dbc Attributes; nullopt without a record
    bool meleeTarget = false;                    // +0xA20/+0xA24: what its swing is on
    std::uint8_t field = 1;                      // UNIT_FIELD_BYTES_2 byte 0
};
// orig: FUN_00738180: the state it passes to CGUnit_C_SetSheathState 0x00736D30, nullopt when it calls none (or only
// one that changes nothing). WeaponFlags 4 sheathes (unless kept); with the ranged weapon drawn a non-ranged animation
// sheathes (0x10) or draws (0x20); a cast without SPELL_ATTR0_DO_NOT_SHEATH (0x40000) sheathes; a swing in a combat
// animation draws; then 0x10 sheathes (unless kept), 0x20 or a swing draws, and another unit falls back to its field.
[[nodiscard]] std::optional<std::uint8_t> animationSheathState(const AnimationSheath& a);
// orig: FUN_00738180's other half, the aura state kit gate (+0xA30 0x10000): false where it clears the bit (WeaponFlags
// 4 sheathing, a cast, a swing in a combat animation), true where it ends at rest (0x00726090(1): no draw or sheathe
// asked and the stored state already the field's, or the active player), nullopt where it leaves it.
[[nodiscard]] std::optional<bool> animationAuraStateKits(const AnimationSheath& a);

} // namespace ow::world
