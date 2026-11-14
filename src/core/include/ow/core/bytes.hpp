#pragma once

// Binary (de)serialisation: one home for every buffer reader and writer in the tree.
//
// Two access patterns, because the data needs both:
//
//   * ByteWriter / ByteReader - a cursor over a span, for the wire protocols (auth, world) and
//     anything else that consumes a buffer front to back. The reader is bounds-checked and
//     *poisons*: once a read runs past the end every later read fails too, so a parser can read
//     everything it expects and check ok() once at the end instead of testing at every call.
//   * readAt<T>(span, offset) - random access by byte offset, for the chunked file formats
//     (ADT, M2, WMO), whose parsers walk a chunk tree and already hold absolute offsets.
//
// They used to be three separate implementations (net::ByteReader/ByteWriter, formats'
// read<T>, and a private Reader in net/capture.cpp) plus three copies of readVec3. The
// "poison + check ok() at the end" contract is the point of ByteReader; keep it.
//
// asBytes / asChars view text as bytes and bytes as text: the one place in the tree that
// reinterprets between the two.
//
// Everything is little-endian, matching both the wire formats and Blizzard's files. This is
// host-native on every platform we build for; the static_assert below says so rather than
// silently byteswapping.

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace ow::core {

static_assert(std::endian::native == std::endian::little, "byte helpers assume a little-endian host");

// NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast) the one place text and bytes convert: char and
// unsigned char may alias any object
// The bytes of `s` (hashing, sending text on the wire).
[[nodiscard]] inline std::span<const std::uint8_t> asBytes(std::string_view s) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}
// `b` as text (string blocks, listfiles, writing to a char stream).
[[nodiscard]] inline std::string_view asChars(std::span<const std::uint8_t> b) noexcept {
    return {reinterpret_cast<const char*>(b.data()), b.size()};
}
// NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)

class ByteWriter {
public:
    template <typename T>
        requires std::is_arithmetic_v<T> || std::is_enum_v<T>
    ByteWriter& put(T value) {
        const auto bytes = std::bit_cast<std::array<std::uint8_t, sizeof(T)>>(value);
        m_data.insert(m_data.end(), bytes.begin(), bytes.end());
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
    template <typename T> void patch(std::size_t offset, T value) {
        std::memcpy(std::span{m_data}.subspan(offset, sizeof(T)).data(), &value, sizeof(T));
    }

    [[nodiscard]] std::size_t size() const { return m_data.size(); }
    [[nodiscard]] const std::vector<std::uint8_t>& data() const& { return m_data; }
    std::vector<std::uint8_t>&& data() && { return std::move(m_data); }

private:
    std::vector<std::uint8_t> m_data;
};

// Bounds-checked cursor. Every read returns nullopt (and poisons the reader) once the data runs
// out, so a parser can read everything and check ok() at the end.
class ByteReader {
public:
    explicit ByteReader(std::span<const std::uint8_t> data) : m_data(data) {}

    template <typename T>
        requires std::is_arithmetic_v<T> || std::is_enum_v<T>
    std::optional<T> get() {
        if (!need(sizeof(T))) {
            return std::nullopt;
        }
        T value;
        std::memcpy(&value, m_data.subspan(m_pos, sizeof(T)).data(), sizeof(T));
        m_pos += sizeof(T);
        return value;
    }

    template <typename T> T getOr(T fallback) { return get<T>().value_or(fallback); }

    std::optional<std::span<const std::uint8_t>> bytes(std::size_t n) {
        if (!need(n)) {
            return std::nullopt;
        }
        auto out = m_data.subspan(m_pos, n);
        m_pos += n;
        return out;
    }

    template <std::size_t N> bool copyTo(std::array<std::uint8_t, N>& out) {
        auto b = bytes(N);
        if (!b) {
            return false;
        }
        std::memcpy(out.data(), b->data(), N);
        return true;
    }

