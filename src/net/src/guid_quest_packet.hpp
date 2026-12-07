#pragma once

// Internal helper for the two quest-giver packets whose payload is the npc's guid and the quest id:
// CMSG_QUESTGIVER_COMPLETE_QUEST (0x006D4D40) and CMSG_QUESTGIVER_REQUEST_REWARD (0x006D4DD0).

#include "ow/core/bytes.hpp"

#include <cstdint>
#include <utility>
#include <vector>

namespace ow::net {

inline std::vector<std::uint8_t> buildGuidQuestPacket(std::uint64_t guid, std::uint32_t quest) {
    core::ByteWriter w;
    w.put(guid).put(quest);
    return std::move(w).data();
}

} // namespace ow::net
