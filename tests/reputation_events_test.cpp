/// @file reputation_events_test.cpp
/// T-0498: a standing change processed in one frame fires its two chat lines and then UPDATE_FACTION. The
/// expected order is the end of NetClient_HandleSetFactionStanding (0x005D20A0): the two GlobalStrings lines
/// are added first (FUN_0050B8C0/FUN_0050BA10), and FrameScript_SignalEvent(0x16A) is the handler's last call.
#include "ow/app/reputation_events.hpp"

#include "ow/object/object_manager.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/reputation_state.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

struct World : ow::ui::GameWorld {
    ow::object::ObjectManager manager;

    [[nodiscard]] const ow::object::ObjectManager& objects() const override { return manager; }
    [[nodiscard]] std::uint64_t player() const override { return 1; }
    [[nodiscard]] std::uint64_t target() const override { return 0; }
    [[nodiscard]] std::uint64_t focus() const override { return 0; }
    [[nodiscard]] std::uint64_t mouseover() const override { return 0; }
    [[nodiscard]] std::string_view name(const ow::object::Object&) const override { return "Owdk"; }
    [[nodiscard]] int reaction(const ow::object::Object&, const ow::object::Object&) const override { return 3; }
    [[nodiscard]] bool canAttack(const ow::object::Object&, const ow::object::Object&) const override { return false; }
    [[nodiscard]] const ow::net::CreatureName* creature(const ow::object::Object&) const override { return nullptr; }
};

std::vector<ow::app::UiEvent> asUiEvents(const std::vector<ow::ui::ChatState::Event>& events) {
    std::vector<ow::app::UiEvent> out;
    out.reserve(events.size());
    for (const auto& event : events) {
        out.push_back({.name = event.name, .args = event.args});
    }
    return out;
}

ow::ui::FactionStandingEventView standingChange() {
    ow::ui::FactionStandingEventView packet;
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
    return packet;
}

} // namespace

TEST_CASE("reputation: a standing change fires UPDATE_FACTION after its chat lines (T-0498)") {
    const auto name = [](std::uint32_t id) { return id == 469 ? std::string("Darnassus") : std::string{}; };
    const auto globalText = [](std::string_view key) {
        if (key == "FACTION_STANDING_INCREASED") {
            return std::string("Reputation with %s increased by %d.");
        }
        if (key == "FACTION_STANDING_LABEL5") {
            return std::string("Friendly");
        }
        if (key == "FACTION_STANDING_CHANGED") {
            return std::string("%s with %s.");
        }
        return std::string(key);
    };

    const auto lines = ow::ui::factionStandingLines(standingChange(), name, globalText);
    REQUIRE(lines.size() == 2); // 0x0050B8C0's delta line, then 0x0050BA10's rank line
    ow::ui::ChatState chat;
    const World world;
    std::vector<ow::app::UiEvent> chatEvents;
    for (const auto& line : lines) {
        auto events = asUiEvents(chat.lineEvents(world, line, globalText));
        chatEvents.insert(chatEvents.end(), std::make_move_iterator(events.begin()),
                          std::make_move_iterator(events.end()));
    }
    REQUIRE(chatEvents.size() == 2);
    CHECK(chatEvents[0].name == "CHAT_MSG_COMBAT_FACTION_CHANGE"); // type 0x23
    CHECK(chatEvents[1].name == "CHAT_MSG_SYSTEM");                // type 0x00

    // syncReputation() ran at this frame's start, so the flag is already set when the standing lines are fired.
    const auto events = ow::app::orderFactionEvents({.chat = std::move(chatEvents), .update = true});
    REQUIRE(events.size() == 3);
    CHECK(events[0].name == "CHAT_MSG_COMBAT_FACTION_CHANGE");
    REQUIRE(events[0].args.size() >= 1);
    CHECK(std::get<std::string>(events[0].args[0]) == "Reputation with Darnassus increased by 100.");
    CHECK(events[1].name == "CHAT_MSG_SYSTEM");
    REQUIRE(events[1].args.size() >= 1);
    CHECK(std::get<std::string>(events[1].args[0]) == "Friendly with Darnassus.");
    CHECK(events[2].name == "UPDATE_FACTION");
}

TEST_CASE("reputation: no UPDATE_FACTION when the frame had no standing change") {
    const auto events = ow::app::orderFactionEvents({.chat = {}, .update = false});
    CHECK(events.empty());
}
