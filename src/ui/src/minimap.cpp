#include "ow/ui/minimap.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace ow::ui {

namespace {

constexpr float kMapMax = 17066.666f;        // 0x46855555: 32 tiles from the map's centre
constexpr float kTileSize = 533.33333f;      // 0x44055555: an ADT tile
constexpr float kHalfTile = 266.66666f;      // 0x43855555
constexpr float kBlockSize = 1066.6666f;     // 0x44855555: the 2x2 block
constexpr float kHalfChunk = 33.333332f;     // 0x42055555, times 0.5 a chunk count
constexpr int kTilesPerSide = 64;            // 0x40
constexpr std::size_t kFileBytes = 0x28 - 1; // the table's file buffer (orig: ConsoleVar_StrCopyBounded 0x28)
constexpr std::array<int, kMinimapZoomLevels> kZoomChunks{14, 12, 10, 8, 6, 4}; // 0x00A41E04

// The ADT tile index of a world coordinate along one axis (orig: 0x007F3C80).
int tileIndex(float coordinate) { return static_cast<int>(std::floor((kMapMax - coordinate) / kTileSize)); }

// The block's two tiles along one axis: the first from coordinate + half a tile, the second from - half a tile,
// apart by one even when both halves fall in the same tile (then the next one, or the one before at the edge).
int firstTile(float coordinate) {
    const int first = tileIndex(coordinate + kHalfTile);
    const int second = tileIndex(coordinate - kHalfTile);
    if (first == second && first + 1 >= kTilesPerSide) {
        return first - 1;
    }
    return first;
}

struct Slot {
    int dCol, dRow;   // 0x00A41EF0
    glm::vec2 lo, hi; // 0x00BEBAB0 (0x009CA3B0): the slot's quarter of the block
};
constexpr auto kSlots = std::to_array<Slot>({
    {.dCol = 0, .dRow = 0, .lo = {0.0f, 0.0f}, .hi = {0.5f, 0.5f}},
    {.dCol = 1, .dRow = 0, .lo = {0.5f, 0.0f}, .hi = {1.0f, 0.5f}},
    {.dCol = 1, .dRow = 1, .lo = {0.5f, 0.5f}, .hi = {1.0f, 1.0f}},
    {.dCol = 0, .dRow = 1, .lo = {0.0f, 0.5f}, .hi = {0.5f, 1.0f}},
});

std::uint8_t toByte(float c) { return static_cast<std::uint8_t>(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f)); }

// 0x0057E480: c + ((o - c) * t >> 8), per byte.
std::uint8_t lerpByte(std::uint8_t c, std::uint8_t o, int t) {
    return static_cast<std::uint8_t>(c + ((static_cast<int>(o) - static_cast<int>(c)) * t >> 8));
}

} // namespace

MinimapTextures MinimapTextures::parse(std::string_view text) {
    MinimapTextures table;
    while (!text.empty()) {
        const std::size_t end = text.find_first_of("\r\n");
        const std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (line.empty() || core::iequals(line.substr(0, 4), "dir:")) {
            continue;
        }
        const std::size_t tab = line.find('\t');
        if (tab == std::string_view::npos) {
            continue;
        }
        table.m_files.insert_or_assign(std::string(line.substr(0, tab)), std::string(line.substr(tab + 1, kFileBytes)));
    }
    return table;
}

std::optional<std::string> MinimapTextures::tile(std::string_view mapDirectory, int col, int row) const {
    const auto found = m_files.find(std::format("{}\\map{}_{:02}.blp", mapDirectory, col, row));
    if (found == m_files.end()) {
        return std::nullopt;
    }
    return std::format("Textures\\Minimap\\{}", found->second);
}

std::optional<std::string> MinimapTextures::wmoTile(std::string_view name) const {
    const auto found = m_files.find(std::string(name));
    if (found == m_files.end()) {
        return std::nullopt;
    }
    return std::format("Textures\\Minimap\\{}", found->second);
}

int minimapZoomLevel(double level) {
    const double rounded = std::nearbyint(level);
    // Out of an int's range the x87 store gives 0x80000000, above 4 as unsigned like every negative.
    if (std::isnan(rounded) || rounded < 0.0 || rounded > 4.0) {
        return kMinimapZoomLevels - 1;
    }
    return static_cast<int>(rounded);
}

float minimapInsideRadius(int zoom) {
    constexpr std::array<float, 6> kRadii{150.0f, 120.0f, 90.0f, 60.0f, 40.0f, 25.0f};
    return kRadii.at(static_cast<std::size_t>(std::clamp(zoom, 0, 5)));
}

