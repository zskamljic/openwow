#pragma once

// Storm's string hash (SStrHash), as the client uses it to watermark a missile trajectory (T-0260).
//
// orig: SStrHash @ 0x0076F340 (docs/re/spell-rules.md "The missile trajectory"). Over the bytes up to a 0: the
// seed (0x7FED7FED for 0) plus a running mix, xored with the difference of two entries of a 16-entry table at
// 0x00A39538 picked by the byte's high and low nibble; flag 1 hashes the bytes as they are, without it a-z are
// upper-cased and '/' reads as '\'. A 0 result becomes 1.
//
// The table is data from Wow.exe, so we never ship it: loadStormHashTable() reads it from the player's own
// executable and fallbackStormHashTable() is a stand-in (same algorithm, different numbers).

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>

namespace ow::core {

using StormHashTable = std::array<std::uint32_t, 16>;

std::optional<StormHashTable> loadStormHashTable(const std::filesystem::path& exe);
const StormHashTable& fallbackStormHashTable();

// The bytes are hashed up to the first 0 or the span's end. `asIs` is the client's flag 1.
[[nodiscard]] std::uint32_t stormHash(const StormHashTable& table, std::span<const std::uint8_t> text, bool asIs,
                                      std::uint32_t seed = 0);

} // namespace ow::core
