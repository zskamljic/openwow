// The item checks before a cast (T-0165, T-0257): totems, tool categories, reagents, the equipped item and its ammo,
// as 0x008091D0 and 0x008093D0 test them.

#include "test_env.hpp"

#include "ow/app/spell_rules.hpp"
#include "ow/net/spell.hpp"

#include <doctest/doctest.h>

using namespace ow::app;
namespace cr = ow::net::cast_result;

namespace {

constexpr std::uint32_t kRune = 17031; // Rune of Teleportation
constexpr std::int32_t kWeapon = 2;
constexpr std::uint32_t kDagger = 15, kSword = 7, kBow = 2;
const ItemRefusal kAllowed; // what value_or reads when nothing refuses

// What the checks refuse with, result 0 when nothing.
ItemRefusal refusal(const SpellInfo& spell, const CarriedItems& items) {
    const UnitState caster;
    return checkItems(spell, caster, items).value_or(kAllowed);
}

SpellInfo teleport() {
    SpellInfo s;
    s.reagents[0] = kRune;
    s.reagentCounts[0] = 1;
    return s;
}

SpellInfo needsWeapon(std::uint32_t subClassMask) {
    SpellInfo s;
    s.equippedItemClass = kWeapon;
    s.equippedItemSubClassMask = subClassMask;
    return s;
}

CarriedItems wearing(std::size_t slot, std::uint32_t subClass, bool broken = false) {
    CarriedItems items;
    items.worn[slot] = CarriedItems::Worn{.itemClass = kWeapon, .subClass = subClass, .broken = broken};
    return items;
}

} // namespace

TEST_CASE("item rules: reagents are counted across the backpack and the bags") {
    const UnitState me;
    CarriedItems items;
    const auto missing = checkItems(teleport(), me, items);
    REQUIRE(missing);
    CHECK(missing->result == cr::Reagents); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 53.
    CHECK(missing->arg1 == kRune);          // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 53.

    items.bags = {{.entry = kRune, .count = 1}};
    CHECK_FALSE(checkItems(teleport(), me, items));

    auto portal = teleport();
    portal.reagentCounts[0] = 2;
    CHECK(checkItems(portal, me, items));               // one is not two
    items.bags.push_back({.entry = kRune, .count = 1}); // ... but a second stack in another bag makes two
    CHECK_FALSE(checkItems(portal, me, items));
}

TEST_CASE("item rules: reagents are waived in an arena's preparation, and by our no-reagent-cost flags") {
    auto spell = teleport();
    CarriedItems items; // no rune
    UnitState preparing;
    preparing.flags = 0x20;                     // UNIT_FLAG_PREPARATION
    CHECK(checkItems(spell, preparing, items)); // only for AttributesEx5 0x2 spells
    spell.attributes[5] = 0x2;
    CHECK_FALSE(checkItems(spell, preparing, items));

    auto mage = teleport();
    mage.spellFamily = 3;
    mage.spellFamilyFlags = {0, 0x40, 0};
    items.noReagentCost = {0, 0x40, 0};
    UnitState aMage;
    aMage.family = 3;
    CHECK_FALSE(checkItems(mage, aMage, items));
    UnitState aRogue;
    aRogue.family = 8; // the flags are ours only for our own class's spells
    CHECK(checkItems(mage, aRogue, items));
}

TEST_CASE("item rules: totems are carried, not used up, and come before the reagents") {
    SpellInfo spell = teleport();
    spell.totems[0] = 5175; // Earth Totem
    CarriedItems items;
    const auto r = checkItems(spell, UnitState{}, items);
    REQUIRE(r);
    CHECK(r->result == cr::Totems); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 93.
    CHECK(r->arg1 == 5175);         // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 93.
    items.bags = {{.entry = 5175, .count = 1}};
    CHECK(ow::test::requireValue(checkItems(spell, UnitState{}, items)).result == cr::Reagents);
}

TEST_CASE("item rules: the equipped weapon, by class and subclass, and which hand") {
    const auto daggers = needsWeapon(1u << kDagger);
    CHECK_FALSE(checkItems(daggers, UnitState{}, wearing(kMainHandSlot, kDagger)));
    const auto none = checkItems(daggers, UnitState{}, wearing(kMainHandSlot, kSword));
    REQUIRE(none);
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 104.
    CHECK(none->result == cr::EquippedItemClass);
    CHECK(none->arg1 == kWeapon);       // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 104.
    CHECK(none->arg2 == 1u << kDagger); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 104.
    // A broken one counts as not worn.
    CHECK(checkItems(daggers, UnitState{}, wearing(kMainHandSlot, kDagger, true)));

    // AttributesEx3 0x400: the main hand only (a dagger in the off hand does not do); 0x1000000: the off hand.
    auto mainHand = daggers;
    mainHand.attributes[3] = 0x400;
    CHECK(ow::test::requireValue(checkItems(mainHand, UnitState{}, wearing(kOffHandSlot, kDagger))).result ==
          cr::EquippedItemClassMainHand);
    auto offHand = daggers;
    offHand.attributes[3] = 0x1000000;
    CHECK(ow::test::requireValue(checkItems(offHand, UnitState{}, wearing(kMainHandSlot, kDagger))).result ==
          cr::EquippedItemClassOffHand);
    CHECK_FALSE(checkItems(offHand, UnitState{}, wearing(kOffHandSlot, kDagger)));

    // A ranged spell (Attributes 0x2) looks in the ranged slot.
    auto shoot = needsWeapon(1u << kBow);
    shoot.attributes[0] = 0x2;
    CHECK_FALSE(checkItems(shoot, UnitState{}, wearing(kRangedSlot, kBow)));
    CHECK(checkItems(shoot, UnitState{}, wearing(kMainHandSlot, kBow)));

    // Disarmed: the main hand holds nothing.
    UnitState disarmed;
    disarmed.flags = 0x200000;
    CHECK(checkItems(daggers, disarmed, wearing(kMainHandSlot, kDagger)));

    // Nothing to wear for a spell on an item, or without a class or mask.
    auto onItem = daggers;
    onItem.targets = 0x10;
    CHECK_FALSE(checkItems(onItem, UnitState{}, CarriedItems{}));
    CHECK_FALSE(checkItems(SpellInfo{}, UnitState{}, CarriedItems{}));
}

