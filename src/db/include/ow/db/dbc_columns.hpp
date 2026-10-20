#pragma once
/// @file dbc_columns.hpp
/// Column types of a DBC file, inferred from the data.
///
/// WDBC headers carry no field types, and `db::schema` only names the fields its users read. The
/// client knows each column's type from its generated record readers (e.g. AreaTable's at
/// 0x008A9C60 turns string offsets into pointers). Tools that print arbitrary files infer the type
/// from the whole column instead of guessing value by value.

#include "ow/db/dbc.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ow::db {

enum class ColumnType : std::uint8_t {
    Int,    ///< Integer (also all-zero columns, flags and masks).
    Float,  ///< IEEE-754 single.
    String, ///< Offset into the string block.
};

[[nodiscard]] std::string_view columnTypeName(ColumnType type) noexcept;

/// Infer the type of every 4-byte column. A column is a string when each non-zero value starts a
/// non-empty string in the block and the values are not one small integer repeated, a float when each non-zero
/// value is a finite float of plausible magnitude, and an integer otherwise. The columns are bounded by
/// `min(fieldCount, recordSize / 4)`: the header's field count is the client's schema and disagrees with
/// the record size in 5 of the 246 shipped tables, and a header that claims billions of fields must not
/// turn into an allocation. A record with no room for a 4-byte field yields an empty vector.
[[nodiscard]] std::vector<ColumnType> inferColumnTypes(const DbcFile& dbc);

/// A run of columns of one type in the client's own layout of one table (wowdev.wiki 3.3.5 field
/// types, matching `db::schema`'s named constants). `firstColumn` counts 4-byte columns.
struct DbcColumnRun {
    std::uint32_t firstColumn;
    std::uint32_t count;
    ColumnType type;
};

/// The declared layout of one table, keyed by the file's name (the `DBFilesClient\` prefix is
/// optional, as in `schema::findSchema`).
struct DbcTableLayout {
    std::string_view filename;
    std::span<const DbcColumnRun> runs;
};

/// The tables whose column types are declared: ChrRaces.dbc and ChrClasses.dbc, the dump the
/// T-0129 review flagged. Add a table here when its string/locstring columns are pinned by
/// `db::schema`'s constants or wowdev.wiki; everything else keeps inferring from the data.
[[nodiscard]] const DbcTableLayout* findTableLayout(std::string_view filename);

/// The type of every 4-byte column: the schema's declared layout for tables that have one (so a
/// mixed schema cannot print an integer as text), `inferColumnTypes` otherwise.
[[nodiscard]] std::vector<ColumnType> columnTypes(const DbcFile& dbc, std::string_view filename);

} // namespace ow::db
