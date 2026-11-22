// The minimap's tiles without a GPU (ow/ui/minimap.hpp, docs/re/minimap.md). The expected values are worked out by
// hand from the client's constants (17066.667, 533.333, 1066.667) in the comments.
#include "ow/ui/minimap.hpp"

#include <doctest/doctest.h>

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

TEST_CASE("minimap: party blips use the class atlas cell and the self sentinel") {
    // 0x0057FF70: the record's +0x1C is class - 1; the party array's -1 sentinel becomes cell 15.
    CHECK(ow::ui::minimapPartyBlipIcon(1) == 0);
    CHECK(ow::ui::minimapPartyBlipIcon(11) == 10);
    CHECK(ow::ui::minimapPartyBlipIcon(0) == 0); // a bad class id must not index before the table
    CHECK(ow::ui::minimapPartyBlipIcon(99) == 31);
    CHECK(ow::ui::minimapPartyBlipIcon(4, true) == 15);
    CHECK(ow::ui::kMinimapBlipSize == doctest::Approx(0.0375f)); // 0x00A11F90, 0x0057DCA0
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
