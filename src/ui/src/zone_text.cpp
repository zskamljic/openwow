/// @file zone_text.cpp
/// The zone strings the minimap and the zone text read (T-0514, T-0542). The original's FUN_0078f020 @ 0x0078f020
/// re-resolves the area under the player every tenth frame (FUN_0077fa00 @ 0x0077fa00) and names the zone from that
/// area's parent row. Until we have the terrain ray, the area id comes from the SoundFeed's own tenth-frame lookup
/// (MCNK +0x34, or a WMOAreaTable row); indoors the WMO group under the player gives the WMOAreaTable key.
/// Both DBC names are at byte offset 44.

#include "ow/ui/game_world.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

namespace ow::ui {
namespace {

/// The WMOAreaTable row for the group/nameSet under the player (orig: FUN_00990560 @ 0x00990560, which compares
/// fields 1..3). WMO.dbc is not in the client's archives, so the root WMO id is unavailable; the row whose AreaTable
/// id matches the area just resolved under the player wins when a (nameSet, group) pair has more than one row.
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

// orig: 0x0078F020 names GetZoneText from the area's parent row (or the area itself when it has no parent),
// whichever area the player is standing in now, not from the zone id of the login packet. `nameSub` is false for
// an indoor row that already supplied a WMOAreaTable sub/minimap name.
bool nameFromArea(const db::Database& db, ZoneTexts& out, std::uint32_t areaId, bool nameSub) {
    const auto areas = db.table<db::schema::AreaTable>();
    if (!areas) {
        return false;
    }
    const auto& store = areas->get();
    const auto area = store.find(areaId);
    if (!area) {
        return false;
    }
    const auto parentId = area->getUInt32(db::schema::AreaTable::kParentAreaId);
    if (const auto zone = store.find(parentId != 0 ? parentId : areaId)) {
        out.zone = zone->getLocString(db::schema::AreaTable::kAreaName);
        out.real = out.zone;
    }
    if (nameSub) {
        out.sub = area->getLocString(db::schema::AreaTable::kAreaName);
        out.minimap = out.sub;
    }
    return true;
}

} // namespace

ZoneTexts resolveZoneTexts(const db::Database& db, std::uint32_t zoneId, std::uint32_t areaId,
                           std::optional<std::pair<std::uint32_t, std::uint32_t>> wmoKey) {
    ZoneTexts out;
    if (wmoKey) {
        if (const auto row = wmoRow(db, wmoKey->first, wmoKey->second, areaId)) {
            const auto name = row->getLocString(db::schema::WmoAreaTable::kName);
            if (!name.empty()) {
                out.sub = name;
                out.minimap = name;
            }
            nameFromArea(db, out, row->getUInt32(db::schema::WmoAreaTable::kAreaId), out.sub.empty());
            return out;
        }
    }
    if (!nameFromArea(db, out, areaId, true)) {
        // An unknown area still leaves the packet's zone name usable (T-0514).
        if (const auto zones = db.table<db::schema::AreaTable>()) {
            if (const auto zone = zones->get().find(zoneId)) {
                out.zone = zone->getLocString(db::schema::AreaTable::kAreaName);
                out.real = out.zone;
            }
        }
    }
    return out;
}

} // namespace ow::ui