float minimapRadius(int zoom) {
    const auto index = static_cast<std::size_t>(std::clamp(zoom, 0, kMinimapZoomLevels - 1));
    return static_cast<float>(kZoomChunks.at(index)) * 0.5f * kHalfChunk;
}

MinimapBlock minimapBlock(double x, double y, float radiusYards) {
    const auto fx = static_cast<float>(x);
    const auto fy = static_cast<float>(y);
    MinimapBlock block{.col = firstTile(fy), .row = firstTile(fx)};
    const float originX = kMapMax - static_cast<float>(block.row) * kTileSize; // the block's north edge
    const float originY = kMapMax - static_cast<float>(block.col) * kTileSize; // and its west edge
    block.player = {(originY - fy) / kBlockSize, (originX - fx) / kBlockSize};
    block.radius = radiusYards / kBlockSize;
    return block;
}

std::size_t minimapQuads(const MinimapBlock& block, std::array<MinimapQuad, 4>& out) {
    const glm::vec2 viewLo = block.player - block.radius;
    const glm::vec2 viewHi = block.player + block.radius;
    const float toView = 1.0f / (block.radius * 2.0f);
    std::size_t count = 0;
    for (const Slot& slot : kSlots) {
        const glm::vec2 lo = glm::max(viewLo, slot.lo);
        const glm::vec2 hi = glm::min(viewHi, slot.hi);
        if (hi.x <= lo.x || hi.y <= lo.y) {
            continue;
        }
        out.at(count++) = MinimapQuad{
            .col = block.col + slot.dCol,
            .row = block.row + slot.dRow,
            .min = (lo - viewLo) * toView,
            .max = (hi - viewLo) * toView,
            .uvMin = (lo - slot.lo) * 2.0f,
            .uvMax = (hi - slot.lo) * 2.0f,
        };
    }
    return count;
}

MinimapQuadCorners minimapQuadCorners(const MinimapQuad& quad) {
    const auto corners = [](glm::vec2 lo, glm::vec2 hi) {
        return std::array<glm::vec2, 4>{
            glm::vec2{lo.x, lo.y},
            glm::vec2{hi.x, lo.y},
            glm::vec2{hi.x, hi.y},
            glm::vec2{lo.x, hi.y},
        };
    };
    return {.view = corners(quad.min, quad.max), .uv = corners(quad.uvMin, quad.uvMax)};
}

glm::vec2 minimapRotatePoint(glm::vec2 point, float facing) {
    // 0x00581E80 multiplies the view by RotationAxisAngle((0,0,1), -facing) about the camera: in world x/y that
    // is (x cos - y sin(-f), x sin(-f) + y cos); the square maps world x/y to (-y, -x), so the same turn is
    // (dx cos(f) - dy sin(f), dx sin(f) + dy cos(f)) here.
    const float c = std::cos(facing);
    const float s = std::sin(facing);
    const glm::vec2 d = point - 0.5f;
    return {0.5f + c * d.x - s * d.y, 0.5f + s * d.x + c * d.y};
}

std::array<glm::vec2, 4> minimapArrowUv(float facing) {
    // 0x00483120: the offset from the texture's centre is (sin, -cos) rotated by `facing - pi/4`. WoW's
    // Texture:GetTexCoord order is UL, LL, UR, LR - Script_SetTexCoord's 8-argument usage string (0x0048E170)
    // names them UL, ULy, LLx, LLy, URx, URy, LRx, LRy. Draw2d wants UL, UR, LR, LL. Live check at facing 3.14:
    // UL (1.208232, 1.205980), LL (1.205980, -0.208232), UR (-0.205980, 1.208232).
    const float angle = facing - (std::numbers::pi_v<float> / 4.0f);
    const float s = std::sin(angle);
    const float c = std::cos(angle);
    const glm::vec2 ul{s + 0.5f, 0.5f - c};
    const glm::vec2 ll{0.5f - c, 0.5f - s};
    const glm::vec2 ur{c + 0.5f, s + 0.5f};
    const glm::vec2 lr{0.5f - s, c + 0.5f};
    return {ul, ur, lr, ll};
}

glm::vec4 minimapTint(glm::vec3 ambient, glm::vec3 direct, float alpha) {
    const std::array<std::uint8_t, 3> d{toByte(direct.r), toByte(direct.g), toByte(direct.b)};
    std::array<std::uint8_t, 3> c{toByte(ambient.r), toByte(ambient.g), toByte(ambient.b)};
    const int luminance = (d[1] * 0x97 + d[0] * 0x4D + d[2] * 0x1C) >> 8; // 0x0057C260
    const int towardWhite = std::min(luminance + 0x60, 0xFF);
    for (std::size_t i = 0; i < c.size(); ++i) {
        c.at(i) = lerpByte(c.at(i), lerpByte(d.at(i), 0xFF, towardWhite), 0xC0);
    }
    return {static_cast<float>(c[0]) / 255.0f, static_cast<float>(c[1]) / 255.0f, static_cast<float>(c[2]) / 255.0f,
            std::clamp(alpha, 0.0f, 1.0f)};
}

