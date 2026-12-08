#include "test_env.hpp"

#include "ow/app/look.hpp"
#include "ow/db/database.hpp"
#include "ow/formats/m2.hpp"
#include "ow/net/query.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/object/unit.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <array>
#include <optional>
#include <utility>

using ow::app::Look;
using ow::app::LookResolver;
using ow::object::Object;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint16_t kItemStride = uf::PLAYER_VISIBLE_ITEM_2_ENTRYID - uf::PLAYER_VISIBLE_ITEM_1_ENTRYID;

std::uint16_t visibleItem(std::size_t slot) {
    return static_cast<std::uint16_t>(uf::PLAYER_VISIBLE_ITEM_1_ENTRYID + slot * kItemStride);
}

// A human male in his own form (display 49 is the human male model).
Object player() {
    Object o(0x1, ow::object::ObjectTypeId::Player);
    o.applyValues({
        {uf::UNIT_FIELD_DISPLAYID, 49},
        {uf::UNIT_FIELD_NATIVEDISPLAYID, 49},
        {uf::UNIT_FIELD_BYTES_0, 0x00000101}, // race 1, class 1, gender 0
        {uf::PLAYER_BYTES, 0x02030405},
        {uf::PLAYER_BYTES_2, 0x00000006},
    });
    return o;
}

} // namespace

TEST_CASE("look: units, players and morphs, from the update fields alone") {
    const ow::vfs::FileSystem empty; // no tables: equipment and gameobjects stay undrawn
    const ow::db::Database db(empty);
    const LookResolver looks(db);

    Object creature(0x2, ow::object::ObjectTypeId::Unit);
    CHECK(looks.of(creature).kind == Look::Kind::None); // no display id yet
    creature.applyValues({{uf::UNIT_FIELD_DISPLAYID, 856}});
    const auto wolf = looks.of(creature);
    CHECK(wolf.kind == Look::Kind::Creature);
    CHECK(wolf.displayId == 856);

    auto p = player();
    const auto own = looks.of(p);
    REQUIRE(own.kind == Look::Kind::Character);
    CHECK(own.character == ow::world::CharacterAppearance{1, 0, 5, 4, 3, 2, 6});

    // Health or any other field leaves the look equal: the model is not rebuilt.
    p.applyValues({{uf::UNIT_FIELD_HEALTH, 50}});
    CHECK(looks.of(p) == own);
    // A morph (display != native) is drawn as that creature display.
    p.applyValues({{uf::UNIT_FIELD_DISPLAYID, 856}});
    CHECK(looks.of(p).kind == Look::Kind::Creature);
    CHECK(looks.of(p) != own);
}

TEST_CASE("look: our own unit, built from the character list, is rebuilt only for a look that draws otherwise") {
    const ow::vfs::FileSystem empty;
    const ow::db::Database db(empty);
    const LookResolver looks(db);

    // Scene::load built the unit from the character list: appearance and displays, no item entries.
    auto p = player();
    auto own = looks.of(p);
    Look built;
    built.kind = Look::Kind::Character;
    built.character = {.race = 1, .gender = 0, .skin = 5, .face = 4, .hairStyle = 3, .hairColor = 2, .facialHair = 6};
    built.equipment.player = true; // as Scene::load builds it
    CHECK(LookResolver::drawsAsBuilt(own, built));
    own.itemEntries[4] = 1234; // an item entry the list does not carry: still the same model
    CHECK(LookResolver::drawsAsBuilt(own, built));
    own.equipment.displayIds[4] = 9; // what it wears differs: rebuilt
    CHECK_FALSE(LookResolver::drawsAsBuilt(own, built));

    // In a form at world entry (or after a teleport): the creature display, not the character.
    p.applyValues({{uf::UNIT_FIELD_DISPLAYID, 892}});
    CHECK_FALSE(LookResolver::drawsAsBuilt(looks.of(p), built));
}

TEST_CASE("look: a corpse is its owner's model, lying where they fell") {
    const ow::vfs::FileSystem empty;
    const ow::db::Database db(empty);
    const LookResolver looks(db);

    Object corpse(0x3, ow::object::ObjectTypeId::Corpse);
    CHECK(looks.of(corpse).kind == Look::Kind::None); // nothing yet
    // CORPSE_FIELD_DISPLAY_ID is the owner's CreatureDisplayInfo; without the tables to say it is a
    // character model it is drawn as that display. The death pose is the presenter's business.
    corpse.applyValues({{uf::CORPSE_FIELD_DISPLAY_ID, 49}});
    const auto look = looks.of(corpse);
    CHECK(look.kind == Look::Kind::Creature);
    CHECK(look.displayId == 49);
    // Bones (CORPSE_FIELD_FLAGS 1) have no body; without ChrRaces.dbc there is no skeleton either.
    corpse.applyValues({{uf::CORPSE_FIELD_FLAGS, 0x1}});
    CHECK(looks.of(corpse).kind == Look::Kind::None);
}

