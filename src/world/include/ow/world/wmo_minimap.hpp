#pragma once

// The minimap indoors: the WMO's own map tiles (T-0528, docs/re/minimap.md "Indoors").

#include "ow/world/scene_collision.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

namespace ow::world {

// One tile of a WMO group's minimap: its md5translate name ("<WMO path from WMO\ without .wmo>_<group:03>_<col:02>_
// <row:02>.blp", orig 0x00AF4E60 in 0x007F5070), its corners in world x/y in the order (x0, y0), (x1, y0), (x1, y1),
// (x0, y1) of the group's own axes, and the draw order (orig: record +0x8C; lower first).
struct WmoMinimapTile {
    std::string name;
    std::array<glm::dvec2, 4> corners{};
    float order = 0.0f;
};

// A group's tile grid (orig: 0x007AF8D0) over its MOGP box in model space: per axis ceil(extent / 128) tiles, each
// clamp(1 << ceil(log2(extent / 128 * 256)), 32, 256) pixels at 0.5 yards a pixel, from the box's minimum; the outer
// edges pushed out one yard. Those overlapping `box` (model-space x/y min, max) are added with their column and row.
struct WmoMinimapCell {
    std::uint32_t col = 0, row = 0;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0, z = 0;
};
void wmoGroupMinimapCells(const std::array<float, 6>& bounds, const std::array<float, 4>& box,
                          std::vector<WmoMinimapCell>& out);

// The tiles the minimap shows indoors (orig: Minimap_PlaceTiles 0x007F5BA0's indoor branch -> 0x007A17E0 ->
// 0x007B00A0): the query box is the inside radius's square holding the player (floor(p / r) * r, r on a side), z from
// the player down half a radius, grown by r on every side (0x0070BD70), its top then the player's group's.
// With `wholeWmo` (the WMO's own WMOAreaTable row has 0x18: Stormwind) and a start group with MOGP 0x8 or 0x40, the
// tiles of MOHD's box, numbered as group <MOGI count> ("Stormwind_286_xx_yy", 0x007AFE70). Otherwise the portal walk
// (0x007AFC70): from the start group, through every portal not wholly outside that cell (outcodes 0x007AE1F0; into a
// group without MOGP 0x80), the groups whose box meets the cell in x and y (0x007AE2B0) and whose flags & 0x48 equal
// the start group's & 0x40 (from an interior group) or whose flags & 0x8 are set (from an exterior one) give their
// tiles. `name` is the WMO path as md5translate spells it ("WMO\...\NSabbey"); `startGroup` an index into wmo.groups.
// Not done: the group ids 0x59E7 / 0x59E8 the walk stops at (MOGP's id is not read) and minimapPortalMax (99 portals by
// default).
void wmoMinimapTiles(const WmoCollision& wmo, std::string_view name, const Placement& at, std::size_t startGroup,
                     const glm::dvec3& player, float radius, bool wholeWmo, std::vector<WmoMinimapTile>& out);

// "World\wmo\Azeroth\X.wmo" -> "WMO\Azeroth\X": md5translate's spelling of a WMO's minimap tiles.
[[nodiscard]] std::string wmoMinimapName(std::string_view wmoPath);

} // namespace ow::world
