#include "test_env.hpp"

#include "ow/db/database.hpp"
#include "ow/formats/m2.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/m2.hpp"
#include "ow/world/m2_animation.hpp"
#include "ow/world/m2_lighting.hpp"

#include <doctest/doctest.h>

#include <glm/gtc/quaternion.hpp>

#include <array>
#include <vector>

using namespace ow::world;

TEST_CASE("lighting: skybox animation uses the client's 1/1440 and 1/86400") {
    // FUN_007ECF20 0x007ECF20: frame = round(timeMs * *0x009F9878 * duration), speed = *0x00A24884 * duration.
    // Both constants are floats (1/1440 and 1/86400); the frame is ROUND-ed to an i32, not truncated.
    const auto a = skyboxAnimation(320000, 1440);
    CHECK(a.frame == 320000u);
    CHECK(a.rate == doctest::Approx(320000.0f / 86400.0f));
    CHECK(skyboxAnimation(320000, 720).frame == 160000u);
    CHECK(skyboxAnimation(320000, 1).frame == 222u); // 320000/1440 = 222.22, rounded up
    CHECK(skyboxAnimation(0, 999999).frame == 0u);
    CHECK(skyboxAnimation(0, 999999).rate == 0.0f);
}

TEST_CASE("lighting: skybox DBC rows and the death slot (T-0110)" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lights = LightSystem::load(db);
    REQUIRE_MESSAGE(lights.has_value(), (lights ? "" : lights.error()));

    // LightSkybox.dbc row 90 is the 3-column, 12-byte row ENVIRONMENTS\Stars\DeathSkybox.mdx, flags 0:
    // the client does not animate it (FUN_007ECF20 needs flags bit 0). LightParams row 4 is Azeroth light 1's
    // death slot (+0x2C), which is the params-slot override that becomes the main skybox at 0x00D38B5C.
    const auto def = lights->skybox(90);
    REQUIRE(def.has_value());
    CHECK(def->model == R"(ENVIRONMENTS\Stars\DeathSkybox.mdx)");
    CHECK(def->flags == 0u);
    CHECK_FALSE(lights->skybox(99999).has_value());
    const auto params = lights->params(4, 0.5f);
    REQUIRE(params.has_value());
    CHECK(params->skyboxes[0].id == 90u);
    CHECK(params->skyboxes[0].opacity == 1.0f);
    const auto override = lights->evaluate(0, {-8990.0, -100.0, 95.0}, 0.5f, 4);
    CHECK(override.skyboxes[0].id == 90u); // copied from the override row, not from the default's slot
    CHECK(override.skyboxes[0].opacity == 1.0f);
    // The normal Azeroth path has no skybox in slot 0.
    const auto clear = lights->evaluate(0, {-8990.0, -100.0, 95.0}, 0.5f);
    CHECK(clear.skyboxes[0].id == 0u);

    //.flags 1 is the Outland Nagrand skybox; it is not animated by this case but its row is parsed.
    const auto nag = lights->skybox(12);
    REQUIRE(nag.has_value());
    CHECK(nag->flags == 1u);
    CHECK(nag->model == R"(Environments\Stars\NagrandSkyBox.mdx)");
}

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