int minimapPartyBlipIcon(int classId) {
    // 0x0057FF70's party branch (the 5-record array, local_1c == 1): cell = icon - 1. The original indexes its
    // table directly; we bound the cell so bad update data cannot read past it.
    return std::clamp(classId - 1, 0, 31);
}

std::array<glm::vec2, 4> minimapBlipUv(int icon) {
    // 0x005832F0: `u = (icon & 7) * 1/8`, `v = (icon / 8 + 1) * 1/4` at the cell's top-left, with v going up.
    const int cell = std::clamp(icon, 0, 31);
    const int column = cell % 8;
    const int row = cell / 8;
    const float u = static_cast<float>(column) * 0.125f;
    const float top = static_cast<float>(row + 1) * 0.25f;
    const float bottom = static_cast<float>(row) * 0.25f;
    return {{glm::vec2{u, top}, glm::vec2{u + 0.125f, top}, glm::vec2{u + 0.125f, bottom}, glm::vec2{u, bottom}}};
}

// orig: Minimap_LoadTextures @ 0x005832F0 (docs/re/minimap.md): the POI table at 0x00BF6148. `col = icon % 14`,
// `row = icon / 14`, 18-pixel cells in a texture whose width FUN_004B6610 reports as 256. The first u/v is inset by
// one pixel, the second is the cell's far edge; the table is stored UL, UR, LL, LR, Draw2d wants UL, UR, LR, LL.
std::array<glm::vec2, 4> minimapPoiBlipUv(int icon) {
    constexpr float kCell = 18.0f;     // 0x00A120B0
    constexpr float kTexture = 256.0f; // local_8 in 0x005832F0
    const int cell = std::clamp(icon, 0, kMinimapPoiIcons - 1);
    const int column = cell % kMinimapPoiColumns;
    const int row = cell / kMinimapPoiColumns;
    const float u0 = (static_cast<float>(column) * kCell + 1.0f) / kTexture;
    const float u1 = static_cast<float>(column + 1) * kCell / kTexture;
    const float v1 = static_cast<float>(row + 1) * kCell / kTexture;
    const float v0 = (static_cast<float>(row) * kCell + 1.0f) / kTexture;
    return {{glm::vec2{u0, v1}, glm::vec2{u1, v1}, glm::vec2{u1, v0}, glm::vec2{u0, v0}}};
}

// orig: CGMinimapFrame_DrawTrackedBlips @ 0x00580380 (docs/re/minimap.md): the i-th array's UVs come from
// 0x00BF7A08 + i*0x20, i.e. ObjectIcons cell i + 2. Minimap_LoadTextures @ 0x005832F0 builds that 16-cell table
// (0x00BF79C8) as 8 columns (0x009E8CB8 = 0.125) by 2 rows (0x009E2EC4 = 0.5) — NOT the party atlas's 8x4 grid.
std::array<glm::vec2, 4> minimapTrackedBlipUv(int category) {
    constexpr float kU = 0.125f; // 0x009E8CB8
    constexpr float kV = 0.5f;   // 0x009E2EC4
    const int cell = std::clamp(category, 0, kMinimapTrackedCategories - 1) + 2;
    const float u = static_cast<float>(cell & 7) * kU;
    const float top = static_cast<float>((cell >> 3) + 1) * kV;
    const float bottom = static_cast<float>(cell >> 3) * kV;
    return {{glm::vec2{u, top}, glm::vec2{u + kU, top}, glm::vec2{u + kU, bottom}, glm::vec2{u, bottom}}};
}

glm::vec2 minimapBlipPosition(glm::dvec2 center, glm::dvec2 world, float radiusYards) {
    // The view is the square of half-width `radiusYards` around the player; the map's texture coordinate x runs
    // east (world -y) and y runs south (world -x), as in `minimapBlock` (0x007F5930).
    const float scale = 1.0f / (2.0f * std::max(radiusYards, 1.0f));
    return {0.5f + static_cast<float>(center.y - world.y) * scale,
            0.5f + static_cast<float>(center.x - world.x) * scale};
}

