#pragma once

// Whether the minimap shows a WMO's own map (T-0528, T-0650; docs/re/minimap.md "Indoors").

#include "ow/db/database.hpp"
#include "ow/world/scene_collision.hpp"

namespace ow::app {

struct MinimapIndoorRule {
    bool indoors = false;  // orig: 0x00D39434
    bool wholeWmo = false; // the WMO's own row has 0x18 (orig: 0x00D39450)
};

// Minimap_PlaceTiles' indoor test for the WMO group the player links to (orig: 0x007F5BA0 with the rows 0x007A1640
// finds): indoors unless the group's WMOAreaTable row has 0x20, when the WMO's own row (group -1) has 0x1 or 0x18 or
// the group is interior (MOGP 0x8 clear, 0x007A1480); 0x18 also draws the whole WMO's map (Stormwind).
[[nodiscard]] MinimapIndoorRule minimapIndoorRule(const db::Database& db, const world::WmoAreaLink& link);

} // namespace ow::app
