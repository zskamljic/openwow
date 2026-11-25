#pragma once
/// @file item_push_events.hpp
/// The Lua events around a self item push, in the order captured from the original on `.additem 2589 3`
/// (T-0519): BAG_UPDATE(0, -2, -4), UNIT_INVENTORY_CHANGED(player), ITEM_PUSH, CHAT_MSG_LOOT, then the same
/// three BAG_UPDATEs again. 0x00523900 signals ITEM_PUSH before it adds the chat line; the two bag rounds come
/// from the update-object packets before and after the push, which openwow coalesces into one frame.

#include "ow/ui/game_world.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ow::app {

/// One script event, in the shape `fireAll` takes.
struct UiEvent {
    std::string name;
    std::vector<ui::EventArg> args;
};

/// The three BAG_UPDATEs 0x005D7070 sends for the player (backpack, keyring and bank), as doubles.
[[nodiscard]] std::vector<UiEvent> playerBagUpdateEvents();

/// UNIT_INVENTORY_CHANGED("player"), which the captured push fires between the bag events and ITEM_PUSH.
[[nodiscard]] UiEvent playerInventoryChangedEvent();

/// ITEM_PUSH(bag, icon) for a self push (0x00523900's event 0xF8); null when the push was for somebody else.
[[nodiscard]] std::optional<UiEvent> itemPushSignalEvent(const ui::ItemPushEffects& effects);

/// The batches to interleave, each in the order its producer already gives.
struct ItemPushEventParts {
    std::vector<UiEvent> inventory; ///< BAG_UPDATEs from the update blocks before the push
    std::vector<UiEvent> unit;      ///< UNIT_INVENTORY_CHANGED and the other watched-unit events
    std::vector<UiEvent> push;      ///< ITEM_PUSH (0x00523900 signals it before Chat_AddLine)
    std::vector<UiEvent> chat;      ///< the chat lines' events, including this push's CHAT_MSG_LOOT
    std::vector<UiEvent> postChat;  ///< the tutorials and quest-item update 0x00523900 does after the line
    std::vector<UiEvent> refresh;   ///< BAG_UPDATEs from the update blocks after the push
    bool selfPush = false;          ///< whether to add the captured UNIT_INVENTORY_CHANGED before ITEM_PUSH
};

/// The batches in the client's order. Kept as data so the exact nine-event sequence is testable without a window.
[[nodiscard]] std::vector<UiEvent> orderItemPushEvents(ItemPushEventParts parts);

} // namespace ow::app
