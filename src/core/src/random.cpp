#include "ow/core/random.hpp"

#include "ow/core/file.hpp"
#include "ow/core/log.hpp"

#include <cstring>
#include <span>
#include <vector>

namespace ow::core {
namespace {

constexpr std::uint32_t kBuildTimestamp = 0x4C2452FE; // 3.3.5a (12340) PE header TimeDateStamp
constexpr std::uint32_t kTableVa = 0x009F1700;

template <typename T> std::optional<T> readAt(std::span<const std::uint8_t> bytes, std::size_t offset) {
    if (offset > bytes.size() || bytes.size() - offset < sizeof(T)) {
        return std::nullopt;
    }
    T value;
    std::memcpy(&value, bytes.subspan(offset, sizeof(T)).data(), sizeof(T));
    return value;
}

// File offset of a virtual address in a PE32 image.
std::optional<std::size_t> fileOffset(std::span<const std::uint8_t> pe, std::uint32_t va) {
    const auto peOffset = readAt<std::uint32_t>(pe, 0x3C);
    if (!peOffset) {
        return std::nullopt;
    }
    const auto sectionCount = readAt<std::uint16_t>(pe, *peOffset + 6);
    const auto optionalSize = readAt<std::uint16_t>(pe, *peOffset + 20);
    const auto imageBase = readAt<std::uint32_t>(pe, *peOffset + 52);
    if (!sectionCount || !optionalSize || !imageBase || va < *imageBase) {
        return std::nullopt;
    }
    const std::uint32_t rva = va - *imageBase;
    for (std::size_t i = 0; i < *sectionCount; ++i) {
        const std::size_t s = *peOffset + 24 + *optionalSize + i * 40;
        const auto virtualAddress = readAt<std::uint32_t>(pe, s + 12);
        const auto rawSize = readAt<std::uint32_t>(pe, s + 16);
        const auto rawOffset = readAt<std::uint32_t>(pe, s + 20);
        if (!virtualAddress || !rawSize || !rawOffset) {
            return std::nullopt;
        }
        if (rva >= *virtualAddress && rva - *virtualAddress < *rawSize) {
            return *rawOffset + (rva - *virtualAddress);
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<std::vector<std::uint8_t>> readExeData(const std::filesystem::path& exe, std::uint32_t va,
                                                     std::size_t size) {
    const auto file = readFile(exe);
    if (!file) {
        return std::nullopt;
    }
    const std::span<const std::uint8_t> pe(*file);
    const auto peOffset = readAt<std::uint32_t>(pe, 0x3C);
    if (!peOffset || readAt<std::uint32_t>(pe, *peOffset) != 0x00004550u ||
        readAt<std::uint32_t>(pe, *peOffset + 8) != kBuildTimestamp) {
        log::warn("core: {} is not the 3.3.5a (12340) client", exe.string());
        return std::nullopt;
    }
    const auto offset = fileOffset(pe, va);
    if (!offset || *offset > pe.size() || pe.size() - *offset < size) {
        return std::nullopt;
    }
    const auto part = pe.subspan(*offset, size);
    return std::vector<std::uint8_t>(part.begin(), part.end());
}

std::optional<RandomTable> loadRandomTable(const std::filesystem::path& exe) {
    const auto bytes = readExeData(exe, kTableVa, sizeof(RandomTable));
    if (!bytes) {
        return std::nullopt;
    }
    RandomTable table;
    std::memcpy(table.data(), bytes->data(), sizeof table);
    return table;
}

const RandomTable& fallbackRandomTable() {
    static const RandomTable table = [] {
        RandomTable t;
        std::uint64_t x = 0x9E3779B97F4A7C15ull; // splitmix64
        for (auto& v : t) {
            x += 0x9E3779B97F4A7C15ull;
            std::uint64_t z = x;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            v = static_cast<std::uint32_t>(z ^ (z >> 31));
        }
        return t;
    }();
    return table;
}

} // namespace ow::core
