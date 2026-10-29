#pragma once

// Quest givers: the "!" or "?" the client draws over an NPC whose quests we can take, are doing, or
// can hand in. The packet carries only a status number per NPC; the client keeps it on the unit and
// the UI turns it into a marker (a later task - this module and Session only keep the data).
//
// Both packets are registered on the quest-giver dispatcher NetClient_HandleQuestGiver @ 0x006D7F10
// (build 12340), which handles 0x183 itself (0x006D11C0) and 0x418 (0x006D1230); both read a guid and
// a status byte per entry and store the byte with CGUnit_C's setter 0x00744400. See
// docs/protocol/quests.md.

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

// One NPC and the status the server gave it. The status is kept raw: it is a server-side enum (0
// none, 1 unavailable, ... 9; AzerothCore's QuestGiverStatus) whose meaning is the marker's, and the
// original client only maps it through a table (0x00A34F5C) when it draws.
struct QuestGiverStatus {
    std::uint64_t guid = 0;
    std::uint8_t status = 0;
};

// CMSG_QUESTGIVER_STATUS_QUERY (0x182): guid npc. The server answers with SMSG_QUESTGIVER_STATUS.
[[nodiscard]] std::vector<std::uint8_t> buildQuestGiverStatusQuery(std::uint64_t npc);

// SMSG_QUESTGIVER_STATUS (0x183): guid npc, u8 status - 9 bytes.
[[nodiscard]] std::expected<QuestGiverStatus, std::string> parseQuestGiverStatus(std::span<const std::uint8_t> payload);

// SMSG_QUESTGIVER_STATUS_MULTIPLE (0x418): u32 count, then count x (guid npc, u8 status). The count
// is bounded by the bytes left (9 per entry), as the original's reader is by its size check.
[[nodiscard]] std::expected<std::vector<QuestGiverStatus>, std::string>
parseQuestGiverStatusMultiple(std::span<const std::uint8_t> payload);

} // namespace ow::net
