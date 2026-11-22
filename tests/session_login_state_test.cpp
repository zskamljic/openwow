/// @file session_login_state_test.cpp
/// The login-time player state packets in Session (T-0185): each handler keeps what the packet said,
/// the MOTD also lands in the chat log, and the cinematic is taken once.
#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/chat.hpp"
#include "ow/net/login_state.hpp"
#include "ow/net/opcodes.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using ow::test::SessionFixture;
namespace opcode = ow::net::opcode;

TEST_CASE("session: a standing packet records the original's chat, rank and tutorial decisions") {
    using ow::net::uf::UNIT_FIELD_LEVEL;
    SessionFixture f({{ow::net::uf::UNIT_FIELD_HEALTH, 100}, {UNIT_FIELD_LEVEL, 10}});
    auto& session = f.session();
    session.setReputationBaseLookup([](std::uint32_t index, std::uint8_t, std::uint8_t) -> std::optional<std::int32_t> {
        return index == 5 ? std::optional<std::int32_t>(0) : std::nullopt;
    });
    session.setGameUiInWorld(); // computes the bases from the lookup, as GameUI_EnterWorld does

    ow::core::ByteWriter init;
    init.put(std::uint32_t{ow::net::kFactionCount});
    for (std::uint32_t i = 0; i < ow::net::kFactionCount; ++i) {
        init.put(static_cast<std::uint8_t>(i == 5 ? 0x1 : 0)).put(std::int32_t{0});
    }
    f.deliver(opcode::SMSG_INITIALIZE_FACTIONS, std::move(init).data());

    ow::core::ByteWriter standing;
    standing.put(0.0f).put(std::uint8_t{1}).put(std::uint32_t{1}).put(std::uint32_t{5}).put(std::int32_t{4000});
    f.deliver(opcode::SMSG_SET_FACTION_STANDING, std::move(standing).data());

    auto notices = session.takeFactionStandingNotices();
    REQUIRE(notices.size() == 1);
    REQUIRE(notices[0].changes.size() == 1);
    const auto& change = notices[0].changes[0];
    CHECK(change.index == 5);
    CHECK(change.delta == 4000);
    CHECK(change.oldRank == 3);
    CHECK(change.newRank == 4);
    CHECK(change.message);
    CHECK_FALSE(change.generic);
    CHECK(change.rankMessage);
    CHECK(change.rankUp);
    CHECK_FALSE(change.newlyAdded);
    CHECK(notices[0].showIncrease);
    CHECK(notices[0].questLogUpdate);
    CHECK(notices[0].rankEffect);
    CHECK(notices[0].tutorialTrigger);
    CHECK(session.loginState().tutorialFlags.at(0) == (1U << 15));
    CHECK(session.loginState().factionStandings.at(5).flags == 0x1);
    CHECK(session.takeFactionStandingNotices().empty());
}

TEST_CASE("session: outgoing faction packets obey the original's guards") {
    using ow::net::uf::PLAYER_FIELD_WATCHED_FACTION_INDEX;
    SessionFixture f({{ow::net::uf::UNIT_FIELD_HEALTH, 100}, {PLAYER_FIELD_WATCHED_FACTION_INDEX, 7}});
    auto& session = f.session();
    session.setReputationBaseLookup([](std::uint32_t index, std::uint8_t, std::uint8_t) -> std::optional<std::int32_t> {
        return index == 5 ? std::optional<std::int32_t>(-4000) : std::nullopt;
    });
    session.setGameUiInWorld();
    const auto setFlags = [&](std::uint8_t flags) {
        ow::core::ByteWriter init;
        init.put(std::uint32_t{ow::net::kFactionCount});
        for (std::uint32_t i = 0; i < ow::net::kFactionCount; ++i) {
            init.put(static_cast<std::uint8_t>(i == 5 ? flags : 0)).put(std::int32_t{0});
        }
        f.deliver(opcode::SMSG_INITIALIZE_FACTIONS, std::move(init).data());
    };
    setFlags(0x1);

    const auto countSent = [&](std::uint32_t opcode) {
        std::size_t n = 0;
        for (const auto& sent : f.transport().sent()) {
            n += sent.opcode == opcode;
        }
        return n;
    };
    const auto payloadOf = [&](std::uint32_t opcode) {
        for (const auto& sent : f.transport().sent()) {
            if (sent.opcode == opcode) {
                return sent.payload;
            }
        }
        return std::vector<std::uint8_t>{};
    };

    f.transport().clearSent();
    session.setWatchedFaction(7); // already watching: no packet (0x005D0BA0)
    CHECK(countSent(opcode::CMSG_SET_WATCHED_FACTION) == 0);
    session.setWatchedFaction(5);
    CHECK(countSent(opcode::CMSG_SET_WATCHED_FACTION) == 1);

    f.transport().clearSent();
    session.setFactionAtWar(5, false); // rank 1: the client refuses peace (0x005D0A10)
    CHECK(countSent(opcode::CMSG_SET_FACTION_ATWAR) == 0);
    setFlags(0x11); // flag 0x10: at war cannot be started
    f.transport().clearSent();
    session.setFactionAtWar(5, true);
    CHECK(countSent(opcode::CMSG_SET_FACTION_ATWAR) == 1);
    const auto warPayload = payloadOf(opcode::CMSG_SET_FACTION_ATWAR);
    REQUIRE(warPayload.size() == 5);
    CHECK(warPayload[4] == 0);

    f.transport().clearSent();
    setFlags(0x3);
    f.transport().clearSent();
    session.setFactionAtWar(5, false);
    CHECK(countSent(opcode::CMSG_SET_FACTION_ATWAR) == 0); // rank 1 still refuses
}

