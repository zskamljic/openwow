#pragma once

// Internal helper for the parsers of the client's lenient readers (gossip, quests).

#include "ow/core/bytes.hpp"

#include <cstdint>
#include <span>
#include <string>

namespace ow::net {

// The client's reads past a packet's end (or past a string longer than its buffer, 0x0047B480) give zeros and
// empty strings; the packet is still taken. `past` says it happened, for the log.
class LenientReader {
public:
    explicit LenientReader(std::span<const std::uint8_t> payload) : m_r(payload) {}

    template <class T> T read() {
        if (m_past) {
            return T{};
        }
        const auto v = m_r.get<T>();
        m_past = !v.has_value();
        return v.value_or(T{});
    }
    // A string into a buffer of `cap` bytes (0x0047B480 with that bound).
    std::string string(std::size_t cap) {
        if (m_past) {
            return {};
        }
        auto s = m_r.cstring();
        if (!s || s->size() >= cap) {
            m_past = true; // no room for the terminator: the reader is past the end from here on
            return {};
        }
        return std::move(*s);
    }
    // A string the client reads with no bound (0x0047B480 with 0x7FFFFFFF) into a buffer of `cap` bytes: the
    // whole string is read; past the buffer the client would write over what follows it, so we keep `cap` - 1.
    std::string unbounded(std::size_t cap) {
        if (m_past) {
            return {};
        }
        auto s = m_r.cstring();
        if (!s) {
            m_past = true;
            return {};
        }
        if (s->size() >= cap) {
            s->resize(cap - 1);
        }
        return std::move(*s);
    }
    // A packed guid (CDataStore_ReadPackedGuid): the mask byte, then a byte for each bit set; zeros past the end.
    std::uint64_t packedGuid() {
        const auto mask = read<std::uint8_t>();
        std::uint64_t guid = 0;
        for (unsigned i = 0; i < 8; ++i) {
            if ((mask & (1U << i)) != 0) {
                guid |= static_cast<std::uint64_t>(read<std::uint8_t>()) << (8 * i);
            }
        }
        return guid;
    }
    [[nodiscard]] bool past() const { return m_past; }
    [[nodiscard]] std::size_t remaining() const { return m_past ? 0 : m_r.remaining(); }

private:
    core::ByteReader m_r;
    bool m_past = false;
};

} // namespace ow::net