TEST_CASE("look: a player's corpse is dressed as its owner was (0x00705B20)" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const LookResolver looks(db);

    // What the server writes (Player::CreateCorpse): BYTES_1 = 0, race, gender, skin; BYTES_2 = face,
    // hair style, hair colour, facial hair; ITEM[i] = ItemDisplayInfo id | inventory type << 24.
    Object corpse(0x3, ow::object::ObjectTypeId::Corpse);
    corpse.applyValues({
        {uf::CORPSE_FIELD_DISPLAY_ID, 49}, // human male: a character model (flag 4)
        {uf::CORPSE_FIELD_BYTES_1, 0x05000100},
        {uf::CORPSE_FIELD_BYTES_2, 0x06030204},
        {uf::CORPSE_FIELD_ITEM + 0, 1000 | (1u << 24)},   // a helm
        {uf::CORPSE_FIELD_ITEM + 14, 2000 | (16u << 24)}, // a cloak
        {uf::CORPSE_FIELD_ITEM + 15, 1542 | (21u << 24)}, // the Worn Shortsword
        {uf::CORPSE_FIELD_ITEM + 16, 1684 | (14u << 24)}, // a shield
        {uf::CORPSE_FIELD_ITEM + 17, 3000 | (15u << 24)},
    }); // a bow: not on a corpse
    const auto look = looks.of(corpse);
    REQUIRE(look.kind == Look::Kind::Character);
    CHECK(look.character == ow::world::CharacterAppearance{1, 0, 5, 4, 2, 3, 6});
    CHECK(look.equipment.displayIds[0] == 1000);
    CHECK(look.equipment.displayIds[14] == 2000);
    CHECK(look.equipment.displayIds[15] == 1542);
    CHECK(look.equipment.inventoryTypes[15] == 21);
    CHECK(look.equipment.displayIds[16] == 1684);
    CHECK(look.equipment.inventoryTypes[16] == ow::world::kInventoryTypeShield);
    CHECK(look.equipment.displayIds[17] == 0);

    // The helm and cloak the owner hid (flags 8 and 0x10) stay off the corpse too.
    corpse.applyValues({{uf::CORPSE_FIELD_FLAGS, 0x08 | 0x10}});
    const auto hidden = looks.of(corpse);
    CHECK(hidden.equipment.displayIds[0] == 0);
    CHECK(hidden.equipment.displayIds[14] == 0);
    CHECK(hidden.equipment.displayIds[15] == 1542);

    // A display whose model is not a character model stays a creature (856: a wolf).
    corpse.applyValues({{uf::CORPSE_FIELD_DISPLAY_ID, 856}, {uf::CORPSE_FIELD_FLAGS, 0}});
    CHECK(looks.of(corpse).kind == Look::Kind::Creature);
    // Bones: the race's skeleton (0x00705670), a model that exists for every playable race and gender.
    corpse.applyValues({{uf::CORPSE_FIELD_DISPLAY_ID, 49}, {uf::CORPSE_FIELD_FLAGS, 0x1}});
    const auto bones = looks.of(corpse);
    REQUIRE(bones.kind == Look::Kind::Model);
    CHECK(bones.model == "World\\Generic\\PassiveDoodads\\DeathSkeletons\\HumanMaleDeathSkeleton.mdx");
    for (std::uint8_t race : {1, 2, 3, 4, 5, 6, 7, 8, 10, 11}) {
        for (std::uint8_t gender : {0, 1}) {
            const auto model = looks.bonesModel(race, gender);
            REQUIRE(model);
            CHECK_MESSAGE(fs.exists(ow::formats::m2Path(*model)), *model);
        }
    }
    CHECK_FALSE(looks.bonesModel(200, 0));
}

TEST_CASE("look: every values update bumps the object's version") {
    Object o(0x3, ow::object::ObjectTypeId::Unit);
    const auto before = o.valuesVersion();
    o.applyValues({{uf::UNIT_FIELD_HEALTH, 1}});
    CHECK(o.valuesVersion() == before + 1);
}