TEST_CASE("item rules: a tool category is covered by carried tools of its type") {
    // TotemCategory.dbc: 2 Earth Totem (type 2, mask 1), 3 Air Totem (type 2, mask 2); a mask 0xF item stands in for
    // every totem of the type, and two items may cover a mask between them.
    SpellInfo spell;
    spell.toolCategories[0] = ToolCategory{.id = 2, .type = 2, .mask = 1};
    CarriedItems items;
    const auto missing = refusal(spell, items);
    CHECK(missing.result == cr::TotemCategory);
    CHECK(missing.arg1 == 2);
    items.tools = {{.type = 2, .mask = 2}}; // an air totem is not an earth totem
    CHECK(checkItems(spell, UnitState{}, items));
    items.tools = {{.type = 3, .mask = 1}}; // nor is mask 1 of another type
    CHECK(checkItems(spell, UnitState{}, items));
    items.tools = {{.type = 2, .mask = 0xF}};
    CHECK_FALSE(checkItems(spell, UnitState{}, items));

    spell.toolCategories[0].mask = 3; // needs both bits
    items.tools = {{.type = 2, .mask = 1}};
    CHECK(checkItems(spell, UnitState{}, items));
    items.tools.push_back({.type = 2, .mask = 2});
    CHECK_FALSE(checkItems(spell, UnitState{}, items));
}

TEST_CASE("item rules: a reagent that casts the spell itself needs one more") {
    auto spell = teleport();
    spell.id = 1234;
    CarriedItems items;
    items.bags = {{.entry = kRune, .count = 1, .chargedSpells = {1234}}};
    CHECK(checkItems(spell, UnitState{}, items).value_or(kAllowed).result == cr::Reagents);
    items.bags[0].count = 2;
    CHECK_FALSE(checkItems(spell, UnitState{}, items));
    items.bags[0] = {.entry = kRune, .count = 1, .chargedSpells = {999}}; // another spell's charges don't count
    CHECK_FALSE(checkItems(spell, UnitState{}, items));
}

TEST_CASE("item rules: a ranged weapon needs its ammo in the ammo slot and in the bags") {
    constexpr std::uint32_t kArrows = 2;
    constexpr std::uint32_t kBullets = 3;
    constexpr std::uint32_t kArrow = 2512; // Rough Arrow
    constexpr std::int32_t kProjectile = 6;
    auto shoot = needsWeapon(1u << kBow);
    shoot.attributes[0] = 0x2;
    CarriedItems items;
    items.worn[kRangedSlot] = CarriedItems::Worn{.itemClass = kWeapon, .subClass = kBow, .ammoType = kArrows};
    const auto none = refusal(shoot, items);
    CHECK(none.result == cr::NeedAmmo);
    CHECK(none.arg1 == kArrows);
    items.ammo = kArrow; // named, but none carried
    CHECK(checkItems(shoot, UnitState{}, items));
    items.bags = {{.entry = kArrow, .count = 200, .itemClass = kProjectile, .subClass = kArrows}};
    CHECK_FALSE(checkItems(shoot, UnitState{}, items));
    items.bags[0].subClass = kBullets; // the wrong kind for a bow
    CHECK(checkItems(shoot, UnitState{}, items));
    items.worn[kRangedSlot] = CarriedItems::Worn{.itemClass = kWeapon, .subClass = kBow}; // a wand fires none
    CHECK_FALSE(checkItems(shoot, UnitState{}, items));
}

TEST_CASE("item rules: both hand flags need a weapon in each hand") {
    auto both = needsWeapon(1u << kDagger);
    both.attributes[3] = 0x400 | 0x1000000;
    auto items = wearing(kMainHandSlot, kDagger);
    CHECK(checkItems(both, UnitState{}, items).value_or(kAllowed).result == cr::EquippedItemClassOffHand);
    items.worn[kOffHandSlot] = CarriedItems::Worn{.itemClass = kWeapon, .subClass = kDagger};
    CHECK_FALSE(checkItems(both, UnitState{}, items));
    CHECK(checkItems(both, UnitState{}, wearing(kOffHandSlot, kDagger)).value_or(kAllowed).result ==
          cr::EquippedItemClassMainHand);
}
