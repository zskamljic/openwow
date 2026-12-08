#include "ow/world/character.hpp"
#include "ow/world/equipment.hpp"

#include <doctest/doctest.h>

#include <utility>

using namespace ow::world;

namespace {

ItemDisplay item(std::array<std::uint32_t, 3> groups, std::array<std::string, 8> textures = {}) {
    ItemDisplay d;
    d.geosetGroups = groups;
    d.textures = std::move(textures);
    return d;
}

Dressed wearing(std::initializer_list<std::pair<ComponentSlot, const ItemDisplay*>> items) {
    Dressed d;
    for (const auto& [slot, it] : items) {
        d[slot] = it;
    }
    return d;
}

} // namespace

TEST_CASE("equipment: equipment slots map to the client's component slots") {
    CHECK(componentSlot(EquipmentSlot::Head) == ComponentSlot::Head);
    CHECK(componentSlot(EquipmentSlot::Shoulders) == ComponentSlot::Shoulder);
    CHECK(componentSlot(EquipmentSlot::Chest) == ComponentSlot::Chest);
    CHECK(componentSlot(EquipmentSlot::Hands) == ComponentSlot::Hands);
    CHECK(componentSlot(EquipmentSlot::Back) == ComponentSlot::Cape);
    CHECK(componentSlot(EquipmentSlot::Tabard) == ComponentSlot::Tabard);
    CHECK_FALSE(componentSlot(EquipmentSlot::Neck).has_value());     // neck
    CHECK_FALSE(componentSlot(EquipmentSlot::Finger1).has_value());  // finger
    CHECK_FALSE(componentSlot(EquipmentSlot::MainHand).has_value()); // main hand: an attachment, not a component
}

TEST_CASE("equipment: gloves, sleeves, boots and the plain kneepads") {
    const auto gloves = item({2, 0, 0});
    const auto chest = item({1, 0, 0}, {"", "ArmLow", "", "Torso"});
    const auto boots = item({3, 0, 0});
    auto g = GeosetSelection::naked();
    applyEquipmentGeosets(
        g, wearing({{ComponentSlot::Hands, &gloves}, {ComponentSlot::Chest, &chest}, {ComponentSlot::Feet, &boots}}));
    CHECK(g.values[4] == 3); // 401 + 2
    CHECK(g.values[8] == 1); // gloves win: the chest's sleeves are not shown
    CHECK(g.values[5] == 4); // 501 + 3
    CHECK(g.values[9] == 1); // 901: the plain kneepads with boots

    // Without gloves the chest's sleeves show.
    g = GeosetSelection::naked();
    applyEquipmentGeosets(g, wearing({{ComponentSlot::Chest, &chest}}));
    CHECK(g.values[8] == 2);
}

TEST_CASE("equipment: a robe hides boots, kneepads and trousers") {
    const auto robe = item({0, 0, 2});
    const auto legs = item({3, 1, 0});
    const auto boots = item({3, 0, 0});
    auto g = GeosetSelection::naked();
    applyEquipmentGeosets(
        g, wearing({{ComponentSlot::Chest, &robe}, {ComponentSlot::Legs, &legs}, {ComponentSlot::Feet, &boots}}));
    CHECK(g.values[13] == 3); // 1301 + 2
    CHECK(g.values[5] == 0);
    CHECK(g.values[9] == 0);
    CHECK(g.values[11] == 0); // a chest robe also skips the trousers
}

TEST_CASE("equipment: trousers, tabard, cape and belt") {
    const auto legs = item({1, 2, 0});
    const auto tabard = item({1, 0, 0});
    const auto cape = item({4, 0, 0});
    const auto belt = item({1, 0, 0});
    auto g = GeosetSelection::naked();
    applyEquipmentGeosets(
        g, wearing({{ComponentSlot::Legs, &legs}, {ComponentSlot::Cape, &cape}, {ComponentSlot::Belt, &belt}}));
    CHECK(g.values[9] == 3);  // 901 + 2 from the legs (no boots)
    CHECK(g.values[11] == 2); // 1101 + 1
    CHECK(g.values[15] == 5); // 1501 + 4
    CHECK(g.values[18] == 2); // 1801 + 1

    // With a tabard, trousers with a small group (< 3) are left out.
    g = GeosetSelection::naked();
    applyEquipmentGeosets(g, wearing({{ComponentSlot::Legs, &legs}, {ComponentSlot::Tabard, &tabard}}));
    CHECK(g.values[12] == 2);
    CHECK(g.values[11] == 1); // the default, not 1101 + 1
}

