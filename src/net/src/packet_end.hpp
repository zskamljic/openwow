#pragma once

// Internal helper for the server packet parsers.

#include "ow/core/bytes.hpp"

#include <expected>
#include <format>
#include <string>
#include <string_view>

namespace ow::net {
inline namespace packet_end_detail {

// A fixed-layout packet is read to the end and then checked once: a reader that ran past the end is
// "truncated <what>", one that stopped short is "trailing bytes after <what>". Every parser uses these
// two messages, so a log line names the packet the same way whichever parser rejected it.
template <class T>
std::expected<T, std::string> finishPacket(const core::ByteReader& r, T out, std::string_view what) {
    if (!r.ok()) return std::unexpected(std::format("truncated {}", what));
    if (r.remaining() != 0) return std::unexpected(std::format("trailing bytes after {}", what));
    return out;
}

} // namespace packet_end_detail
} // namespace ow::net
