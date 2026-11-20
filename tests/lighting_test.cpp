#include "test_env.hpp"

#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/lighting.hpp"

#include <doctest/doctest.h>

#include <array>

using namespace ow::world;

TEST_CASE("lighting: sun and moon follow the client's tables") {
    const auto noon = skyBodies(0.5f);
    const auto midnight = skyBodies(0.0f);
    CHECK(noon.sun.z > 0.99f);     // 5 degrees from the zenith (polar 0.0873 rad)
    CHECK(midnight.sun.z < 0.0f);  // 100 degrees: below the horizon
    CHECK(midnight.moon.z > 0.8f); // 35 degrees from the zenith
    CHECK(noon.moon.z < 0.0f);
    CHECK(noon.sun.x == doctest::Approx(noon.sun.y));                       // azimuth 45 degrees
    CHECK(skyBodies(0.1666667f).moonSize == doctest::Approx(1.75f * 1.5f)); // larger near the horizon
    CHECK(midnight.moonSize == doctest::Approx(1.75f).epsilon(0.02));
    // Read from the running original (hook OWPEEK, 2026-10-14): at DayNight time 0.6272525 the sun
    // sprite sat at camera + (4.7247, 4.7247, 9.9701), 12 units away (0x00D38E28).
    const glm::vec3 expected = glm::normalize(glm::vec3(4.7247f, 4.7247f, 9.9701f));
    const auto t = skyBodies(0.6272525f);
    CHECK(t.sun.x == doctest::Approx(expected.x).epsilon(1e-3));
    CHECK(t.sun.z == doctest::Approx(expected.z).epsilon(1e-3));
}

TEST_CASE("lighting: world light direction matches the original") {
    // Read from the running original (hook OWPEEK, 2026-10-14): at DayNight time 0.5255567 the
    // client's light travels along (-0.549869, -0.549869, -0.557630) (0x00D38C9C, unnormalised).
    const glm::vec3 expected = -glm::normalize(glm::vec3(-0.549869f, -0.549869f, -0.557630f));
    const glm::vec3 d = lightDirection(0.5255567f);
    CHECK(d.x == doctest::Approx(expected.x).epsilon(1e-5));
    CHECK(d.y == doctest::Approx(expected.y).epsilon(1e-5));
    CHECK(d.z == doctest::Approx(expected.z).epsilon(1e-5));
    // Always from the north-west and above the horizon, also at night; the day wraps.
    for (float const t : {0.0f, 0.1f, 0.25f, 0.6f, 0.75f, 0.9f, 1.0f}) {
        const glm::vec3 v = lightDirection(t);
        CHECK(v.x == doctest::Approx(v.y));
        CHECK(v.x > 0.0f);
        CHECK(v.z > 0.3f);
        CHECK(glm::length(v) == doctest::Approx(1.0f));
    }
    CHECK(lightDirection(0.0f).z == doctest::Approx(lightDirection(1.0f).z));
    CHECK(lightDirection(0.0f).z == doctest::Approx(lightDirection(0.5f).z)); // highest at 00:00 and 12:00
    CHECK(lightDirection(0.25f).z < lightDirection(0.5f).z);                  // lowest at 06:00 and 18:00
}

TEST_CASE("lighting: zone lights from the real client" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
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
    // LightParams 12 glow 0.65: the strength of the full-screen glow (docs/re/glow.md).
    CHECK(noon.glow == doctest::Approx(0.65f));
    CHECK(noon.fogStart == doctest::Approx(125.0f));

    // Inside light 51 (Stormwind, inner radius 66 yd, params 62) its own ambient #2d5a87 applies.
    // (The big Stormwind light 77 uses params 79, identical to the default at noon.)
    const auto keep = lights->evaluate(0, {-8480.0, 548.0, 81.0}, 0.5f);
    CHECK(keep.color(LightColor::Ambient).r == doctest::Approx(0x2d / 255.0f));
    CHECK(keep.color(LightColor::Ambient).b == doctest::Approx(0x87 / 255.0f));
}

// GlueParent.lua's RaceLights.HUMAN as the original keeps them for the character (peeked at CharacterModelFrame
// +0x6E8: colours quantised to bytes, times the intensity); the expected values worked out by hand from 0x00835280.
TEST_CASE("lighting: directional lights merge into one as the client's light set does") {
    const std::array lights{
        GxDirectionalLight{.direction = {0.0f, 0.0f, -1.0f}, .ambient = glm::vec3(69.0f / 255.0f), .diffuse = {}},
        GxDirectionalLight{
            .direction = {-0.45756075f, -0.58900136f, -0.66611975f},
            .ambient = {},
            .diffuse = {51.0f / 255.0f, 89.0f / 255.0f, 111.0f / 255.0f},
        },
        GxDirectionalLight{
            .direction = {-0.64623469f, 0.57582057f, -0.50081086f},
            .ambient = {},
            .diffuse = {2.0f * 133.0f / 255.0f, 2.0f * 112.0f / 255.0f, 2.0f * 76.0f / 255.0f},
        },
    };
    const ModelLight m = mergeDirectionalLights(lights);
    CHECK(m.towards.x == doctest::Approx(0.701078).epsilon(1e-4));
    CHECK(m.towards.y == doctest::Approx(-0.312921).epsilon(1e-4));
    CHECK(m.towards.z == doctest::Approx(0.640757).epsilon(1e-4));
    CHECK(m.direct.r == doctest::Approx(1.074171).epsilon(1e-4));
    CHECK(m.direct.g == doctest::Approx(0.986578).epsilon(1e-4));
    CHECK(m.direct.b == doctest::Approx(0.759588).epsilon(1e-4));
    CHECK(m.ambient.r == doctest::Approx(0.304382).epsilon(1e-4));
    CHECK(m.ambient.g == doctest::Approx(0.318763).epsilon(1e-4));
    CHECK(m.ambient.b == doctest::Approx(0.324945).epsilon(1e-4));

    // Only ambients (no diffuse luminance): straight down, nothing direct.
    const std::array ambientOnly{GxDirectionalLight{.direction = {1.0f, 0.0f, 0.0f}, .ambient = glm::vec3(0.5f)}};
    const ModelLight a = mergeDirectionalLights(ambientOnly);
    CHECK(a.towards.z == doctest::Approx(1.0f));
    CHECK(a.direct.r == doctest::Approx(0.0f));
    CHECK(a.ambient.g == doctest::Approx(0.5f));
}