TEST_CASE("equipment: a chest flagged 0x4 leaves out the legs' geosets (component flag 0x20, 0x004ED900)") {
    auto chest = item({0, 0, 0});
    chest.flags = kItemDisplayHidesLegs;
    const auto robeLegs = item({1, 2, 1});
    auto g = GeosetSelection::naked();
    applyEquipmentGeosets(g, wearing({{ComponentSlot::Chest, &chest}, {ComponentSlot::Legs, &robeLegs}}));
    CHECK(g.values[13] == GeosetSelection::naked().values[13]); // no robe from the legs (1301 + 1 without the flag)
    CHECK(g.values[9] == 1);                                    // 901: the plain kneepads, not 901 + 2
    CHECK(g.values[11] == 1);                                   // the default trousers, not 1101 + 1

    // The same legs under an unflagged chest are a robe.
    chest.flags = 0;
    g = GeosetSelection::naked();
    applyEquipmentGeosets(g, wearing({{ComponentSlot::Chest, &chest}, {ComponentSlot::Legs, &robeLegs}}));
    CHECK(g.values[13] == 2);
    CHECK(g.values[11] == 2);
}

TEST_CASE("equipment: a bare-footed race wears no Foot texture (component flag 0x10, 0x004EFFA0)") {
    const auto boots = item({0, 0, 0}, {"", "", "", "", "", "", "BootLL", "BootFO"});
    auto dressed = wearing({{ComponentSlot::Feet, &boots}});
    const auto regions = [&] {
        std::vector<BodyRegion> out;
        for (const auto& l : equipmentBodyLayers(dressed, 0)) {
            REQUIRE(l.region.has_value());
            out.push_back(*l.region);
        }
        return out;
    };
    CHECK(regions() == std::vector{BodyRegion::Foot, BodyRegion::LegLower}); // by layer: Foot 0, LegLower 2
    dressed.bareFeet = true;
    CHECK(regions() == std::vector{BodyRegion::LegLower});
}

TEST_CASE("equipment: body texture layers follow the client's table and exceptions") {
    // Region order: ArmUpper, ArmLower, Hand, TorsoUpper, TorsoLower, LegUpper, LegLower, Foot.
    const auto shirt = item({0, 0, 0}, {"ShirtAU", "ShirtAL", "", "ShirtTU"});
    const auto gloves = item({1, 0, 0}, {"", "GloveAL", "GloveHA"});
    const auto chest = item({0, 0, 0}, {"", "ChestAL"});
    const auto layers = equipmentBodyLayers(
        wearing({{ComponentSlot::Shirt, &shirt}, {ComponentSlot::Hands, &gloves}, {ComponentSlot::Chest, &chest}}), 1);

    std::vector<std::string> armLower;
    for (const auto& l : layers) {
        if (l.region == BodyRegion::ArmLower) {
            armLower.push_back(l.texture);
        }
    }
    // shirt (0), chest (1), gloves with a geoset group (6 instead of 3): drawn in that order.
    REQUIRE(armLower.size() == 3);
    CHECK(armLower[0] == "Item\\TextureComponents\\ArmLowerTexture\\ShirtAL_U.blp");
    CHECK(armLower[1] == "Item\\TextureComponents\\ArmLowerTexture\\ChestAL_U.blp");
    CHECK(armLower[2] == "Item\\TextureComponents\\ArmLowerTexture\\GloveAL_U.blp");
    // Unisex first, then the gendered file.
    CHECK(layers.front().fallback.ends_with("_F.blp"));
}

TEST_CASE("equipment: the cape texture") {
    ItemDisplay cape;
    cape.modelTextures[0] = "Cape_Basic_01";
    CHECK(capeTexture(wearing({{ComponentSlot::Cape, &cape}})) == "Item\\ObjectComponents\\Cape\\Cape_Basic_01.blp");
    CHECK(capeTexture(Dressed{}).empty());
}

