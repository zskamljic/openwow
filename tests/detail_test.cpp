#include "test_env.hpp"

#include "ow/core/random.hpp"
#include "ow/db/database.hpp"
#include "ow/formats/adt.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/detail.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ow;

TEST_CASE("random: deterministic, signed floats in [-1, 1]") {
    const auto& table = core::fallbackRandomTable();
    core::LaggedRandom a(table, 1234);
    core::LaggedRandom b(table, 0);
    b.reseed(1234);
    for (int i = 0; i < 1000; ++i) {
        CHECK(a.next() == b.next());
        const float f = a.nextSigned();
        b.nextSigned();
        CHECK(f >= -1.0f);
        CHECK(f <= 1.0f);
    }
    // Every mantissa maps to a value; both signs occur.
    core::LaggedRandom c(table, 7);
    int negative = 0;
    for (int i = 0; i < 1000; ++i) {
        negative += static_cast<int>(c.nextSigned() < 0.0f);
    }
    CHECK(negative > 300);
    CHECK(negative < 700);
}

TEST_CASE("detail: generator on Elwynn (32_48)" * doctest::skip(!ow::test::clientDir())) {
    vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto table = core::loadRandomTable(ow::test::requireValue(ow::test::clientDir()) / "Wow.exe");
    REQUIRE(table.has_value());
    const db::Database database(fs);
    auto effects = world::GroundEffects::load(database);
    REQUIRE(effects.has_value());
    CHECK(effects->doodads.at(effects->effects.at(757).doodads[0]).model.ends_with(".m2"));

    auto bytes = fs.read(formats::adtPath("Azeroth", 32, 48));
    REQUIRE(bytes.has_value());
    auto adt = formats::parseAdt(*bytes, false);
    REQUIRE(adt.has_value());

    std::size_t total = 0;
    std::size_t shadowed = 0;
    std::map<std::uint32_t, int> byDoodad;
    std::vector<world::DetailPlacement> out;
    std::vector<world::DetailPlacement> again;
    for (const auto& c : adt->chunks) {
        const auto chunk = world::DetailChunk::from(c, 32, 48);
        world::generateDetailDoodads(chunk, *effects, 64, *table, out);
        world::generateDetailDoodads(chunk, *effects, 64, *table, again);
        REQUIRE(out.size() == again.size());
        const auto [minH, maxH] = std::ranges::minmax(chunk.heights);
        for (std::size_t i = 0; i < out.size(); ++i) {
            const auto& p = out[i];
            CHECK(p.position == again[i].position);
            // Inside the chunk (it extends towards -x and -y from its origin) and on the ground.
            CHECK(p.position.x <= 0.0f);
            CHECK(p.position.x >= -formats::kChunkSize);
            CHECK(p.position.y <= 0.0f);
            CHECK(p.position.y >= -formats::kChunkSize);
            CHECK(p.position.z >= minH - 0.01f);
            CHECK(p.position.z <= maxH + 0.01f);
            CHECK(p.normal.z >= 0.4f);
            CHECK(p.scale >= 0.66f);
            CHECK(p.scale <= 1.34f);
            CHECK((p.color[3] == 0 || p.color[3] == 255));
            shadowed += static_cast<std::size_t>(p.color[3] == 0);
            ++byDoodad[p.doodadId];
        }
        total += out.size();
    }
    MESSAGE("32_48: ", total, " detail doodads, ", shadowed, " shadowed, ", byDoodad.size(), " kinds");
    CHECK(total > 10000); // Elwynn is grassy
    CHECK(shadowed > 0);
}