TEST_CASE("lighting: the second moon keeps its own 1.7-day clock") {
    // Sky_UpdateSunMoonPosition 0x007EECC0, fixed-point clock at 0x007EF3A1..0x007EF44C: ticks are
    // round(t*65536 - 0.5), and the period is the float 1.7 at 0x00A241A0 (T-0109). Two days are not
    // two cycles: day 2 starts 0.17647 into the third cycle, and 1.7 days wraps to phase 0.
    CHECK(secondMoonPhase(0.0f, 0.0f) == doctest::Approx(0.0f));
    CHECK(secondMoonPhase(0.0f, 0.5f) == doctest::Approx(0.29411764f).epsilon(1e-5));
    CHECK(secondMoonPhase(1.0f, 0.0f) == doctest::Approx(0.58823528f).epsilon(1e-5));
    CHECK(secondMoonPhase(2.0f, 0.0f) == doctest::Approx(0.17647238f).epsilon(1e-5));
    CHECK(secondMoonPhase(1.7f, 0.0f) == doctest::Approx(0.0f).epsilon(1e-5));

    // The moon02 sprite (Sky_Init 0x007F2790) uses the moon's phi table, its own 135/150/165-degree
    // azimuth table 0x00D39148 and size band 0x00D39108 × 1.0 (not g_moonSize's 1.75).
    const auto midnight = skyBodies(0.0f);
    CHECK(midnight.moon2.x == doctest::Approx(-midnight.moon2.y).epsilon(1e-2)); // 135 degrees
    CHECK(midnight.moon2Size == doctest::Approx(1.0f));
    const auto rising = skyBodies(0.28333334f); // phase 0.16666: 150 degrees, size 1.5
    CHECK(rising.moon2Size == doctest::Approx(1.5f).epsilon(1e-2));
    CHECK(rising.moon2.y / rising.moon2.x == doctest::Approx(-0.57735f).epsilon(2e-2));
    CHECK(skyBodies(0.0f, 3.4f).moonSize == doctest::Approx(midnight.moonSize)); // the first moon is daily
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

// SMSG_WEATHER intensity fades the map's default light's storm slot (Azeroth light 1 slot 2 = params 10) into its
// clear slot before the local lights are added: DayNight_UpdateLight 0x007F3230 -> FUN_007EC220 0x007EC220. The
// byte fade is CImVector_Fade 0x006ACC50, so half intensity is floor-rounded per channel, not a float mix.
TEST_CASE("lighting: weather fades the default light to its storm params" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto lights = LightSystem::load(db);
    REQUIRE_MESSAGE(lights.has_value(), (lights ? "" : lights.error()));
    const glm::dvec3 northshire{-8990.0, -100.0, 95.0};

    const auto storm = lights->evaluate(0, northshire, 0.5f, std::nullopt, 1.0f);
    CHECK(storm.color(LightColor::Direct).r == doctest::Approx(0x65 / 255.0f));
    CHECK(storm.color(LightColor::Direct).g == doctest::Approx(0x65 / 255.0f));
    CHECK(storm.color(LightColor::Ambient).r == doctest::Approx(0x4e / 255.0f));
    CHECK(storm.color(LightColor::Ambient).b == doctest::Approx(0x5f / 255.0f));
    CHECK(storm.fogEnd == doctest::Approx(10000.0f / 36.0f));
    CHECK(storm.fogStart == doctest::Approx(0.0f)); // LightParams 10's -0.5 scalar is clamped by 0x007EBFF0
    CHECK(storm.glow == doctest::Approx(0.5f));

    // Half intensity: 255 + ((0x65 - 255) * 128 >> 8) = 178, likewise 136 -> 118 and 0 -> 50.
    const auto half = lights->evaluate(0, northshire, 0.5f, std::nullopt, 0.5f);
    CHECK(half.color(LightColor::Direct).r == doctest::Approx(178.0f / 255.0f));
    CHECK(half.color(LightColor::Direct).g == doctest::Approx(118.0f / 255.0f));
    CHECK(half.color(LightColor::Direct).b == doctest::Approx(50.0f / 255.0f));

    // A point fully inside local light 51 keeps that light's colour: the storm fade touches only the default.
    const auto covered = lights->evaluate(0, {-8480.0, 548.0, 81.0}, 0.5f, std::nullopt, 1.0f);
    CHECK(covered.color(LightColor::Ambient).r == doctest::Approx(0x2d / 255.0f));
    CHECK(covered.color(LightColor::Ambient).b == doctest::Approx(0x87 / 255.0f));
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

TEST_CASE("lighting: M2 point lights and nearest-four keep the client's order") {
    const auto key = []<typename T>(T value, std::uint32_t time = 0) {
        ow::formats::M2Track<T> track;
        track.sequences.push_back({std::vector<std::uint32_t>{time}, std::vector<T>{value}});
        return track;
    };
    using ow::formats::M2Vec3;

    ow::formats::M2Model model;
    model.lights.resize(5);
    auto& directional = model.lights[0];
    directional.type = 0;
    directional.visible = key(std::uint8_t{1});
    directional.diffuseColor = key(M2Vec3{1.0f, 1.0f, 1.0f});
    directional.diffuseIntensity = key(10.0f);
    auto& hidden = model.lights[1];
    hidden.type = 1;
    hidden.visible = key(std::uint8_t{0});
    hidden.diffuseColor = key(M2Vec3{1.0f, 0.0f, 0.0f});
    hidden.diffuseIntensity = key(10.0f);
    auto& plain = model.lights[2];
    plain.type = 1;
    plain.position = M2Vec3{1.0f, 0.0f, 0.0f};
    plain.visible = key(std::uint8_t{1});
    plain.diffuseColor = key(M2Vec3{1.0f, 0.0f, 0.0f});
    plain.diffuseIntensity = key(2.0f);
    auto& attached = model.lights[3];
    attached.type = 1;
    attached.bone = 1;
    attached.position = M2Vec3{0.0f, 1.0f, 0.0f};
    attached.visible = key(std::uint8_t{1});
    attached.diffuseColor = key(M2Vec3{1.0f, 0.0f, 0.0f});
    attached.diffuseIntensity = key(1.0f);
    auto& untracked = model.lights[4]; // no visibility track: the client keeps it enabled
    untracked.type = 1;
    untracked.position = M2Vec3{3.0f, 0.0f, 0.0f};

    std::vector<glm::mat4> bones(2, glm::mat4(1.0f));
    bones[1][3] = glm::vec4(0.0f, 0.0f, 5.0f, 1.0f);
    const AnimTime t;
    std::vector<GxPointLight> sampled;
    sampleM2PointLights(model, t, bones, 2.0f, sampled);
    REQUIRE(sampled.size() == 3); // directional and hidden records dropped
    CHECK(sampled[0].position == glm::vec3(2.0f, 0.0f, 0.0f));
    CHECK(sampled[0].color == glm::vec3(2.0f, 0.0f, 0.0f));
    CHECK(sampled[1].position == glm::vec3(0.0f, 2.0f, 10.0f));
    CHECK(sampled[2].position == glm::vec3(6.0f, 0.0f, 0.0f));
    CHECK(sampled[2].color == glm::vec3(0.0f));

    const auto near = nearestPointLights(sampled, glm::vec3(0.0f));
    REQUIRE(near.count == 3);
    CHECK(near.lights[0].position == sampled[0].position);
    CHECK(near.lights[1].position == sampled[2].position);
    CHECK(near.lights[2].position == sampled[1].position);

    // Distances 0, 1, 1, 4, 4, 1: a tie for the farthest is rejected (d2 < worst), but the final d2=1 shifts past
    // both earlier d2=1 entries (0x00834FE1 FCOM / 0x00834FF0 TEST AH,0x41 / 0x00834FF2 JZ only break on d2 > prev).
    const std::vector<GxPointLight> candidates{
        GxPointLight{.position = {0, 0, 0}, .color = {1, 0, 0}},
        GxPointLight{.position = {1, 0, 0}, .color = {0, 1, 0}},
        GxPointLight{.position = {-1, 0, 0}, .color = {0, 0, 1}},
        GxPointLight{.position = {2, 0, 0}, .color = {1, 1, 1}},
        GxPointLight{.position = {-2, 0, 0}, .color = {0, 1, 1}},
        GxPointLight{.position = {1, 0, 0}, .color = {1, 1, 0}},
    };
    const auto four = nearestPointLights(candidates, glm::vec3(0.0f));
    REQUIRE(four.count == 4);
    CHECK(four.lights[0].color == glm::vec3(1, 0, 0));
    CHECK(four.lights[1].color == glm::vec3(1, 1, 0));
    CHECK(four.lights[2].color == glm::vec3(0, 0, 1));
    CHECK(four.lights[3].color == glm::vec3(0, 1, 0));
}

TEST_CASE("lighting: in-world M2 lights follow the instance transform") {
    const auto key = []<typename T>(T value) {
        ow::formats::M2Track<T> track;
        track.sequences.push_back({std::vector<std::uint32_t>{0}, std::vector<T>{value}});
        return track;
    };
    using ow::formats::M2Vec3;

    ow::formats::M2Model model;
    model.lights.resize(2);
    auto& point = model.lights[0];
    point.type = 1;
    point.position = M2Vec3{1.0f, 0.0f, 0.0f};
    point.diffuseColor = key(M2Vec3{0.2f, 0.4f, 0.6f});
    point.diffuseIntensity = key(3.0f);
    // No visibility track: the client leaves such a record enabled (M2Light +0x88).
    auto& directional = model.lights[1];
    directional.type = 0;
    directional.diffuseColor = key(M2Vec3{1.0f, 1.0f, 1.0f});
    directional.diffuseIntensity = key(100.0f);

    std::vector<GxPointLight> sampled;
    const AnimTime t;
    const std::vector<glm::mat4> noBones;
    sampleM2PointLights(model, t, noBones, 1.0f, sampled);
    REQUIRE(sampled.size() == 1); // the directional record cannot reach the point-light list
    CHECK(sampled[0].position == glm::vec3(1.0f, 0.0f, 0.0f));
    CHECK(sampled[0].color.r == doctest::Approx(0.6f));
    CHECK(sampled[0].color.g == doctest::Approx(1.2f));
    CHECK(sampled[0].color.b == doctest::Approx(1.8f));

    // +90 degrees about z maps +x to +y; the matrix includes the instance's scale of 2.
    const glm::mat3 turnAndScale =
        glm::mat3_cast(glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 0.0f, 1.0f))) * 2.0f;
    std::vector<GxPointLight> placed;
    detail::placePointLights(sampled, glm::dvec3(10.0f, 20.0f, 30.0f), turnAndScale, placed);
    REQUIRE(placed.size() == 1);
    CHECK(placed[0].position == glm::vec3(10.0f, 22.0f, 30.0f));
    CHECK(placed[0].color == sampled[0].color);

    // A second instance's lights append: the renderer feeds every visible M2 into the same light set.
    detail::placePointLights(sampled, glm::dvec3(-5.0f, 0.0f, 0.0f), glm::mat3(1.0f), placed);
    REQUIRE(placed.size() == 2);
    CHECK(placed[1].position == glm::vec3(-4.0f, 0.0f, 0.0f));
}

