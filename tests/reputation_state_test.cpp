/// @file reputation_state_test.cpp
/// T-0466: the visible faction list and its Lua answers, checked against the real client's
/// Faction.dbc (the same seven rows Owtwo sees) and against a small in-memory GameWorld.
#include "test_env.hpp"

#include "ow/db/database.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/reputation_state.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace {

using ow::net::FactionStanding;
using ow::ui::ReputationState;

// The seven standings Owtwo's server sends (the other 121 records are absent). Flags and base/standing
// values are the live 0x00C22B70 records read from the original with OWPEEK.
std::array<FactionStanding, ow::net::kFactionCount> owtwoStandings() {
    std::array<FactionStanding, ow::net::kFactionCount> out{};
    out[96] = {.flags = 0x0C, .standing = 0}; // Classic: header, no visible bit (its child adds the header)
    out[11] = {.flags = 0x19, .standing = 0}; // Alliance: header + cannot toggle at war
    out[21] = {.flags = 0x11, .standing = 0}; // Darnassus
    out[49] = {.flags = 0x11, .standing = 0}; // Exodar
    out[18] = {.flags = 0x11, .standing = 0}; // Gnomeregan Exiles
    out[20] = {.flags = 0x11, .standing = 0}; // Ironforge
    out[19] = {.flags = 0x11, .standing = 0}; // Stormwind
    return out;
}

} // namespace

TEST_CASE("reputation: Owtwo's seven visible rows from Faction.dbc" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);

    ReputationState state;
    state.load(db);
    REQUIRE(state.loaded());
    const auto standings = owtwoStandings();
    state.rebuild(standings, 1, 1, -1); // human warrior, no watched faction

    REQUIRE(state.numFactions() == 7);
    const std::array<std::string, 7> names{
        "Classic", "Alliance", "Darnassus", "Exodar", "Gnomeregan Exiles", "Ironforge", "Stormwind",
    };
    const std::array<int, 7> values{0, 3300, 3100, 3000, 3100, 3100, 4000};
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto info = state.info(static_cast<int>(i + 1));
        REQUIRE(info.has_value());
        CHECK(info->name == names[i]);
        CHECK(info->barValue == values[i]);
        CHECK(info->standingID == (i == 0 ? 4 : 5));
        CHECK(info->barMin == (i == 0 ? 0 : 3000));
        CHECK(info->barMax == (i == 0 ? 3000 : 9000));
        CHECK_FALSE(info->atWarWith);
        CHECK_FALSE(info->hasRep);
        CHECK_FALSE(info->isWatched);
        CHECK(info->isHeader == (i < 2));
        CHECK(info->isChild == (i >= 1));
        CHECK_FALSE(state.inactiveAt(static_cast<int>(i + 1)));
    }
    CHECK(state.selectedIndex() == 0);
    CHECK_FALSE(state.watchedInfo().has_value());

    // GetFactionInfoByID answers the same thing for a visible id, and still answers for one that is not shown.
    const auto byId = state.infoById(72);
    REQUIRE(byId.has_value());
    CHECK(byId->name == "Stormwind");
    CHECK(byId->barValue == 4000);
    const auto hidden = state.infoById(169); // Steamwheedle Cartel, no standing
    REQUIRE(hidden.has_value());
    CHECK(hidden->name == "Steamwheedle Cartel");
    CHECK(hidden->standingID == 4); // Faction.dbc's base, verified live on the original
}

TEST_CASE("reputation: at war, watched, selection and collapsed headers" * doctest::skip(!ow::test::clientDir())) {
    auto standings = owtwoStandings();
    standings[21].flags |= 0x02; // Darnassus at war

    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    ReputationState state;
    state.load(db);
    state.rebuild(standings, 1, 1, 21);

    REQUIRE(state.numFactions() == 7);
    const auto darnassus = state.info(3);
    REQUIRE(darnassus.has_value());
    CHECK(darnassus->atWarWith);
    CHECK(darnassus->isWatched);
    const auto watched = state.watchedInfo();
    REQUIRE(watched.has_value());
    CHECK(watched->name == "Darnassus");
    CHECK(watched->standingID == 5);
    CHECK(watched->barMin == 3000);
    CHECK(watched->barValue == 3100);

    state.selectFaction(47); // Ironforge's Faction.dbc id
    CHECK(state.selectedIndex() == 6);
    state.setCollapsed(469, true);
    CHECK(state.numFactions() < 7);
    CHECK_FALSE(state.info(3).has_value());
    state.setCollapsed(469, false);
    CHECK(state.numFactions() == 7);
}

TEST_CASE("reputation: standing packet chat lines") {
    using ow::ui::FactionStandingChangeView;
    using ow::ui::FactionStandingEventView;
    const auto name = [](std::uint32_t id) { return id == 469 ? std::string("Darnassus") : std::string{}; };
    const auto globalText = [](std::string_view key) {
        return key == "FACTION_STANDING_LABEL5" ? std::string("Friendly") : std::string(key);
    };

    FactionStandingEventView packet;
    packet.changes.push_back({
        .reputationIndex = 21,
        .factionId = 469,
        .delta = 100,
        .oldRank = 3,
        .newRank = 4,
        .message = true,
        .rankMessage = true,
        .rankUp = true,
    });
    auto lines = ow::ui::factionStandingLines(packet, name, globalText);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].origin == ow::ui::ChatLineView::Origin::Formatted);
    CHECK(lines[0].type == 0x23);
    CHECK(lines[0].notice == "FACTION_STANDING_INCREASED");
    REQUIRE(lines[0].noticeArgs.size() == 2);
    CHECK(lines[0].noticeArgs[0] == "Darnassus");
    CHECK(lines[0].noticeArgs[1] == "100");
    CHECK(lines[1].type == 0);
    CHECK(lines[1].notice == "FACTION_STANDING_CHANGED");
    REQUIRE(lines[1].noticeArgs.size() == 2);
    CHECK(lines[1].noticeArgs[0] == "Friendly");
    CHECK(lines[1].noticeArgs[1] == "Darnassus");

    packet.referBonus = 2.5f;
    packet.changes.front().generic = false;
    lines = ow::ui::factionStandingLines(packet, name, globalText);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].notice == "FACTION_STANDING_INCREASED_BONUS");
    REQUIRE(lines[0].noticeArgs.size() == 3);
    CHECK(lines[0].noticeArgs[2] == "2.5");
    const std::array args{std::string("Darnassus"), std::string("100"), std::string("2.5")};
    CHECK(ow::ui::fillFormat("Reputation with %s increased by %d. (+%.1f Refer-A-Friend bonus)", args) ==
          "Reputation with Darnassus increased by 100. (+2.5 Refer-A-Friend bonus)");

    packet.referBonus = 0.0f;
    packet.changes.front().message = true;
    packet.changes.front().generic = true;
    packet.changes.front().delta = -50;
    packet.changes.front().rankMessage = false;
    lines = ow::ui::factionStandingLines(packet, name, globalText);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].notice == "FACTION_STANDING_DECREASED_GENERIC");
    REQUIRE(lines[0].noticeArgs.size() == 1);
    CHECK(lines[0].noticeArgs[0] == "Darnassus");
}
