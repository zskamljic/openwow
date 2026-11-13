/// @file dbc_columns.cpp
/// Column type inference for DBC files.

#include "ow/db/dbc_columns.hpp"

#include "ow/core/strings.hpp"

#include <algorithm>
#include <array>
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
    if (offset == 0 || offset >= block.size() || block[offset - 1] != '\0' || block[offset] == '\0') {
        return false;
    }
    const auto tail = block.subspan(offset);
    const std::string_view rest(tail.data(), tail.size());
    const std::string_view text = rest.substr(0, rest.find('\0'));
    return std::ranges::none_of(
        text, [](char c) { return static_cast<unsigned char>(c) < 32 && c != '\t' && c != '\n' && c != '\r'; });
}

bool plausibleFloat(std::uint32_t bits) {
    const float value = std::abs(std::bit_cast<float>(bits));
    return std::isfinite(value) && value >= kMinFloat && value <= kMaxFloat;
}

void accumulate(ColumnStats& stats, std::uint32_t value, std::span<const char> block) {
    if (value == 0) {
        return;
    }
    if (!stats.anyNonZero) {
        stats.firstNonZero = value;
    }
    stats.anyNonZero = true;
    stats.distinctNonZero = stats.distinctNonZero || value != stats.firstNonZero;
    if (stats.allStrings && startsPrintableString(block, value)) {
        stats.anyLargeOffset = stats.anyLargeOffset || value > kMaxAccidentalOffset;
    } else {
        stats.allStrings = false;
    }
    stats.allFloats = stats.allFloats && plausibleFloat(value);
}

ColumnType classify(const ColumnStats& stats) {
    if (!stats.anyNonZero) {
        return ColumnType::Int;
    }
    if (stats.allStrings && (stats.anyLargeOffset || stats.distinctNonZero)) {
        return ColumnType::String;
    }
    if (stats.allFloats) {
        return ColumnType::Float;
    }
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
    if (columns == 0) {
        return {};
    }
    std::vector<ColumnStats> stats(columns);
    const auto block = dbc.stringBlock();
    for (std::uint32_t i = 0; i < dbc.recordCount(); ++i) {
        const auto rec = dbc.record(i);
        for (std::size_t f = 0; f < columns; ++f) {
            accumulate(stats[f], rec.getUInt32(f * 4), block);
        }
    }
    std::vector<ColumnType> types(columns);
    std::ranges::transform(stats, types.begin(), classify);
    return types;
}

// ---- Declared layouts ----------------------------------------------------------

// ChrRaces.dbc, 69 columns (wowdev.wiki/DB/ChrRaces, 3.3.5; matches db::schema::ChrRaces's
// constants: kClientPrefix 24, kClientFileString 44, kName 56, kNameFemale 124, kNameMale 192
// locstrings - each 17 columns, the 17th being the locale mask - and the three
// FacialHair/HairCustomization strings). kId, the display ids, kBaseLanguage and every
// `k*Sound*` count column are ints: values like 12 land mid-string in the block ("NORMAL")
// and are exactly what the inference would print if it guessed.
constexpr std::array kChrRacesRuns{
    DbcColumnRun{.firstColumn = 0, .count = 6, .type = ColumnType::Int},
    DbcColumnRun{.firstColumn = 6, .count = 1, .type = ColumnType::String},
    DbcColumnRun{.firstColumn = 7, .count = 4, .type = ColumnType::Int},
    DbcColumnRun{.firstColumn = 11, .count = 1, .type = ColumnType::String},
    DbcColumnRun{.firstColumn = 12, .count = 2, .type = ColumnType::Int},
    DbcColumnRun{.firstColumn = 14, .count = 16, .type = ColumnType::String},
    DbcColumnRun{.firstColumn = 30, .count = 1, .type = ColumnType::Int},
    DbcColumnRun{.firstColumn = 31, .count = 16, .type = ColumnType::String},
    DbcColumnRun{.firstColumn = 47, .count = 1, .type = ColumnType::Int},
    DbcColumnRun{.firstColumn = 48, .count = 16, .type = ColumnType::String},
    DbcColumnRun{.firstColumn = 64, .count = 1, .type = ColumnType::Int},
    DbcColumnRun{.firstColumn = 65, .count = 3, .type = ColumnType::String},
    DbcColumnRun{.firstColumn = 68, .count = 1, .type = ColumnType::Int},
};

// ChrClasses.dbc, 60 columns (wowdev.wiki/DB/ChrClasses, 3.3.5; matches db::schema::ChrClasses:
// kPetNameToken 12 string, kName 16, kNameFemale 84, kNameMale 152 locstrings, kFilename 220
// string; the rest ints).
constexpr std::array kChrClassesRuns{
    DbcColumnRun{.firstColumn = 0, .count = 3, .type = ColumnType::Int},
    DbcColumnRun{.firstColumn = 3, .count = 1, .type = ColumnType::String},
    DbcColumnRun{.firstColumn = 4, .count = 16, .type = ColumnType::String},
    DbcColumnRun{.firstColumn = 20, .count = 1, .type = ColumnType::Int},
    DbcColumnRun{.firstColumn = 21, .count = 16, .type = ColumnType::String},
    DbcColumnRun{.firstColumn = 37, .count = 1, .type = ColumnType::Int},
    DbcColumnRun{.firstColumn = 38, .count = 16, .type = ColumnType::String},
    DbcColumnRun{.firstColumn = 54, .count = 1, .type = ColumnType::Int},
    DbcColumnRun{.firstColumn = 55, .count = 1, .type = ColumnType::String},
    DbcColumnRun{.firstColumn = 56, .count = 4, .type = ColumnType::Int},
};

constexpr std::array kTableLayouts{
    DbcTableLayout{.filename = "ChrRaces.dbc", .runs = kChrRacesRuns},
    DbcTableLayout{.filename = "ChrClasses.dbc", .runs = kChrClassesRuns},
};

const DbcTableLayout* findTableLayout(std::string_view filename) {
    // MPQ paths are case-insensitive: `owtool dbc dump chrraces` must find ChrRaces.dbc's layout.
    constexpr std::string_view kDir = "DBFilesClient";
    if (filename.size() > kDir.size() && core::iequals(filename.substr(0, kDir.size()), kDir) &&
        (filename[kDir.size()] == '\\' || filename[kDir.size()] == '/')) {
        filename.remove_prefix(kDir.size() + 1);
    }
    for (const auto& layout : kTableLayouts) {
        if (core::iequals(layout.filename, filename)) {
            return &layout;
        }
    }
    return nullptr;
}

std::vector<ColumnType> columnTypes(const DbcFile& dbc, std::string_view filename) {
    auto types = inferColumnTypes(dbc);
    const DbcTableLayout* layout = findTableLayout(filename);
    if (layout == nullptr) {
        return types;
    }
    for (const auto& run : layout->runs) {
        for (std::uint32_t c = run.firstColumn; c < run.firstColumn + run.count; ++c) {
            if (c < types.size()) {
                types[c] = run.type;
            }
        }
    }
    return types;
}

} // namespace ow::db