TEST_CASE("equipment: helm, shoulder and weapon models") {
    ItemDisplay helm;
    helm.models[0] = "Helm_Plate_A_01.mdx";
    helm.modelTextures[0] = "Helm_Plate_A_01Blue";
    ItemDisplay shoulders;
    shoulders.models = {"LShoulder_Plate_A_01.mdx", "RShoulder_Plate_A_01.mdx"};
    shoulders.modelTextures = {"Shoulder_Tex", "Shoulder_Tex"};
    ItemDisplay dagger;
    dagger.models[0] = "Knife_1H_Dagger_A_01.mdx";
    dagger.modelTextures[0] = "Knife_1H_Dagger_A_01Tex";
    ItemDisplay shield;
    shield.models[0] = "Shield_Round_A_01.mdx";

    const auto models = equipmentModels(wearing({{ComponentSlot::Head, &helm}, {ComponentSlot::Shoulder, &shoulders}}),
                                        {.mainHand = &dagger, .offHand = &shield, .offHandIsShield = true}, "Hu", 1);
    REQUIRE(models.size() == 5);
    CHECK(models[0].attachment == AttachmentPoint::Helm);
    CHECK(models[0].model == "Item\\ObjectComponents\\Head\\Helm_Plate_A_01_HuF.mdx");
    CHECK(models[0].texture == "Item\\ObjectComponents\\Head\\Helm_Plate_A_01Blue.blp");
    CHECK(models[1].attachment == AttachmentPoint::ShoulderLeft); // model 0 on the left shoulder point
    CHECK(models[1].model.ends_with("LShoulder_Plate_A_01.mdx"));
    CHECK(models[2].attachment == AttachmentPoint::ShoulderRight);
    CHECK(models[3].attachment == AttachmentPoint::HandRight); // main hand
    CHECK(models[3].model == "Item\\ObjectComponents\\Weapon\\Knife_1H_Dagger_A_01.mdx");
    CHECK(models[4].attachment == AttachmentPoint::Shield); // a shield
    CHECK(models[4].model.starts_with("Item\\ObjectComponents\\Shield\\"));
    CHECK(models[4].texture.empty());
}

// Worn Dagger (entry 2092, display 6442, sheathe type 3 in Item.dbc and the captured item query,
// tests/item_query_test.cpp). orig: FUN_004EACD0 slot 15, sheathe type 3 -> point 0x20 (32); the sheath
// state is UNIT_FIELD_BYTES_2 byte 0, 0 = sheathed (0x0073F660 / 0x00736D30 / 0x0072DBC0).
// NOLINTBEGIN(readability-trailing-comma) doctest's CHECK expansion of a string comparison
TEST_CASE("equipment: a sheathed Worn Dagger hangs on point 32") {
    ItemDisplay dagger;
    dagger.models[0] = "Knife_1H_Dagger_A_01.mdx";
    dagger.modelTextures[0] = "Knife_1H_Dagger_A_01Tex";
    HeldItems held{.mainHand = &dagger, .sheathState = 0, .mainHandSheatheType = 3};
    const auto sheathed = equipmentModels(Dressed(), held, "Hu", 0);
    REQUIRE(sheathed.size() == 1);
    CHECK(sheathed[0].attachment == AttachmentPoint::HipWeaponLeft);
    CHECK(std::to_underlying(sheathed[0].attachment) == 32);
    CHECK(sheathed[0].model == "Item\\ObjectComponents\\Weapon\\Knife_1H_Dagger_A_01.mdx");

    held.sheathState = 1; // melee drawn: the character screen's hand point 1
    CHECK(equipmentModels(Dressed(), held, "Hu", 0)[0].attachment == AttachmentPoint::HandRight);
}
// NOLINTEND(readability-trailing-comma)

namespace {

// A hand slot's visible-item record as 0x00715D00 reads it: +0 class, +4 inventory type.
void hold(Equipment& e, EquipmentSlot slot, std::uint8_t itemClass, std::uint8_t inventoryType) {
    e.itemClasses[std::to_underlying(slot)] = itemClass;
    e.inventoryTypes[std::to_underlying(slot)] = inventoryType;
}

} // namespace

