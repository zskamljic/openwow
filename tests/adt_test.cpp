#include "test_env.hpp"

#include "ow/formats/adt.hpp"
#include "ow/formats/m2.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

using namespace ow::formats;

namespace {

// Expected values come from the client's own builders, not from our parser: 4-bit maps are low
// nibble first (CMapChunk_BuildLayerAlpha4444 0x007B75B0: masks 0x0F/0xF0 at 0x00A3FFF4, shifts
// 0/4), RLE is "0x80 | n, value" fill or "n, n bytes" copy (0x007B7420), fix alpha copies texel 62
// into 63 and row 62 into 63 (0x007B76F0), and MCSH is LSB first (CMapChunk_BuildShadowTexels
// 0x007B7930).
//
// One MCNK written the way the parsers read it: sub-chunk offsets are relative to the chunk's
// own magic, the 0x80-byte header included (a probe on real tile 32_48 puts MCVT exactly where
// ofsHeight 0x88 says, right after the header). `syntheticAdt` tiles 256 copies of it.
std::vector<std::uint8_t> syntheticAdt(std::uint32_t chunkFlags, const std::vector<AdtLayer>& layers,
                                       std::span<const std::uint8_t> mcal, bool withShadow,
                                       std::span<const std::uint8_t> shadow) {
    const auto put32 = [](std::vector<std::uint8_t>& v, std::size_t at, std::uint32_t x) {
        for (unsigned k = 0; k < 4; ++k) {
            v[at + k] = static_cast<std::uint8_t>(x >> (k * 8));
        }
    };
    const auto put16 = [](std::vector<std::uint8_t>& v, std::size_t at, std::uint16_t x) {
        v[at] = static_cast<std::uint8_t>(x & 0xFF);
        v[at + 1] = static_cast<std::uint8_t>(x >> 8);
    };
    const auto f32 = [](float x) { return std::bit_cast<std::uint32_t>(x); };
    std::vector<std::uint8_t> chunk(8 + 0x80, 0);                   // chunk header + MCNK header
    chunk[0] = 'K', chunk[1] = 'N', chunk[2] = 'C', chunk[3] = 'M'; // fourcc("MCNK") little endian
    const auto append = [&](std::string_view magic, std::span<const std::byte> data) {
        const auto at = chunk.size();
        chunk.resize(chunk.size() + 8 + data.size());
        chunk[at] = static_cast<std::uint8_t>(magic[3]), chunk[at + 1] = static_cast<std::uint8_t>(magic[2]),
        chunk[at + 2] = static_cast<std::uint8_t>(magic[1]), chunk[at + 3] = static_cast<std::uint8_t>(magic[0]);
        put32(chunk, at + 4, static_cast<std::uint32_t>(data.size()));
        std::memcpy(std::span(chunk).subspan(at + 8).data(), data.data(), data.size());
        return at;
    };
    const std::array<float, kChunkVertices> heights = [] {
        std::array<float, kChunkVertices> h{};
        for (std::size_t i = 0; i < h.size(); ++i) {
            h[i] = static_cast<float>(i % 7) - 3.0f;
        }
        return h;
    }();
    put32(chunk, 8 + 0x00, chunkFlags);
    put32(chunk, 8 + 0x0C, static_cast<std::uint32_t>(layers.size()));
    put32(chunk, 8 + 0x34, 42);           // areaId
    put32(chunk, 8 + 0x3C, 0x0009);       // holes (u16)
    for (std::size_t y = 0; y < 8; ++y) { // lowQualityLayer, noEffect: asserted in a readback below
        put16(chunk, 8 + 0x40 + y * 2, static_cast<std::uint16_t>(0x1144 * (y + 1)));
        chunk[8 + 0x50 + y] = static_cast<std::uint8_t>(0xF1 - y);
    }
    put32(chunk, 8 + 0x68, f32(12345.0f)); // position (any corner will do)
    put32(chunk, 8 + 0x6C, f32(9849.0f));
    put32(chunk, 8 + 0x70, f32(225.0f));
    const auto asBytes = [](const auto& v) { return std::as_bytes(std::span(v)); };
    put32(chunk, 8 + 0x14, static_cast<std::uint32_t>(append("MCVT", asBytes(heights))));
    put32(chunk, 8 + 0x18, 0); // no MCNR
    put32(chunk, 8 + 0x1C, static_cast<std::uint32_t>(append("MCLY", asBytes(layers))));
    put32(chunk, 8 + 0x24, mcal.empty() ? 0 : static_cast<std::uint32_t>(append("MCAL", asBytes(mcal))));
    put32(chunk, 8 + 0x2C,
          withShadow && !shadow.empty() ? static_cast<std::uint32_t>(append("MCSH", asBytes(shadow))) : 0);
    put32(chunk, 8 + 0x74, 0);                                     // no MCCV
    put32(chunk, 4, static_cast<std::uint32_t>(chunk.size() - 8)); // the chunk's declared size

    std::vector<std::uint8_t> adt;
    for (int i = 0; i < 256; ++i) {
        adt.insert(adt.end(), chunk.begin(), chunk.end());
    }
    return adt;
}

// The alphas parsed below: layer 1 is a 4-bit map (both nibbles distinct; the tile's final byte
// has nibbles 0xF/0x0), layer 2 an RLE-compressed map with a fill, a copy and a second fill.
constexpr std::uint8_t kFixByte = 0x5A, kLastByte = 0x0F;

std::vector<std::uint8_t> fourBitAlpha() {
    std::vector<std::uint8_t> a(2048, kFixByte);
    a.back() = kLastByte;
    return a;
}

std::vector<std::uint8_t> rleAlpha() {
    // 10 texels of 7, raw copies {1, 2, 3, 244, 17}, then 1 texel of 90; the rest stays 0.
    return std::vector<std::uint8_t>{
        static_cast<std::uint8_t>(0x80 | 10), 7, 5, 1, 2, 3, 244, 17, static_cast<std::uint8_t>(0x80 | 1), 90,
    };
}

std::vector<std::uint8_t> bigAlpha() {
    std::vector<std::uint8_t> a(4096);
    for (std::size_t i = 0; i < a.size(); ++i) {
        a[i] = static_cast<std::uint8_t>(i * 7 % 251 + 1);
    }
    return a;
}

// Fix alpha's shape: column 63 repeats column 62 in every row, and row 63 repeats row 62.
bool fixedEdges(const std::array<std::uint8_t, 64UZ * 64>& a) {
    for (std::size_t i = 0; i < 64; ++i) {
        if (a[i * 64 + 63] != a[i * 64 + 62] || a[(63UZ * 64) + i] != a[(62UZ * 64) + i]) {
            return false;
        }
    }
    return true;
}

std::vector<AdtLayer> theLayers() {
    return {
        {.textureId = 0, .flags = 0},
        {.textureId = 1, .flags = 0x100, .alphaOffset = 0},
        {.textureId = 2, .flags = 0x100 | 0x200, .alphaOffset = 2048},
    };
}

} // namespace

