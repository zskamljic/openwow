// The minimap's tiles without a GPU (ow/ui/minimap.hpp, docs/re/minimap.md). The expected values are worked out by
// hand from the client's constants (17066.667, 533.333, 1066.667) in the comments.
#include "ow/ui/frame_script.hpp"
#include "ow/ui/minimap.hpp"
#include "ow/ui/widget.hpp"
#include "ui_fixture.hpp"

#include <doctest/doctest.h>

#include <array>
#include <numbers>

using ow::ui::MinimapBlock;
using ow::ui::MinimapQuad;
using ow::ui::MinimapTextures;

TEST_CASE("minimap: md5translate names a tile's texture, skipping dir lines") {
    const auto table = MinimapTextures::parse("dir: Azeroth\r\n"
                                              "Azeroth\\map32_48.blp\tb53fb722839e0c7a81bae678ea694f5c.blp\r\n"
                                              "Azeroth\\map32_49.blp\tfirst.blp\r\n"
                                              "Azeroth\\map32_49.blp\tsecond.blp\r\n"
                                              "no tab here\r\n");
    CHECK(table.size() == 2);
    CHECK(table.tile("azeroth", 32, 48) == R"(Textures\Minimap\b53fb722839e0c7a81bae678ea694f5c.blp)");
    CHECK(table.tile("Azeroth", 32, 49) == R"(Textures\Minimap\second.blp)"); // a later line replaces the file
    CHECK_FALSE(table.tile("Azeroth", 31, 48).has_value());
    // The row is two digits ("%02d"): map5_07 is not map5_7.
    const auto padded = MinimapTextures::parse("Kalimdor\\map5_07.blp\tx.blp\n");
    CHECK(padded.tile("Kalimdor", 5, 7) == R"(Textures\Minimap\x.blp)");
}

TEST_CASE("minimap: SetZoom's levels and the radius of each") {
    CHECK(ow::ui::minimapZoomLevel(3.4) == 3);
    CHECK(ow::ui::minimapZoomLevel(4.0) == 4);
    CHECK(ow::ui::minimapZoomLevel(4.6) == 5); // rounded to 5: above 4
    CHECK(ow::ui::minimapZoomLevel(9.0) == 5);
    CHECK(ow::ui::minimapZoomLevel(-1.0) == 5);                   // unsigned, so above 4
    CHECK(ow::ui::minimapRadius(0) == doctest::Approx(233.333f)); // 14 chunks * 0.5 * 33.333
    CHECK(ow::ui::minimapRadius(3) == doctest::Approx(133.333f)); // the minimapZoom CVar's default
    CHECK(ow::ui::minimapRadius(5) == doctest::Approx(66.667f));
    // Indoors (orig: 0x00A41E1C): 150, 120, 90, 60, 40, 25 yards.
    CHECK(ow::ui::minimapInsideRadius(0) == 150.0f);
    CHECK(ow::ui::minimapInsideRadius(3) == 60.0f);
    CHECK(ow::ui::minimapInsideRadius(5) == 25.0f);
}

TEST_CASE("minimap: rotateMinimap turns the map square by the facing") {
    // 0x00581E80 multiplies the view by RotationAxisAngle((0,0,1), -facing) about the player; with the square's
    // world->view mapping (-y, -x) that is the ordinary y-down turn (dx*cos - dy*sin, dx*sin + dy*cos). The
    // centre (the player) stays put, and the point above it goes right at a quarter turn.
    constexpr float kPi = std::numbers::pi_v<float>;
    const glm::vec2 centre = ow::ui::minimapRotatePoint({0.5f, 0.5f}, 1.0f);
    CHECK(centre.x == doctest::Approx(0.5f));
    CHECK(centre.y == doctest::Approx(0.5f));
    const glm::vec2 right = ow::ui::minimapRotatePoint({0.5f, 0.0f}, kPi * 0.5f);
    CHECK(right.x == doctest::Approx(1.0f));
    CHECK(right.y == doctest::Approx(0.5f));
    const glm::vec2 back = ow::ui::minimapRotatePoint(right, -kPi * 0.5f);
    CHECK(back.x == doctest::Approx(0.5f));
    CHECK(back.y == doctest::Approx(0.0f));
    // 0x00580AE0 subtracts facing from a ring arrow's bearing instead of rotating its position: the two ways
    // agree, so the arrow keeps pointing at the same member on the turned map.
    const float bearing = 2.0f;
    const glm::vec2 fromRotation = ow::ui::minimapRotatePoint(ow::ui::minimapRingArrowPosition(bearing), 1.0f);
    const glm::vec2 fromAngle = ow::ui::minimapRingArrowPosition(bearing - 1.0f);
    CHECK(fromRotation.x == doctest::Approx(fromAngle.x));
    CHECK(fromRotation.y == doctest::Approx(fromAngle.y));
}

