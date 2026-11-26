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
// focused regression test. Nine significant digits round-trip a float32 exactly. `tri` is omitted:
// DetailPlacement does not carry it (the client only uses it to cache the flags&1 vertex basis).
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
    }
}