TEST_CASE("adt: alpha maps and shadows decode exactly (synthetic tile)") {
    const auto fourBit = fourBitAlpha();
    const auto rle = rleAlpha();
    const auto big = bigAlpha();
    const auto shadowBytes = [] {
        std::vector<std::uint8_t> s(512, 0);
        s[0] = 0x01;   // texel 0
        s[9] = 0x08;   // texel 75 (72 + bit 3): LSB first within the byte, row-major layout
        s[300] = 0xFF; // texels 2400..2407 (bit 6 of byte 37 would be texel ~301: no over-reach)
        return s;
    }();
    auto mcal = fourBit;
    mcal.insert(mcal.end(), rle.begin(), rle.end()); // layer 2's alphaOffset is 2048

    SUBCASE("small alpha: 4-bit layer, RLE layer, fix alpha, shadow") {
        const auto adt = parseAdt(syntheticAdt(0x1, theLayers(), mcal, true, shadowBytes), false);
        REQUIRE_MESSAGE(adt.has_value(), (adt ? "" : adt.error()));
        REQUIRE(adt->chunks.size() == 256);
        const auto& c = adt->chunks[0];

        // The MCNK header comes back the way it was written.
        CHECK(c.flags == 0x1);
        CHECK(c.areaId == 42);
        CHECK(c.holes == 0x0009);
        CHECK(c.lowQualityLayer[3] == 0x1144 * 4);
        CHECK(c.noEffect[5] == 0xF1 - 5);
        CHECK(c.position[0] == 12345.0f);
        CHECK(c.position[1] == 9849.0f);
        CHECK(c.position[2] == 225.0f);

        // A layer's texture id comes through the MCLY stride.
        REQUIRE(c.layers.size() == 3);
        for (std::size_t l = 0; l < 3; ++l) {
            CHECK(c.layers[l].textureId == l);
        }

        // Layer 0 is opaque regardless of MCAL; the parser also fills back it fully.
        CHECK(std::ranges::count(c.alpha[0], 255) == 4096);
        CHECK(c.alpha.size() == 3);

        // 4-bit: low nibble first, each nibble x 17. kFixByte 0x5A -> even texels 170, odd 85.
        const auto& a = c.alpha[1];
        CHECK(std::ranges::all_of(a, [](int v) { return v % 17 == 0; }));
        CHECK(a[0] == 17 * (kFixByte & 0xF));
        CHECK(a[1] == 17 * (kFixByte >> 4));
        // Fix alpha: the last row and column repeat the previous ones (flag 0x8000 unset), as the
        // client's 0x007B76F0 builds them. kLastByte's nibbles would be 255 and 0 here otherwise.
        CHECK(a[4094] == a[4030]);
        CHECK(a[4095] == a[4030]);
        CHECK(fixedEdges(a));

        // RLE: three runs as coded above; the 64x64 map is filled to the end with 0.
        const auto& r = c.alpha[2];
        for (std::size_t t = 0; t < 10; ++t) {
            CHECK(r[t] == 7);
        }
        CHECK(r[10] == 1);
        CHECK(r[11] == 2);
        CHECK(r[12] == 3);
        CHECK(r[13] == 244);
        CHECK(r[14] == 17);
        CHECK(r[15] == 90);
        CHECK(r[16] == 0);
        CHECK(r[4095] == 0);

        // Shadow: bit i of byte i/8 is texel i, LSB first, 0 or 255.
        REQUIRE(c.shadow.has_value());
        const auto& sh = *c.shadow;
        CHECK(sh[0] == 255);
        for (std::size_t t = 1; t < 8; ++t) {
            CHECK(sh[t] == 0);
        }
        CHECK(sh[75] == 255); // texel 72 + 3, from byte 9's bit 3
        CHECK(sh[76] == 0);   // MSB first within the byte would light this one instead
        for (std::size_t t = 2400; t <= 2407; ++t) {
            CHECK(sh[t] == 255); // byte 300 is all ones
        }
        CHECK(sh[2408] == 0);
        CHECK(std::ranges::all_of(sh, [](int v) { return v == 0 || v == 255; }));
    }

    SUBCASE("flag 0x8000: no fix alpha") {
        const auto adt = parseAdt(syntheticAdt(0x8000, theLayers(), mcal, false, {}), false);
        REQUIRE(adt.has_value());
        const auto& a = adt->chunks[0].alpha[1];
        CHECK(a[0] == 17 * (kFixByte & 0xF));
        CHECK(a[4094] == 17 * (kLastByte & 0xF)); // 0x0F's low nibble is 15 -> 255
        CHECK(a[4095] == 17 * (kLastByte >> 4));  // and its high one 0
        CHECK(a[4030] == 17 * (kFixByte & 0xF));
        CHECK(a[4031] == 17 * (kFixByte >> 4)); // the true last column, untouched
        CHECK(std::ranges::all_of(a, [](int v) { return v % 17 == 0; }));
        CHECK_FALSE(adt->chunks[0].shadow.has_value()); // no flag 0x1, no MCSH
    }

    SUBCASE("8-bit maps when the WDT says big alpha") {
        const std::vector<AdtLayer> layers{
            {.textureId = 0, .flags = 0},
            {.textureId = 1, .flags = 0x100, .alphaOffset = 0},
        };
        const auto adt = parseAdt(syntheticAdt(0, layers, big, false, {}), true);
        REQUIRE(adt.has_value());
        const auto& a = adt->chunks[0].alpha[1];
        CHECK(std::ranges::equal(a, big)); // straight copy, and no fix-alpha on 8-bit maps
    }

    SUBCASE("a shadow flag without an MCSH chunk leaves no shadow") {
        const auto adt = parseAdt(syntheticAdt(0x1, theLayers(), mcal, true, {}), false);
        REQUIRE(adt.has_value());
        CHECK_FALSE(adt->chunks[0].shadow.has_value());
    }
}