TEST_CASE("minimap: hover follows blips moved by rotateMinimap") {
    // T-0494's hit test must use the same view matrix as T-0493's draw pass: a blip drawn east of the player with
    // no rotation moves below the player at a quarter turn, and the tooltip has to follow it.
    const std::array<ow::ui::MinimapBlip, 1> blips{ow::ui::MinimapBlip{.world = {0.0, -50.0}, .name = "Owshield"}};
    const glm::dvec2 player{0.0, 0.0};
    constexpr float kQuarter = std::numbers::pi_v<float> * 0.5f;
    CHECK(ow::ui::minimapBlipAt({0.75f, 0.5f}, player, 100.0f, blips) == 0);
    CHECK_FALSE(ow::ui::minimapBlipAt({0.75f, 0.5f}, player, 100.0f, blips, 0.0f, kQuarter, true).has_value());
    CHECK(ow::ui::minimapBlipAt({0.5f, 0.75f}, player, 100.0f, blips, 0.0f, kQuarter, true) == 0);
}

TEST_CASE("minimap: the player arrow's UVs turn with the facing") {
    // Live 3.3.5a Texture:GetTexCoord() at facing 3.14 was UL (1.208232, 1.205980), LL (1.205980, -0.208232),
    // UR (-0.205980, 1.208232), LR (-0.208232, -0.205980): the 8 values are UL, LL, UR, LR (0x0048E170's
    // SetTexCoord usage string). Draw2d orders its corners UL, UR, LR, LL.
    const auto south = ow::ui::minimapArrowUv(3.1400001049042f);
    CHECK(south[0].x == doctest::Approx(1.2082320f).epsilon(1e-5));
    CHECK(south[0].y == doctest::Approx(1.2059798f).epsilon(1e-5));
    CHECK(south[1].x == doctest::Approx(-0.2059798f).epsilon(1e-5));
    CHECK(south[1].y == doctest::Approx(1.2082320f).epsilon(1e-5));
    CHECK(south[2].x == doctest::Approx(-0.2082320f).epsilon(1e-5));
    CHECK(south[2].y == doctest::Approx(-0.2059798f).epsilon(1e-5));
    CHECK(south[3].x == doctest::Approx(1.2059798f).epsilon(1e-5));
    CHECK(south[3].y == doctest::Approx(-0.2082320f).epsilon(1e-5));
    // Facing north puts the 0x00483120 corners outside 0..1 symmetrically; clamped sampling shows the arrow.
    const auto north = ow::ui::minimapArrowUv(0.0f);
    CHECK(north[0].x == doctest::Approx(-0.2071068f).epsilon(1e-5));
    CHECK(north[0].y == doctest::Approx(-0.2071068f).epsilon(1e-5));
    CHECK(north[1].x == doctest::Approx(1.2071068f).epsilon(1e-5));
    CHECK(north[1].y == doctest::Approx(-0.2071068f).epsilon(1e-5));
    CHECK(north[2].x == doctest::Approx(1.2071068f).epsilon(1e-5));
    CHECK(north[2].y == doctest::Approx(1.2071068f).epsilon(1e-5));
    CHECK(north[3].x == doctest::Approx(-0.2071068f).epsilon(1e-5));
    CHECK(north[3].y == doctest::Approx(1.2071068f).epsilon(1e-5));
}

