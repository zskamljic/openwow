#include "ow/core/storm_hash.hpp"

#include "ow/core/random.hpp"

#include <cstring>

namespace ow::core {
namespace {
constexpr std::uint32_t kTableVa = 0x00A39538;
constexpr std::uint32_t kDefaultSeed = 0x7FED7FED;
constexpr std::uint32_t kMixStart = 0xEEEEEEEE; // -0x11111112
} // namespace

std::optional<StormHashTable> loadStormHashTable(const std::filesystem::path& exe) {
    const auto bytes = readExeData(exe, kTableVa, sizeof(StormHashTable));
    if (!bytes) {
        return std::nullopt;
    }
    StormHashTable table;
    std::memcpy(table.data(), bytes->data(), sizeof table);
    return table;
}

const StormHashTable& fallbackStormHashTable() {
    static const StormHashTable table = [] {
        StormHashTable t;
        std::uint32_t x = 0x2545F491;
        for (auto& v : t) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            v = x;
        }
        return t;
    }();
    return table;
}

// orig: SStrHash @ 0x0076F340
std::uint32_t stormHash(const StormHashTable& table, std::span<const std::uint8_t> text, bool asIs,
                        std::uint32_t seed) {
    std::uint32_t hash = seed == 0 ? kDefaultSeed : seed;
    std::uint32_t mix = kMixStart;
    for (const std::uint8_t byte : text) {
        if (byte == 0) {
            break;
        }
        std::uint32_t c = byte;
        if (!asIs) {
            if (c - 'a' < 26u) {
                c -= 0x20;
            }
            if (c == '/') {
                c = '\\';
            }
        }
        hash = (hash + mix) ^ (table[c >> 4] - table[c & 0xF]);
        mix = mix * 33 + c + hash + 3;
    }
    return hash == 0 ? 1 : hash;
}

} // namespace ow::core