std::optional<std::size_t> minimapBlipAt(glm::vec2 cursor, glm::dvec2 center, float radiusYards,
                                         std::span<const MinimapBlip> blips, float ringFrom, float facing,
                                         bool rotate) {
    // orig: CGMinimapFrame_OnMouseOver @ 0x0057C720 (docs/re/minimap.md). Its lower bound is open and its upper
    // bound closed in both axes; it does not compare distances, and it keeps every hit (we return the first).
    // The ctor makes 0x00BEBA58 from 0x00A11F94 (0.0125): the hit half-size, and the drawn blip's corners too.
    const float half = kMinimapBlipSize * 0.5f;
    for (std::size_t i = 0; i < blips.size(); ++i) {
        const MinimapBlip& blip = blips[i];
        if (ringFrom > 0.0f && glm::length(blip.world - center) > ringFrom * radiusYards) {
            continue; // drawn as a ring arrow, as 0x007F3F40's outside flag decides
        }
        glm::vec2 at = minimapBlipPosition(center, blip.world, radiusYards);
        // 0x00581E80 applies the same view matrix to the blip passes; with rotateMinimap the drawn square turns
        // with the facing, so the hit test must follow it (T-0426).
        if (rotate) {
            at = minimapRotatePoint(at, facing);
        }
        // A blip whose centre is outside the square is not drawn, so it cannot be hovered either.
        if (at.x < 0.0f || at.x > 1.0f || at.y < 0.0f || at.y > 1.0f) {
            continue;
        }
        if (cursor.x > at.x - half && cursor.x <= at.x + half && cursor.y > at.y - half && cursor.y <= at.y + half) {
            return i;
        }
    }
    return std::nullopt;
}

glm::vec2 minimapRingArrowPosition(float angle) {
    // orig: Minimap_DrawPartyRingArrows @ 0x00580AE0 (docs/re/minimap.md). The client's view has y up, so its
    // `+cos` northward offset becomes a smaller y here. The ring is a fixed distance from the centre, not from
    // the zoom's radius (0x00BEBA44 is set once by the constructor 0x0057DCA0).
    return {0.5f - kMinimapRingArrowRadius * std::sin(angle), 0.5f - kMinimapRingArrowRadius * std::cos(angle)};
}

std::array<glm::vec2, 4> minimapRingArrowUv(float angle) {
    // orig: Minimap_DrawPartyRingArrows @ 0x00580AE0 (docs/re/minimap.md). 0x00ACEC64 is 2.3561945 = 3pi/4.
    // FUN_0057FD50 writes the client's four UV pairs in the quad-corner order (-,-), (+,-), (-,+), (+,+):
    // (s+.5, .5-c), (.5-c, .5-s), (c+.5, s+.5), (.5-s, c+.5). Draw2d wants UL, UR, LR, LL, so the corners
    // are reordered to the client's third, fourth, second and first pair.
    const float turned = angle - 2.356194496154785f;
    const float s = std::sin(turned);
    const float c = std::cos(turned);
    return {
        {
            glm::vec2{c + 0.5f, s + 0.5f},
            glm::vec2{0.5f - s, c + 0.5f},
            glm::vec2{0.5f - c, 0.5f - s},
            glm::vec2{s + 0.5f, 0.5f - c},
        },
    };
}

std::size_t minimapPoiArrows(std::span<const MinimapPoi> pois, glm::dvec2 player, float radius,
                             std::array<std::size_t, 3>& out) {
    std::array<float, 3> distance{};
    std::array<int, 3> importance{};
    std::size_t kept = 0;
    std::size_t worst = 0;
    for (std::size_t i = 0; i < pois.size(); ++i) {
        const auto d = static_cast<float>(glm::length(pois[i].world - player));
        if (d <= kMinimapRingFrom * radius || (d > kMinimapPoiArrowReach && !pois[i].anyDistance)) {
            continue; // on the map, or out of the arrows' reach
        }
        std::size_t into = kept;
        if (kept == out.size()) {
            const bool better = pois[i].importance < importance.at(worst) ||
                                (pois[i].importance == importance.at(worst) && d < distance.at(worst));
            if (!better) {
                continue;
            }
            into = worst;
        } else {
            ++kept;
        }
        out.at(into) = i;
        distance.at(into) = d;
        importance.at(into) = pois[i].importance;
        if (kept == out.size()) { // the worst kept: the highest importance, of equal ones the farthest
            worst = 0;
            for (std::size_t k = 1; k < kept; ++k) {
                if (importance.at(k) > importance.at(worst) ||
                    (importance.at(k) == importance.at(worst) && distance.at(k) > distance.at(worst))) {
                    worst = k;
                }
            }
        }
    }
    return kept;
}

} // namespace ow::ui