TEST_CASE("minimap: Northshire shows one tile at the default zoom") {
    // x -8913, y -137: col = floor((17066.667 - (y + 266.667)) / 533.333) = 31 (y - 266.667 gives 32), row 48 (49);
    // the block's corner (x -8533.333, y 533.333), the player at ((533.333 + 137), (-8533.333 + 8913)) / 1066.667.
    const MinimapBlock block = ow::ui::minimapBlock(-8913.0, -137.0, ow::ui::minimapRadius(3));
    CHECK(block.col == 31);
    CHECK(block.row == 48);
    CHECK(block.player.x == doctest::Approx(0.62844).epsilon(1e-4));
    CHECK(block.player.y == doctest::Approx(0.35594).epsilon(1e-4));
    CHECK(block.radius == doctest::Approx(0.125f));
    // The view u 0.50344..0.75344, v 0.23094..0.48094 lies in slot 1's quarter (u 0.5..1, v 0..0.5): tile (32, 48).
    std::array<MinimapQuad, 4> quads{};
    REQUIRE(ow::ui::minimapQuads(block, quads) == 1);
    CHECK(quads[0].col == 32);
    CHECK(quads[0].row == 48);
    CHECK(quads[0].min.x == doctest::Approx(0.0f));
    CHECK(quads[0].max.y == doctest::Approx(1.0f));
    CHECK(quads[0].uvMin.x == doctest::Approx(0.00688).epsilon(1e-3)); // (0.50344 - 0.5) * 2
    CHECK(quads[0].uvMin.y == doctest::Approx(0.46188).epsilon(1e-3)); // 0.23094 * 2
    CHECK(quads[0].uvMax.x == doctest::Approx(0.50688).epsilon(1e-3));
    CHECK(quads[0].uvMax.y == doctest::Approx(0.96188).epsilon(1e-3));
}