TEST_CASE("session: login-time player state is kept") {
    SessionFixture f;
    auto& session = f.session();

    // SMSG_SET_PROFICIENCY, twice: the masks are kept per item class.
    f.deliver(opcode::SMSG_SET_PROFICIENCY, {0x02, 0x00, 0x80, 0x00, 0x00});
    f.deliver(opcode::SMSG_SET_PROFICIENCY, {0x04, 0x02, 0x00, 0x00, 0x00});
    REQUIRE(session.loginState().proficiencies.size() == 2);
    CHECK(session.loginState().proficiencies.at(2) == 0x8000);
    CHECK(session.loginState().proficiencies.at(4) == 2);

    // SMSG_INITIALIZE_FACTIONS: 128 standings, one of them with a reputation.
    ow::core::ByteWriter factions;
    factions.put(std::uint32_t{ow::net::kFactionCount});
    for (std::size_t i = 0; i < ow::net::kFactionCount; ++i) {
        factions.put(static_cast<std::uint8_t>(i == 72 ? 0x02 : 0)).put(std::int32_t{i == 72 ? 900 : 0});
    }
    f.deliver(opcode::SMSG_INITIALIZE_FACTIONS, std::move(factions).data());
    CHECK(session.loginState().factionStandings[72].flags == 0x02);
    CHECK(session.loginState().factionStandings[72].standing == 900);
    CHECK(session.loginState().factionStandings[0].standing == 0);
    // A shorter table overwrites only its own records (0x005D2E30).
    ow::core::ByteWriter firstTwo;
    firstTwo.put(std::uint32_t{2})
        .put(std::uint8_t{0})
        .put(std::int32_t{10})
        .put(std::uint8_t{0})
        .put(std::int32_t{20});
    f.deliver(opcode::SMSG_INITIALIZE_FACTIONS, std::move(firstTwo).data());
    CHECK(session.loginState().factionStandings[1].standing == 20);
    CHECK(session.loginState().factionStandings[72].standing == 900);

    // SMSG_SET_FORCED_REACTIONS: a script making faction 14 friendly; a later packet replaces it.
    ow::core::ByteWriter forced;
    forced.put(std::uint32_t{1}).put(std::uint32_t{14}).put(std::uint32_t{4});
    f.deliver(opcode::SMSG_SET_FORCED_REACTIONS, std::move(forced).data());
    REQUIRE(session.loginState().forcedReactions.size() == 1);
    CHECK(session.loginState().forcedReactions[0].faction == 14);
    CHECK(session.loginState().forcedReactions[0].reaction == 4);
    f.deliver(opcode::SMSG_SET_FORCED_REACTIONS, {0x00, 0x00, 0x00, 0x00});
    CHECK(session.loginState().forcedReactions.empty());

    // SMSG_BINDPOINTUPDATE.
    ow::core::ByteWriter bind;
    bind.put(-8945.0f).put(-132.5f).put(83.5f).put(std::uint32_t{0}).put(std::uint32_t{12});
    f.deliver(opcode::SMSG_BINDPOINTUPDATE, std::move(bind).data());
    const auto bindPoint = session.loginState().bindPoint;
    REQUIRE(bindPoint.has_value());
    if (bindPoint) {
        CHECK(bindPoint->x == doctest::Approx(-8945.0f));
        CHECK(bindPoint->map == 0);
        CHECK(bindPoint->area == 12);
    }

    // SMSG_TUTORIAL_FLAGS: 32 bytes of bits.
    ow::core::ByteWriter tutorials;
    tutorials.put(std::uint32_t{0x00000006}).put(std::uint32_t{0x00000200});
    for (int i = 0; i < 6; ++i) {
        tutorials.put(std::uint32_t{0});
    }
    f.deliver(opcode::SMSG_TUTORIAL_FLAGS, std::move(tutorials).data());
    CHECK(session.loginState().tutorialFlags[0] == 6);
    CHECK(session.loginState().tutorialFlags[1] == 0x200);
    CHECK(session.loginState().tutorialFlags[7] == 0);

    // SMSG_MOTD: kept, and queued in the chat log as the server's own lines.
    ow::core::ByteWriter motd;
    motd.put(std::uint32_t{2}).cstring("Welcome.").cstring("Have fun.");
    f.deliver(opcode::SMSG_MOTD, std::move(motd).data());
    REQUIRE(session.loginState().motd.size() == 2);
    CHECK(session.loginState().motd[0] == "Welcome.");
    const auto lines = session.takeChatLines();
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].type == ow::net::ChatType::System);
    CHECK(lines[0].text == "Welcome.");
    CHECK(lines[1].text == "Have fun.");

    // SMSG_FEATURE_SYSTEM_STATUS.
    f.deliver(opcode::SMSG_FEATURE_SYSTEM_STATUS, {0x01, 0x02});
    const auto features = session.loginState().featureSystemStatus;
    REQUIRE(features.has_value());
    if (features) {
        CHECK(features->complaintSystem == 1);
        CHECK(features->voiceChat == 2);
    }

    // SMSG_TRIGGER_CINEMATIC: a pending id the app takes once.
    f.deliver(opcode::SMSG_TRIGGER_CINEMATIC, {0x51, 0x00, 0x00, 0x00});
    const auto cinematic = session.takeCinematic();
    REQUIRE(cinematic.has_value());
    if (cinematic) {
        CHECK(*cinematic == 81);
    }
    CHECK_FALSE(session.takeCinematic().has_value());
}

