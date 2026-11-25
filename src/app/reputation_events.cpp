#include "ow/app/reputation_events.hpp"

#include <utility>

namespace ow::app {

std::vector<UiEvent> orderFactionEvents(FactionEventParts parts) {
    // orig: NetClient_HandleSetFactionStanding 0x005D20A0 signals 0x16A after its per-entry chat lines and
    // quest-log/tutorial work; the chat pump fires those lines before this event (T-0498).
    if (parts.update) {
        parts.chat.push_back({.name = "UPDATE_FACTION", .args = {}});
    }
    return std::move(parts.chat);
}

} // namespace ow::app