TEST_CASE("adt: tile lookup and paths") {
    CHECK(TileCoord::at(-8950.0f, -132.5f) == TileCoord{32, 48}); // Northshire
    CHECK(adtPath("Azeroth", 32, 48) == "World\\Maps\\Azeroth\\Azeroth_32_48.adt");
    CHECK(wdtPath("Azeroth") == "World\\Maps\\Azeroth\\Azeroth.wdt");
}

TEST_CASE("adt: Elwynn tile 32_48 from the real client" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto wdtBytes = fs.read(wdtPath("Azeroth"));
    REQUIRE(wdtBytes.has_value());
    auto wdt = parseWdt(*wdtBytes);
    REQUIRE(wdt.has_value());
    CHECK(wdt->hasTile(32, 48));
    CHECK_FALSE(wdt->bigAlpha());

    auto bytes = fs.read(adtPath("Azeroth", 32, 48));
    REQUIRE(bytes.has_value());
    auto adt = parseAdt(*bytes, wdt->bigAlpha());
    REQUIRE_MESSAGE(adt.has_value(), (adt ? "" : adt.error()));
    CHECK(adt->chunks.size() == 256);
    CHECK_FALSE(adt->textures.empty());

    const auto& first = adt->chunks[0];
    CHECK(first.indexX == 0);
    CHECK(first.indexY == 0);
    // Chunk 0 sits in the tile corner with the largest x and y.
    CHECK(first.position[0] == doctest::Approx((32 - 48) * kTileSize).epsilon(0.001));
    CHECK(first.position[1] == doctest::Approx((32 - 32) * kTileSize).epsilon(0.001));

    for (const auto& c : adt->chunks) {
        REQUIRE(c.layers.size() >= 1);
        REQUIRE(c.layers.size() <= 4);
        CHECK(c.alpha.size() == c.layers.size());
        for (const auto& l : c.layers) {
            CHECK(l.textureId < adt->textures.size());
        }
        for (float const h : c.heights) {
            CHECK(std::isfinite(h));
        }
        // Normals are unit-ish vectors pointing mostly up (stored z is at index 1).
        CHECK(c.normals[0][2] > 0); // z (up) is the third component

        // Alpha decode invariants: layer 0 opaque, no-flag layers empty, 4-bit values are
        // nibbles x 17, and the fix-alpha replication holds unless the chunk says otherwise.
        for (std::size_t l = 0; l < c.layers.size(); ++l) {
            const auto& a = c.alpha[l];
            if (l == 0) {
                CHECK(std::ranges::count(a, 255) == 4096);
                continue;
            }
            if ((c.layers[l].flags & 0x100) == 0) {
                CHECK(std::ranges::count(a, 0) == 4096);
                continue;
            }
            if ((c.layers[l].flags & 0x200) == 0) { // 4-bit map on this tile (not big alpha)
                CHECK(std::ranges::all_of(a, [](int v) { return v % 17 == 0; }));
                if ((c.flags & 0x8000) == 0) {
                    CHECK(fixedEdges(a));
                }
            }
        }
        // Shadow: present exactly when the chunk has flag 0x1, and 0 or 255 per texel.
        CHECK(c.shadow.has_value() == ((c.flags & 0x1) != 0));
        if (c.shadow) {
            CHECK(std::ranges::all_of(*c.shadow, [](int v) { return v == 0 || v == 255; }));
        }
    }
    // Neighbouring chunks share their border vertices exactly.
    const auto& a = adt->chunks[0];
    const auto& b = adt->chunks[1]; // indexX 1: next along -y
    for (int row = 0; row < 9; ++row) {
        const auto pa = a.vertexPosition(row * 17 + 8);
        const auto pb = b.vertexPosition(row * 17 + 0);
        CHECK(pa[0] == doctest::Approx(pb[0]).epsilon(1e-4));
        CHECK(pa[1] == doctest::Approx(pb[1]).epsilon(1e-4));
        CHECK(pa[2] == doctest::Approx(pb[2]).epsilon(0.01));
    }
}

