/// @file zone_text.cpp
/// The zone strings the minimap and the zone text read (T-0514). The original's FUN_0078f020 @ 0x0078f020
/// resolves the area under the player (terrain, or a WMOAreaTable row indoors) to names for the four globals the
/// Lua getters read. Until we have the terrain lookup, the ids come from SMSG_INIT_WORLD_STATES; indoors the WMO
/// group under the player gives a WMOAreaTable key. Both DBC names are at byte offset 44.

#include "ow/ui/game_world.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

namespace ow::ui {
namespace {

/// The WMOAreaTable row for the group/nameSet under the player (orig: FUN_00990560 @ 0x00990560, which compares
/// fields 1..3). WMO.dbc is not in the client's archives, so the root WMO id is unavailable; the row whose AreaTable
/// id matches the server's current area wins when a (nameSet, group) pair has more than one row.
std::optional<db::RecordView> wmoRow(const db::Database& db, std::uint32_t group, std::uint32_t nameSet,
                                     std::uint32_t areaId) {
    const auto table = db.table<db::schema::WmoAreaTable>();
    if (!table) {
        return std::nullopt;
    }
    std::optional<db::RecordView> first;
    for (const auto& row : table->get()) {
        if (row.getUInt32(db::schema::WmoAreaTable::kNameSet) != nameSet ||
            row.getUInt32(db::schema::WmoAreaTable::kGroupId) != group) {
            continue;
        }
        if (row.getUInt32(db::schema::WmoAreaTable::kAreaId) == areaId) {
            return row;
        }
        if (!first) {
            first = row;
        }
    }
    return first;
}

} // namespace

ZoneTexts resolveZoneTexts(const db::Database& db, std::uint32_t zoneId, std::uint32_t areaId,
                           std::optional<std::pair<std::uint32_t, std::uint32_t>> wmoKey) {
    ZoneTexts out;
    const auto areas = db.table<db::schema::AreaTable>();
    if (!areas) {
        return out;
    }
    const auto& store = areas->get();
    if (wmoKey) {
        const auto row = wmoRow(db, wmoKey->first, wmoKey->second, areaId);
        if (row) {
            const auto name = row->getLocString(db::schema::WmoAreaTable::kName);
            if (!name.empty()) {
                out.sub = name;
                out.minimap = name;
            }
            const auto id = row->getUInt32(db::schema::WmoAreaTable::kAreaId);
            if (const auto area = store.find(id)) {
                const auto parentId = area->getUInt32(8); // AreaTable field 2: parent area
                const auto zone = store.find(parentId != 0 ? parentId : id);
                if (zone) {
                    out.zone = zone->getLocString(db::schema::AreaTable::kAreaName);
                    out.real = out.zone;
                }
                if (out.sub.empty()) {
                    out.sub = area->getLocString(db::schema::AreaTable::kAreaName);
                    out.minimap = out.sub;
                }
            }
            return out;
        }
    }
    if (const auto zone = store.find(zoneId)) {
        out.zone = zone->getLocString(db::schema::AreaTable::kAreaName);
        out.real = out.zone;
    }
    if (const auto area = store.find(areaId)) {
        out.sub = area->getLocString(db::schema::AreaTable::kAreaName);
        out.minimap = out.sub;
    }
    return out;
}

} // namespace ow::ui
