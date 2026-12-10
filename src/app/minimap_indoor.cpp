#include "ow/app/minimap_indoor.hpp"

#include "ow/db/dbc_schemas.hpp"
#include "ow/db/wmo_area.hpp"

#include <cstdint>

namespace ow::app {

// orig: Minimap_PlaceTiles 0x007F5BA0: CMapEntity_GetWmoAreaRows 0x0077F1B0 -> 0x007A1640 gives the group's row and
// the WMO's own row; the own row's 0x1 or 0x18, or CMapEntityLink_IsInterior (0x0077F090), make it indoors unless the
// group's row has 0x20 (Stormwind's Valley of Heroes). Not done: 0x007A1640 and 0x007A1480 walk the entity's links
// and pass over an exterior group of a WMO whose CMapObj +0xC has 0x400; ours takes the highest link (areaLink).
MinimapIndoorRule minimapIndoorRule(const db::Database& db, const world::WmoAreaLink& link) {
    using Table = db::schema::WmoAreaTable;
    constexpr std::uint32_t kIndoorMap = 0x1;
    constexpr std::uint32_t kWholeWmo = 0x18;
    constexpr std::uint32_t kOutdoors = 0x20;
    const auto group = db::wmoAreaRow(db, link.wmoId, link.nameSet, link.groupId);
    const auto own = db::wmoAreaRow(db, link.wmoId, link.nameSet, -1);
    const std::uint32_t ownFlags = own ? own->getUInt32(Table::kFlags) : 0;
    if (group && (group->getUInt32(Table::kFlags) & kOutdoors) != 0) {
        return {};
    }
    const bool wholeWmo = (ownFlags & kWholeWmo) != 0;
    return {.indoors = wholeWmo || (ownFlags & kIndoorMap) != 0 || link.interior, .wholeWmo = wholeWmo};
}

} // namespace ow::app