TEST_CASE("adt: MH2O liquids of Elwynn tile 32_49 (Crystal Lake)" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto bytes = fs.read(adtPath("Azeroth", 32, 49));
    REQUIRE(bytes.has_value());
    auto adt = parseAdt(*bytes, false);
    REQUIRE(adt.has_value());
    // 73 instances, all "Slow Water" (LiquidType 5) with heights + depths (format 0).
    CHECK(adt->liquids.size() == 73);
    bool lake = false;
    for (const auto& l : adt->liquids) {
        CHECK(l.type == 5);
        CHECK(l.vertexFormat == 0);
        const std::size_t n = std::size_t{l.width + 1u} * (l.height + 1u);
        CHECK(l.heights.size() == n);
        CHECK(l.depths.size() == n);
        CHECK(l.x + l.width <= 8);
        CHECK(l.y + l.height <= 8);
        CHECK(l.cells != 0);
        // Only vertices of cells that have liquid carry real heights (the others are 0), and
        // maxHeight can be a few hundredths below the true maximum.
        for (int r = 0; std::cmp_less_equal(r, l.height); ++r) {
            for (int c = 0; std::cmp_less_equal(c, l.width); ++c) {
                bool used = false;
                for (int dr = -1; dr <= 0; ++dr) {
                    for (int dc = -1; dc <= 0; ++dc) {
                        const int cr = r + dr;
                        const int cc = c + dc;
                        if (cr >= 0 && cc >= 0 && std::cmp_less(cr, l.height) && std::cmp_less(cc, l.width) &&
                            l.hasCell(l.x + cc, l.y + cr)) {
                            used = true;
                        }
                    }
                }
                if (!used) {
                    continue;
                }
                const float h = l.heights[(static_cast<std::size_t>(r) * (l.width + 1u)) + static_cast<std::size_t>(c)];
                CHECK(h >= l.minHeight - 0.1f);
                CHECK(h <= l.maxHeight + 0.1f);
            }
        }
        // Crystal Lake's surface sits at z 57.6 around (-9417, -150).
        const auto& c = adt->chunks[l.chunk];
        if (std::abs(c.position[0] - -9400.0f) < 34.0f && std::abs(c.position[1] - -133.3f) < 34.0f &&
            std::abs(l.minHeight - 57.6f) < 0.1f) {
            lake = true;
        }
    }
    CHECK(lake);
}

TEST_CASE("adt: every Azeroth tile parses" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto wdt = parseWdt(*fs.read(wdtPath("Azeroth")));
    REQUIRE(wdt.has_value());
    int tiles = 0;
    for (int ty = 0; ty < 64; ++ty) {
        for (int tx = 0; tx < 64; ++tx) {
            if (!wdt->hasTile(tx, ty)) {
                continue;
            }
            auto bytes = fs.read(adtPath("Azeroth", tx, ty));
            REQUIRE_MESSAGE(bytes.has_value(), adtPath("Azeroth", tx, ty));
            auto adt = parseAdt(*bytes, wdt->bigAlpha());
            REQUIRE_MESSAGE(adt.has_value(), adtPath("Azeroth", tx, ty), " ", (adt ? "" : adt.error()));
            ++tiles;
        }
    }
    CHECK(tiles > 600);
}

