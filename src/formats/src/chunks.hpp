#pragma once

// Internal helpers for Blizzard's IFF-style chunked files (ADT, WDT, WMO, ...).

#include "ow/core/bytes.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ow::formats::inline chunksDetail {

// IFF-style chunk: u32 magic (stored byte-reversed, e.g. "REVM" for MVER), u32 size, data.
// The reference binds a 4-character string literal, so the call site stays fourcc("MVER") with
// no length taken.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays) a literal reference, see above
constexpr std::uint32_t fourcc(const char (&s)[5]) {
    return (static_cast<std::uint32_t>(s[0]) << 24) | (static_cast<std::uint32_t>(s[1]) << 16) |
           (static_cast<std::uint32_t>(s[2]) << 8) | static_cast<std::uint32_t>(s[3]);
}

struct Chunk {
    std::uint32_t magic;
    std::span<const std::uint8_t> data;
    std::size_t offset; // of the 8-byte header within the parent
};

inline std::optional<Chunk> chunkAt(std::span<const std::uint8_t> d, std::size_t off) {
    if (off + 8 > d.size()) {
        return std::nullopt;
    }
    const auto magic = core::readAt<std::uint32_t>(d, off);
    auto size = static_cast<std::size_t>(core::readAt<std::uint32_t>(d, off + 4));
    if (off + 8 + size > d.size()) {
        size = d.size() - off - 8; // tolerate a short final chunk
    }
    return Chunk{.magic = magic, .data = d.subspan(off + 8, size), .offset = off};
}

inline std::vector<Chunk> topLevelChunks(std::span<const std::uint8_t> d) {
    std::vector<Chunk> out;
    for (std::size_t off = 0; off + 8 <= d.size();) {
        auto c = chunkAt(d, off);
        if (!c) {
            break; // loop bounds guarantee the chunk header is present
        }
        off += 8 + c->data.size();
        out.push_back(*c);
    }
    return out;
}

inline std::vector<std::string> splitStrings(std::span<const std::uint8_t> d) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i < d.size(); ++i) {
        if (d[i] == 0) {
            if (i > start) {
                out.emplace_back(core::asChars(d.subspan(start, i - start)));
            }
            start = i + 1;
        }
    }
    return out;
}

// Null-terminated string at `offset` inside a string block (MOTX, MODN, ...).
inline std::string stringAt(std::span<const std::uint8_t> block, std::size_t offset) {
    if (offset >= block.size()) {
        return {};
    }
    const auto rest = core::asChars(block.subspan(offset));
    return std::string(rest.substr(0, rest.find('\0')));
}

} // namespace ow::formats::inline chunksDetail
