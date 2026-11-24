/// @file app_combat_log_test.cpp
/// The packet -> combat-log entry step (T-0363): the enchant name from SpellItemEnchantment.dbc, the item name
/// from the item cache, the FLAG bits from 0x0074DCB0 and the 11-argument order from 0x0074E290.
#include "ow/app/combat_log.hpp"
#include "ow/app/spellbook.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/query.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/vfs/filesystem.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace {

struct World : ow::ui::GameWorld {
    ow::object::ObjectManager m_objects;
    std::uint64_t playerGuid = 1, targetGuid = 0, focusGuid = 0;
    std::map<std::uint64_t, std::string> names;
    std::map<std::uint32_t, ow::net::ItemStats> items;
    const ow::db::Database* db = nullptr;

    [[nodiscard]] const ow::db::Database* database() const override { return db; }
    [[nodiscard]] const ow::object::ObjectManager& objects() const override { return m_objects; }
    [[nodiscard]] std::uint64_t player() const override { return playerGuid; }
    [[nodiscard]] std::uint64_t target() const override { return targetGuid; }
    [[nodiscard]] std::uint64_t focus() const override { return focusGuid; }
    [[nodiscard]] std::uint64_t mouseover() const override { return 0; }
    [[nodiscard]] std::string_view name(const ow::object::Object&) const override { return {}; }
    [[nodiscard]] int reaction(const ow::object::Object&, const ow::object::Object&) const override { return 3; }
    [[nodiscard]] bool canAttack(const ow::object::Object&, const ow::object::Object&) const override { return false; }
    [[nodiscard]] const ow::net::CreatureName* creature(const ow::object::Object&) const override { return nullptr; }
    [[nodiscard]] std::string_view playerName(std::uint64_t guid) const override {
        const auto it = names.find(guid);
        return it != names.end() ? std::string_view(it->second) : std::string_view{};
    }
    [[nodiscard]] const ow::net::ItemStats* cachedItem(std::uint32_t entry) const override {
        const auto it = items.find(entry);
        return it != items.end() ? &it->second : nullptr;
    }
};

std::string show(const ow::ui::EventArg& arg) {
    using ow::ui::EventArg;
    if (std::holds_alternative<std::monostate>(arg)) {
        return "nil";
    }
    if (const auto* text = std::get_if<std::string>(&arg)) {
        return *text;
    }
    if (std::holds_alternative<bool>(arg)) {
        return std::get<bool>(arg) ? "true" : "false";
    }
    return std::format("{}", std::get<double>(arg));
}

} // namespace

TEST_CASE("combat log flags: affiliation, reaction, unit type and target") {
    World world;
    CHECK(ow::app::combatLogFlags(world, 0) == 0x80000000U);
    CHECK(ow::app::combatLogFlags(world, 1) == 0x511U); // mine, friendly, player-controlled player
    CHECK(ow::app::combatLogFlags(world, 2) == 0x518U); // outsider, friendly, player-controlled player
    world.targetGuid = 2;
    CHECK(ow::app::combatLogFlags(world, 2) == 0x10518U);
    const std::uint64_t creature = 0xF030000000000123ULL;
    CHECK(ow::app::combatLogFlags(world, creature) == 0xA08U); // outsider, controlled NPC, type NPC
}

TEST_CASE("combat log: SMSG_ENCHANTMENTLOG becomes an 11-argument applied entry") {
    World world;
    world.names[2] = "Target";
    world.names[3] = "Caster";
    world.items[404].found = true;
    world.items[404].name = "Sword";

    const ow::ui::EnchantmentLogView log{.target = 2, .caster = 3, .itemEntry = 404, .enchantSpell = 5678};
    const auto entry = ow::app::enchantmentLogEntry(world, log, 12.5);
    CHECK(entry.event == "ENCHANT_APPLIED");
    CHECK(entry.type == ow::ui::kEnchantApplied);
    CHECK(entry.sourceGuid == 3);
    CHECK(entry.destGuid == 2);
    REQUIRE(entry.args.size() == 11);
    const std::string joined = [&] {
        std::string out;
        for (const auto& arg : entry.args) {
            if (!out.empty()) {
                out += '|';
            }
            out += show(arg);
        }
        return out;
    }();
    // No DBC is mounted in most tests, so the enchant name is empty; the rest comes from the world.
    CHECK(joined == "12.5|ENCHANT_APPLIED|0x0000000000000003|Caster|1304|0x0000000000000002|Target|1304||404|Sword");
}