TEST_CASE("look: worn items, a shield in the off hand, and a gear change" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const LookResolver looks(db);

    // Item.dbc 12340: 25 Worn Shortsword (display 1542, main hand 21), 1957 a shield (display 1684, 14).
    auto p = player();
    p.applyValues({{visibleItem(15), 25}, {visibleItem(16), 1957}});
    const auto armed = looks.of(p);
    REQUIRE(armed.kind == Look::Kind::Character);
    CHECK(armed.equipment.displayIds[15] == 1542);
    CHECK(armed.equipment.inventoryTypes[15] == 21);
    CHECK(armed.equipment.displayIds[16] == 1684);
    CHECK(armed.equipment.inventoryTypes[16] == ow::world::kInventoryTypeShield);

    // Taking the shield off is a different look (the model is rebuilt), putting it back the same one.
    p.applyValues({{visibleItem(16), 0}});
    const auto unarmed = looks.of(p);
    CHECK(unarmed != armed);
    CHECK(unarmed.equipment.displayIds[16] == 0);
    p.applyValues({{visibleItem(16), 1957}});
    CHECK(looks.of(p) == armed);
}

// T-0551: a creature's UNIT_VIRTUAL_ITEM_SLOT_ID[0..2] are Item.dbc entries (0x0073F660 / 0x00725010), never the
// item cache; UNIT_FIELD_FLAGS_2 0x400 leaves no ranged record (0x0071F440).
TEST_CASE("look: a creature's virtual weapons from Item.dbc and its byte-0 sheath state" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const LookResolver looks(db);

    Object creature(0x2, ow::object::ObjectTypeId::Unit);
    creature.applyValues({
        {uf::UNIT_FIELD_DISPLAYID, 123},
        {uf::UNIT_VIRTUAL_ITEM_SLOT_ID, 25},
        {static_cast<std::uint16_t>(uf::UNIT_VIRTUAL_ITEM_SLOT_ID + 2), 2209},
        {uf::UNIT_FIELD_BYTES_2, 0x00000000},
        {uf::UNIT_FIELD_FLAGS, 0x00200000},
    });
    const auto look = looks.of(creature);
    REQUIRE(look.kind == Look::Kind::Creature);
    CHECK(look.sheathState == 0);
    CHECK(look.equipment.displayIds[15] == 1542);
    CHECK(look.equipment.itemClasses[15] == 2);
    CHECK(look.equipment.sheatheTypes[15] == 3);
    CHECK(look.equipment.displayIds[17] == 22139);
    CHECK(look.equipment.unitFlags == 0x00200000); // the disarm is applied by equipmentModels
    CHECK_FALSE(look.equipment.player);

    creature.applyValues({{uf::UNIT_FIELD_FLAGS_2, 0x400}});
    const auto noRanged = looks.of(creature);
    CHECK(noRanged != look);
    CHECK(noRanged.equipment.displayIds[17] == 0);
    CHECK(noRanged.equipment.displayIds[15] == 1542);
}

TEST_CASE("look: a visible item's display comes from the item cache, else Item.dbc (0x00758E50)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const LookResolver looks(db);

    // 25 (Worn Shortsword) is in Item.dbc; 900001 is in neither Item.dbc nor (at first) the cache.
    auto p = player();
    p.applyValues({{visibleItem(15), 25}, {visibleItem(4), 900001}});
    std::vector<std::uint32_t> asked;
    ow::net::ItemStats robe;
    robe.displayId = 12345;
    robe.inventoryType = 20;
    bool answered = false;
    const auto items = [&](std::uint32_t entry) -> const ow::net::ItemStats* {
        asked.push_back(entry);
        return (answered && entry == 900001) ? &robe : nullptr;
    };
    const auto before = looks.of(p, items);
    CHECK(asked == std::vector<std::uint32_t>{900001, 25}); // every visible item is asked of the cache, in slot order
    CHECK(before.equipment.displayIds[15] == 1542);         // the Item.dbc row meanwhile
    CHECK(before.equipment.displayIds[4] == 0);             // nothing to draw yet

    answered = true;
    const auto after = looks.of(p, items);
    CHECK(after.equipment.displayIds[4] == 12345);
    CHECK(after.equipment.inventoryTypes[4] == 20);
    CHECK(after != before);

    // Read again after another field changed, the slot keeps what was applied: the client applies a slot again only
    // when its own field changes (0x006E1E10).
    auto kept = after;
    LookResolver::keepAppliedItems(kept, before);
    CHECK(kept == before);
    // A new entry in the slot is applied from the cache.
    p.applyValues({{visibleItem(4), 0}});
    auto taken = looks.of(p, items);
    LookResolver::keepAppliedItems(taken, before);
    p.applyValues({{visibleItem(4), 900001}});
    auto again = looks.of(p, items);
    LookResolver::keepAppliedItems(again, taken);
    CHECK(again == after);
}

