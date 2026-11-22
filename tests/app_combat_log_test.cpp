/// @file app_combat_log_test.cpp
/// The packet -> combat-log entry step (T-0363): the enchant name from SpellItemEnchantment.dbc, the item name
/// from the item cache, the FLAG bits from 0x0074DCB0 and the 11-argument order from 0x0074E290.
#include "ow/app/combat_log.hpp"

#include "ow/net/query.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/game_world.hpp"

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
    CHECK(std::get<double>(entry.args[4]) == 0.0);
    CHECK(std::get<std::string>(entry.args[6]) == "Target");
    CHECK(std::get<std::string>(entry.args[10]) == "UNKNOWNOBJECT");
}