TEST_CASE("session: a tutorial flags once, or goes out when tutorials are hidden") {
    SessionFixture f;
    auto& session = f.session();
    // 0x00530840 does nothing until the flags packet has provided DAT_00BD1AE0.
    CHECK_FALSE(session.triggerTutorial(7, true));

    ow::core::ByteWriter flags;
    for (int i = 0; i < 8; ++i) {
        flags.put(std::uint32_t{0});
    }
    f.deliver(opcode::SMSG_TUTORIAL_FLAGS, std::move(flags).data());
    CHECK(session.triggerTutorial(7, true)); // TUTORIAL_TRIGGER(8) is the app's half
    // 0x00530840 fires the event before setting the bit, so a handler still sees it unset.
    CHECK(session.loginState().tutorialFlags[0] == 0);
    session.confirmTutorial(7);
    CHECK_FALSE(session.triggerTutorial(7, true)); // the bit is now set
    CHECK(f.sent(opcode::CMSG_TUTORIAL).empty());

    // With showTutorials off, 0x00530450 sends the index as a u32 instead of firing the event.
    CHECK_FALSE(session.triggerTutorial(8, false));
    const auto sent = f.sent(opcode::CMSG_TUTORIAL);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0] == std::vector<std::uint8_t>{8, 0, 0, 0});
    CHECK_FALSE(session.triggerTutorial(8, true));
    CHECK(f.sent(opcode::CMSG_TUTORIAL).size() == 1);
}

TEST_CASE("session: a malformed login-state packet is a parse error, not state") {
    SessionFixture f;
    auto& session = f.session();
    f.deliver(opcode::SMSG_SET_PROFICIENCY, {0x02, 0x00}); // truncated
    ow::core::ByteWriter factions;                         // more standings than the client's table holds
    factions.put(std::uint32_t{ow::net::kFactionCount + 1});
    for (std::size_t i = 0; i <= ow::net::kFactionCount; ++i) {
        factions.put(std::uint8_t{0}).put(std::int32_t{1});
    }
    f.deliver(opcode::SMSG_INITIALIZE_FACTIONS, std::move(factions).data());
    f.deliver(opcode::SMSG_TRIGGER_CINEMATIC, {}); // truncated
    CHECK(session.stats().parseErrors == 3);
    CHECK(session.loginState().proficiencies.empty());
    CHECK(session.loginState().factionStandings[0].standing == 0);
    CHECK_FALSE(session.takeCinematic().has_value());
}