TEST_CASE("wmo: Northshire Abbey placement and model" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto adt = parseAdt(*fs.read(adtPath("Azeroth", 32, 48)), false);
    REQUIRE(adt.has_value());
    const auto it =
        std::ranges::find_if(adt->wmos, [](const AdtWmoPlacement& p) { return p.model.contains("NSABBEY"); });
    REQUIRE(it != adt->wmos.end());
    CHECK(it->uniqueId == 10286);

    auto root = parseWmoRoot(*fs.read(it->model));
    REQUIRE_MESSAGE(root.has_value(), (root ? "" : root.error()));
    CHECK(root->groupCount > 0);
    CHECK(root->groups.size() == root->groupCount);
    CHECK_FALSE(root->materials.empty());
    for (const auto& m : root->materials) {
        CHECK_FALSE(m.texture1.empty());
    }

    for (std::uint32_t i = 0; i < root->groupCount; ++i) {
        auto bytes = fs.read(wmoGroupPath(it->model, i));
        REQUIRE_MESSAGE(bytes.has_value(), wmoGroupPath(it->model, i));
        auto group = parseWmoGroup(*bytes);
        REQUIRE_MESSAGE(group.has_value(), wmoGroupPath(it->model, i), ": ", (group ? "" : group.error()));
        CHECK(group->batches.size() ==
              std::size_t(group->transBatchCount) + group->intBatchCount + group->extBatchCount);
        for (const auto& b : group->batches) {
            CHECK(b.material < root->materials.size());
        }
    }
}

TEST_CASE("m2: Elwynn doodads from tile 32_48 parse with their skins" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto adt = parseAdt(*fs.read(adtPath("Azeroth", 32, 48)), false);
    REQUIRE(adt.has_value());
    CHECK(adt->doodads.size() == 785);
    CHECK(adt->doodads.front().scale == doctest::Approx(1.0f));

    std::set<std::string> models;
    for (const auto& d : adt->doodads) {
        models.insert(m2Path(d.model));
    }
    CHECK(models.size() == 75);
    for (const auto& path : models) {
        auto bytes = fs.read(path);
        REQUIRE_MESSAGE(bytes.has_value(), path);
        auto model = parseM2(*bytes);
        REQUIRE_MESSAGE(model.has_value(), path, ": ", (model ? "" : model.error()));
        REQUIRE(model->skinCount >= 1);
        auto skinBytes = fs.read(m2SkinPath(path, 0));
        REQUIRE_MESSAGE(skinBytes.has_value(), m2SkinPath(path, 0));
        auto skin = parseM2Skin(*skinBytes);
        REQUIRE_MESSAGE(skin.has_value(), m2SkinPath(path, 0), ": ", (skin ? "" : skin.error()));
        for (auto const v : skin->vertices) {
            CHECK(v < model->vertices.size());
        }
        for (const auto& b : skin->batches) {
            CHECK(b.skinSectionIndex < skin->sections.size());
            CHECK(b.materialIndex < model->materials.size());
            CHECK(b.textureComboIndex < model->textureLookup.size());
        }
    }
}

TEST_CASE("wmo: liquid type resolution") {
    WmoGroup g;
    g.groupLiquid = 5; // MOHD flag 0x4: already a LiquidType id (Slow Water) -> WMO Water
    CHECK(wmoLiquidType(0x4, g) == 13);
    g.flags = 0x80000; // water in a group flagged as ocean
    CHECK(wmoLiquidType(0x4, g) == 14);
    g.flags = 0;
    g.groupLiquid = 2; // old files: kind + 1, so 2 means kind 2 (magma) -> id 3 -> WMO Magma
    CHECK(wmoLiquidType(0, g) == 19);
    g.groupLiquid = 3; // slime
    CHECK(wmoLiquidType(0, g) == 20);
    g.groupLiquid = 41; // ids past the basic 20 are used as they are
    CHECK(wmoLiquidType(0x4, g) == 41);
    g.groupLiquid = 15; // old files: no type; the first cell with liquid decides
    CHECK(wmoLiquidType(0, g) == 0);
    g.liquid.emplace();
    g.liquid->tiles = {0x0F, 0x41};
    CHECK(wmoLiquidType(0, g) == 14); // kind 1 (ocean)
}

