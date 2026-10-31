#pragma once

// Dying, the corpse, the spirit at the graveyard and being brought back. The state itself is not a
// packet: it is our own object's UNIT_FIELD_HEALTH (0 = dead) and PLAYER_FLAGS (the ghost bit), which
// the server sends in the ordinary update blocks. These four packets are the actions around it.
//
// All of it read out of Wow.exe (build 12340); see docs/protocol/death.md.

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

// CMSG_REPOP_REQUEST ("release spirit"): one byte, the client's confirm flag. Sent when the player
// releases the spirit at the corpse; the server answers by creating the corpse where we fell,
// moving us to the graveyard and setting the ghost bit. Orig: FUN_006D2950, which is PutUInt32(0x15A)
// followed by PutUInt8(confirm); both 0 (FUN_006DC0F0, the automatic path) and 1 (the corpse-reclaim
// path at 0x0052841B) occur, and the server skips the byte (AzerothCore's read_skip<uint8>).
[[nodiscard]] std::vector<std::uint8_t> buildReleaseSpirit(std::uint8_t confirm = 0);

// SMSG_RESURRECT_REQUEST: a spirit healer (or an item) wants to bring us back, and the client answers
// with CMSG_RESURRECT_RESPONSE. Orig: FUN_006DBD00 - GetGuid64, GetUInt32, then a string of that
// length, then two bytes.
struct ResurrectRequest {
    std::uint64_t resurrector = 0;         // the healer's guid, a full u64
    std::string resurrectorName;           // empty for an item or an NPC spell ("you will have
                                           // resurrection sickness"); what the client shows
    std::uint8_t resurrectionSickness = 0; // 1 when the resurrector is not a player
    std::uint32_t delayMs = 0;             // only when the server sends it (an instant resurrection)
};
[[nodiscard]] std::expected<ResurrectRequest, std::string> parseResurrectRequest(std::span<const std::uint8_t> payload);

struct DeathReleaseLocation {
    std::uint32_t map = 0;
    float x = 0, y = 0, z = 0;
};
[[nodiscard]] std::expected<DeathReleaseLocation, std::string>
parseDeathReleaseLocation(std::span<const std::uint8_t> payload);

[[nodiscard]] std::expected<std::uint32_t, std::string> parseCorpseReclaimDelay(std::span<const std::uint8_t> payload);

struct CorpseQueryResponse {
    bool found = false;
    std::uint32_t map = 0;
    float x = 0, y = 0, z = 0;
    std::uint32_t corpseMap = 0, unused = 0;
};
[[nodiscard]] std::expected<CorpseQueryResponse, std::string>
parseCorpseQueryResponse(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<std::uint64_t, std::string> parsePreResurrect(std::span<const std::uint8_t> payload);
[[nodiscard]] std::vector<std::uint8_t> buildCorpseQuery();

// CMSG_RESURRECT_RESPONSE: the healer's guid as a **full u64** and one status byte (1 accept,
// 0 decline). Orig: FUN_006D1D30 - PutUInt32(0x15C), PutUInt64(guid), PutUInt8(status), from the
// guid it kept in DAT_00C9EAB8/DAT_00C9EABC when the request arrived. AzerothCore reads the same
// (`recv_data >> guid >> status`).
[[nodiscard]] std::vector<std::uint8_t> buildResurrectResponse(std::uint64_t resurrector, std::uint8_t accept);

} // namespace ow::net
