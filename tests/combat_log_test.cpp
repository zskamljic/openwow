/// @file combat_log_test.cpp
/// The combat log's history, filters and Lua surface (T-0363; docs/re/combat-log.md). The expected argument order
/// and return values come from 0x0074E290 / 0x0074FA70 / 0x0074FAE0 / 0x0074FC20, not from the implementation.
#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/core/cvar.hpp"
#include "ow/ui/combat_log.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>

using ow::test::UiFixture;

namespace {

ow::ui::CombatLogEntry entry(std::string_view event = "ENCHANT_APPLIED", std::uint32_t sourceFlags = 0x511U,
                             bool sourceName = true) {
    using namespace ow::ui;
    CombatLogEntry e;
    e.event = event;
    e.type = event == "ENCHANT_APPLIED" ? kEnchantApplied : kEnchantRemoved;
    e.sourceGuid = 3;
    e.destGuid = 2;
    e.sourceFlags = sourceFlags;
    e.destFlags = 0x511U;
    e.args = {
        12.5,
        std::string(event),
        "0x0000000000000003",
        sourceName ? EventArg(std::string("Caster")) : kEventNil,
        static_cast<double>(sourceFlags),
        "0x0000000000000002",
        std::string("Target"),
        static_cast<double>(0x511U),
        std::string("Enchant"),
        404.0,
        std::string("Sword"),
    };
    return e;
}

struct Fixture : UiFixture {
    ow::core::CVarRegistry cvars;
    Fixture() {
        script->registerGameApi();
        ow::core::registerClientCVars(cvars, "enUS");
        ow::core::registerWorldCVars(cvars, "enUS");
        script->environment().cvars = &cvars;
    }
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
};

} // namespace

TEST_CASE("combat log: guids, event names and the enchantment types") {
    using namespace ow::ui;
    // Upper case: 0x0074D0D0 adds 0x37 to a digit over 9, and the original's COMBAT_LOG_EVENT_UNFILTERED for Owdk
    // reads "0x000000000000042E" (T-0522).
    CHECK(combatLogGuid(0x123456789ABCDEF0ULL) == "0x123456789ABCDEF0");
    CHECK(combatLogGuid(3) == "0x0000000000000003");
    CHECK(parseCombatLogGuid("0x123456789abcdef0") == 0x123456789ABCDEF0ULL);
    CHECK(parseCombatLogGuid("123456789ABCDEF0") == 0x123456789ABCDEF0ULL);
    CHECK_FALSE(parseCombatLogGuid("0x123").has_value());
    CHECK_FALSE(parseCombatLogGuid("0x123456789abcdeg0").has_value());
    CHECK(combatLogEventName(kEnchantApplied) == "ENCHANT_APPLIED");
    CHECK(combatLogEventName(kEnchantRemoved) == "ENCHANT_REMOVED");
    CHECK(combatLogEventName(0xFF).empty());
}

TEST_CASE("combat log: the cursor walks the stored entries and honours filters") {
    ow::ui::CombatLog log;
    CHECK(log.numEntries() == 0);
    CHECK_FALSE(log.setCurrentEntry(0));
    for (int i = 0; i < 3; ++i) {
        log.append(entry(i == 1 ? "ENCHANT_REMOVED" : "ENCHANT_APPLIED", i == 1 ? 0U : 0x511U));
    }
    CHECK(log.entryCount() == 3);
    CHECK(log.numEntries() == 3);

    REQUIRE(log.setCurrentEntry(0)); // index 0 is the newest entry
    CHECK(log.currentEntry()->args[1] == ow::ui::EventArg(std::string("ENCHANT_APPLIED")));
    CHECK(log.advanceEntry(-1)); // -1 walks towards older entries
    CHECK(log.currentEntry()->args[1] == ow::ui::EventArg(std::string("ENCHANT_REMOVED")));
    CHECK_FALSE(log.advanceEntry(2)); // two newer: past the newest
    CHECK(log.currentEntry() == nullptr);
    REQUIRE(log.setCurrentEntry(-1)); // the second newest
    CHECK(log.currentEntry()->args[1] == ow::ui::EventArg(std::string("ENCHANT_REMOVED")));
    REQUIRE(log.setCurrentEntry(1)); // a positive index counts from the oldest
    CHECK(log.currentEntry()->args[1] == ow::ui::EventArg(std::string("ENCHANT_APPLIED")));
    CHECK(log.setCurrentEntry(9) == false);

    ow::ui::CombatLogFilter filter;
    filter.events.emplace_back("ENCHANT_REMOVED");
    log.addFilter(filter);
    CHECK(log.numEntries() == 1);
    REQUIRE(log.setCurrentEntry(0));
    CHECK(log.currentEntry()->args[1] == ow::ui::EventArg(std::string("ENCHANT_REMOVED")));
    // A second filter ORs with the first, as 0x0074F6C0 does.
    ow::ui::CombatLogFilter byFlags;
    byFlags.allEvents = true;
    byFlags.sourceFlags = 0x511U;
    log.addFilter(byFlags);
    CHECK(log.numEntries() == 3);
    log.resetFilter();
    CHECK(log.numEntries() == 3);
    log.clear();
    CHECK(log.entryCount() == 0);
    CHECK(log.currentEntry() == nullptr);
}