TEST_CASE("wmo: MLIQ of the Stormwind canals and Ironforge lava" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto load = [&](const std::string& path, std::uint32_t index) {
        auto root = parseWmoRoot(*fs.read(path));
        REQUIRE(root.has_value());
        auto bytes = fs.read(wmoGroupPath(path, index));
        REQUIRE(bytes.has_value());
        auto group = parseWmoGroup(*bytes);
        REQUIRE_MESSAGE(group.has_value(), (group ? "" : group.error()));
        REQUIRE(group->liquid.has_value());
        return std::pair{root->flags, std::move(*group)};
    };

    const auto [swFlags, canal] = load(R"(World\wmo\Azeroth\Buildings\Stormwind\Stormwind.wmo)", 281);
    const auto& l = *canal.liquid;
    CHECK(canal.groupLiquid == 5);
    CHECK(wmoLiquidType(swFlags, canal) == 13);
    CHECK(l.xTiles == 52);
    CHECK(l.yTiles == 46);
    CHECK(l.xVerts == 53);
    CHECK(l.corner[0] == doctest::Approx(-287.5f).epsilon(0.001));
    CHECK(l.corner[2] == doctest::Approx(-6.5f).epsilon(0.01));
    CHECK(l.heights.size() == 53u * 47u);
    CHECK(l.tiles.size() == 52u * 46u);
    std::size_t wet = 0;
    float minHeight = 1e9f;
    float maxHeight = -1e9f;
    for (std::uint32_t y = 0; y < l.yTiles; ++y) {
        for (std::uint32_t x = 0; x < l.xTiles; ++x) {
            if (!l.hasTile(x, y)) {
                continue;
            }
            ++wet;
            const float h = l.heights[y * l.xVerts + x]; // a corner of a cell with water
            minHeight = std::min(minHeight, h);
            maxHeight = std::max(maxHeight, h);
        }
    }
    CHECK(wet == 707);
    CHECK(maxHeight - minHeight < 0.5f); // a flat canal surface
    CHECK(minHeight == doctest::Approx(-6.5f).epsilon(0.05));

    const auto [ifFlags, lava] = load(R"(World\wmo\KhazModan\Cities\Ironforge\ironforge.wmo)", 8);
    CHECK(lava.groupLiquid == 3);
    CHECK(wmoLiquidType(ifFlags, lava) == 19); // WMO Magma
}

TEST_CASE("wmo: BSP floor query matches a brute-force search" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const std::string path = R"(World\wmo\KhazModan\Cities\Ironforge\ironforge.wmo)";
    auto root = parseWmoRoot(*fs.read(path));
    REQUIRE(root.has_value());
    CHECK_FALSE(root->portalRefs.empty());

    auto group = parseWmoGroup(*fs.read(wmoGroupPath(path, 40))); // a hall next to the Great Forge
    REQUIRE(group.has_value());
    CHECK(group->interior());
    REQUIRE_FALSE(group->bspNodes.empty());
    CHECK(group->portalStart + group->portalCount <= root->portalRefs.size());

    WmoGroup brute = *group;
    brute.bspNodes.clear(); // floorBelow then tests every triangle
    const auto& b = group->bounds;
    int hits = 0;
    for (int i = 0; i < 400; ++i) { // a deterministic grid over the group's bounds
        const float x = b[0] + (b[3] - b[0]) * static_cast<float>(i % 20) / 19.0f;
        const int row = i / 20;
        const float y = b[1] + (b[4] - b[1]) * static_cast<float>(row) / 19.0f;
        const std::array<float, 3> p{x, y, b[5]};
        const auto fast = group->floorBelow(p);
        const auto slow = brute.floorBelow(p);
        REQUIRE(fast.has_value() == slow.has_value());
        if (fast) {
            CHECK(*fast == doctest::Approx(*slow));
            ++hits;
        }
    }
    CHECK(hits > 100);
    // The camera point used for the indoor check (docs/formats/wmo.md#indoor-culling).
    const auto floor = group->floorBelow({-191.6f, 4.3f, 11.3f});
    REQUIRE(floor.has_value());
    CHECK(*floor < 11.3f);
}

TEST_CASE("adt: TileCoord::at keeps WoW's tx-from-y transposition") {
    // tile (tx, ty) spans x in [(32-ty-1)*T, (32-ty)*T] and y in [(32-tx-1)*T, (32-tx)*T].
    // Northshire (-8950, -132.5) is tile (32, 48): tx comes from the world's y, ty from its x.
    CHECK(TileCoord::at(-8950.0f, -132.5f) == TileCoord{32, 48});

    // origin() is the tile's HIGH corner (chunk 0), so a point just inside - below and left of it -
    // is inside this tile, and the corner itself belongs to the next tile along each axis.
    for (int ty = 1; ty < kTilesPerRow; ty += 7) {
        for (int tx = 1; tx < kTilesPerRow; tx += 7) {
            const TileCoord c{.tx = tx, .ty = ty};
            const auto [ox, oy] = c.origin();
            CHECK(TileCoord::at(ox - 1.0f, oy - 1.0f) == c);
            // The tile's own low corner is one tile-size down and left.
            CHECK(TileCoord::at(ox - kTileSize + 1.0f, oy - kTileSize + 1.0f) == c);
        }
    }
    // Points strictly inside the tile. Deliberately NOT testing points exactly on a tile
    // boundary: those land on a float rounding knife-edge (1600/3 is not exact in binary), so the
    // same expression gives different tiles in float and double. Nothing in the client queries a
    // position that precisely on an edge.
    const TileCoord c{.tx = 1, .ty = 1};
    const auto [ox, oy] = c.origin();
    CHECK(TileCoord::at(ox - kTileSize / 2.0f, oy - kTileSize / 2.0f) == c); // centre
    CHECK(TileCoord::at(ox - 1.0f, oy - kTileSize / 2.0f) == c);             // just below the high corner
    CHECK(TileCoord::at(ox - kTileSize + 1.0f, oy - 1.0f) == c);             // just inside the low corner
    // Past the low x boundary: that moves **ty**, because ty comes from x. This is the whole
    // reason the type exists.
    CHECK(TileCoord::at(ox - kTileSize - 1.0f, oy - kTileSize / 2.0f) == TileCoord{1, 2});
    CHECK(TileCoord::at(ox - kTileSize / 2.0f, oy - kTileSize - 1.0f) == TileCoord{2, 1});
}

