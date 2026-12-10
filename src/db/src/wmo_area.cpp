#include "ow/db/wmo_area.hpp"

#include "ow/db/dbc_schemas.hpp"

namespace ow::db {

// orig: WmoAreaTable_FindRow 0x00990560
std::optional<RecordView> wmoAreaRow(const Database& db, std::uint32_t wmoId, std::uint32_t nameSet,
                                     std::int32_t groupId) {
    using Table = schema::WmoAreaTable;
    const auto table = db.table<Table>();
    if (!table) {
        return std::nullopt;
    }
    for (const auto& row : table->get()) {
        if (row.getUInt32(Table::kWmoId) == wmoId && row.getUInt32(Table::kNameSet) == nameSet &&
            row.getInt32(Table::kGroupId) == groupId) {
            return row;
        }
    }
    return std::nullopt;
}

} // namespace ow::db
