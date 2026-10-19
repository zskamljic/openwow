#include "test_env.hpp"

#include "ow/app/look.hpp"
#include "ow/db/database.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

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
    o.applyValues({{uf::UNIT_FIELD_DISPLAYID, 49},
                   {uf::UNIT_FIELD_NATIVEDISPLAYID, 49},
                   {uf::UNIT_FIELD_BYTES_0, 0x00000101}, // race 1, class 1, gender 0
                   {uf::PLAYER_BYTES, 0x02030405},
                   {uf::PLAYER_BYTES_2, 0x00000006}});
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

TEST_CASE("look: a corpse is its owner's model, lying where they fell") {
    const ow::vfs::FileSystem empty;
    const ow::db::Database db(empty);
    const LookResolver looks(db);

    Object corpse(0x3, ow::object::ObjectTypeId::Corpse);
    CHECK(looks.of(corpse).kind == Look::Kind::None); // nothing yet
    // CORPSE_FIELD_DISPLAY_ID is the owner's CreatureDisplayInfo (a player's own, so the character
    // model); the death pose is the presenter's business, not the look's.
    corpse.applyValues({{uf::CORPSE_FIELD_DISPLAY_ID, 49}});
    const auto look = looks.of(corpse);
    CHECK(look.kind == Look::Kind::Creature);
    CHECK(look.displayId == 49);
}

TEST_CASE("look: every values update bumps the object's version") {
    Object o(0x3, ow::object::ObjectTypeId::Unit);
    const auto before = o.valuesVersion();
    o.applyValues({{uf::UNIT_FIELD_HEALTH, 1}});
    CHECK(o.valuesVersion() == before + 1);
}

TEST_CASE("look: worn items, a shield in the off hand, and a gear change" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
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