TEST_CASE("adt: TileCoord key round trips and ordering is row-major") {
    for (int ty = 0; ty < kTilesPerRow; ++ty) {
        for (int tx = 0; tx < kTilesPerRow; ++tx) {
            const TileCoord c{.tx = tx, .ty = ty};
            CHECK(TileCoord::fromKey(c.key()) == c);
            CHECK(c.key() == ty * kTilesPerRow + tx);
        }
    }
    CHECK(TileCoord{0, 0}.key() == 0);
    CHECK(TileCoord{1, 0}.key() == 1);
    CHECK(TileCoord{0, 1}.key() == kTilesPerRow);
    CHECK(TileCoord{63, 63}.key() == kTilesPerRow * kTilesPerRow - 1);

    // Row-major ordering: (1,0) < (0,1), and the default spaceship works in a std::map.
    CHECK(TileCoord{1, 0} < TileCoord{0, 1});
    CHECK(TileCoord{0, 1} < TileCoord{1, 1});
    CHECK(TileCoord{1, 1} < TileCoord{2, 1});
    CHECK_FALSE(TileCoord{2, 1} < TileCoord{1, 1});
}

TEST_CASE("adt: TileCoord works as a map key") {
    std::map<TileCoord, int> m;
    m[{.tx = 32, .ty = 48}] = 1;
    m[{.tx = 48, .ty = 32}] = 2;
    CHECK(m.size() == 2);
    CHECK(m[TileCoord{32, 48}] == 1);
    CHECK(m.contains(TileCoord{48, 32}));
    CHECK_FALSE(m.contains(TileCoord{0, 0}));
}

TEST_CASE("adt: TileCoord::distanceTo and chunkAt agree with the tile's span") {
    const TileCoord c{.tx = 32, .ty = 48}; // Northshire
    const auto [ox, oy] = c.origin();
    // Inside: distance 0, and the chunk counts from the high corner.
    CHECK(c.distanceTo(ox - 10.0, oy - 10.0) == 0.0);
    const auto first = TileCoord::chunkAt(ox - 1.0, oy - 1.0);
    CHECK(first.tile == c);
    CHECK(first.chunkX == 0);
    CHECK(first.chunkY == 0);
    CHECK(first.index() == 0);
    // Half a chunk below the high x edge and 3.5 chunks below the high y edge: chunkY 0, chunkX 3.
    const auto inner = TileCoord::chunkAt(ox - kChunkSize / 2, oy - 3.5 * kChunkSize);
    CHECK(inner.chunkY == 0);
    CHECK(inner.chunkX == 3);
    CHECK(inner.index() == 3);
    const auto last = TileCoord::chunkAt(ox - kTileSize + 1.0, oy - kTileSize + 1.0);
    CHECK(last.tile == c);
    CHECK(last.index() == 255);
    // Outside: the distance to the nearest edge. The corner in double: origin() is float, and its
    // rounding (~2e-4 yards here) is exactly what distanceTo avoids.
    const double hx = (32.0 - c.ty) * 1600.0 / 3.0;
    const double hy = (32.0 - c.tx) * 1600.0 / 3.0;
    CHECK(c.distanceTo(hx + 100.0, hy - 10.0) == doctest::Approx(100.0));
    CHECK(c.distanceTo(hx + 3.0, hy + 4.0) == doctest::Approx(5.0)); // diagonal from the corner
    CHECK(TileCoord{-1, 5}.inMap() == false);
    CHECK(TileCoord{63, 0}.inMap());
    CHECK_FALSE(TileCoord{64, 0}.inMap());
}

