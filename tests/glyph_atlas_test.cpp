// ui::GlyphAtlas: the client's own font rasterised for Draw2d, past ASCII (T-0167). Needs the client
// data for FRIZQT__.TTF.

#include "test_env.hpp"

#include "ow/core/strings.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/ui/frame_script.hpp"
#include "ow/ui/frame_xml.hpp"
#include "ow/ui/script_vm.hpp"
#include "ow/ui/widget.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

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

// T-0389: the glue baker must not stop at Latin-1. FRIZQT__.TTF maps these itself; ą/ę/ż and Cyrillic are
// absent from it (the client skips them too), see the DejaVu test below for a font that does map Cyrillic.
TEST_CASE("font: glue inks non-Latin-1 glyphs" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto ttf = fs.read("Fonts\\FRIZQT__.TTF");
    REQUIRE(ttf);
    const auto bytes = std::as_bytes(std::span(*ttf));
    const auto options = ow::ui::GlyphAtlas::FontOptions{.hinted = false};

    ow::ui::GlyphAtlas capped;
    auto latin1 = capped.addFont(bytes, 16.0f, ow::ui::GlyphAtlas::FontOptions{.hinted = false, .lastChar = 0xFF});
    REQUIRE(latin1);
    CHECK_FALSE(latin1->has(U'š')); // the old glue cap: this is what made the letter vanish

    ow::ui::GlyphAtlas full;
    auto glue = full.addFont(bytes, 16.0f, options);
    REQUIRE(glue);
    for (const char32_t c : {U'Š', U'š', U'Ł', U'ł', U'Ž', U'ž', U'Δ', U'Ω'}) {
        CAPTURE(static_cast<std::uint32_t>(c));
        const auto* g = glue->glyph(c);
        REQUIRE(g != nullptr);
        CHECK(g->advance > 0.0f);
        bool inked = false;
        for (int y = 0; y < static_cast<int>(g->h) && !inked; ++y) {
            for (int x = 0; x < static_cast<int>(g->w); ++x) {
                inked = texel(full, *g, x, y) > 0.0f;
                if (inked) {
                    break;
                }
            }
        }
        CHECK(inked); // a baked quad with actual coverage, not just a metric
    }
    CHECK_FALSE(glue->has(U'ą')); // FRIZQT__ has no glyph for it
    CHECK(glue->width("x\xC5\xA1y\xC3\xA9z") > glue->width("xyz"));
}

// A font that really maps Cyrillic: the atlas machinery is not Latin-1-specific. Skipped where DejaVu is absent.
TEST_CASE("font: the glyph atlas bakes Cyrillic from a font that maps it" *
          doctest::skip(!std::filesystem::exists("/usr/share/fonts/TTF/DejaVuSans.ttf"))) {
    std::ifstream file("/usr/share/fonts/TTF/DejaVuSans.ttf", std::ios::binary);
    REQUIRE(file.good());
    const std::vector<char> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    ow::ui::GlyphAtlas atlas;
    auto font = atlas.addFont(std::as_bytes(std::span(data)), 12.0f, ow::ui::GlyphAtlas::FontOptions{.hinted = false});
    REQUIRE(font);
    for (const char32_t c : {U'Ж', U'ш', U'і'}) {
        CAPTURE(static_cast<std::uint32_t>(c));
        const auto* g = font->glyph(c);
        REQUIRE(g != nullptr);
        CHECK(g->w > 0.0f);
        CHECK(g->h > 0.0f);
    }
}

// The memory bound (T-0389): every font/size/outline the loaded GlueXML asks for, baked with its whole cmap,
// still fits the fixed 2048x2048 atlas. The numbers are at 1200 screen lines, as in docs/re/ui.md.
TEST_CASE("glue: all glue fonts fit the atlas with the whole character map" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto reader = [&](std::string_view path) -> std::optional<std::string> {
        const auto data = fs.read(path);
        if (!data) {
            return std::nullopt;
        }
        return std::string(ow::core::asChars(std::span<const std::uint8_t>(*data)));
    };
    ow::ui::FrameRegistry registry(ow::ui::kGlueFrameTypes);
    auto vm = ow::ui::ScriptVm::create();
    REQUIRE(vm.has_value());
    ow::ui::LoadLog log;
    auto script = ow::ui::FrameScript::create(*vm, registry);
    ow::ui::FrameXmlLoader(reader, registry, *script, 1).loadToc("Interface\\GlueXML\\GlueXML.toc", log);

    std::set<std::tuple<std::string, int, int>> wanted; // file, pixel size, outline pixels
    for (const auto& frame : registry.frames()) {
        for (const ow::ui::Region* region : frame->regions()) {
            if (region->type() != "FontString") {
                continue;
            }
            const ow::ui::FontSpec& spec = region->font;
            if (spec.file.empty() || !(spec.height > 0.0f)) {
                continue;
            }
            const int px = std::min(static_cast<int>(std::lround(spec.height * (1200.0f / 768.0f))), 32);
            wanted.emplace(spec.file, px, 0);
            if (spec.outline == ow::ui::FontOutline::Normal) {
                wanted.emplace(spec.file, px, 2);
            } else if (spec.outline == ow::ui::FontOutline::Thick) {
                wanted.emplace(spec.file, px, 4);
            }
        }
    }
    REQUIRE(wanted.size() == 14);
    ow::ui::GlyphAtlas atlas;
    for (const auto& [file, px, outline] : wanted) {
        CAPTURE(file);
        CAPTURE(px);
        CAPTURE(outline);
        const auto ttf = fs.read(file);
        REQUIRE(ttf.has_value());
        auto font = atlas.addFont(std::as_bytes(std::span(*ttf)), static_cast<float>(px),
                                  ow::ui::GlyphAtlas::FontOptions{.hinted = false, .outline = outline});
        REQUIRE(font.has_value());
        CHECK(font->has(U'š'));
    }
    CHECK(atlas.usedTexels() < static_cast<std::size_t>(ow::ui::GlyphAtlas::kSize) * ow::ui::GlyphAtlas::kSize);
}