TEST_CASE("combat log: no caster is ENCHANT_REMOVED with a nil source") {
    World world;
    world.names[2] = "Target";
    const ow::ui::EnchantmentLogView log{.target = 2, .caster = 0, .itemEntry = 404, .enchantSpell = 5678};
    const auto entry = ow::app::enchantmentLogEntry(world, log, 1.0);
    CHECK(entry.event == "ENCHANT_REMOVED");
    CHECK(entry.type == ow::ui::kEnchantRemoved);
    REQUIRE(entry.args.size() == 11);
    CHECK(std::holds_alternative<std::monostate>(entry.args[3]));
    // COMBATLOG_OBJECT_NONE as a signed int: the original's ENCHANT_REMOVED for Owdk's sword had -2147483648 (T-0522).
    CHECK(std::get<double>(entry.args[4]) == -2147483648.0);
    CHECK(std::get<std::string>(entry.args[6]) == "Target");
    CHECK(std::get<std::string>(entry.args[10]) == "UNKNOWNOBJECT");
}

TEST_CASE("combat log: 0x00751050 drops an id with no DBC row") {
    const World world;
    CHECK_FALSE(ow::app::acceptsEnchantmentLog(world, 5678)); // no DBC mounted
}

TEST_CASE("combat log: 0x00751050's DBC-row and +0x40 bit 2 gate" * doctest::skip(!ow::test::clientDir())) {
    World world;
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    const ow::db::Database db(fs);
    world.db = &db;
    const auto table = db.table<ow::db::schema::SpellItemEnchantment>();
    REQUIRE(table.has_value());
    std::uint32_t accepted = 0;
    std::uint32_t rejected = 0;
    for (std::uint32_t i = 0; i < table->get().file()->recordCount(); ++i) {
        const auto row = table->get().file()->record(i);
        if ((row.getUInt8(ow::db::schema::SpellItemEnchantment::kFlags) & 2U) != 0) {
            rejected = row.getUInt32(ow::db::schema::SpellItemEnchantment::kId);
        } else if (accepted == 0) {
            accepted = row.getUInt32(ow::db::schema::SpellItemEnchantment::kId);
        }
        if (accepted != 0 && rejected != 0) {
            break;
        }
    }
    // T-0524: the flags are column 32 (17 rows of 3.3.5a have 0x2); the test once read a name column and found none.
    REQUIRE(accepted != 0);
    REQUIRE(rejected != 0);
    CHECK(ow::app::acceptsEnchantmentLog(world, accepted));
    if (rejected != 0) {
        CHECK_FALSE(ow::app::acceptsEnchantmentLog(world, rejected));
    }
    CHECK_FALSE(ow::app::acceptsEnchantmentLog(world, 0xFFFFFFFFU));
}

TEST_CASE("combat log: the cast entries and the spells the log hides (T-0523)") {
    // Compared with the original (Owcastbar): SPELL_CAST_SUCCESS for Frost Nova, no destination, and for Arcane
    // Intellect on ourselves; SPELL_CAST_FAILED for a Fireball without a target, "No target" last.
    World world;
    world.playerGuid = 0x432;
    world.names[0x432] = "Owcastbar";
    ow::app::SpellInfo nova;
    nova.id = 122;
    nova.name = "Frost Nova";
    nova.schoolMask = 16;
    const auto join = [](const ow::ui::CombatLogEntry& e) {
        std::string out;
        for (const auto& arg : e.args) {
            out += (out.empty() ? "" : "|") + show(arg);
        }
        return out;
    };
    const auto success = ow::app::spellCastEntry(world, ow::ui::kSpellCastSuccess, nova, 0x432, 0, std::nullopt, 1.0);
    CHECK(success.event == "SPELL_CAST_SUCCESS");
    CHECK(
        join(success) ==
        "1|SPELL_CAST_SUCCESS|0x0000000000000432|Owcastbar|1297|0x0000000000000000|nil|-2147483648|122|Frost Nova|16");
    ow::app::SpellInfo fireball;
    fireball.id = 133;
    fireball.name = "Fireball";
    fireball.schoolMask = 4;
    fireball.castTime = 1500;
    const auto failed = ow::app::spellCastEntry(world, ow::ui::kSpellCastFailed, fireball, 0x432, 0,
                                                std::string_view("No target"), 2.0);
    CHECK(join(failed) ==
          "2|SPELL_CAST_FAILED|0x0000000000000432|Owcastbar|1297|0x0000000000000000|nil|-2147483648|133|Fireball|4|"
          "No target");
    // 0x0071AD20: a cast time of 0 is an instant (SUCCESS), Attributes 0x2 counts as one that never ends.
    CHECK(ow::app::hasCastTime(fireball));
    CHECK_FALSE(ow::app::hasCastTime(nova));
    nova.attributes[0] = 0x2;
    CHECK(ow::app::hasCastTime(nova));
    // 0x0074D3F0: Attributes 0x180, no name, LEARN_SPELL (36) or AttributesEx4 0x1 keep a spell out of the log.
    CHECK_FALSE(ow::app::hiddenFromCombatLog(fireball));
    fireball.effect[1] = 36;
    CHECK(ow::app::hiddenFromCombatLog(fireball));
    fireball.effect[1] = 0;
    fireball.attributes[4] = 0x1;
    CHECK(ow::app::hiddenFromCombatLog(fireball));
}