// The glue models' point lights use D3D's fixed attenuation, not the M2 attenuation tracks:
// wowdev.wiki/M2 "Lights" and the constants 0.7 (0x009E2EC0) and 0.03 (0x009F23C8) read in FUN_008353D0.
TEST_CASE("lighting: glue model point lights use the client's fixed attenuation") {
    CHECK(kPointLightLinearAttenuation == doctest::Approx(0.7f));
    CHECK(kPointLightQuadraticAttenuation == doctest::Approx(0.03f));
    CHECK(pointLightAttenuation(1.0f) == doctest::Approx(0.73f));
    CHECK(pointLightAttenuation(10.0f) == doctest::Approx(10.0f));
}

// The glue character screen's ghost light (T-0405; orig: 0x004E3A20 reads LightParams 3's bands 37 and 38 at time 0):
// LightIntBand 37 = 0x5E99C6, 38 = 0x1A3855, each a single key at 0.
TEST_CASE("lighting: a LightParams row's light at a time of day" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lights = LightSystem::load(db);
    REQUIRE_MESSAGE(lights.has_value(), (lights ? "" : lights.error()));
    const auto ghost = lights->params(3, 0.0f);
    REQUIRE(ghost.has_value());
    const glm::vec3 direct = ghost->color(LightColor::Direct) * 255.0f;
    const glm::vec3 ambient = ghost->color(LightColor::Ambient) * 255.0f;
    CHECK(direct.r == doctest::Approx(94.0f));
    CHECK(direct.g == doctest::Approx(153.0f));
    CHECK(direct.b == doctest::Approx(198.0f));
    CHECK(ambient.r == doctest::Approx(26.0f));
    CHECK(ambient.g == doctest::Approx(56.0f));
    CHECK(ambient.b == doctest::Approx(85.0f));
    CHECK_FALSE(lights->params(0xFFFFFF, 0.0f).has_value());
}

// A ScreenEffect's LightParams slot (the ghost's 4; orig: 0x007F3230 with *0x00D38B58): the colours and the fog come
// from the map's default light's params in that slot, also inside a local light, and the glow stays the blended
// one. Azeroth's light 1 lists params 12, 13, 10, 13, 4, 0, 0, 0; LightParams 4 (LightIntBand 55, 56, LightFloatBand
// 19, 20) has one key each: direct 0x5E99C6, ambient 0x1A3855, fog end 6500 (0x45CB2000), start scalar 0.1, glow
// 0.8 (not taken).
TEST_CASE("lighting: a light params slot takes the default light's params" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lights = LightSystem::load(db);
    REQUIRE_MESSAGE(lights.has_value(), (lights ? "" : lights.error()));
    for (const glm::dvec3 at : {glm::dvec3{-8990.0, -100.0, 95.0}, glm::dvec3{-8480.0, 548.0, 81.0}}) {
        CAPTURE(at.x);
        const auto ghost = lights->evaluate(0, at, 0.5f, 4);
        const glm::vec3 direct = ghost.color(LightColor::Direct) * 255.0f;
        const glm::vec3 ambient = ghost.color(LightColor::Ambient) * 255.0f;
        CHECK(direct.r == doctest::Approx(0x5E));
        CHECK(direct.g == doctest::Approx(0x99));
        CHECK(direct.b == doctest::Approx(0xC6));
        CHECK(ambient.r == doctest::Approx(0x1A));
        CHECK(ambient.g == doctest::Approx(0x38));
        CHECK(ambient.b == doctest::Approx(0x55));
        CHECK(ghost.fogEnd == doctest::Approx(6500.0f / 36.0f));
        CHECK(ghost.fogStart == doctest::Approx(6500.0f / 36.0f * 0.1f));
        CHECK(ghost.glow == doctest::Approx(lights->evaluate(0, at, 0.5f).glow));
    }
    // Slot 5 is params 0, which LightParams.dbc does not have: the usual light.
    const glm::dvec3 northshire{-8990.0, -100.0, 95.0};
    const auto none = lights->evaluate(0, northshire, 0.5f, 5);
    const auto usual = lights->evaluate(0, northshire, 0.5f);
    CHECK(none.color(LightColor::Direct).g == doctest::Approx(usual.color(LightColor::Direct).g));
    CHECK(none.fogEnd == doctest::Approx(usual.fogEnd));
}