// Worn Dagger (entry 2092): sheath 3 from the item cache (0x00758F50, record +0x198). The client asks for the
// entry of every slot, 17 included (Player_GetVisibleItem 0x006E04D0 / Player_ApplyVisibleItem 0x006E08C0);
// the sheath state is UNIT_FIELD_BYTES_2 byte 0 (0x0073F660).
TEST_CASE("look: item entries carry the sheathe type, including ranged slot 17, and the sheath state") {
    const ow::vfs::FileSystem empty;
    const ow::db::Database db(empty);
    const LookResolver looks(db);

    ow::net::ItemStats dagger;
    dagger.displayId = 6442;
    dagger.inventoryType = 21;
    dagger.sheath = 3;
    const auto items = [&](std::uint32_t entry) -> const ow::net::ItemStats* {
        return entry == 2092 ? &dagger : nullptr;
    };
    auto p = player();
    p.applyValues({{visibleItem(15), 2092}, {visibleItem(17), 2092}, {uf::UNIT_FIELD_BYTES_2, 0x00000300}});
    const auto look = looks.of(p, items);
    REQUIRE(look.kind == Look::Kind::Character);
    CHECK(look.itemEntries[15] == 2092);
    CHECK(look.itemEntries[17] == 2092);
    CHECK(look.equipment.sheatheTypes[15] == 3);
    CHECK(look.equipment.sheatheTypes[17] == 3);
    CHECK(look.sheathState == 0); // fully sheathed, not the PvP / form bytes

    p.applyValues({{uf::UNIT_FIELD_BYTES_2, 0x00000301}}); // melee drawn
    const auto drawn = looks.of(p, items);
    CHECK(drawn.sheathState == 1);
    CHECK(drawn.equipment == look.equipment);

    // A slot whose entry did not change keeps the sheathe type it was applied with.
    auto kept = drawn;
    kept.equipment.sheatheTypes[15] = 0;
    LookResolver::keepAppliedItems(kept, look);
    CHECK(kept.equipment.sheatheTypes[15] == 3);
}

TEST_CASE("model look: a DressUpModel copy's TryOn and Undress override only its own slots") {
    const ow::vfs::FileSystem empty;
    const ow::db::Database db(empty);
    const LookResolver looks(db);

    ow::net::ItemStats helm;
    helm.displayId = 1001;
    helm.inventoryType = 1;
    ow::net::ItemStats sword;
    sword.displayId = 1002;
    sword.inventoryType = 21;
    const auto items = [&](std::uint32_t entry) -> const ow::net::ItemStats* {
        if (entry == 111) {
            return &helm;
        }
        if (entry == 222) {
            return &sword;
        }
        return nullptr;
    };

    Look copied;
    copied.kind = Look::Kind::Character;
    copied.equipment.displayIds[4] = 99; // what the copied unit wears on its chest
    copied.equipment.inventoryTypes[4] = 5;
    copied.itemEntries[4] = 77;
    std::array<std::optional<std::uint32_t>, ow::world::kEquipmentSlots> dress{};
    dress[0] = 111;
    dress[15] = 222;
    ow::app::applyDressItems(copied, dress, looks, items);
    CHECK(copied.itemEntries[0] == 111);
    CHECK(copied.equipment.displayIds[0] == 1001);
    CHECK(copied.equipment.inventoryTypes[0] == 1);
    CHECK(copied.itemEntries[15] == 222);
    CHECK(copied.equipment.displayIds[15] == 1002);
    CHECK(copied.equipment.displayIds[4] == 99); // an unoverridden slot stays the unit's
    CHECK(copied.itemEntries[4] == 77);

    // Undress (0) clears the slot; Dress (no value anywhere) leaves this look as it was.
    dress[0] = 0;
    dress[15] = 0;
    ow::app::applyDressItems(copied, dress, looks, items);
    CHECK(copied.itemEntries[0] == 0);
    CHECK(copied.equipment.displayIds[0] == 0);
    CHECK(copied.itemEntries[15] == 0);
    CHECK(copied.equipment.displayIds[15] == 0);
    const auto undressed = copied;
    dress.fill(std::nullopt);
    ow::app::applyDressItems(copied, dress, looks, items);
    CHECK(copied == undressed);
}

