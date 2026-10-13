#pragma once

// Internal helpers for Blizzard's IFF-style chunked files (ADT, WDT, WMO, ...).

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ow::formats {
inline namespace chunks_detail {

// IFF-style chunk: u32 magic (stored byte-reversed, e.g. "REVM" for MVER), u32 size, data.
inline constexpr std::uint32_t fourcc(const char (&s)[5]) {
    return (std::uint32_t(s[0]) << 24) | (std::uint32_t(s[1]) << 16) | (std::uint32_t(s[2]) << 8) | std::uint32_t(s[3]);
}

struct Chunk {
    std::uint32_t magic;
    std::span<const std::uint8_t> data;
    std::size_t offset; // of the 8-byte header within the parent
};

template <typename T> T read(std::span<const std::uint8_t> d, std::size_t off) {
    T v{};
    if (off + sizeof(T) <= d.size()) std::memcpy(&v, d.data() + off, sizeof(T));
    return v;
}

inline std::optional<Chunk> chunkAt(std::span<const std::uint8_t> d, std::size_t off) {
    if (off + 8 > d.size()) return std::nullopt;
    const auto magic = read<std::uint32_t>(d, off);
    auto size = static_cast<std::size_t>(read<std::uint32_t>(d, off + 4));
    if (off + 8 + size > d.size()) size = d.size() - off - 8; // tolerate a short final chunk
    return Chunk{magic, d.subspan(off + 8, size), off};
}

inline std::vector<Chunk> topLevelChunks(std::span<const std::uint8_t> d) {
    std::vector<Chunk> out;
    for (std::size_t off = 0; off + 8 <= d.size();) {
        auto c = chunkAt(d, off);
        out.push_back(*c);
        off += 8 + c->data.size();
    }
    return out;
}

inline std::vector<std::string> splitStrings(std::span<const std::uint8_t> d) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i < d.size(); ++i) {
        if (d[i] == 0) {
            if (i > start) out.emplace_back(reinterpret_cast<const char*>(d.data() + start), i - start);
            start = i + 1;
        }
    }
    return out;
}

// Null-terminated string at `offset` inside a string block (MOTX, MODN, ...).
inline std::string stringAt(std::span<const std::uint8_t> block, std::size_t offset) {
    if (offset >= block.size()) return {};
    const auto* begin = reinterpret_cast<const char*>(block.data() + offset);
    return std::string(begin, ::strnlen(begin, block.size() - offset));
}

} // namespace chunks_detail
} // namespace ow::formats
