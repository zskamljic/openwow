#pragma once

// Account data: the client's per-account and per-character files (config, key bindings, macros, layout, chat
// settings) kept on the server, zlib-compressed. Read out of Wow.exe build 12340 and the original's captures;
// docs/protocol/account-data.md.

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

// The eight types (the index into the client's table at 0x00AD94E0, 0x40 bytes each).
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
namespace account_data {
inline constexpr std::uint32_t kGlobalConfig = 0, kCharacterConfig = 1, kGlobalBindings = 2, kCharacterBindings = 3,
                               kGlobalMacros = 4, kCharacterMacros = 5, kCharacterLayout = 6, kCharacterChat = 7;
inline constexpr std::size_t kTypes = 8;
} // namespace account_data

// SMSG_ACCOUNT_DATA_TIMES: u32 server time, u8 1, u32 mask of the types it lists, one u32 time (unix seconds; 0 =
// nothing stored) per set bit, in type order. The server sends the global types at login and the per-character
// ones on entering the world.
struct AccountDataTimes {
    std::uint32_t serverTime = 0;
    std::uint32_t mask = 0;
    std::array<std::uint32_t, account_data::kTypes> times{}; // 0 for the types the mask leaves out
};
[[nodiscard]] std::expected<AccountDataTimes, std::string> parseAccountDataTimes(std::span<const std::uint8_t> payload);

// CMSG_REQUEST_ACCOUNT_DATA: u32 type. The client asks for a type whose server time is newer than its own copy.
[[nodiscard]] std::vector<std::uint8_t> buildRequestAccountData(std::uint32_t type);

// SMSG_UPDATE_ACCOUNT_DATA: guid (0 for a global type, the player's for a per-character one), u32 type, u32 time,
// u32 uncompressed size, then the zlib data (none when the size is 0). orig: 0x006B9730, inflating with 0x00778180.
struct AccountData {
    std::uint64_t guid = 0;
    std::uint32_t type = 0;
    std::uint32_t time = 0;
    std::string text; // the file, inflated
};
[[nodiscard]] std::expected<AccountData, std::string> parseUpdateAccountData(std::span<const std::uint8_t> payload);

} // namespace ow::net