// One rule for "dead" (T-0139): the HUD, the presenter and the session used to disagree on it.
TEST_CASE("unit: dead is no health, or Feign Death's flag on anyone but us (0x0060F480)") {
    Object hunter(0x4, ow::object::ObjectTypeId::Player);
    hunter.applyValues({{uf::UNIT_FIELD_HEALTH, 100}, {uf::UNIT_FIELD_MAXHEALTH, 100}});
    CHECK(ow::object::isUnit(hunter));
    CHECK_FALSE(ow::object::isDead(hunter));
    hunter.applyValues({{uf::UNIT_DYNAMIC_FLAGS, ow::object::kDynamicFlagDead}}); // feigning
    CHECK(ow::object::isDead(hunter));
    CHECK_FALSE(ow::object::isDead(hunter, 0x4)); // we know we only feign
    hunter.applyValues({{uf::UNIT_FIELD_HEALTH, 0}, {uf::UNIT_DYNAMIC_FLAGS, 0}});
    CHECK(ow::object::isDead(hunter, 0x4));

    const Object chest(0x5, ow::object::ObjectTypeId::GameObject);
    CHECK_FALSE(ow::object::isUnit(chest));
}

// The client's own IsDead vfunc (T-0572; CGUnit_C 0x00716490, CGPlayer_C's override 0x006DAC10): health
// compared as signed <= 0, and a player's ghost flag. It ignores Feign Death's dynamic flag, unlike isDead.
TEST_CASE("unit: the IsDead vfunc is signed health or a player's ghost (0x00716490 / 0x006DAC10)") {
    Object player(0x4, ow::object::ObjectTypeId::Player);
    Object wolf(0x5, ow::object::ObjectTypeId::Unit);
    player.applyValues({{uf::UNIT_FIELD_HEALTH, 100}, {uf::PLAYER_FLAGS, 0}});
    wolf.applyValues({{uf::UNIT_FIELD_HEALTH, 100}});
    CHECK_FALSE(ow::object::isGhost(player));
    CHECK_FALSE(ow::object::isDeadOrGhost(player));
    CHECK_FALSE(ow::object::isDeadOrGhost(wolf));

    wolf.applyValues({{uf::UNIT_FIELD_HEALTH, static_cast<std::uint32_t>(-5)}}); // dead: signed <= 0
    CHECK(ow::object::isDeadOrGhost(wolf));
    wolf.applyValues({{uf::UNIT_FIELD_HEALTH, 100}});

    player.applyValues({{uf::UNIT_FIELD_HEALTH, 0}}); // dying, the ghost bit comes later
    CHECK(ow::object::isDeadOrGhost(player));
    player.applyValues({{uf::UNIT_FIELD_HEALTH, 100}, {uf::PLAYER_FLAGS, ow::net::player_flag::Ghost}});
    CHECK(ow::object::isGhost(player));
    CHECK(ow::object::isDeadOrGhost(player));

    // The ghost bit is read only on a player (CGPlayer_C's override), and Feign Death's flag is not this test.
    wolf.applyValues({{uf::UNIT_FIELD_HEALTH, 100}, {uf::PLAYER_FLAGS, ow::net::player_flag::Ghost}});
    CHECK_FALSE(ow::object::isDeadOrGhost(wolf));
    wolf.applyValues({{uf::UNIT_DYNAMIC_FLAGS, ow::object::kDynamicFlagDead}});
    CHECK_FALSE(ow::object::isDeadOrGhost(wolf));
    CHECK(ow::object::isDead(wolf));
}

TEST_CASE("look: a unit's flags or sheath state only move the held items; a new weapon rebuilds the model") {
    using ow::app::Look;
    using ow::app::LookResolver;
    Look a;
    a.kind = Look::Kind::Creature;
    a.displayId = 3167;
    a.equipment.displayIds[std::to_underlying(ow::world::EquipmentSlot::MainHand)] = 1234;
    Look b = a;
    // Entering combat (UNIT_FLAG_IN_COMBAT 0x80000) or a disarm: Player_RefreshWeaponSlot 0x0072DBC0 alone.
    b.equipment.unitFlags = 0x80000;
    b.equipment.unitFlags2 = 0x400;
    b.sheathState = 0;
    CHECK(LookResolver::sameButSheath(b, a));
    CHECK_FALSE(b == a); // still a change, which reattaches the items
    b.equipment.displayIds[std::to_underlying(ow::world::EquipmentSlot::MainHand)] = 5678;
    CHECK_FALSE(LookResolver::sameButSheath(b, a));
}