// orig: Unit_AdjustSheathForAnim 0x00715D00, each branch. Classes and inventory types as Item.dbc gives them:
// 2 weapon, 4 armor; 13 one-hand, 14 shield, 21 main hand, 22 off hand, 23 held in off hand.
TEST_CASE("equipment: an unarmed combat animation's sheath override by what the hands hold") {
    const Equipment empty;
    // State 1 with nothing in the main hand and nothing, or a held-in-off-hand item, in the off hand: 0.
    CHECK(adjustSheathForAnimation(1, empty) == 0);
    Equipment orb;
    hold(orb, EquipmentSlot::OffHand, 4, 23);
    CHECK(adjustSheathForAnimation(1, orb) == 0);
    // ... a shield or an off-hand weapon, or any main hand, keeps 1.
    Equipment shield;
    hold(shield, EquipmentSlot::OffHand, 4, 14);
    CHECK(adjustSheathForAnimation(1, shield) == 1);
    Equipment offWeapon;
    hold(offWeapon, EquipmentSlot::OffHand, 2, 22);
    CHECK(adjustSheathForAnimation(1, offWeapon) == 1);
    Equipment fishingPole; // any main-hand record keeps it: here a fishing pole (class 2, two-hand 17)
    hold(fishingPole, EquipmentSlot::MainHand, 2, 17);
    CHECK(adjustSheathForAnimation(1, fishingPole) == 1);

    // State 0 with a shield in the off hand, or a weapon in either hand: 1.
    CHECK(adjustSheathForAnimation(0, shield) == 1);
    CHECK(adjustSheathForAnimation(0, offWeapon) == 1);
    Equipment sword;
    hold(sword, EquipmentSlot::MainHand, 2, 21);
    CHECK(adjustSheathForAnimation(0, sword) == 1);
    // ... nothing, a held-in-off-hand item or a main-hand item that is no weapon keep 0.
    CHECK(adjustSheathForAnimation(0, empty) == 0);
    CHECK(adjustSheathForAnimation(0, orb) == 0);
    Equipment armorMain;
    hold(armorMain, EquipmentSlot::MainHand, 4, 21);
    CHECK(adjustSheathForAnimation(0, armorMain) == 0);

    // State 2 (and anything else) is left alone.
    CHECK(adjustSheathForAnimation(2, empty) == 2);
    CHECK(adjustSheathForAnimation(2, shield) == 2);
}

// orig: CGUnit_C_SheathAnimOverride 0x00721ED0 with Anim_IsUnarmedCombat 0x0071D450 and Anim_IsCombat 0x0071D590.
TEST_CASE("equipment: the sheath override holds during unarmed combat, or combat with an empty main hand") {
    for (const std::uint32_t unarmed : {16U, 20U, 25U, 117U, 118U}) {
        CHECK(isUnarmedCombatBehavior(unarmed));
        CHECK(isCombatBehavior(unarmed) == (unarmed != 25)); // 0x0071D590 lists 16..24, not 25
        CHECK(sheathAnimOverride(unarmed, true));
        CHECK(sheathAnimOverride(unarmed, false));
    }
    for (const std::uint32_t combat : {10U, 17U, 24U, 30U, 36U, 57U, 85U, 95U, 170U, 179U, 212U}) {
        CHECK_FALSE(isUnarmedCombatBehavior(combat));
        CHECK(isCombatBehavior(combat));
        CHECK_FALSE(sheathAnimOverride(combat, true));
        CHECK(sheathAnimOverride(combat, false));
    }
    // Stand, Run, a missing AnimationData row (0x1FA, also no loaded model) and the ids next to the lists.
    for (const std::uint32_t other : {0U, 5U, 0x1FAU, 9U, 11U, 15U, 26U, 119U, 169U, 180U, 211U, 213U}) {
        CHECK_FALSE(isCombatBehavior(other));
        CHECK_FALSE(sheathAnimOverride(other, false));
    }
}

