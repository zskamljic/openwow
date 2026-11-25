/// @file app_item_push_test.cpp
/// The nine Lua events of the captured `.additem 2589 3` push (T-0519): 0x00523900 signals ITEM_PUSH before
/// Chat_AddLine's CHAT_MSG_LOOT, and the original's two update-object rounds fire BAG_UPDATE 0/-2/-4 around them.
/// The expected sequence comes from the original's event trace, not from openwow's output.
#include "ow/app/item_push_events.hpp"

#include "ow/net/query.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/log_lines.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

constexpr std::uint64_t kPlayer = 0x11;
constexpr std::uint32_t kLinen = 2589;

struct World : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::map<std::uint32_t, ow::net::ItemStats> items;

    World() {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = kPlayer;
        create.objectType = ow::net::ObjectTypeId::Player;
        manager.apply(create);
        manager.find(kPlayer)->setField(ow::net::uf::UNIT_FIELD_LEVEL, 10);
        ow::net::ItemStats linen;
        linen.found = true;
        linen.name = "Linen Cloth";
        linen.quality = 1;
        linen.displayId = 0;
        items.emplace(kLinen, linen);
    }

    [[nodiscard]] const ow::object::ObjectManager& objects() const override { return manager; }
    [[nodiscard]] std::uint64_t player() const override { return kPlayer; }
    [[nodiscard]] std::uint64_t target() const override { return 0; }
    [[nodiscard]] std::uint64_t focus() const override { return 0; }
    [[nodiscard]] std::uint64_t mouseover() const override { return 0; }
    [[nodiscard]] std::string_view name(const ow::object::Object&) const override { return "Owdk"; }
    [[nodiscard]] int reaction(const ow::object::Object&, const ow::object::Object&) const override { return 3; }
    [[nodiscard]] bool canAttack(const ow::object::Object&, const ow::object::Object&) const override { return false; }
    [[nodiscard]] const ow::net::CreatureName* creature(const ow::object::Object&) const override { return nullptr; }
    [[nodiscard]] const ow::net::ItemStats* item(const std::uint32_t entry) const override {
        const auto it = items.find(entry);
        return it != items.end() ? &it->second : nullptr;
    }
    [[nodiscard]] const ow::db::Database* database() const override { return nullptr; }
    [[nodiscard]] std::string itemIcon(const std::uint32_t) const override { return "INV_Fabric_Linen_01"; }
    [[nodiscard]] bool tutorialSet(const std::uint8_t) const override { return false; }
};

std::string show(const ow::app::UiEvent& event) {
    std::string out = event.name + "(";
    for (std::size_t i = 0; i < event.args.size(); ++i) {
        if (i != 0) {
            out += ',';
        }
        if (const auto* nil = std::get_if<std::monostate>(&event.args[i])) {
            (void)nil;
            out += "nil";
        } else if (const auto* text = std::get_if<std::string>(&event.args[i])) {
            out += *text;
        } else if (const auto* number = std::get_if<double>(&event.args[i])) {
            out += std::format("{}", *number);
        } else {
            out += std::get<bool>(event.args[i]) ? "true" : "false";
        }
    }
    return out + ")";
}

std::vector<ow::app::UiEvent> asUiEvents(const std::vector<ow::ui::ChatState::Event>& events) {
    std::vector<ow::app::UiEvent> out;
    out.reserve(events.size());
    for (const auto& e : events) {
        out.push_back({.name = e.name, .args = e.args});
    }
    return out;
}

} // namespace

TEST_CASE("app: a stacked item push fires the original's nine events in order") {
    const World world;
    ow::net::ItemPushResult push;
    push.player = kPlayer;
    push.created = 1;
    push.showInChat = 1;
    push.bag = 0xFF;
    push.slot = 24;
    push.itemEntry = kLinen;
    push.count = 3;

    // The item cache has the linen, so the client can signal ITEM_PUSH (0x00523900) and print its line at once.
    const auto effects = ow::ui::itemPushEffects(world, push);
    REQUIRE(effects.self);
    const auto signal = ow::app::itemPushSignalEvent(effects);
    REQUIRE(signal.has_value());
    const std::vector<ow::app::UiEvent> pushEvents{*signal};
    const auto lines = ow::ui::itemPushLines(world, push);
    REQUIRE(lines.has_value());
    REQUIRE(lines->size() == 1);
    ow::ui::ChatState chat;
    const auto chatEvents = asUiEvents(chat.lineEvents(world, (*lines)[0], [](const std::string_view key) {
        return key == "LOOT_ITEM_CREATED_SELF_MULTIPLE" ? std::string("You create: %sx%d.") : std::string{};
    }));
    REQUIRE(chatEvents.size() == 1);

    const auto ordered = ow::app::orderItemPushEvents({
        .inventory = ow::app::playerBagUpdateEvents(),
        .unit = {},
        .push = pushEvents,
        .chat = chatEvents,
        .postChat = {},
        .refresh = ow::app::playerBagUpdateEvents(),
        .selfPush = true,
    });
    REQUIRE(ordered.size() == 9);
    CHECK(show(ordered[0]) == "BAG_UPDATE(0)");
    CHECK(show(ordered[1]) == "BAG_UPDATE(-2)");
    CHECK(show(ordered[2]) == "BAG_UPDATE(-4)");
    CHECK(show(ordered[3]) == "UNIT_INVENTORY_CHANGED(player)");
    CHECK(show(ordered[4]) == "ITEM_PUSH(0,Interface\\Icons\\INV_Fabric_Linen_01)");
    CHECK(ordered[5].name == "CHAT_MSG_LOOT");
    REQUIRE(ordered[5].args.size() >= 1);
    CHECK(std::get<std::string>(ordered[5].args[0]) ==
          "You create: |cffffffff|Hitem:2589:0:0:0:0:0:0:0:10|h[Linen Cloth]|h|rx3.");
    CHECK(show(ordered[6]) == "BAG_UPDATE(0)");
    CHECK(show(ordered[7]) == "BAG_UPDATE(-2)");
    CHECK(show(ordered[8]) == "BAG_UPDATE(-4)");
}
