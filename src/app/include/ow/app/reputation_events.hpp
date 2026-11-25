#pragma once
/// @file reputation_events.hpp
/// The event order at the end of SMSG_SET_FACTION_STANDING (0x005D20A0): the two GlobalStrings chat lines are
/// added by FUN_0050B8C0/FUN_0050BA10 while the packet is read, then FrameScript_SignalEvent(0x16A) fires
/// UPDATE_FACTION when the handler finishes. Kept as data so the frame's order is testable without a window.

#include "ow/app/item_push_events.hpp"

#include <vector>

namespace ow::app {

/// The batches of this frame that the standing handler emits, each already in its own order.
struct FactionEventParts {
    std::vector<UiEvent> chat; ///< the standing lines' CHAT_MSG_* events
    bool update = false;       ///< UPDATE_FACTION from the sync before this frame's events (T-0498)
};

/// The batches in the client's order: chat lines first, UPDATE_FACTION last (0x005D20A0's final call).
[[nodiscard]] std::vector<UiEvent> orderFactionEvents(FactionEventParts parts);

} // namespace ow::app