// orig: 0x0072DBC0: below state 2 the off hand (slot 1) reads its own state, the main hand +0x2D7; at state 2
// both are sheathed whatever the off hand's.
TEST_CASE("equipment: the off hand drawn by its own sheath state") {
    ItemDisplay sword;
    sword.models[0] = "Sword_1H_Short_A_01.mdx";
    ItemDisplay buckler;
    buckler.models[0] = "Buckler_Round_A_01.mdx";
    HeldItems held{
        .mainHand = &sword,
        .offHand = &buckler,
        .offHandIsShield = true,
        .sheathState = 0,
        .offHandSheathState = 1,
        .mainHandSheatheType = 3,
        .offHandSheatheType = 4,
    };
    auto models = equipmentModels(Dressed(), held, "Hu", 0);
    REQUIRE(models.size() == 2);
    CHECK(models[0].attachment == AttachmentPoint::HipWeaponLeft); // the main hand stays sheathed
    CHECK(models[1].attachment == AttachmentPoint::Shield);        // the shield in hand

    held.sheathState = 1;
    held.offHandSheathState = 0;
    models = equipmentModels(Dressed(), held, "Hu", 0);
    REQUIRE(models.size() == 2);
    CHECK(models[0].attachment == AttachmentPoint::HandRight);
    CHECK(models[1].attachment == AttachmentPoint::SheathShield);

    held.sheathState = 2;
    held.offHandSheathState = 1;
    models = equipmentModels(Dressed(), held, "Hu", 0);
    REQUIRE(models.size() == 2);
    CHECK(models[1].attachment == AttachmentPoint::SheathShield);
}

// orig: 0x004EF250 / 0x004EF3B0: "Item\ObjectComponents\Quiver\" + the display's model 0 on point 26, its texture 0.
// NOLINTBEGIN(readability-trailing-comma) doctest's CHECK expansion of a string comparison
TEST_CASE("equipment: a quiver hangs on the back") {
    ItemDisplay quiver;
    quiver.models[0] = "Quiver_A_01.mdx";
    quiver.modelTextures[0] = "Quiver_A_01Brown";
    HeldItems held;
    held.quiver = &quiver;
    const auto models = equipmentModels(Dressed(), held, "Or", 0);
    REQUIRE(models.size() == 1);
    CHECK(models[0].attachment == AttachmentPoint::Quiver);
    CHECK(std::to_underlying(models[0].attachment) == 26);
    CHECK(models[0].model == "Item\\ObjectComponents\\Quiver\\Quiver_A_01.mdx");
    CHECK(models[0].texture == "Item\\ObjectComponents\\Quiver\\Quiver_A_01Brown.blp");
}
// NOLINTEND(readability-trailing-comma)

TEST_CASE("equipment: a helm hides hair, facial hair and ears by race") {
    auto g = GeosetSelection::naked();
    g.hair = 5;
    g.values[1] = 3;
    // Human = race 1: masks hide the hair (bit 1) and the ears, not the facial groups.
    const std::array<std::uint32_t, 7> masks{1u << 1, 0, 0, 0, 1u << 1, 0, 0};
    applyHelmGeosets(g, masks, 1);
    CHECK(g.hair == 1);      // the scalp cap
    CHECK(g.values[1] == 3); // facial hair stays
    CHECK(g.values[7] == 1); // 701: ears hidden
    auto orc = GeosetSelection::naked();
    orc.hair = 5;
    applyHelmGeosets(orc, masks, 2); // a race whose bit is clear
    CHECK(orc.hair == 5);
}

