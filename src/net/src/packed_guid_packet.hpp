#pragma once

// Shared parser for packets whose sole payload is one packed object guid.

#include "ow/core/bytes.hpp"
#include "ow/net/update_object.hpp"
#include "packet_end.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace ow::net {

inline std::expected<std::uint64_t, std::string> parsePackedGuidPacket(std::span<const std::uint8_t> payload,
                                                                       std::string_view label) {
    core::ByteReader reader(payload);
    return finishPacket(reader, readPackedGuid(reader), label);
}

} // namespace ow::net
