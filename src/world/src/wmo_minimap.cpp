#include "ow/world/wmo_minimap.hpp"

#include "ow/core/strings.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <limits>

namespace ow::world {

namespace {

constexpr float kYardsPerPixel = 0.5f;                // orig: 0x00AEE00C
constexpr float kTileYards = kYardsPerPixel * 256.0f; // orig: 0x00D1C47C (0x009CE850)
constexpr float kEdge = 2.0f * kYardsPerPixel;        // orig: 0x00D1C484, the outer tiles' overhang

// The tile's side in pixels for an axis `extent` yards long: 1 << ceil(log2(extent / 128 * 256)), 32..256.
int tilePixels(float extent) {
    const double exponent = std::ceil(std::log2(static_cast<double>(extent) / kTileYards * 256.0));
    if (!(exponent < 8.0)) {
        return 256;
    }
    return std::max(32, 1 << static_cast<int>(std::max(0.0, exponent)));
}

// orig: 0x007AE1F0's outcode of a model-space point against the cell (bits set for each side it is beyond).
unsigned outcode(const glm::vec3& p, const std::array<float, 6>& box) {
    unsigned code = 0;
    for (int k = 0; k < 3; ++k) {
        if (p[k] < box.at(k)) {
            code |= 1U << (2 * k);
        } else if (p[k] > box.at(3 + k)) {
            code |= 2U << (2 * k);
        }
    }
    return code;
}

// orig: 0x007AE2B0: the group's box and the cell meet in x and y (z is not compared).
bool boxesMeet(const std::array<float, 6>& group, const std::array<float, 6>& cell) {
    return cell[0] <= group[3] && cell[1] <= group[4] && group[0] < cell[3] && group[1] < cell[4];
}

} // namespace

void wmoGroupMinimapCells(const std::array<float, 6>& bounds, const std::array<float, 4>& box,
                          std::vector<WmoMinimapCell>& out) {
    const float extentX = bounds[3] - bounds[0];
    const float extentY = bounds[4] - bounds[1];
    const float z = (bounds[5] + bounds[2]) * 0.5f;
    const auto cols = static_cast<int>(std::ceil(extentX / kTileYards));
    const auto rows = static_cast<int>(std::ceil(extentY / kTileYards));
    const float sizeX = static_cast<float>(tilePixels(extentX)) * kYardsPerPixel;
    const float sizeY = static_cast<float>(tilePixels(extentY)) * kYardsPerPixel;
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            WmoMinimapCell c{
                .col = static_cast<std::uint32_t>(col),
                .row = static_cast<std::uint32_t>(row),
                .x0 = bounds[0] + (static_cast<float>(col) * sizeX),
                .y0 = bounds[1] + (static_cast<float>(row) * sizeY),
                .x1 = 0,
                .y1 = 0,
                .z = z,
            };
            c.x1 = c.x0 + sizeX;
            c.y1 = c.y0 + sizeY;
            c.x0 -= col == 0 ? kEdge : 0.0f;
            c.y0 -= row == 0 ? kEdge : 0.0f;
            c.x1 += col == cols - 1 ? kEdge : 0.0f;
            c.y1 += row == rows - 1 ? kEdge : 0.0f;
            if (box[0] <= c.x1 && box[1] <= c.y1 && c.x0 < box[2] && c.y0 < box[3]) {
                out.push_back(c);
            }
        }
    }
}

std::string wmoMinimapName(std::string_view wmoPath) {
    std::string name(wmoPath);
    std::ranges::replace(name, '/', '\\');
    std::string lower = name;
    std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (const auto at = lower.find("wmo\\"); at != std::string::npos) {
        name = "WMO\\" + name.substr(at + 4);
    }
    if (name.size() > 4 && core::iequals(std::string_view(name).substr(name.size() - 4), ".wmo")) {
        name.resize(name.size() - 4);
    }
    return name;
}