TEST_CASE("combat log Lua: the 11 entry arguments, the cursor and the filters") {
    Fixture ui;
    CHECK(ui.eval("out = CombatLogGetNumEntries()") == "0");
    CHECK(ui.eval("out = CombatLogGetCurrentEntry() and 'yes' or 'no'") == "no");
    CHECK(ui.eval("out = CombatLogSetCurrentEntry(0) and 'yes' or 'no'") == "no");

    ui.script->environment().combatLog.append(entry());
    CHECK(ui.eval("out = CombatLogGetNumEntries()") == "1");
    CHECK(ui.eval("out = select('#', CombatLogGetCurrentEntry())") == "0");
    CHECK(ui.eval("out = CombatLogSetCurrentEntry(0) and 'yes' or 'no'") == "yes");
    CHECK(ui.eval("local a,b,c,d,e,f,g,h,i,j,k = CombatLogGetCurrentEntry() "
                  "out = table.concat({a,b,c,tostring(d),e,f,g,h,i,j,k}, '|')") ==
          "12.5|ENCHANT_APPLIED|0x0000000000000003|Caster|1297|0x0000000000000002|Target|1297|Enchant|404|Sword");
    CHECK(ui.eval("out = CombatLogAdvanceEntry(1) and 'yes' or 'no'") == "no");
    CHECK(ui.eval("out = CombatLogAdvanceEntry(-1) and 'yes' or 'no'") == "no");

    // A filter with no events and a source mask: the client's CombatLogAddFilter("", MASK, nil) hack.
    CHECK(ui.eval("CombatLogAddFilter('', 0x511, nil) out = CombatLogGetNumEntries()") == "0");
    CHECK(ui.eval("CombatLogAddFilter('ENCHANT_APPLIED', 0x511, nil) out = CombatLogGetNumEntries()") == "1");
    CHECK(ui.eval("CombatLogResetFilter() out = CombatLogGetNumEntries()") == "1");
    CHECK(ui.eval("CombatLogClearEntries() out = CombatLogGetNumEntries()") == "0");

    // A nil name is pushed as nil, not as an empty string.
    ui.script->environment().combatLog.append(entry("ENCHANT_REMOVED", 0U, false));
    REQUIRE(ui.eval("out = CombatLogSetCurrentEntry(0) and 'yes' or 'no'") == "yes");
    CHECK(ui.eval("out = tostring(select(4, CombatLogGetCurrentEntry()))") == "nil");
}

TEST_CASE("combat log Lua: COMBAT_LOG_EVENT payloads keep a nil argument") {
    Fixture ui;
    ui.files["Empty.toc"] = "";
    (void)ui.load("Empty.toc");
    CHECK(ui.eval("local f = CreateFrame('Frame') f:RegisterEvent('COMBAT_LOG_EVENT') "
                  "f:SetScript('OnEvent', function(_, e, ...) out = e "
                  ".. '|' .. tostring(select(1, ...)) .. '|' .. tostring(select(2, ...)) "
                  ".. '|' .. tostring(select(3, ...)) .. '|' .. tostring(select(4, ...)) "
                  ".. '|' .. tostring(select(5, ...)) .. '|' .. tostring(select(6, ...)) "
                  ".. '|' .. tostring(select(7, ...)) .. '|' .. tostring(select(8, ...)) "
                  ".. '|' .. tostring(select(9, ...)) .. '|' .. tostring(select(10, ...)) "
                  ".. '|' .. tostring(select(11, ...)) end) out = 'none'") == "none");
    const auto e = entry("ENCHANT_REMOVED", 0U, false);
    ui.script->fireEvent("COMBAT_LOG_EVENT", e.args);
    CHECK(ui.global("out") == "COMBAT_LOG_EVENT|12.5|ENCHANT_REMOVED|0x0000000000000003|nil|0|"
                              "0x0000000000000002|Target|1297|Enchant|404|Sword");
}