TEST_CASE("lighting: real M2 light records" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto bytes = fs.read(R"(Interface\GLUES\MODELS\UI_NightElf\UI_NightElf.m2)");
    REQUIRE(bytes.has_value());
    const auto m2 = ow::formats::parseM2(*bytes);
    REQUIRE(m2.has_value());
    REQUIRE(m2->lights.size() == 4); // three point lights and one ambient-only directional light

    const AnimTime t;
    std::vector<glm::mat4> bones(m2->bones.size(), glm::mat4(1.0f));
    computeBoneMatrices(*m2, t, bones);
    std::vector<GxPointLight> sampled;
    sampleM2PointLights(*m2, t, bones, 1.0f, sampled);
    REQUIRE(sampled.size() == 3); // type 1 and visible, in file order
    // File values from the client's M2Light tracks: diffuse colour x intensity.
    CHECK(sampled[0].color.r == doctest::Approx(4.180392f).epsilon(1e-4f));
    CHECK(sampled[0].color.g == doctest::Approx(7.545098f).epsilon(1e-4f));
    CHECK(sampled[1].color.b == doctest::Approx(2.5f).epsilon(1e-4f));
    CHECK(sampled[2].color.g == doctest::Approx(0.612157f).epsilon(1e-4f));
    CHECK(nearestPointLights(sampled, glm::vec3(0.0f)).count == 3);
}

TEST_CASE("lighting: a WMO doodad links its ray from 1.5 yards above its placement") {
    // 0x00A41B18 in CMapEntity_LinkColor 0x007C1C40, the doodad entity vtable 0x00A40318 +0xC; game objects
    // start theirs from their box instead (0x007C2E70).
    const glm::dvec3 placement(-9450.0, 25.0, 60.0);
    const glm::dvec3 start = doodadLinkStart(placement);
    CHECK(start.x == placement.x);
    CHECK(start.y == placement.y);
    CHECK(start.z == doctest::Approx(61.5));
}