TEST_CASE("minimap: at a corner of four tiles each slot shows a quarter") {
    // x = 17066.667 - 49 * 533.333 (rows 48 | 49), y = 17066.667 - 32 * 533.333 = 0 (cols 31 | 32).
    const MinimapBlock block = ow::ui::minimapBlock(-9066.6667, 0.0, ow::ui::minimapRadius(3));
    CHECK(block.col == 31);
    CHECK(block.row == 48);
    std::array<MinimapQuad, 4> quads{};
    REQUIRE(ow::ui::minimapQuads(block, quads) == 4);
    // Slot order: (0,0) north-west, (1,0) north-east, (1,1) south-east, (0,1) south-west.
    CHECK(quads[0].col == 31);
    CHECK(quads[0].row == 48);
    CHECK(quads[1].col == 32);
    CHECK(quads[2].row == 49);
    CHECK(quads[3].col == 31);
    CHECK(quads[3].row == 49);
    // The north-west quarter of the view; that tile's south-east quarter-of-a-quarter: (0.5 - 0.125 - 0) * 2 = 0.75.
    CHECK(quads[0].min.x == doctest::Approx(0.0f));
    CHECK(quads[0].max.x == doctest::Approx(0.5f).epsilon(1e-4));
    CHECK(quads[0].max.y == doctest::Approx(0.5f).epsilon(1e-4));
    CHECK(quads[0].uvMin.x == doctest::Approx(0.75f).epsilon(1e-4));
    CHECK(quads[0].uvMax.y == doctest::Approx(1.0f).epsilon(1e-4));
    CHECK(quads[2].min.x == doctest::Approx(0.5f).epsilon(1e-4));
    CHECK(quads[2].uvMin.x == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(quads[2].uvMax.x == doctest::Approx(0.25f).epsilon(1e-4));
}

TEST_CASE("minimap: a tile's texture coordinates run uvMin to uvMax across its own quad (T-0650)") {
    // Below Stormwind's cathedral (x -8483.5, y 860, zoom 3): block (29, 47), the player at (0.69375, 0.45328); the
    // view v 0.32828..0.57828 crosses row 47 | 48 at v 0.5. Tile (30, 48) fills the view from y (0.5 - 0.32828) / 0.25
    // = 0.68688 down and shows its own v 0 .. (0.57828 - 0.5) * 2 = 0.15656 there, all of it: the old per-corner
    // mix(uvMin, uvMax, view fraction) gave v 0.10754 .. 0.15656 instead, a stretched sliver (the seams).
    const MinimapBlock block = ow::ui::minimapBlock(-8483.5, 860.0, ow::ui::minimapRadius(3));
    CHECK(block.col == 29);
    CHECK(block.row == 47);
    std::array<MinimapQuad, 4> quads{};
    REQUIRE(ow::ui::minimapQuads(block, quads) == 2);
    const MinimapQuad& south = quads[1];
    CHECK(south.col == 30);
    CHECK(south.row == 48);
    CHECK(south.min.y == doctest::Approx(0.68688).epsilon(1e-3));
    const ow::ui::MinimapQuadCorners at = ow::ui::minimapQuadCorners(south);
    // UL, UR, LR, LL: the view corners and the tile's texture coordinates at them.
    CHECK(at.view[0].y == doctest::Approx(south.min.y));
    CHECK(at.view[2].x == doctest::Approx(south.max.x));
    CHECK(at.uv[0].x == doctest::Approx(south.uvMin.x));
    CHECK(at.uv[0].y == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(at.uv[1].x == doctest::Approx(south.uvMax.x));
    CHECK(at.uv[2].y == doctest::Approx(0.15656f).epsilon(1e-3));
    CHECK(at.uv[3].x == doctest::Approx(south.uvMin.x));
    CHECK(at.uv[3].y == doctest::Approx(south.uvMax.y));
}

TEST_CASE("minimap: the tiles' colour from the light, in the client's byte steps") {
    // direct (153, 128, 102): luminance (128*0x97 + 153*0x4D + 102*0x1C) >> 8 = 132, +0x60 = 228; toward white:
    // 153 + (102 * 228 >> 8) = 243, 128 + (127 * 228 >> 8) = 241, 102 + (153 * 228 >> 8) = 238. The ambient 102 each
    // toward that by 0xC0: 102 + (141 * 192 >> 8) = 207, 102 + (139 * 192 >> 8) = 206, 102 + (136 * 192 >> 8) = 204.
    const glm::vec4 tint = ow::ui::minimapTint({0.4f, 0.4f, 0.4f}, {0.6f, 0.5f, 0.4f}, 0.5f);
    CHECK(tint.r * 255.0f == doctest::Approx(207.0f));
    CHECK(tint.g * 255.0f == doctest::Approx(206.0f));
    CHECK(tint.b * 255.0f == doctest::Approx(204.0f));
    CHECK(tint.a == doctest::Approx(0.5f));
    // A darker ambient toward a lighter colour: the arithmetic shift of a negative step rounds down.
    const glm::vec4 down = ow::ui::minimapTint({1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, 1.0f);
    // direct 0: luminance 0, +0x60 = 96: 0 + (255 * 96 >> 8) = 95; 255 + ((95 - 255) * 192 >> 8) = 255 - 120 = 135.
    CHECK(down.r * 255.0f == doctest::Approx(135.0f));
}

TEST_CASE("minimap: party blips use the class atlas cell") {
    // 0x0057FF70's party branch: the 5-record array's +0x1C is class - 1; the 40-record raid array adds 15.
    CHECK(ow::ui::minimapPartyBlipIcon(1) == 0);
    CHECK(ow::ui::minimapPartyBlipIcon(11) == 10);
    CHECK(ow::ui::minimapPartyBlipIcon(0) == 0); // a bad class id must not index before the table
    CHECK(ow::ui::minimapPartyBlipIcon(99) == 31);
    // 0x0057DCA0: the corners 0x00BF7FC8 are +/- half of 0.0125 units, a unit 5/3 DDC on a 140/768 square (T-0516).
    CHECK(ow::ui::kMinimapBlipSize == doctest::Approx(0.0125f * (5.0f / 3.0f) / (140.0f / 768.0f)));
}

TEST_CASE("minimap: PartyRaidBlips cells are an 8x4 grid with v upward") {
    // 0x005832F0: u = (cell & 7) / 8 and the cell's top v = (cell / 8 + 1) / 4.
    const auto first = ow::ui::minimapBlipUv(0);
    CHECK(first[0] == glm::vec2{0.0f, 0.25f});
    CHECK(first[1] == glm::vec2{0.125f, 0.25f});
    CHECK(first[2] == glm::vec2{0.125f, 0.0f});
    CHECK(first[3] == glm::vec2{0.0f, 0.0f});
    const auto self = ow::ui::minimapBlipUv(15); // cell 15: column 7, row 1
    CHECK(self[0] == glm::vec2{0.875f, 0.5f});
    CHECK(self[2] == glm::vec2{1.0f, 0.25f});
    const auto last = ow::ui::minimapBlipUv(31); // bounded, like every cell read from a blip record
    CHECK(last[0] == glm::vec2{0.875f, 1.0f});
    CHECK(last[3] == glm::vec2{0.875f, 0.75f});
    CHECK(ow::ui::minimapBlipUv(32)[0] == last[0]);
}

TEST_CASE("minimap: a blip's square position follows the map's east/south axes") {
    const glm::dvec2 player{0.0, 0.0};
    CHECK(ow::ui::minimapBlipPosition(player, {0.0, -100.0}, 100.0f) == glm::vec2{1.0f, 0.5f});
    CHECK(ow::ui::minimapBlipPosition(player, {100.0, 0.0}, 100.0f) == glm::vec2{0.5f, 0.0f});
    CHECK(ow::ui::minimapBlipPosition(player, {-100.0, 0.0}, 100.0f) == glm::vec2{0.5f, 1.0f});
    // Half way out along the east axis: the centre plus a quarter of the square's width.
    const glm::vec2 east = ow::ui::minimapBlipPosition(player, {0.0, -50.0}, 100.0f);
    CHECK(east.x == doctest::Approx(0.75f));
    CHECK(east.y == doctest::Approx(0.5f));
}

TEST_CASE("minimap: hover picks the drawn party blip under the cursor") {
    // 0x0057C720 tests a square around every blip (`x-H < mouse <= x+H`, the same on y, H half the blip) and
    // keeps every hit; there is no nearest-blip choice. H is 0x00BEBA58, the drawn blip's own half-size (T-0516);
    // ours takes the first hit for the single tooltip line.
    const ow::ui::MinimapBlip ally{.world = {0.0, -50.0}, .icon = 10, .name = "Owshield"};
    const ow::ui::MinimapBlip other{.world = {0.0, 0.0}, .icon = 3, .name = {}};
    const std::array<ow::ui::MinimapBlip, 2> blips{ally, other};
    const glm::dvec2 player{0.0, 0.0};
    // 50 yards east of the player at a 100-yard radius is three quarters across the square.
    const auto hit = ow::ui::minimapBlipAt({0.75f, 0.5f}, player, 100.0f, blips);
    REQUIRE(hit.has_value());
    CHECK(*hit == 0);
    CHECK(blips[*hit].name == "Owshield");
    // 0.05 into the 0.0571 hit half-square still hits; 0.06 past it is outside, and the other blip is not there.
    CHECK(ow::ui::minimapBlipAt({0.8f, 0.55f}, player, 100.0f, blips) == 0);
    CHECK_FALSE(ow::ui::minimapBlipAt({0.81f, 0.5f}, player, 100.0f, blips).has_value());
    CHECK_FALSE(ow::ui::minimapBlipAt({0.25f, 0.5f}, player, 100.0f, blips).has_value());
    // The lower bound is open and the upper closed, as in the client's two compares per axis.
    constexpr float kHalf = ow::ui::kMinimapBlipSize * 0.5f;
    CHECK_FALSE(ow::ui::minimapBlipAt({0.75f - kHalf, 0.5f}, player, 100.0f, blips).has_value());
    CHECK(ow::ui::minimapBlipAt({0.75f + kHalf, 0.5f}, player, 100.0f, blips) == 0);
}

TEST_CASE("minimap: hover skips ring arrows and blips outside the square") {
    // 0x007F3F40 switches a member past 0.8 radii to a ring arrow, which 0x0057FF70 draws instead of a class
    // blip; the hover follows what was drawn.
    const std::array<ow::ui::MinimapBlip, 2> blips{
        ow::ui::MinimapBlip{.world = {0.0, -90.0}, .name = {}},  // 90 yards east at radius 100: on the ring
        ow::ui::MinimapBlip{.world = {0.0, -200.0}, .name = {}}, // beyond the square's edge
    };
    const glm::dvec2 player{0.0, 0.0};
    CHECK_FALSE(ow::ui::minimapBlipAt({0.95f, 0.5f}, player, 100.0f, blips, ow::ui::kMinimapRingFrom).has_value());
    CHECK(ow::ui::minimapBlipAt({0.95f, 0.5f}, player, 100.0f, blips) == 0); // drawn without the ring rule
    CHECK_FALSE(ow::ui::minimapBlipAt({1.5f, 0.5f}, player, 100.0f, blips).has_value());
}

TEST_CASE("minimap: static POIs use the POIIcons 14x14 grid of 18-pixel cells") {
    // 0x005832F0: col = icon % 14, row = icon / 14, u0 = (col*18 + 1)/256 and u1 = (col+1)*18/256, with the same
    // one-texel inset on v; the table is UL, UR, LL, LR and Draw2d wants UL, UR, LR, LL.
    const auto first = ow::ui::minimapPoiBlipUv(0);
    CHECK(first[0] == glm::vec2{1.0f / 256.0f, 18.0f / 256.0f});
    CHECK(first[1] == glm::vec2{18.0f / 256.0f, 18.0f / 256.0f});
    CHECK(first[2] == glm::vec2{18.0f / 256.0f, 1.0f / 256.0f});
    CHECK(first[3] == glm::vec2{1.0f / 256.0f, 1.0f / 256.0f});
    // Icon 14 is the first cell of the second row: v-high (2*18)/256, v-low (1*18 + 1)/256 = 19/256.
    const auto nextRow = ow::ui::minimapPoiBlipUv(14);
    CHECK(nextRow[0].x == doctest::Approx(1.0f / 256.0f));
    CHECK(nextRow[0].y == doctest::Approx(36.0f / 256.0f));
    CHECK(nextRow[2].y == doctest::Approx(19.0f / 256.0f));
    // Icon 195 is the last cell of a 0xC4-cell atlas; 0x00581E80 refuses icons at or above 0xC4.
    const auto last = ow::ui::minimapPoiBlipUv(195);
    CHECK(last[0].x == doctest::Approx(235.0f / 256.0f));
    CHECK(last[1].x == doctest::Approx(252.0f / 256.0f));
    CHECK(last[0].y == doctest::Approx(252.0f / 256.0f));
    CHECK(last[2].y == doctest::Approx(235.0f / 256.0f));
    CHECK(ow::ui::minimapPoiBlipUv(0xC4)[0] == last[0]);
    CHECK(ow::ui::minimapPoiBlipUv(-1)[0] == first[0]);
    // A static blip half way from the centre to the east edge (66.667 yards east at radius 133.333) is 3/4 across.
    const glm::vec2 at =
        ow::ui::minimapBlipPosition({0.0, 0.0}, {0.0, -0.5f * ow::ui::minimapRadius(3)}, ow::ui::minimapRadius(3));
    CHECK(at.x == doctest::Approx(0.75f));
    CHECK(at.y == doctest::Approx(0.5f));
}

TEST_CASE("minimap: tracked blips use ObjectIcons cells 2..15") {
    // 0x00580380 walks 14 arrays whose UVs start two cells into the 16-cell table at 0x00BF79C8. That table is an
    // 8x2 grid (u step 0.125, v step 0.5), unlike the party atlas's 8x4 grid: cell 2 is u 0.25..0.375, v 0..0.5.
    CHECK(ow::ui::kMinimapTrackedCategories == 14);
    const auto cellUv = [](int cell) {
        const float u = static_cast<float>(cell & 7) * 0.125f;
        const float top = static_cast<float>((cell >> 3) + 1) * 0.5f;
        const float bottom = static_cast<float>(cell >> 3) * 0.5f;
        return std::array<glm::vec2, 4>{
            glm::vec2{u, top},
            glm::vec2{u + 0.125f, top},
            glm::vec2{u + 0.125f, bottom},
            glm::vec2{u, bottom},
        };
    };
    CHECK(ow::ui::minimapTrackedBlipUv(0) == cellUv(2));
    CHECK(ow::ui::minimapTrackedBlipUv(6) == cellUv(8)); // the second atlas row starts at cell 8
    CHECK(ow::ui::minimapTrackedBlipUv(13) == cellUv(15));
    CHECK(ow::ui::minimapTrackedBlipUv(-1) == cellUv(2));
    CHECK(ow::ui::minimapTrackedBlipUv(14) == cellUv(15));
    // A blip 100 yards north of the player at a 100-yard zoom sits on the map's top edge; its icon is the category
    // number (0), which the draw pass maps to ObjectIcons cell 2.
    const ow::ui::MinimapBlip north{.world = {100.0, 0.0}, .icon = 0, .name = {}};
    const glm::vec2 at = ow::ui::minimapBlipPosition({0.0, 0.0}, north.world, 100.0f);
    CHECK(at == glm::vec2{0.5f, 0.0f});
    CHECK(ow::ui::minimapTrackedBlipUv(north.icon) == cellUv(2));
}

TEST_CASE("minimap: group arrows sit on a fixed ring around the player") {
    // 0x007F3F40 switches a member to its ring arrow past 0.8 radii (0x00A34C18). The arrow quad comes from the
    // constructor's 0x00BEBA48 (0.045) against the blip's 0x00BEBA58 (0.0125), scaled alike; our units are class-blip
    // widths. The ring's centre (0x00580AE0) is 0.8 * 0.055 units: 0.402 of the square, which the original's arrow
    // shows (T-0516: 79.1 px on a 196.9 px square). (T-0493 had taken 0.132, next to the player arrow.)
    CHECK(ow::ui::kMinimapRingFrom == doctest::Approx(0.8f));
    CHECK(ow::ui::kMinimapRingArrowRadius == doctest::Approx(0.402f).epsilon(0.001));
    CHECK(ow::ui::kMinimapRingArrowSize == doctest::Approx(0.045f / 0.0125f * ow::ui::kMinimapBlipSize));
    constexpr float kPi = std::numbers::pi_v<float>;
    // angle 0 is due north: across unchanged, up (smaller y) by the ring radius.
    const glm::vec2 north = ow::ui::minimapRingArrowPosition(0.0f);
    CHECK(north.x == doctest::Approx(0.5f));
    CHECK(north.y == doctest::Approx(0.5f - ow::ui::kMinimapRingArrowRadius));
    // pi/2 is due west (world y positive): x left, y unchanged; pi is due south.
    const glm::vec2 west = ow::ui::minimapRingArrowPosition(kPi * 0.5f);
    CHECK(west.x == doctest::Approx(0.5f - ow::ui::kMinimapRingArrowRadius));
    CHECK(west.y == doctest::Approx(0.5f));
    const glm::vec2 south = ow::ui::minimapRingArrowPosition(kPi);
    CHECK(south.x == doctest::Approx(0.5f));
    CHECK(south.y == doctest::Approx(0.5f + ow::ui::kMinimapRingArrowRadius));
}

TEST_CASE("minimap: group arrow UVs turn by the bearing minus 3pi/4") {
    // 0x00580AE0 subtracts 0x00ACEC64 (2.3561945) before sin/cos, then writes four UV pairs in the quad's
    // corner order (-,-), (+,-), (-,+), (+,+). Draw2d wants the third, fourth, second and first pair.
    const auto north = ow::ui::minimapRingArrowUv(3.0f * std::numbers::pi_v<float> / 4.0f);
    CHECK(north[0] == glm::vec2{1.5f, 0.5f});
    CHECK(north[1] == glm::vec2{0.5f, 1.5f});
    CHECK(north[2] == glm::vec2{-0.5f, 0.5f});
    CHECK(north[3] == glm::vec2{0.5f, -0.5f});
    // At bearing 0 the rotated corners are symmetric around 0.5, as the player arrow's UVs are.
    const auto zero = ow::ui::minimapRingArrowUv(0.0f);
    CHECK(zero[0].x == doctest::Approx(-0.20710678f).epsilon(1e-5));
    CHECK(zero[0].y == doctest::Approx(-0.20710678f).epsilon(1e-5));
    CHECK(zero[1].x == doctest::Approx(1.20710678f).epsilon(1e-5));
    CHECK(zero[1].y == doctest::Approx(-0.20710678f).epsilon(1e-5));
    CHECK(zero[2].x == doctest::Approx(1.20710678f).epsilon(1e-5));
    CHECK(zero[2].y == doctest::Approx(1.20710678f).epsilon(1e-5));
    CHECK(zero[3].x == doctest::Approx(-0.20710678f).epsilon(1e-5));
    CHECK(zero[3].y == doctest::Approx(1.20710678f).epsilon(1e-5));
}

TEST_CASE("minimap: the POIs that get a ring arrow (0x007F44A0)") {
    using ow::ui::MinimapPoi;
    const auto poi = [](glm::dvec2 at, int importance) {
        MinimapPoi p;
        p.world = at;
        p.importance = importance;
        return p;
    };
    // Northshire (T-0527): Owshield at (-8935, -128) with Goldshire 578 yd away, Stormwind 538 yd away and the abbey
    // 64 yd away (on the map at any zoom): the original draws two ring arrows.
    const std::array<MinimapPoi, 3> northshire{
        poi({-9480.0, 64.0}, 3),   // Goldshire
        poi({-8896.0, -179.0}, 3), // Northshire Abbey
        poi({-9154.0, 364.0}, 3),  // Stormwind City
    };
    std::array<std::size_t, 3> out{};
    REQUIRE(ow::ui::minimapPoiArrows(northshire, {-8935.0, -128.0}, 233.33f, out) == 2);
    CHECK(out[0] == 0);
    CHECK(out[1] == 2);
    // Beyond 694.44 yards: none.
    CHECK(ow::ui::minimapPoiArrows(northshire, {-8935.0 + 2000.0, -128.0}, 233.33f, out) == 0);
    // Of four, the three of lowest importance, of equal ones the nearest; list order is kept for the first three.
    const std::array<MinimapPoi, 4> four{
        poi({500.0, 0.0}, 5),
        poi({400.0, 0.0}, 3),
        poi({600.0, 0.0}, 3),
        poi({300.0, 0.0}, 3),
    };
    REQUIRE(ow::ui::minimapPoiArrows(four, {0.0, 0.0}, 100.0f, out) == 3);
    CHECK(out[0] == 3); // the importance-5 slot taken over
    CHECK(out[1] == 1);
    CHECK(out[2] == 2);
}

// T-0528: indoors GetZoom and SetZoom use minimapInsideZoom (orig: 0x007F3B40 / 0x007F3AE0 pick 0x00AF4E50 while
// 0x00D39434 is set), outdoors minimapZoom.
TEST_CASE("minimap: GetZoom and SetZoom indoors") {
    ow::test::UiFixture ui(ow::ui::kGameFrameTypes);
    ui.script->registerGameApi();
    auto& minimap = ui.script->environment().minimap;
    minimap.zoom = 2;
    minimap.insideZoom = 4;
    ui.files["T.toc"] = "A.xml\n";
    ui.files["A.xml"] = R"(<Ui><Minimap name="TestMinimap"/></Ui>)";
    ui.load("T.toc");
    const bool ran = ui.vm.run("out = TestMinimap:GetZoom()", "test");
    const std::string error = ui.vm.errors().empty() ? std::string() : ui.vm.errors().back();
    INFO(error);
    REQUIRE(ran);
    CHECK(ui.global("out") == "2");
    minimap.indoors = true;
    REQUIRE(ui.vm.run("out = TestMinimap:GetZoom() TestMinimap:SetZoom(1)", "test"));
    CHECK(ui.global("out") == "4");
    CHECK(minimap.insideZoom == 1);
    CHECK(minimap.zoom == 2);
}
