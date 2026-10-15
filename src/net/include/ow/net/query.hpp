#pragma once

// The name caches' queries: who a player is (CMSG_NAME_QUERY) and what a creature entry is
// (CMSG_CREATURE_QUERY). The client keeps the answers in its DBCache (orig: the handlers
// 0x006357D0 and 0x00635190 -> CreatureStats reader 0x0098D4C0); docs/protocol/world.md.

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

// SMSG_NAME_QUERY_RESPONSE: packed guid, u8 status (0 = found), then name, realm (empty unless
// cross-realm), u8 race, u8 gender, u8 class, u8 declined (+ 5 declined names when set).
struct PlayerName {
    std::uint64_t guid = 0;
    bool found = false; // false: the server doesn't know the guid; the fields below are empty
    std::string name, realm;
    std::uint8_t race = 0, gender = 0, cls = 0;
};
std::vector<std::uint8_t> buildNameQuery(std::uint64_t guid);
std::expected<PlayerName, std::string> parseNameQueryResponse(std::span<const std::uint8_t> payload);

// SMSG_CREATURE_QUERY_RESPONSE: u32 entry (bit 31 set = unknown entry, nothing follows), four names
// (only the first is used in 3.3.5a), subname ("<Innkeeper>"), cursor icon, u32 type flags, type
// (CreatureType.dbc), family (CreatureFamily.dbc), rank (0 normal, 1 elite, 2 rare elite, 3 boss,
// 4 rare), ... The rest (kill credit, display ids, modifiers, quest items) is not read.
struct CreatureName {
    std::uint32_t entry = 0;
    bool found = false;
    std::string name, subName, icon;
    std::uint32_t typeFlags = 0, type = 0, family = 0, rank = 0;
};
std::vector<std::uint8_t> buildCreatureQuery(std::uint32_t entry, std::uint64_t guid);
std::expected<CreatureName, std::string> parseCreatureQueryResponse(std::span<const std::uint8_t> payload);

// CMSG_SET_SELECTION: the guid we target, 0 when the target is cleared (orig: 0x00524BF0 / 0x005241B0).
std::vector<std::uint8_t> buildSetSelection(std::uint64_t guid);

} // namespace ow::net