namespace {

// The query box in model space (orig: 0x007A17E0 -> 0x007F9430): the radius's square holding the player, z from the
// player down half a radius, grown by r on every side (0x0070BD70), its top then the start group's (0x007B00A0).
std::array<float, 6> queryBox(const Placement& at, const glm::dvec3& player, double r, float groupTop) {
    const double x0 = (std::floor(player.x / r) * r) - r;
    const double y0 = (std::floor(player.y / r) * r) - r;
    const double z0 = player.z - (r * 0.5) - r;
    const double z1 = player.z + r;
    const double side = 3.0 * r;
    std::array<float, 6> box{
        std::numeric_limits<float>::max(),    std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max(),    std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
    };
    for (int i = 0; i < 8; ++i) {
        const glm::dvec3 corner{x0 + ((i & 1) != 0 ? side : 0.0), y0 + ((i & 2) != 0 ? side : 0.0),
                                (i & 4) != 0 ? z1 : z0};
        const glm::vec3 q = at.toModel(corner);
        for (int k = 0; k < 3; ++k) {
            box.at(k) = std::min(box.at(k), q[k]);
            box.at(3 + k) = std::max(box.at(3 + k), q[k]);
        }
    }
    box[5] = groupTop;
    return box;
}

// Whether a portal's vertices are not all beyond one side of the box (orig: the AND of 0x007AE1F0's outcodes is 0).
bool portalReaches(const WmoCollision& wmo, const formats::WmoPortal& portal, const std::array<float, 6>& box) {
    unsigned all = ~0U;
    for (std::uint32_t v = 0; v < portal.vertexCount; ++v) {
        const std::size_t index = std::size_t{portal.startVertex} + v;
        if (index < wmo.portalVertices.size()) {
            const auto& p = wmo.portalVertices[index];
            all &= outcode({p[0], p[1], p[2]}, box);
        }
    }
    return portal.vertexCount != 0 && all == 0;
}

// The tiles of the grid over `bounds` (a group's MOGP box, or MOHD's for the whole WMO) that meet the query box,
// named with `file` (the group's index in the root, or the group count for the whole WMO), in world corners, with
// their draw order.
void addTiles(std::string_view name, const Placement& at, const std::array<float, 6>& bounds, std::uint32_t file,
              bool own, float playerZ, const std::array<float, 6>& box, std::vector<WmoMinimapTile>& out) {
    std::vector<WmoMinimapCell> cells;
    wmoGroupMinimapCells(bounds, {box[0], box[1], box[3], box[4]}, cells);
    for (const auto& c : cells) {
        WmoMinimapTile tile;
        tile.name = std::format("{}_{:03}_{:02}_{:02}.blp", name, file, c.col, c.row);
        const std::array<glm::vec3, 4> local{
            glm::vec3(c.x0, c.y0, c.z),
            glm::vec3(c.x1, c.y0, c.z),
            glm::vec3(c.x1, c.y1, c.z),
            glm::vec3(c.x0, c.y1, c.z),
        };
        for (std::size_t k = 0; k < 4; ++k) {
            const glm::dvec3 w = at.position + glm::dvec3(at.rotation * local.at(k));
            tile.corners.at(k) = {w.x, w.y};
        }
        // orig: 0x007F5070 / 0x007F3CE0: the player's own group last, the others by their height over the player.
        tile.order = own ? std::numeric_limits<float>::max() : c.z - playerZ;
        out.push_back(std::move(tile));
    }
}

} // namespace

void wmoMinimapTiles(const WmoCollision& wmo, std::string_view name, const Placement& at, std::size_t startGroup,
                     const glm::dvec3& player, float radius, bool wholeWmo, std::vector<WmoMinimapTile>& out) {
    if (startGroup >= wmo.groups.size() || !(radius > 0.0f)) {
        return;
    }
    const auto& start = wmo.groups[startGroup];
    const std::array<float, 6> box = queryBox(at, player, radius, start.bounds[5]);
    const auto playerZ = static_cast<float>(at.toModel(player).z);
    // orig: 0x007A17E0 keeps the whole-WMO map only for a start group with MOGP 0x8 or 0x40; 0x007B00A0 then draws
    // 0x007AFE70's tiles: MOHD's box (CMapObj +0x1A8) as one group numbered the MOGI count (+0x16C), no portal walk.
    if (wholeWmo && (start.flags & 0x48) != 0) {
        addTiles(name, at, wmo.rootBounds, static_cast<std::uint32_t>(wmo.groupSlot.size()), false, playerZ, box, out);
        std::ranges::stable_sort(out, {}, &WmoMinimapTile::order);
        return;
    }
    // orig: 0x007B00A0 / 0x007AFC70: from an interior group the groups whose flags & 0x48 equal its & 0x40, from an
    // exterior one (indoors by its WMOAreaTable row) the exterior groups.
    constexpr std::uint32_t kExterior = 0x8;
    constexpr std::uint32_t kUnreachable = 0x80;
    const bool interior = (start.flags & kExterior) == 0;
    const std::uint32_t mask = interior ? 0x48 : kExterior;
    const std::uint32_t want = interior ? (start.flags & 0x40) : kExterior;
    std::vector<bool> visited(wmo.groups.size(), false);
    std::vector<std::size_t> todo{startGroup};
    while (!todo.empty()) {
        const std::size_t g = todo.back();
        todo.pop_back();
        const auto& group = wmo.groups[g];
        if (visited[g] || (group.flags & mask) != want) {
            continue;
        }
        visited[g] = true;
        if (!boxesMeet(group.bounds, box)) {
            continue;
        }
        const std::uint32_t file = g < wmo.groupFile.size() ? wmo.groupFile[g] : static_cast<std::uint32_t>(g);
        addTiles(name, at, group.bounds, file, g == startGroup, playerZ, box, out);
        for (const auto& ref : portalRefsOf(wmo, group)) {
            if (ref.portal >= wmo.portals.size() || ref.group >= wmo.groupSlot.size()) {
                continue;
            }
            const int slot = wmo.groupSlot[ref.group];
            if (slot >= 0 && !visited[static_cast<std::size_t>(slot)] &&
                (wmo.groups[static_cast<std::size_t>(slot)].flags & kUnreachable) == 0 &&
                portalReaches(wmo, wmo.portals[ref.portal], box)) {
                todo.push_back(static_cast<std::size_t>(slot));
            }
        }
    }
    std::ranges::stable_sort(out, {}, &WmoMinimapTile::order);
}

} // namespace ow::world
