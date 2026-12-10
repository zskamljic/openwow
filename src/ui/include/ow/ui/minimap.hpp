#pragma once
// What the Minimap frame draws, without a GPU (docs/re/minimap.md): the md5translate table that names the
// terrain map's tiles, the zoom's radius, the 2x2 block of ADT tiles around the player and each tile's quad in
// the frame, and the colour the light gives them. GameUi draws the quads (orig: CGMinimapFrame's draw 0x00581E80).

#include "ow/core/strings.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

#include <glm/glm.hpp>

namespace ow::ui {

/// Textures\Minimap\md5translate.trs (orig: 0x007F6540): "<map directory>\map<col>_<row>.blp" -> the texture's
/// file under Textures\Minimap.
class MinimapTextures {
public:
    static constexpr std::string_view kTable = R"(Textures\Minimap\md5translate.trs)";

    /// The table's lines: "dir: ..." lines are skipped, the others are the name, a tab and the file (at most
    /// 0x27 bytes kept, as the client's 0x28-byte buffer).
    [[nodiscard]] static MinimapTextures parse(std::string_view text);
    /// "Textures\Minimap\<file>" for the tile at (`col`, `row`) of `mapDirectory` (orig: 0x007F5240,
    /// "%s\map%d_%02d.blp"); nullopt when the table does not list it.
    [[nodiscard]] std::optional<std::string> tile(std::string_view mapDirectory, int col, int row) const;
    /// A WMO tile's texture by its md5translate name ("WMO\\...\\NSabbey_000_00_00.blp", orig: 0x0055F4D0).
    [[nodiscard]] std::optional<std::string> wmoTile(std::string_view name) const;
    [[nodiscard]] std::size_t size() const { return m_files.size(); }

private:
    std::unordered_map<std::string, std::string, core::CaseInsensitiveHash, core::CaseInsensitiveEqual> m_files;
};

/// The zoom levels (orig: GetZoomLevels 0x0057BF50 -> 0x007F3B60).
inline constexpr int kMinimapZoomLevels = 6;
/// SetZoom's level (orig: 0x007F3AE0): rounded, and anything above 4 as an unsigned number (so negatives too) is 5.
[[nodiscard]] int minimapZoomLevel(double level);
/// Yards from the minimap's centre to its edge outdoors at `zoom` (orig: 0x007F3B90, chunks 0x00A41E04
/// {14, 12, 10, 8, 6, 4} times half a chunk's 33.333 yards).
/// The radius indoors in yards for minimapInsideZoom 0..5 (orig: 0x00A41E1C: 150, 120, 90, 60, 40, 25).
[[nodiscard]] float minimapInsideRadius(int zoom);
[[nodiscard]] float minimapRadius(int zoom);

/// A point of the map square (x right, y down, the centre at 0.5,0.5) turned with `rotateMinimap` (CVar at
/// 0x00BD093C+0x30). The client rotates the view by -`facing` about the player in world coordinates
/// (Matrix_RotationAxisAngle at 0x00581E80), which is +`facing` in these y-down square coordinates.
[[nodiscard]] glm::vec2 minimapRotatePoint(glm::vec2 point, float facing);

/// The player's arrow: the centre-anchored child texture of the Minimap frame (orig: ctor 0x0057DCA0 creates it,
/// `GetWidth` 40, `GetPoint` offset 1.449 in the live 3.3.5a client). The frame's width is in UI pixels.
inline constexpr float kMinimapArrowSize = 40.0f;
inline constexpr float kMinimapArrowOffset = 1.449f;
/// The arrow's four texture coordinates in Draw2d's order (top left, top right, bottom right, bottom left).
/// The client rotates the texture's UVs, not the quad (orig: 0x00483120 with `facing - pi/4`, centre 0.5).
[[nodiscard]] std::array<glm::vec2, 4> minimapArrowUv(float facing);

/// The 2x2 block of ADT tiles the minimap shows (orig: 0x007F5930) and the player in it.
struct MinimapBlock {
    int col = 0, row = 0; ///< the block's north-west tile (ADT indices: col from y, row from x)
    glm::vec2 player{};   ///< in the block's unit square: x east, y south (0..1 over 1066.667 yards)
    float radius = 0.0f;  ///< the view's half size in the same units
};
/// The block around world (`x`, `y`) for a view of `radiusYards`.
[[nodiscard]] MinimapBlock minimapBlock(double x, double y, float radiusYards);

/// One tile of the block drawn into the frame (orig: 0x0057E630 / 0x0057D5F0): the part of the view square it
/// covers, axis-aligned.
struct MinimapQuad {
    int col = 0, row = 0; ///< the ADT tile whose texture it shows
    /// The quad in fractions of the view: x from the left, y from the top; also the mask's texture coordinates.
    glm::vec2 min{}, max{};
    glm::vec2 uvMin{}, uvMax{}; ///< the tile's texture coordinates at min and max
};
/// The quads of the block's four tiles the view overlaps, in the client's slot order; returns how many.
std::size_t minimapQuads(const MinimapBlock& block, std::array<MinimapQuad, 4>& out);

/// A quad's corners in Draw2d's order (UL, UR, LR, LL): where it lies in the view (also the mask's coordinates) and
/// its tile's texture coordinates there, uvMin at the min corner and uvMax at the max (orig: 0x0057D5F0, T-0650).
struct MinimapQuadCorners {
    std::array<glm::vec2, 4> view{};
    std::array<glm::vec2, 4> uv{};
};
[[nodiscard]] MinimapQuadCorners minimapQuadCorners(const MinimapQuad& quad);

/// The tiles' colour (orig: in 0x00581E80): the light's direct colour (LightIntBand 0) lerped toward white by its
/// luminance + 0x60, and the ambient (band 1) lerped toward that by 0xC0/0x100, in bytes as the client keeps them;
/// `alpha` is the frame's.
[[nodiscard]] glm::vec4 minimapTint(glm::vec3 ambient, glm::vec3 direct, float alpha);

/// One blip: its world position and the atlas cell to draw. Also used for POIs and tracked objects, whose cells
/// index different textures. The class blip's size is 0x00A11F90 (0.0375) of the map square's width (orig: ctor
/// 0x0057DCA0).
struct MinimapBlip {
    glm::dvec2 world{};      ///< x north, y west, as the player's `MinimapView::position`
    int icon = 0;            ///< PartyRaidBlips cell 0..31, POIIcons cell 0..195, tracked category 0..13
    float brightness = 1.0f; ///< the client dims tracked objects of source 1 to 0xB0/0xFF (0x00580380)
    /// The tooltip's name, looked up from the record's guid in the original (0x0057C720 -> FindByGuid). A
    /// non-owning view: the host's party member keeps the string alive for the frame the view is used in.
    std::string_view name;
};
/// A static POI on the minimap: an AreaPOI.dbc row of our map with flag 0x1, as Minimap_WorldInit (orig: 0x007F6730)
/// lists them (the table walked from its last row), and its state this frame.
struct MinimapPoi {
    glm::dvec2 world{};    ///< AreaPOI's X, Y
    int importance = 0;    ///< AreaPOI +0x04: the lower, the sooner it gets a ring arrow
    int icon = 0;          ///< POIIcons cell: Icon[clamp(world state value - 1, 0, 8)] (0x00581E80)
    bool blip = false;     ///< flag 0x2: drawn as a blip while on the map
    bool indoors = false;  ///< flag 0x100: its ring arrow is drawn indoors too (0x0057D860, 0x007F4B60)
    std::string_view name; ///< AreaPOI's name, for the tooltip
    /// The ring arrow's kind (0x007F4B60, record +0x48): -2 an AreaPOI (Rotating-MinimapArrow), else the dynamic
    /// slot: 2 our corpse (Rotating-MinimapCorpseArrow), 0, 1 and 3 the guide arrow.
    int arrowType = -2;
    bool anyDistance = false; ///< the corpse slot (0x00D39540) gets its arrow at any distance (0x007F44A0)
};
/// The ring arrow's reach (orig: 0x00A41E00, 694.44 yards): a POI farther away gets none.
inline constexpr float kMinimapPoiArrowReach = 694.44446f;
/// The POIs that get a ring arrow this frame (orig: 0x007F44A0): of those beyond `kMinimapRingFrom` radii and within
/// `kMinimapPoiArrowReach` yards, at most three: the first three in list order, then a later one replaces the worst
/// kept (the highest importance, of equal ones the farthest) when its importance is lower or, equal, it is nearer.
/// Returns how many of `out` are set, as indices into `pois`.
[[nodiscard]] std::size_t minimapPoiArrows(std::span<const MinimapPoi> pois, glm::dvec2 player, float radius,
                                           std::array<std::size_t, 3>& out);

/// The minimap constructor's size unit in map squares (orig: 0x0057DCA0: `g_ddcHeight * 0x00A0B634` (5/3), against
/// the Minimap frame's 140 of the screen's 768 units). Every blip, ring and arrow size is a constant times it; checked
/// against the original's ring arrow (T-0516: 0.402 of the square measured, 0.8 * 0.055 * 9.143 = 0.402 computed).
inline constexpr float kMinimapUnit = (5.0f / 3.0f) / (140.0f / 768.0f);
/// The class (and POI, tracked) blip's side: the corners 0x00BF7FC8 are +/- 0x00BEBA58, half of 0x00A11F94 (0.0125)
/// units; the hover test 0x0057C720 uses the same half-size (T-0516; T-0425 had taken 0x00A11F90's 0.0375 as a
/// fraction of the square, a blip a third of this size).
inline constexpr float kMinimapBlipSize = 0.0125f * kMinimapUnit;

/// The class blip's cell in the 5-record party array: `icon - 1`, where the record's icon is the member's class id
/// (orig: the local_1c == 1 branch of CGMinimapFrame_DrawPartyRaidBlips @ 0x0057FF70, docs/re/minimap.md).
[[nodiscard]] int minimapPartyBlipIcon(int classId);
/// The four UVs of a PartyRaidBlips cell in Draw2d's order (UL, UR, LR, LL). The client builds 32 cells in an
/// 8x4 grid, with v increasing upward (orig: Minimap_LoadTextures @ 0x005832F0, table 0x00BF7BC8).
[[nodiscard]] std::array<glm::vec2, 4> minimapBlipUv(int icon);
/// Where a blip falls in the map square: x right as the world's y goes west, y down as its x goes north
/// (orig: the blip quad's corner offsets at 0x00BF7FC8 and 0x0057C660, docs/re/minimap.md).
[[nodiscard]] glm::vec2 minimapBlipPosition(glm::dvec2 center, glm::dvec2 world, float radiusYards);

/// The drawn blip under `cursor` (fractions of the map square, y down), or nullopt. The client's mouse-over
/// 0x0057C720 tests each record's square with `x-H < mouse <= x+H`, H = 0x00BEBA58 = half its 0x00A11F94 blip,
/// then ORs every hit into a bitmask and appends every name to one tooltip - there is no closest-blip choice.
/// Ours tests one third of each drawn blip's square (the client's 0x00A11F94 hit size vs its 0x00A11F90 quad);
/// the first hit stands in for the single line we show. `ringFrom` skips members drawn as ring arrows (0x007F3F40);
/// 0 tests every blip. With `rotate`, each position is turned by `facing` first, matching the drawn blip (T-0426).
[[nodiscard]] std::optional<std::size_t> minimapBlipAt(glm::vec2 cursor, glm::dvec2 center, float radiusYards,
                                                       std::span<const MinimapBlip> blips, float ringFrom = 0.0f,
                                                       float facing = 0.0f, bool rotate = false);

/// The POIIcons atlas (orig: Minimap_LoadTextures @ 0x005832F0): 0xC4 = 14x14 cells of 18x18 pixels in the 256-pixel
/// texture (0x00A120B0 is 18.0f; FUN_004C4E10 rounds 0xC4 up to 14 columns). The client insets a cell's top and left
/// by one texel: u0 = (col*18 + 1)/256, u1 = (col+1)*18/256, v-high = (row+1)*18/256, v-low = (row*18 + 1)/256.
inline constexpr int kMinimapPoiIcons = 0xC4;
inline constexpr int kMinimapPoiColumns = 14;
[[nodiscard]] std::array<glm::vec2, 4> minimapPoiBlipUv(int icon);

/// A tracked-object atlas cell. The 14 arrays of 0x00580380 use the ObjectIcons cells 2..15 (the table starts at
/// 0x00BF7A08, two 0x20-byte cells into the 16-cell table at 0x00BF79C8). That atlas is an 8x2 grid (u step 0.125,
/// v step 0.5), unlike the party atlas's 8x4 grid (v step 0.25); both are built by Minimap_LoadTextures @ 0x005832F0.
inline constexpr int kMinimapTrackedCategories = 14;
[[nodiscard]] std::array<glm::vec2, 4> minimapTrackedBlipUv(int category);

/// A party/raid member further than this fraction of the view's radius from the player gets a group arrow on
/// the ring instead of its class blip (orig: 0x00A34C18, read by the record fill at 0x007F3F40, T-0493).
inline constexpr float kMinimapRingFrom = 0.8f;
/// The ring arrow's centre distance and size in fractions of the map square (orig: 0x00580AE0 places it 0.8 *
/// 0x00BEBA44 from the centre, the quad's corners 0x00BF8028 are +/- 0x00BEBA48, both in kMinimapUnit).
inline constexpr float kMinimapRingArrowRadius = 0.8f * 0.055f * kMinimapUnit; // 0x00BEBA44: 0.402
inline constexpr float kMinimapRingArrowSize = 0.045f * kMinimapUnit;          // 0x00BEBA4C: 0.411

/// Where a group arrow sits for a bearing from the player (orig: 0x00580AE0's ring-quad centre,
/// `-0.8 * 0x00BEBA44 * sin(angle)` across and `+... * cos(angle)` up, docs/re/minimap.md).
/// `angle` is Math_AngleTo's bearing (0x004F5130), and y is down as in the rest of the map square.
[[nodiscard]] glm::vec2 minimapRingArrowPosition(float angle);
/// The group arrow's four UVs in Draw2d's order (UL, UR, LR, LL), turned by `angle - 3pi/4`
/// (orig: the rotated UV table at 0x00580AE0 with 0x00ACEC64, docs/re/minimap.md).
[[nodiscard]] std::array<glm::vec2, 4> minimapRingArrowUv(float angle);

} // namespace ow::ui