TEST_CASE("equipment: the sheath state an animation's start stores (FUN_00738180)") {
    // Another unit's plain start of `animation` (as its own BehaviorID) with these WeaponFlags and stored state.
    const auto start = [](std::int32_t animation, std::uint32_t flags, std::uint8_t stored) {
        AnimationSheath a;
        a.animation = animation;
        a.behavior = static_cast<std::uint32_t>(animation);
        a.weaponFlags = flags;
        a.stored = stored;
        return a;
    };
    using State = std::optional<std::uint8_t>;
    // A potion mid-fight, as the original stores it (live trace of 2026-12-08, T-0601): EmoteEat (61, WeaponFlags
    // 0x10) on the key bone sheathes; a swing's start under it reads the emote and sheathes again. ReadyUnarmed (25,
    // WeaponFlags 0x10, not in Anim_IsCombat 0x0071D590's list) sheathes too, but it is an unarmed combat behaviour, so
    // CGUnit_C_SetSheathState's override (0x00721ED0 -> 0x00715D00) stores 1 for the shield-only warrior instead.
    auto eat = start(61, 0x10, 1);
    eat.meleeTarget = true;
    CHECK_EQ(animationSheathState(eat), State(0));
    CHECK_FALSE(sheathAnimOverride(61, false));
    auto ready = start(25, 0x10, 0);
    ready.meleeTarget = true;
    CHECK_EQ(animationSheathState(ready), State(0));
    CHECK(sheathAnimOverride(25, false));
    // Flag 0x20 draws; flag 4 and flag 0x10 sheathe unless the kit keeps the weapons (PlayAnimation flag 0x20).
    CHECK_EQ(animationSheathState(start(0, 0x20, 0)), State(1));
    CHECK_EQ(animationSheathState(start(0, 0x4, 1)), State(0));
    auto kept = start(0, 0x4, 1);
    kept.keepWeapons = true;
    kept.activePlayer = true;
    CHECK_EQ(animationSheathState(kept), std::nullopt);
    kept = start(61, 0x10, 1);
    kept.keepWeapons = true;
    kept.activePlayer = true;
    CHECK_EQ(animationSheathState(kept), std::nullopt);
    // A cast sheathes unless its spell has SPELL_ATTR0_DO_NOT_SHEATH (0x40000), and then nothing else is read.
    auto cast = start(25, 0x20, 1);
    cast.casting = true;
    cast.meleeTarget = true;
    cast.castAttributes = 0;
    CHECK_EQ(animationSheathState(cast), State(0));
    cast.castAttributes = 0x40000;
    CHECK_EQ(animationSheathState(cast), std::nullopt);
    // With the ranged weapon drawn (2): a non-ranged animation's 0x10 sheathes and 0x20 draws; 0x69 keeps it.
    CHECK_EQ(animationSheathState(start(0, 0x10, 2)), State(0));
    CHECK_EQ(animationSheathState(start(0, 0x20, 2)), State(1));
    CHECK_EQ(animationSheathState(start(0x69, 0x10, 2)), std::nullopt);
    // Nothing read: the active player keeps its state, another unit falls back to its field.
    auto plain = start(0, 0, 1);
    plain.field = 0;
    CHECK_EQ(animationSheathState(plain), State(0));
    plain.activePlayer = true;
    CHECK_EQ(animationSheathState(plain), std::nullopt);
    // A melee target with nothing else to read draws.
    auto swing = start(0, 0, 0);
    swing.meleeTarget = true;
    CHECK_EQ(animationSheathState(swing), State(1));
}

TEST_CASE("equipment: the aura state kit gate an animation's start sets (FUN_00738180, +0xA30 0x10000)") {
    const auto start = [](std::uint32_t flags, std::uint8_t stored, std::uint8_t field) {
        AnimationSheath a;
        a.animation = 0;
        a.behavior = 0;
        a.weaponFlags = flags;
        a.stored = stored;
        a.field = field;
        return a;
    };
    using Gate = std::optional<bool>;
    // At rest with the stored state the field's: 0x00726090(1).
    CHECK_EQ(animationAuraStateKits(start(0, 0, 0)), Gate(true));
    // Another unit whose stored state differs from its field: SetSheathState(field) and return, the bit stays.
    CHECK_EQ(animationAuraStateKits(start(0, 1, 0)), std::nullopt);
    // ... the active player ends at rest whatever its field.
    auto self = start(0, 1, 0);
    self.activePlayer = true;
    CHECK_EQ(animationAuraStateKits(self), Gate(true));
    // WeaponFlags 4 (unless kept), a cast, a swing in a combat animation: cleared.
    CHECK_EQ(animationAuraStateKits(start(0x4, 0, 0)), Gate(false));
    auto cast = start(0, 0, 0);
    cast.casting = true;
    CHECK_EQ(animationAuraStateKits(cast), Gate(false));
    auto swing = start(0, 1, 1);
    swing.meleeTarget = true;
    swing.behavior = 17; // Attack1H, in Anim_IsCombat's list
    CHECK_EQ(animationAuraStateKits(swing), Gate(false));
    // A melee target outside a combat animation, WeaponFlags 0x10 / 0x20, the ranged weapon drawn: left as it is.
    swing.behavior = 0;
    CHECK_EQ(animationAuraStateKits(swing), std::nullopt);
    CHECK_EQ(animationAuraStateKits(start(0x10, 0, 0)), std::nullopt);
    CHECK_EQ(animationAuraStateKits(start(0x20, 0, 0)), std::nullopt);
    CHECK_EQ(animationAuraStateKits(start(0, 2, 2)), std::nullopt);
}
