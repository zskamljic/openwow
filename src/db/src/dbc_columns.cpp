/// @file dbc_columns.cpp
/// Column type inference for DBC files.

#include "ow/db/dbc_columns.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <span>
#include <string_view>

namespace ow::db {

namespace {

// Offset 1 always starts a string, and other small values may, so a flag column that only ever holds
// one small value must not become a string column. Two different values that both start non-empty
// strings cannot be neighbours (1 and 2), which makes them real evidence.
constexpr std::uint32_t kMaxAccidentalOffset = 16;

// Floats outside this magnitude are integers in practice (IDs, masks, -1 as 0xFFFFFFFF).
constexpr float kMinFloat = 1e-6f;
constexpr float kMaxFloat = 1e8f;

struct ColumnStats {
    bool anyNonZero = false;
    bool allStrings = true;
    bool anyLargeOffset = false;
    std::uint32_t firstNonZero = 0;
    bool distinctNonZero = false;
    bool allFloats = true;
};

bool startsPrintableString(std::span<const char> block, std::uint32_t offset) {
    // offset 0 is the empty string the block starts with; without the check it reads block[-1].
    if (offset == 0 || offset >= block.size() || block[offset - 1] != '\0' || block[offset] == '\0') return false;
    const std::string_view rest(block.data() + offset, block.size() - offset);
    const std::string_view text = rest.substr(0, rest.find('\0'));
    return std::ranges::none_of(
        text, [](char c) { return static_cast<unsigned char>(c) < 32 && c != '\t' && c != '\n' && c != '\r'; });
}

bool plausibleFloat(std::uint32_t bits) {
    const float value = std::abs(std::bit_cast<float>(bits));
    return std::isfinite(value) && value >= kMinFloat && value <= kMaxFloat;
}

void accumulate(ColumnStats& stats, std::uint32_t value, std::span<const char> block) {
    if (value == 0) return;
    if (!stats.anyNonZero) stats.firstNonZero = value;
    stats.anyNonZero = true;
    stats.distinctNonZero = stats.distinctNonZero || value != stats.firstNonZero;
    if (stats.allStrings && startsPrintableString(block, value))
        stats.anyLargeOffset = stats.anyLargeOffset || value > kMaxAccidentalOffset;
    else
        stats.allStrings = false;
    stats.allFloats = stats.allFloats && plausibleFloat(value);
}

ColumnType classify(const ColumnStats& stats) {
    if (!stats.anyNonZero) return ColumnType::Int;
    if (stats.allStrings && (stats.anyLargeOffset || stats.distinctNonZero)) return ColumnType::String;
    if (stats.allFloats) return ColumnType::Float;
    return ColumnType::Int;
}

} // namespace

std::string_view columnTypeName(ColumnType type) noexcept {
    switch (type) {
    case ColumnType::Int: return "int";
    case ColumnType::Float: return "float";
    case ColumnType::String: return "string";
    }
    return "?";
}

std::vector<ColumnType> inferColumnTypes(const DbcFile& dbc) {
    // The header's fieldCount is the client's schema, not the record's size, and 5 of the 246 shipped
    // tables disagree: CharStartOutfit.dbc claims 77 fields in 296 bytes, SpellChainEffects.dbc 48 in
    // 177, CharBaseInfo.dbc 2 in 2. So the columns are bounded by what a record can hold
    // (recordSize / 4), never by fieldCount alone - and never by fieldCount * 4 in 32-bit arithmetic,
    // which is how a 20-byte file claiming fieldCount = 0x40000000 asked for a 12 GB vector.
    const auto columns = std::min<std::size_t>(dbc.fieldCount(), dbc.recordSize() / 4);
    if (columns == 0) return {};
    std::vector<ColumnStats> stats(columns);
    const auto block = dbc.stringBlock();
    for (std::uint32_t i = 0; i < dbc.recordCount(); ++i) {
        const auto rec = dbc.record(i);
        for (std::size_t f = 0; f < columns; ++f) accumulate(stats[f], rec.getUInt32(f * 4), block);
    }
    std::vector<ColumnType> types(columns);
    std::ranges::transform(stats, types.begin(), classify);
    return types;
}

} // namespace ow::db