    std::optional<std::string> cstring() {
        if (!m_ok) {
            return std::nullopt;
        }
        // memchr's arguments must be valid even for length 0, and a reader sitting at the end of an
        // empty span has a null data() (UBSan flagged it from a packet parser).
        if (m_pos >= m_data.size()) {
            return std::nullopt;
        }
        const auto tail = m_data.subspan(m_pos);
        const auto end = std::ranges::find(tail, std::uint8_t{0});
        if (end == tail.end()) {
            m_ok = false;
            return std::nullopt;
        }
        std::string s(tail.begin(), end);
        m_pos += s.size() + 1;
        return s;
    }

    // A length-prefixed string: a u32 length that *counts the terminator*, and the bytes including
    // that terminator. The wire convention of every protocol that sends names (chat, resurrection,
    // ...): the client reads it with GetUInt32 plus a length-limited read (orig: FUN_0047B6B0) and
    // AzerothCore's writers send `string.size() + 1`. Nullopt when the length or its bytes do not
    // fit; the reader stays poisoned afterwards, like any other failed read. A length of 0 is an
    // empty string, not an error: the client's reader (CDataStore::GetDataInSitu) accepts it.
    std::optional<std::string> sizedString() {
        const auto length = get<std::uint32_t>();
        if (!length) {
            return std::nullopt;
        }
        const auto data = bytes(*length);
        if (!data) {
            return std::nullopt;
        }
        std::string s(asChars(*data));
        if (!s.empty() && s.back() == '\0') {
            s.pop_back(); // the length covers the terminator
        }
        return s;
    }

    bool skip(std::size_t n) { return need(n) && (m_pos += n, true); }

    [[nodiscard]] bool ok() const { return m_ok; }
    [[nodiscard]] std::size_t remaining() const { return m_data.size() - m_pos; }
    [[nodiscard]] std::size_t position() const { return m_pos; }
    // The span being read, from the cursor onwards. Useful for handing a sub-parser its tail.
    [[nodiscard]] std::span<const std::uint8_t> rest() const { return m_data.subspan(m_pos); }

private:
    bool need(std::size_t n) {
        if (!m_ok || m_data.size() - m_pos < n) {
            m_ok = false;
        }
        return m_ok;
    }

    std::span<const std::uint8_t> m_data;
    std::size_t m_pos = 0;
    bool m_ok = true;
};

// --- offset access, for the chunked file formats ------------------------------------
//
// The format parsers read by absolute byte offset, not through a cursor, and there are ~180
// such reads in src/formats alone. An out-of-range read used to return a value-initialised T,
// i.e. a silent zero: a layout mismatch then showed up much later as nonsense geometry instead
// of as a failed parse. readAt still returns T (changing 180 call sites to handle an error
// each is not worth it) but it *reports* the overrun, so a test can assert it never happened.

// Parsing happens on the tile-loader thread as well as the main thread, hence atomic.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables) a process-wide counter, atomic
inline std::atomic<int> g_readOverruns{0};

// Number of readAt calls that ran past the end of their buffer since the last resetReadOverruns().
[[nodiscard]] inline int readOverruns() noexcept { return g_readOverruns.load(std::memory_order_relaxed); }
inline void resetReadOverruns() noexcept { g_readOverruns.store(0, std::memory_order_relaxed); }

template <typename T> [[nodiscard]] T readAt(std::span<const std::uint8_t> d, std::size_t off) {
    if (off > d.size() || d.size() - off < sizeof(T)) {
        ++g_readOverruns;
        return T{};
    }
    T v{};
    std::memcpy(&v, d.subspan(off, sizeof(T)).data(), sizeof(T));
    return v;
}

// Reads two consecutive floats (x, y). `T` may be a struct or an array; the one readVec2 for the
// whole tree, exactly as readVec3At below is the one readVec3.
template <typename T> [[nodiscard]] T readVec2At(std::span<const std::uint8_t> d, std::size_t off) {
    return T{readAt<float>(d, off), readAt<float>(d, off + 4)};
}

// Reads three consecutive floats (x, y, z). `T` may be a struct or an array; this is the one
// readVec3 for the whole tree - the three copies that used to exist differed only in whether
// they took an offset or a reader.
template <typename T> [[nodiscard]] T readVec3At(std::span<const std::uint8_t> d, std::size_t off) {
    return T{readAt<float>(d, off), readAt<float>(d, off + 4), readAt<float>(d, off + 8)};
}

} // namespace ow::core
