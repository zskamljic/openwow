// UnitState (spell_rules.cpp) and LookResolver::resolve: the flag and look mapping the spell rules
// and the presenter read, tested without a window or a device.

#include "test_env.hpp"

#include "ow/app/look.hpp"
#include "ow/app/spell_rules.hpp"
#include "ow/db/database.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/character.hpp"

#include <doctest/doctest.h>

#include <limits>

namespace uf = ow::net::uf;

TEST_CASE("unitState: each field it reads") {
    ow::object::Object o(0x5, ow::object::ObjectTypeId::Player);
    o.applyValues({{uf::UNIT_FIELD_HEALTH, 80},
                   {uf::UNIT_FIELD_POWER1, 50},
                   {uf::UNIT_FIELD_POWER2, 10},
                   {uf::UNIT_FIELD_BASE_MANA, 60},
                   {uf::UNIT_FIELD_BASE_HEALTH, 100},
                   {uf::UNIT_FIELD_LEVEL, 60},
                   {uf::UNIT_FIELD_FLAGS, 0x00002000},  // silenced
                   {uf::UNIT_FIELD_FLAGS_2, 0x80},      // disarm offhand
                   {uf::UNIT_DYNAMIC_FLAGS, 0x20},      // dead dyn flag
                   {uf::UNIT_FIELD_AURASTATE, 0x4},     // aura state bit 2
                   {uf::UNIT_FIELD_BYTES_2, 0x1000000}, // form 1 in byte 3
                   {uf::UNIT_FIELD_BYTES_1, 0x20003},   // stand state 3, stealthed bit, ...
                   {uf::UNIT_FIELD_MOUNTDISPLAYID, 2410},
                   {uf::UNIT_FIELD_POWER_COST_MODIFIER, 7},
                   {uf::UNIT_FIELD_COMBATREACH, std::bit_cast<std::uint32_t>(1.5f)}});
    const auto u = ow::app::unitState(o);
    CHECK(u.player == true);
    CHECK(u.health == 80);
    CHECK(u.dead == false);
    CHECK(u.power[0] == 50);
    CHECK(u.power[1] == 10);
    CHECK(u.baseMana == 60);
    CHECK(u.baseHealth == 100);
    CHECK(u.level == 60);
    CHECK(u.flags == 0x00002000u);
    CHECK(u.flags2 == 0x80u);
    CHECK(u.dynamicFlags == 0x20u);
    CHECK(u.auraState == 0x4u);
    CHECK(u.form == 1);
    CHECK(u.stealthed == true);
    CHECK(u.standState == 3);
    CHECK(u.mounted == true);
    CHECK(u.costModifier[0] == 7);
    CHECK(u.combatReach == doctest::Approx(1.5f));

    // A unit (not a player) with no fields set: everything zero, not a player.
    const ow::object::Object creature(0x6, ow::object::ObjectTypeId::Unit);
    const auto c = ow::app::unitState(creature);
    CHECK(c.player == false);
    CHECK(c.health == 0);
    CHECK(c.dead == true); // health 0 is dead
    CHECK(c.level == 0);
    CHECK(c.form == 0);
    CHECK(c.stealthed == false);
    CHECK(c.mounted == false);
}

TEST_CASE("unitState: dead follows health, signed") {
    ow::object::Object o(0x7, ow::object::ObjectTypeId::Unit);
    o.applyValues({{uf::UNIT_FIELD_HEALTH, 0}});
    CHECK(ow::app::unitState(o).dead);
    o.applyValues({{uf::UNIT_FIELD_HEALTH, 1}});
    CHECK_FALSE(ow::app::unitState(o).dead);
    // A health field of all ones reads as -1 (int32): dead, as the client's own check is > 0.
    o.applyValues({{uf::UNIT_FIELD_HEALTH, (std::numeric_limits<std::uint32_t>::max)()}});
    CHECK(ow::app::unitState(o).dead);
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization) doctest registers each TEST_CASE as a static object
TEST_CASE("LookResolver::resolve: Model takes the path as it is" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lib = ow::world::CharacterLibrary::load(db);
    REQUIRE_MESSAGE(lib.has_value(), (lib ? "" : lib.error()));

    ow::app::Look look;
    look.kind = ow::app::Look::Kind::None;
    const auto none = ow::app::LookResolver::resolve(look, *lib);
    CHECK_FALSE(none.has_value());
    CHECK(none.error() == "nothing to draw");

    look.kind = ow::app::Look::Kind::Model;
    look.model = "World\\Scale\\Cube.mdx";
    const auto resolved = ow::app::LookResolver::resolve(look, *lib);
    REQUIRE(resolved.has_value());
    CHECK(resolved->model == look.model);
    CHECK(resolved->body.empty()); // its textures come with the model
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization) doctest registers each TEST_CASE as a static object
TEST_CASE("LookResolver::resolve: Character and Creature go through the library" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lib = ow::world::CharacterLibrary::load(db);
    REQUIRE_MESSAGE(lib.has_value(), (lib ? "" : lib.error()));

    // The test character Owbot: human female (race 1, gender 1).
    ow::app::Look look;
    look.kind = ow::app::Look::Kind::Character;
    look.character = {.race = 1, .gender = 1, .skin = 9, .face = 12, .hairStyle = 9, .hairColor = 4, .facialHair = 3};
    const auto character = ow::app::LookResolver::resolve(look, *lib);
    REQUIRE(character.has_value());
    CHECK(character->model == "Character\\Human\\Female\\HumanFemale.m2");

    // The white rabbit's creature display.
    look = {};
    look.kind = ow::app::Look::Kind::Creature;
    look.displayId = 328;
    const auto creature = ow::app::LookResolver::resolve(look, *lib);
    REQUIRE(creature.has_value());
    CHECK(creature->model.ends_with(".m2"));
}
