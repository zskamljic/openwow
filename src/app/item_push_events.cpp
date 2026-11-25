#include "ow/app/item_push_events.hpp"

#include <utility>

namespace ow::app {

std::vector<UiEvent> playerBagUpdateEvents() {
    // orig: Container_SignalBagUpdate 0x005D7070 fires the player's 0, -2 and -4 in that order.
    std::vector<UiEvent> out;
    out.reserve(3);
    for (const double bag : {0.0, -2.0, -4.0}) {
        out.push_back({.name = "BAG_UPDATE", .args = {bag}});
    }
    return out;
}

UiEvent playerInventoryChangedEvent() {
    // The watcher callback 0x0060C260 signals unit event 0x93 (UNIT_INVENTORY_CHANGED); the captured push has
    // its arg as "player" between the two bag rounds (T-0519).
    return {.name = "UNIT_INVENTORY_CHANGED", .args = {std::string("player")}};
}

std::optional<UiEvent> itemPushSignalEvent(const ui::ItemPushEffects& effects) {
    if (!effects.self) {
        return std::nullopt;
    }
    // orig: GameUI_ItemPushResult 0x00523900 signals event 0xF8 before Chat_AddLine's 0x1B line.
    return UiEvent{.name = "ITEM_PUSH", .args = {static_cast<double>(effects.bag), effects.icon}};
}

std::vector<UiEvent> orderItemPushEvents(ItemPushEventParts parts) {
    std::vector<UiEvent> out;
    const auto append = [&out](std::vector<UiEvent>& events) {
        out.insert(out.end(), std::make_move_iterator(events.begin()), std::make_move_iterator(events.end()));
    };
    append(parts.inventory);
    if (parts.selfPush) {
        out.push_back(playerInventoryChangedEvent());
    }
    append(parts.unit);
    append(parts.push);
    append(parts.chat);
    append(parts.postChat);
    append(parts.refresh);
    return out;
}

} // namespace ow::app