// T-0046: per-instance oracle from the original client. `OW_TRACE_DETAIL=1` logged 3945
// CDetailDoodad_AddInstance calls (0x7B31E0) in 10 chunks of Elwynn 32_48 at density 64; all 3945
// matched generateDetailDoodads field for field. The first 16 of chunk 515/778 are kept here as a
// focused regression test. Nine significant digits round-trip a float32 exactly. `tri` is checked
// separately (kTriangles, T-0555): it keys the terrain-matrix cache of GroundEffectDoodad flags & 1.
TEST_CASE("detail: per-instance placement matches the original (Elwynn 32_48)" *
          doctest::skip(!ow::test::clientDir())) {
    struct Captured {
        std::uint32_t doodadId = 0;
        glm::vec3 position{};
        float rotation = 0.0f;
        float scale = 1.0f;
        glm::vec3 normal{};
        std::array<std::uint8_t, 4> color{};
    };
    constexpr std::array<Captured, 16> kCaptured = {
        {
            {
                .doodadId = 10U,
                .position = {-11.4217548f, -11.2121696f, -0.33469218f},
                .rotation = 2.04789782f,
                .scale = 1.28543115f,
                .normal = {0.0732369125f, -0.142739832f, 0.987046957f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 11U,
                .position = {-8.87190819f, -10.2422113f, -0.352791429f},
                .rotation = 3.37792611f,
                .scale = 1.28100634f,
                .normal = {0.0546975918f, -0.153104529f, 0.986695051f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 7U,
                .position = {-9.9424696f, -9.6893549f, -0.206619948f},
                .rotation = 3.23190737f,
                .scale = 0.972235501f,
                .normal = {0.0586960874f, -0.157018736f, 0.985849857f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 10U,
                .position = {-9.19265652f, -8.91939735f, -0.128629729f},
                .rotation = 3.82289863f,
                .scale = 1.22249711f,
                .normal = {0.0586960874f, -0.157018736f, 0.985849857f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 10U,
                .position = {-8.76175404f, -11.1206827f, -0.495209426f},
                .rotation = 2.86733937f,
                .scale = 0.959598958f,
                .normal = {0.0546975918f, -0.153104529f, 0.986695051f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 11U,
                .position = {-8.69178009f, -8.36809063f, -0.0706431046f},
                .rotation = 5.78831434f,
                .scale = 1.00023186f,
                .normal = {0.0586960874f, -0.157018736f, 0.985849857f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 7U,
                .position = {-12.0644732f, -8.9405098f, 0.0415078439f},
                .rotation = 2.75477982f,
                .scale = 0.997516692f,
                .normal = {0.0732369125f, -0.142739832f, 0.987046957f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 10U,
                .position = {-10.2833891f, -11.0655661f, -0.394746393f},
                .rotation = 5.50004196f,
                .scale = 0.75218904f,
                .normal = {0.0692461208f, -0.138808787f, 0.98789531f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 11U,
                .position = {-0.5985322f, -14.3329382f, -1.00826538f},
                .rotation = 4.44414139f,
                .scale = 1.22014511f,
                .normal = {0.0499083921f, -0.0051076971f, 0.998740733f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 7U,
                .position = {-0.493544072f, -15.901742f, -1.02153492f},
                .rotation = 1.74734461f,
                .scale = 1.15859103f,
                .normal = {0.0499083921f, -0.0051076971f, 0.998740733f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 10U,
                .position = {-2.88028288f, -14.4090137f, -0.893661499f},
                .rotation = 3.11131883f,
                .scale = 1.01250756f,
                .normal = {0.0625381768f, 0.0475078449f, 0.996911228f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 10U,
                .position = {-3.10852242f, -14.7988586f, -0.860765576f},
                .rotation = 5.97186232f,
                .scale = 0.768287361f,
                .normal = {0.0625381768f, 0.0475078449f, 0.996911228f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 11U,
                .position = {-1.46186399f, -14.0039349f, -0.963441014f},
                .rotation = 5.42953634f,
                .scale = 1.25103807f,
                .normal = {0.0499083921f, -0.0051076971f, 0.998740733f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 7U,
                .position = {-3.92138934f, -14.4867268f, -0.824647486f},
                .rotation = 4.12080145f,
                .scale = 1.28017306f,
                .normal = {0.0625381768f, 0.0475078449f, 0.996911228f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 10U,
                .position = {-1.34805334f, -13.463316f, -0.97405982f},
                .rotation = 5.37284946f,
                .scale = 1.2354629f,
                .normal = {0.0299502797f, 0.0148818102f, 0.99944061f},
                .color = {255, 255, 255, 0},
            },
            {
                .doodadId = 10U,
                .position = {-0.464011699f, -13.7591715f, -1.01205325f},
                .rotation = 1.69617832f,
                .scale = 0.711809933f,
                .normal = {0.0499083921f, -0.0051076971f, 0.998740733f},
                .color = {255, 255, 255, 0},
            },
        },
    };

    // The same calls' `tri` argument: (cellX + cellY * 8) * 4 + the cell's triangle.
    constexpr std::array<std::uint16_t, 16> kTriangles = {
        74, 73, 72, 72, 73, 72, 74, 75, 13, 13, 14, 14, 13, 14, 12, 13,
    };
    vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto table = core::loadRandomTable(ow::test::requireValue(ow::test::clientDir()) / "Wow.exe");
    REQUIRE(table.has_value());
    const db::Database database(fs);
    auto effects = world::GroundEffects::load(database);
    REQUIRE(effects.has_value());
    auto bytes = fs.read(formats::adtPath("Azeroth", 32, 48));
    REQUIRE(bytes.has_value());
    auto adt = formats::parseAdt(*bytes, false);
    REQUIRE(adt.has_value());

    const formats::AdtChunk* found = nullptr;
    for (const auto& c : adt->chunks) {
        if (c.indexX == 3 && c.indexY == 10) {
            found = &c;
        }
    }
    REQUIRE(found != nullptr);
    const auto chunk = world::DetailChunk::from(*found, 32, 48);
    CHECK(chunk.globalX == 515);
    CHECK(chunk.globalY == 778);
    std::vector<world::DetailPlacement> out;
    world::generateDetailDoodads(chunk, *effects, 64, *table, out);
    CHECK(out.size() == 506); // the full hook capture had 506 calls in this chunk
    REQUIRE(out.size() >= kCaptured.size());
    for (std::size_t i = 0; i < kCaptured.size(); ++i) {
        const auto& got = out[i];
        const auto& want = kCaptured[i];
        CHECK(got.doodadId == want.doodadId);
        CHECK(glm::distance(got.position, want.position) <= 1e-4f);
        CHECK(std::abs(got.rotation - want.rotation) <= 1e-5f);
        CHECK(std::abs(got.scale - want.scale) <= 1e-5f);
        CHECK(glm::distance(got.normal, want.normal) <= 1e-5f);
        CHECK(got.color == want.color);
        CHECK(got.triangle == kTriangles[i]);
    }
}

// T-0555: CDetailDoodad_BuildVertices @ 0x007B1B50 and CDetailDoodad_AddInstance @ 0x007B31E0 without data.
TEST_CASE("detail: terrain-aligned matrix on flat ground is the z rotation mirrored in x") {
    const float r = 0.7f;
    const glm::mat3 m = world::detailTerrainMatrix({0.0f, 0.0f, 1.0f}, r);
    // b = n x t = (-1, 0, 0), t = (0, 1, 0): model x goes to (-cos, sin, 0), model y to (sin, cos, 0).
    CHECK(glm::distance(m[0], glm::vec3(-std::cos(r), std::sin(r), 0.0f)) <= 1e-6f);
    CHECK(glm::distance(m[1], glm::vec3(std::sin(r), std::cos(r), 0.0f)) <= 1e-6f);
    CHECK(glm::distance(m[2], glm::vec3(0.0f, 0.0f, 1.0f)) <= 1e-6f);
    // On a slope model z follows the normal and the matrix stays orthonormal (left-handed).
    const glm::vec3 n = glm::normalize(glm::vec3(0.3f, -0.4f, 0.85f));
    const glm::mat3 s = world::detailTerrainMatrix(n, 2.1f);
    CHECK(glm::distance(s[2], n) <= 1e-6f);
    CHECK(std::abs(glm::dot(s[0], s[1])) <= 1e-6f);
    CHECK(std::abs(glm::length(s[0]) - 1.0f) <= 1e-6f);
    CHECK(glm::determinant(s) == doctest::Approx(-1.0f).epsilon(1e-5));
}

TEST_CASE("detail: layout batches, drops and the terrain-matrix cache") {
    const std::unordered_map<std::uint32_t, world::DetailBatchModel> models = {
        {1, {.texture = 1, .vertexCount = 10, .indexCount = 30, .terrainAligned = false}},
        {2, {.texture = 2, .vertexCount = 10, .indexCount = 30, .terrainAligned = true}},
        {3, {.texture = 3, .vertexCount = 10, .indexCount = 30, .terrainAligned = false}},
        {4, {.texture = 4, .vertexCount = 10, .indexCount = 30, .terrainAligned = false}},
        {5, {.texture = 5, .vertexCount = 10, .indexCount = 30, .terrainAligned = false}},
    };
    const auto place = [](std::uint32_t id, float rotation, std::uint16_t triangle, glm::vec3 normal = {0, 0, 1}) {
        world::DetailPlacement p;
        p.doodadId = id;
        p.rotation = rotation;
        p.scale = 2.0f;
        p.triangle = triangle;
        p.normal = normal;
        return p;
    };
    const glm::vec3 slope = glm::normalize(glm::vec3(0.2f, 0.1f, 0.9f));
    const std::vector<world::DetailPlacement> placements = {
        place(1, 0.5f, 0),         // plain: batch 0
        place(2, 1.0f, 41, slope), // aligned: batch 1, fills cell 10 triangle 1
        place(2, 2.0f, 41, slope), // same triangle: reuses rotation 1.0
        place(2, 3.0f, 42, slope), // other triangle of the cell: its own rotation
        place(1, 0.5f, 4),         // plain instances leave the cache alone
        place(2, 2.5f, 41, slope), // still rotation 1.0
        place(2, 0.2f, 45, slope), // cell 11: invalidates the cache
        place(2, 2.5f, 41, slope), // back in cell 10: rebuilt with 2.5
        place(3, 0.0f, 0),         // batch 2
        place(4, 0.0f, 0),         // batch 3
        place(5, 0.0f, 0),         // a fifth texture: dropped
        place(9, 0.0f, 0),         // no model: dropped
    };
    std::vector<world::DetailInstance> out;
    world::layoutDetailDoodads(placements, models, 64, out);
    REQUIRE(out.size() == placements.size());
    const std::array<std::uint8_t, 12> batches = {0, 1, 1, 1, 0, 1, 1, 1, 2, 3, 0xff, 0xff};
    for (std::size_t i = 0; i < batches.size(); ++i) {
        CHECK(out[i].batch == batches[i]);
    }
    const auto aligned = [&](float rotation) { return world::detailTerrainMatrix(slope, rotation) * 2.0f; };
    const auto same = [](const glm::mat3& a, const glm::mat3& b) {
        return glm::distance(a[0], b[0]) + glm::distance(a[1], b[1]) + glm::distance(a[2], b[2]) <= 1e-6f;
    };
    CHECK(same(out[0].transform,
               glm::mat3(glm::vec3(std::cos(0.5f), std::sin(0.5f), 0.0f),
                         glm::vec3(-std::sin(0.5f), std::cos(0.5f), 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)) *
                   2.0f));
    CHECK(same(out[1].transform, aligned(1.0f)));
    CHECK(same(out[2].transform, aligned(1.0f)));
    CHECK(same(out[3].transform, aligned(3.0f)));
    CHECK(same(out[5].transform, aligned(1.0f)));
    CHECK(same(out[6].transform, aligned(0.2f)));
    CHECK(same(out[7].transform, aligned(2.5f)));

    // Capacity: density 16 gives 1024; a batch takes instances while both sums stay below it, then the next free
    // batch takes the same texture, and once all four are full the rest are dropped.
    const std::unordered_map<std::uint32_t, world::DetailBatchModel> big = {
        {1, {.texture = 1, .vertexCount = 300, .indexCount = 900, .terrainAligned = false}},
    };
    const std::vector<world::DetailPlacement> five(5, place(1, 0.0f, 0));
    world::layoutDetailDoodads(five, big, 16, out);
    // 900 < 1024 fits once; 1800 does not, so each instance opens a new batch.
    CHECK(out[0].batch == 0);
    CHECK(out[1].batch == 1);
    CHECK(out[2].batch == 2);
    CHECK(out[3].batch == 3);
    CHECK(out[4].batch == world::DetailInstance::kDropped);
}

// T-0555: the hooked original in Desolace at groundEffectDensity 64 (OW_TRACE_DETAIL; docs/re/detail-doodads.md).
// For three chunks it logged each batch's instance count and, in order, the rotation of every
// CDetailDoodad_BuildTerrainMatrix call (one per cache miss of a GroundEffectDoodad flags & 1 instance). The 40
// logged matrices matched detailTerrainMatrix within 7e-8.
TEST_CASE("detail: batches and terrain-matrix cache misses match the original (Desolace)" *
          doctest::skip(!ow::test::clientDir())) {
    struct CapturedBatch {
        std::uint32_t count = 0;
        std::vector<float> misses; // rotations, in call order
    };
    struct CapturedChunk {
        int tileX = 0, tileY = 0;
        std::uint32_t chunkX = 0, chunkY = 0;
        std::vector<CapturedBatch> batches;
    };
    const std::vector<CapturedChunk> captured = {
        {
            .tileX = 27,
            .tileY = 33,
            .chunkX = 13,
            .chunkY = 1,
            .batches =
                {
                    {.count = 136, .misses = {6.18676853f, 5.13364935f}},
                    {.count = 135, .misses = {0.654225945f, 5.56252766f, 2.82532644f}},
                    {.count = 135, .misses = {5.38464165f, 2.683707f, 3.06451845f, 4.58889484f}},
                    {.count = 46, .misses = {}},
                },
        },
        {
            .tileX = 27,
            .tileY = 32,
            .chunkX = 13,
            .chunkY = 15,
            .batches =
                {
                    {
                        .count = 136,
                        .misses =
                            {
                                0.235623345f,
                                1.69712472f,
                                0.296389371f,
                                2.61190057f,
                                2.93484306f,
                                5.22889996f,
                                1.04280281f,
                                0.403720826f,
                            },
                    },
                    {.count = 137, .misses = {3.84447813f, 3.82647443f}},
                    {.count = 135, .misses = {4.2253871f, 1.62401795f, 1.67221475f}},
                    {.count = 24, .misses = {}},
                },
        },
        {
            .tileX = 27,
            .tileY = 33,
            .chunkX = 12,
            .chunkY = 2,
            .batches =
                {
                    {.count = 138, .misses = {3.93190622f, 1.43587983f, 4.2134366f}},
                    {.count = 135, .misses = {4.35753489f}},
                    {.count = 136, .misses = {}},
                    {.count = 71, .misses = {}},
                },
        },
    };

    vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto table = core::loadRandomTable(ow::test::requireValue(ow::test::clientDir()) / "Wow.exe");
    REQUIRE(table.has_value());
    const db::Database database(fs);
    auto effects = world::GroundEffects::load(database);
    REQUIRE(effects.has_value());

    std::unordered_map<std::uint32_t, world::DetailBatchModel> models;
    std::unordered_map<std::string, std::uint32_t> textureKeys;
    for (const auto& want : captured) {
        CAPTURE(want.tileX);
        CAPTURE(want.chunkX);
        CAPTURE(want.chunkY);
        auto bytes = fs.read(formats::adtPath("Kalimdor", want.tileX, want.tileY));
        REQUIRE(bytes.has_value());
        auto adt = formats::parseAdt(*bytes, false);
        REQUIRE(adt.has_value());
        const auto it = std::ranges::find_if(adt->chunks, [&](const formats::AdtChunk& c) {
            return c.indexX == want.chunkX && c.indexY == want.chunkY;
        });
        REQUIRE(it != adt->chunks.end());
        const auto chunk = world::DetailChunk::from(*it, want.tileX, want.tileY);
        std::vector<world::DetailPlacement> placements;
        world::generateDetailDoodads(chunk, *effects, 64, *table, placements);
        for (const auto& p : placements) {
            if (models.contains(p.doodadId)) {
                continue;
            }
            const auto& doodad = effects->doodads.at(p.doodadId);
            auto m2Bytes = fs.read(doodad.model);
            auto skinBytes = fs.read(formats::m2SkinPath(doodad.model, 0));
            REQUIRE(m2Bytes.has_value());
            REQUIRE(skinBytes.has_value());
            auto m2 = formats::parseM2(*m2Bytes);
            auto skin = formats::parseM2Skin(*skinBytes);
            REQUIRE(m2.has_value());
            REQUIRE(skin.has_value());
            models.emplace(p.doodadId, world::detailBatchModel(*m2, *skin, doodad.flags, textureKeys));
        }
        std::vector<world::DetailInstance> instances;
        world::layoutDetailDoodads(placements, models, 64, instances);
        REQUIRE(want.batches.size() == 4);
        for (std::size_t k = 0; k < 4; ++k) {
            CAPTURE(k);
            std::uint32_t count = 0;
            std::vector<float> misses;
            for (std::size_t i = 0; i < instances.size(); ++i) {
                if (instances[i].batch != k) {
                    continue;
                }
                ++count;
                const auto& m = models.at(placements[i].doodadId);
                if (m.terrainAligned && instances[i].source == i) {
                    misses.push_back(placements[i].rotation);
                }
            }
            CHECK(count == want.batches[k].count);
            REQUIRE(misses.size() == want.batches[k].misses.size());
            for (std::size_t j = 0; j < misses.size(); ++j) {
                CHECK(misses[j] == doctest::Approx(want.batches[k].misses[j]).epsilon(1e-6));
            }
        }
    }
}
