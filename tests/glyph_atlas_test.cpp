// ui::GlyphAtlas: the client's own font rasterised for Draw2d, past ASCII (T-0167). Needs the client
// data for FRIZQT__.TTF.

#include "test_env.hpp"

#include "ow/ui/draw2d.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// NOLINTNEXTLINE(bugprone-throwing-static-initialization) doctest registers each TEST_CASE as a static object
TEST_CASE("glyph atlas: FRIZQT__.TTF draws accented letters, and both glue sizes fit" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto ttf = fs.read("Fonts\\FRIZQT__.TTF");
    REQUIRE(ttf);
    ow::ui::GlyphAtlas atlas;
    const auto bytes = std::as_bytes(std::span(*ttf));
    auto body = atlas.addFont(bytes, 16.0f);
    REQUIRE(body);
    auto const title = atlas.addFont(bytes, 34.0f); // the glue screens put both in one atlas
    REQUIRE(title);

    CHECK(body->has(U'e'));
    CHECK(body->has(U' '));
    CHECK(body->has(U'é'));        // é
    CHECK(body->has(U'ß'));        // ß
    CHECK(body->has(U'…'));        // …
    CHECK_FALSE(body->has(U'中')); // no CJK in the Latin font
    CHECK_FALSE(body->has(U'\n'));

    // é is as wide as its glyph, not nothing; a character the font lacks adds nothing.
    CHECK(body->width("\xC3\xA9") > 0.0f);
    CHECK(body->width("caf\xC3\xA9") > body->width("caf"));
    CHECK(body->width("a\xE4\xB8\xAD") == body->width("a"));
}

namespace {

// A glyph's texel in the atlas, 0 outside it.
float texel(const ow::ui::GlyphAtlas& atlas, const ow::ui::Font::Glyph& g, int x, int y) {
    if (x < 0 || y < 0 || x >= static_cast<int>(g.w) || y >= static_cast<int>(g.h)) {
        return 0.0f;
    }
    constexpr auto kSize = static_cast<float>(ow::ui::GlyphAtlas::kSize);
    const auto u = static_cast<std::size_t>(std::lround(g.u * kSize)) + static_cast<std::size_t>(x);
    const auto v = static_cast<std::size_t>(std::lround(g.v * kSize)) + static_cast<std::size_t>(y);
    return static_cast<float>(atlas.pixels()[(v * ow::ui::GlyphAtlas::kSize) + u]) / 255.0f;
}

// How many of `outline`'s texels are not `glyph` drawn at every offset up to `pixels` away but its own, each
// over the others (written apart from draw2d.cpp's, as the check of it).
int outlineMismatches(const ow::ui::GlyphAtlas& atlas, const ow::ui::Font::Glyph& glyph,
                      const ow::ui::Font::Glyph& outline, int pixels) {
    int mismatched = 0;
    for (int y = 0; y < static_cast<int>(outline.h); ++y) {
        for (int x = 0; x < static_cast<int>(outline.w); ++x) {
            float through = 1.0f;
            for (int dy = -pixels; dy <= pixels; ++dy) {
                for (int dx = -pixels; dx <= pixels; ++dx) {
                    if (dx != 0 || dy != 0) {
                        through *= 1.0f - texel(atlas, glyph, x - pixels - dx, y - pixels - dy);
                    }
                }
            }
            mismatched += std::abs(texel(atlas, outline, x, y) - (1.0f - through)) > 1.0f / 255.0f ? 1 : 0;
        }
    }
    return mismatched;
}

} // namespace

// An outline font's glyph is the glyph's coverage at every offset up to the outline's width but its own,
// each over the others: what drawing the glyph there in black, one after another, leaves (T-0246).
// NOLINTBEGIN(readability-function-cognitive-complexity) doctest CHECK expansions
// NOLINTNEXTLINE(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers it at start-up
// NOLINTNEXTLINE(bugprone-throwing-static-initialization) doctest registers each TEST_CASE as a static object
TEST_CASE("glyph atlas: an outline glyph is its glyph drawn around itself" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const auto ttf = fs.read("Fonts\\FRIZQT__.TTF");
    REQUIRE(ttf);
    ow::ui::GlyphAtlas atlas;
    const std::vector<std::uint8_t> data = ttf.value_or(std::vector<std::uint8_t>{});
    const auto bytes = std::as_bytes(std::span(data));
    constexpr int kThick = 2;
    auto plain = atlas.addFont(bytes, 19.0f, {.hinted = false, .lastChar = 0xFF});
    REQUIRE(plain);
    auto outline = atlas.addFont(bytes, 19.0f, {.hinted = false, .lastChar = 0xFF, .outline = kThick});
    REQUIRE(outline);
    for (const char32_t c : {U'A', U'g', U'é'}) {
        CAPTURE(static_cast<std::uint32_t>(c));
        const auto* g = plain->glyph(c);
        const auto* o = outline->glyph(c);
        REQUIRE(g != nullptr);
        REQUIRE(o != nullptr);
        CHECK(o->advance == g->advance); // laid out like the glyph
        CHECK(o->x == g->x - kThick);
        CHECK(o->y == g->y - kThick);
        CHECK(o->w == g->w + (2 * kThick));
        CHECK(o->h == g->h + (2 * kThick));
        CHECK(outlineMismatches(atlas, *g, *o, kThick) == 0);
    }
}
// NOLINTEND(readability-function-cognitive-complexity)
