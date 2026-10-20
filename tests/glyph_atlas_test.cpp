// ui::GlyphAtlas: the client's own font rasterised for Draw2d, past ASCII (T-0167). Needs the client
// data for FRIZQT__.TTF.

#include "test_env.hpp"

#include "ow/ui/draw2d.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <cstddef>
#include <span>

TEST_CASE("glyph atlas: FRIZQT__.TTF draws accented letters, and both glue sizes fit" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    const auto ttf = fs.read("Fonts\\FRIZQT__.TTF");
    REQUIRE(ttf);
    ow::ui::GlyphAtlas atlas;
    const auto bytes = std::as_bytes(std::span(*ttf));
    auto body = atlas.addFont(bytes, 16.0f);
    REQUIRE(body);
    auto title = atlas.addFont(bytes, 34.0f); // the glue screens put both in one atlas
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
