#pragma once

// Little-endian packet (de)serialisation, matching the wire format of both the
// auth (grunt) and world protocols.

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace ow::net {

static_assert(std::endian::native == std::endian::little, "wire format helpers assume a little-endian host");

class ByteWriter {
public:
    template <typename T>
        requires std::is_arithmetic_v<T> || std::is_enum_v<T>
    ByteWriter& put(T value) {
        const auto* p = reinterpret_cast<const std::uint8_t*>(&value);
        m_data.insert(m_data.end(), p, p + sizeof(T));
        return *this;
    }

    ByteWriter& bytes(std::span<const std::uint8_t> b) {
        m_data.insert(m_data.end(), b.begin(), b.end());
        return *this;
    }

    // Raw characters without terminator.
    ByteWriter& chars(std::string_view s) {
        m_data.insert(m_data.end(), s.begin(), s.end());
        return *this;
    }

    // Null-terminated string.
    ByteWriter& cstring(std::string_view s) {
        chars(s);
        m_data.push_back(0);
        return *this;
    }

    // Overwrites an already written value at `offset` (for size fields).
    template <typename T>
    void patch(std::size_t offset, T value) {
        std::memcpy(m_data.data() + offset, &value, sizeof(T));
    }

    std::size_t size() const { return m_data.size(); }
    const std::vector<std::uint8_t>& data() const& { return m_data; }
    std::vector<std::uint8_t>&& data() && { return std::move(m_data); }

private:
    std::vector<std::uint8_t> m_data;
};

// Bounds-checked reader. Every read returns nullopt (and poisons the reader) once
// the data runs out, so a parser can read everything and check ok() at the end.
class ByteReader {
public:
    explicit ByteReader(std::span<const std::uint8_t> data) : m_data(data) {}

    template <typename T>
        requires std::is_arithmetic_v<T> || std::is_enum_v<T>
    std::optional<T> get() {
        if (!need(sizeof(T))) return std::nullopt;
        T value;
        std::memcpy(&value, m_data.data() + m_pos, sizeof(T));
        m_pos += sizeof(T);
        return value;
    }

    template <typename T>
    T getOr(T fallback) {
        return get<T>().value_or(fallback);
    }

    std::optional<std::span<const std::uint8_t>> bytes(std::size_t n) {
        if (!need(n)) return std::nullopt;
        auto out = m_data.subspan(m_pos, n);
        m_pos += n;
        return out;
    }

    template <std::size_t N>
    bool copyTo(std::array<std::uint8_t, N>& out) {
        auto b = bytes(N);
        if (!b) return false;
        std::memcpy(out.data(), b->data(), N);
        return true;
    }

    std::optional<std::string> cstring() {
        if (!m_ok) return std::nullopt;
        const auto* begin = m_data.data() + m_pos;
        const auto* end = static_cast<const std::uint8_t*>(std::memchr(begin, 0, m_data.size() - m_pos));
        if (!end) {
            m_ok = false;
            return std::nullopt;
        }
        std::string s(reinterpret_cast<const char*>(begin), static_cast<std::size_t>(end - begin));
        m_pos += s.size() + 1;
        return s;
    }

    bool skip(std::size_t n) { return need(n) && (m_pos += n, true); }

    bool ok() const { return m_ok; }
    std::size_t remaining() const { return m_data.size() - m_pos; }
    std::size_t position() const { return m_pos; }

private:
    bool need(std::size_t n) {
        if (!m_ok || m_data.size() - m_pos < n) m_ok = false;
        return m_ok;
    }

    std::span<const std::uint8_t> m_data;
    std::size_t m_pos = 0;
    bool m_ok = true;
};

} // namespace ow::net
