#pragma once

// The client's deterministic random generator. It places detail doodads (ground clutter), so
// matching it bit for bit makes our grass land exactly where the original's does.
//
// orig: next @ 0x464580, seed @ 0x4C1510 (see docs/re/detail-doodads.md). A lagged additive
// generator over a fixed table of 61 u32 at 0x9F1700: four read cursors (lags 47, 53, 59, 61)
// walk the table backwards, and each step adds a rotate/xor mix of the four entries.
//
// The table is data from Wow.exe, so we never ship it: loadRandomTable() reads it from the
// player's own executable at runtime, and fallbackRandomTable() supplies a stand-in (same
// algorithm, different numbers) when that isn't available.

#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace ow::core {

// 64 entries: the generator indexes up to entry 62 right after seeding (the lag-47 cursor
// starts at up to 63*4 bytes), so read a little past the 61 "real" entries like the original.
using RandomTable = std::array<std::uint32_t, 64>;

// Reads the table from a 3.3.5a build 12340 Wow.exe (checked by PE timestamp).
std::optional<RandomTable> loadRandomTable(const std::filesystem::path& exe);
// `size` bytes at virtual address `va` of a 3.3.5a build 12340 Wow.exe (checked by PE timestamp); for the
// few tables of constants we read from the player's own executable instead of shipping them.
std::optional<std::vector<std::uint8_t>> readExeData(const std::filesystem::path& exe, std::uint32_t va,
                                                     std::size_t size);
const RandomTable& fallbackRandomTable();

class LaggedRandom {
public:
    explicit LaggedRandom(const RandomTable& table, std::uint32_t seed = 0) : m_table(&table) { reseed(seed); }

    void reseed(std::uint32_t s) {
        // Byte cursors (byte offsets into the table): 3 = lag 47, 2 = lag 53, 1 = lag 59, 0 = lag 61.
        m_cursors = (s % 59) * 0x400 | (s % 61) * 4 | (s % 53) * 0x40000 | ((s / 47) * 17 + s) * 0x4000000;
        m_acc = s;
    }

    std::uint32_t next() {
        int c3 = static_cast<int>(m_cursors >> 24) - 4;
        int c2 = static_cast<int>(m_cursors >> 16 & 0xFF) - 0x0C;
        int c1 = static_cast<int>(m_cursors >> 8 & 0xFF) - 0x18;
        int c0 = static_cast<int>(m_cursors & 0xFF) - 0x1C;
        if (c3 < 0) {
            c3 += 0xBC;
        }
        if (c2 < 0) {
            c2 += 0xD4;
        }
        if (c1 < 0) {
            c1 += 0xEC;
        }
        if (c0 < 0) {
            c0 += 0xF4;
        }
        m_acc += std::rotl(at(c1), 3) ^ std::rotl(at(c2), 2) ^ at(c0) ^ std::rotl(at(c3), 1);
        m_cursors = static_cast<std::uint32_t>(c3) << 24 | static_cast<std::uint32_t>(c2) << 16 |
                    static_cast<std::uint32_t>(c1) << 8 | static_cast<std::uint32_t>(c0);
        return m_acc;
    }

    // A float in [-1, 1]: the low 23 bits as a mantissa in [1, 2), mapped by the sign bit to
    // (0, 1] (2 - m) or [-1, 0) (m - 2). Inlined at every use in the original.
    float nextSigned() {
        const std::uint32_t r = next();
        const auto m = std::bit_cast<float>((r & 0x7FFFFF) | 0x3F800000);
        return static_cast<std::int32_t>(r) < 0 ? 2.0f - m : m - 2.0f;
    }

private:
    [[nodiscard]] std::uint32_t at(int byteOffset) const {
        return (*m_table)[static_cast<std::size_t>(byteOffset) / 4];
    }

    const RandomTable* m_table;
    std::uint32_t m_acc = 0;
    std::uint32_t m_cursors = 0;
};

} // namespace ow::core
