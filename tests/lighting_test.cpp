#include "test_env.hpp"

#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/lighting.hpp"

#include <doctest/doctest.h>

using namespace ow::world;

TEST_CASE("lighting: sun is up at noon and down at midnight") {
    CHECK(approximateSunDirection(0.5f).z > 0.5f);
    CHECK(approximateSunDirection(0.0f).z < 0.0f);
}

TEST_CASE("lighting: zone lights from the real client" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    const ow::db::Database db(fs);
    auto lights = LightSystem::load(db);
    REQUIRE_MESSAGE(lights.has_value(), (lights ? "" : lights.error()));
    REQUIRE(lights->mapId("Azeroth") == 0u);

    // Northshire is outside every local light: Azeroth's default (params 12) at noon gives
    // direct #ff8800 and ambient #68829a, fog end 18000/36 = 500 yards.
    const auto noon = lights->evaluate(0, {-8990.0, -100.0, 95.0}, 0.5f);
    CHECK(noon.color(LightColor::Direct).r == doctest::Approx(1.0f));
    CHECK(noon.color(LightColor::Direct).g == doctest::Approx(0x88 / 255.0f));
    CHECK(noon.color(LightColor::Ambient).b == doctest::Approx(0x9a / 255.0f));
    CHECK(noon.fogEnd == doctest::Approx(500.0f));
    CHECK(noon.fogStart == doctest::Approx(125.0f));

    // Inside light 51 (Stormwind, inner radius 66 yd, params 62) its own ambient #2d5a87 applies.
    // (The big Stormwind light 77 uses params 79, identical to the default at noon.)
    const auto keep = lights->evaluate(0, {-8480.0, 548.0, 81.0}, 0.5f);
    CHECK(keep.color(LightColor::Ambient).r == doctest::Approx(0x2d / 255.0f));
    CHECK(keep.color(LightColor::Ambient).b == doctest::Approx(0x87 / 255.0f));
}
