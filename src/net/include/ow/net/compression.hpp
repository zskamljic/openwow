#pragma once

// zlib as the protocol uses it: a payload that says its own uncompressed size (SMSG_COMPRESSED_UPDATE_OBJECT,
// SMSG_UPDATE_ACCOUNT_DATA), inflated to exactly that.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

// Inflates `compressed` into exactly `size` bytes; refuses a size above `limit` (it comes off the wire) and data
// that does not inflate to exactly that size.
[[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string>
inflateExact(std::span<const std::uint8_t> compressed, std::size_t size, std::size_t limit);

// Deflates `data` into a zlib stream at `level` (the client's account data uses 1: 0x00778040 -> deflateInit_).
[[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string> deflateZlib(std::span<const std::uint8_t> data,
                                                                                int level);

} // namespace ow::net