TEST_CASE("adt: MCLQ liquid in Ahn'Qiraj tile 28_48 (no MH2O)" * doctest::skip(!ow::test::clientDir())) {
    const auto dir = ow::test::clientDir().value_or(std::filesystem::path{});
    REQUIRE_FALSE(dir.empty());
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(dir) > 0);
    auto bytes = fs.read(adtPath("AhnQiraj", 28, 48));
    REQUIRE(bytes.has_value());
    auto adt = parseAdt(*bytes, false);
    REQUIRE_MESSAGE(adt.has_value(), (adt ? "" : adt.error()));
    // 50 chunks carry an MCLQ block; every layer it yields covers the whole chunk with 9x9 vertices.
    REQUIRE_FALSE(adt->liquids.empty());
    CHECK(adt->liquids.size() <= 50);
    const auto wellFormed = [](const AdtLiquid& l) {
        return l.chunk < 256 && l.type >= 1 && l.type <= 4 && l.heights.size() == 81 && l.cells != 0 &&
               l.minHeight <= l.maxHeight && l.depths.size() + l.uvs.size() == 81;
    };
    CHECK(std::ranges::all_of(adt->liquids, wellFormed));
}

TEST_CASE("adt: MFBO flight bounds come through MHDR's flag and offset, as the client reads them (T-0081)") {
    // orig: 0x007D6EF0: MHDR flags 0x1 -> the data at MHDR's data + [MHDR + 0x24] + 8, whatever its magic is.
    const auto withHeader = [](std::uint32_t flags, std::string_view magic) {
        std::vector<std::uint8_t> v;
        const auto chunk = [&](std::string_view m, std::size_t size) {
            for (int k = 3; k >= 0; --k) {
                v.push_back(static_cast<std::uint8_t>(m[static_cast<std::size_t>(k)]));
            }
            for (unsigned k = 0; k < 4; ++k) {
                v.push_back(static_cast<std::uint8_t>(size >> (k * 8)));
            }
            const auto at = v.size();
            v.resize(v.size() + size, 0);
            return at;
        };
        const auto mhdr = chunk("MHDR", 64);
        v[mhdr] = static_cast<std::uint8_t>(flags);
        v[mhdr + 0x24] = 64; // the next chunk's header, right after MHDR's data
        const auto mfbo = chunk(magic, 36);
        for (std::size_t i = 0; i < 9; ++i) {
            const auto top = static_cast<std::uint16_t>(300 + i);
            const auto bottom = static_cast<std::uint16_t>(-20 - static_cast<int>(i));
            v[mfbo + (i * 2)] = static_cast<std::uint8_t>(top & 0xFF);
            v[mfbo + (i * 2) + 1] = static_cast<std::uint8_t>(top >> 8);
            v[mfbo + 18 + (i * 2)] = static_cast<std::uint8_t>(bottom & 0xFF);
            v[mfbo + 18 + (i * 2) + 1] = static_cast<std::uint8_t>(bottom >> 8);
        }
        const auto tile = syntheticAdt(0, {}, {}, false, {});
        v.insert(v.end(), tile.begin(), tile.end());
        return v;
    };
    for (const auto* magic : {"MFBO", "XXXX"}) {
        CAPTURE(magic);
        const auto adt = parseAdt(withHeader(1, magic), false);
        REQUIRE_MESSAGE(adt.has_value(), (adt ? "" : adt.error()));
        REQUIRE(adt->flightBounds.has_value());
        CHECK(adt->flightBounds->max[0] == 300);
        CHECK(adt->flightBounds->max[8] == 308);
        CHECK(adt->flightBounds->min[0] == -20);
        CHECK(adt->flightBounds->min[8] == -28);
    }
    const auto none = parseAdt(withHeader(0, "MFBO"), false);
    REQUIRE(none.has_value());
    CHECK_FALSE(none->flightBounds.has_value());
}

TEST_CASE("adt: Northrend's MFBO agrees with a plain read of the chunk" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    int checked = 0;
    for (int tx = 25; tx <= 35 && checked < 5; ++tx) {
        const auto bytes = fs.read(adtPath("Northrend", tx, 25));
        if (!bytes) {
            continue;
        }
        const auto adt = parseAdt(*bytes, true, 571);
        REQUIRE(adt.has_value());
        // A second reading: the chunk found by its magic, not through MHDR.
        const std::span<const std::uint8_t> file(*bytes);
        std::optional<std::size_t> at;
        for (std::size_t o = 12; o + 8 <= file.size();) {
            const auto magic = file.subspan(o, 4);
            std::uint32_t size = 0;
            std::memcpy(&size, file.subspan(o + 4, 4).data(), 4);
            if (std::ranges::equal(magic, std::array<std::uint8_t, 4>{'O', 'B', 'F', 'M'})) {
                at = o + 8;
                break;
            }
            o += 8 + size;
        }
        CHECK(adt->flightBounds.has_value() == at.has_value());
        if (!at || !adt->flightBounds) {
            continue;
        }
        for (std::size_t i = 0; i < 9; ++i) {
            std::int16_t top = 0;
            std::int16_t bottom = 0;
            std::memcpy(&top, file.subspan(*at + (i * 2), 2).data(), 2);
            std::memcpy(&bottom, file.subspan(*at + 18 + (i * 2), 2).data(), 2);
            CHECK(adt->flightBounds->max[i] == top);
            CHECK(adt->flightBounds->min[i] == bottom);
            CHECK(top > bottom);
        }
        ++checked;
    }
    CHECK(checked > 0);
}
