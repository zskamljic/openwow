#pragma once

// The client's zone lighting: Light.dbc picks parameter sets by position (with falloff
// between an inner and outer radius, the map's default light filling the rest), and
// LightIntBand / LightFloatBand give every colour and distance as keyframes over the day.
// docs/re/lighting.md.

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ow::db {
class Database;
}

namespace ow::world {

// LightIntBand slots (18 per parameter set). Meanings from the data and wowdev.wiki;
// see docs/re/lighting.md for which are confirmed.
enum class LightColor : std::uint8_t {
    Direct = 0, // global directional (sun/moon) light
    Ambient = 1,
    SkyTop = 2,
    SkyMiddle = 3,
    SkyBand1 = 4,
    SkyBand2 = 5,
    SkySmog = 6, // horizon haze
    Fog = 7,
    Shadow = 8,
    Sun = 9,
    SunHalo = 10,
    CloudEmissive = 11,
    CloudLayer1Ambient = 12,
    CloudLayer2Ambient = 13,
    OceanClose = 14,
    OceanFar = 15,
    RiverClose = 16,
    RiverFar = 17,
};
inline constexpr std::size_t kLightColorCount = 18;

// The terrain specular exponent the client hardcodes: c27.w in `Terrain_SetLightConstants`
// (0x007CFBE0), the float at 0x00A3FFF0 (0x41A00000 = 20.0). docs/re/lighting.md.
inline constexpr float kTerrainSpecularExponent = 20.0f;

// LightFloatBand slots (6 per parameter set).
enum class LightFloat : std::uint8_t {
    FogEnd = 0,         // stored in yards * 36
    FogStartScalar = 1, // fog start = end * scalar
    CloudDensity = 2,
    FogDensity = 3, // unconfirmed
    Unknown4 = 4,
    Unknown5 = 5,
};
inline constexpr std::size_t kLightFloatCount = 6;

// The client keeps four skybox id/opacity pairs in the DayNight light at +0x7C..+0x98. Slot 0 comes straight
// from LightParams (byte offset 8) with opacity 1; local lights add their own skybox to the first matching or
// empty slot with their blend weight (orig: FUN_007ED4C0 @ 0x007ED4C0). The optional params-slot override is
// separate at 0x00D38B5C/0x00D38B60 (docs/re/lighting.md, T-0110).
struct SkyboxSlot {
    std::uint32_t id = 0;
    float opacity = 0.0f;
};
inline constexpr std::size_t kSkyboxSlotCount = 4;

struct LightState {
    std::array<glm::vec3, kLightColorCount> colors{};
    float fogEnd = 500.0f;   // yards
    float fogStart = 125.0f; // yards
    float cloudDensity = 1.0f;
    // LightParams: river shallow/deep and ocean shallow/deep surface opacity.
    std::array<float, 4> waterAlpha{0.5f, 1.0f, 0.75f, 1.0f};
    float glow = 0.0f; // LightParams glow: strength of the full-screen glow (gx::Glow)
    std::array<SkyboxSlot, kSkyboxSlotCount> skyboxes{}; // LightSkybox id + opacity, slot 0 = main
    glm::vec3 sunDirection{0, 0, 1};                     // towards the sun disc (sky only)
    glm::vec3 moonDirection{0, 0, -1};                   // towards the moon
    glm::vec3 moon2Direction{0, 0, -1};                  // towards the second moon (moon02.blp)
    float sunSize = 1.0f, moonSize = 1.75f;              // sprite sizes at 12 units from the camera
    float moon2Size = 1.0f;                              // its own size band × 1.0, not g_moonSize
    glm::vec3 lightDirection{0, 0, 1};                   // towards the light that shades the world (lightDirection())

    [[nodiscard]] glm::vec3 color(LightColor c) const { return colors[static_cast<std::size_t>(c)]; }
};

// A fog that takes the place of the light's outdoor fog (orig: DayNight_OverrideFog @ 0x007ED870, read by
// DayNight_UpdateFog @ 0x007F16F0; ScreenEffect.dbc type 2 sets it, docs/re/lighting.md "Fog override").
struct FogOverride {
    glm::vec3 color{1.0f};
    float end = 150.0f;       // yards, clipped to the far plane
    float startScalar = 0.7f; // start = end * startScalar
};

// A LightSkybox.dbc row. The path is an M2 (the DBC still uses the 1.x `.mdx` suffix).
struct SkyboxDef {
    std::string model;
    std::uint32_t flags = 0;
};

// The client's skybox animation clock: frame = round(timeMs / 1440 * durationMs), rate = durationMs / 86400
// (orig: FUN_007ECF20 @ 0x007ECF20, constants at 0x009F9878 and 0x00A24884). Only flags bit 0 uses it.
struct SkyboxAnimation {
    std::uint32_t frame = 0;
    float rate = 0.0f;
};
[[nodiscard]] SkyboxAnimation skyboxAnimation(std::uint32_t durationMs, std::uint64_t timeMs);

class LightSystem {
public:
    static std::expected<LightSystem, std::string> load(const db::Database& db);

    // Map ID for a map directory name (Map.dbc), e.g. "Azeroth" -> 0.
    std::optional<std::uint32_t> mapId(std::string_view directory) const;

    // Light at a world position on `mapId` at `timeOfDay` in [0, 1) (0 = midnight): the lights around `position`
    // blended with their clear-weather params (slot 0). `weatherIntensity` (SMSG_WEATHER, the client's
    // *0x00D38B88) fades the map's default light's storm params (slot 2) into the clear one before the local lights
    // are blended (orig: DayNight_UpdateLight 0x007F3230 -> FUN_007EC220 0x007EC220). With `paramsSlot` (0..7; a
    // ScreenEffect row's, the ghost's 4) the colours, fog and cloud density come from the map's default light's
    // params in that slot instead, unblended, when it has a row there; the glow and the water stay the blended ones
    // (DayNight_SetLightParamsSlot's *0x00D38B58, docs/re/lighting.md "Light params slots").
    // `dayCount` is the client's day counter (*0x00D38B08), which drives the second moon's 1.7-day clock;
    // our world keeps 0 until a server day feed is modelled (T-0109).
    LightState evaluate(std::uint32_t mapId, const glm::dvec3& position, float timeOfDay,
                        std::optional<std::size_t> paramsSlot = std::nullopt, float weatherIntensity = 0.0f,
                        float dayCount = 0.0f) const;
    // One LightParams row's light at `timeOfDay` (0..1); nullopt when there is no such row.
    std::optional<LightState> params(std::uint32_t paramsId, float timeOfDay) const;
    // A LightSkybox.dbc row (model path and flags), nullopt for an id without a row.
    std::optional<SkyboxDef> skybox(std::uint32_t id) const;

private:
    struct Band {
        std::vector<std::uint32_t> times; // half-minutes, 0..2879
        std::vector<glm::vec3> colors;
        std::vector<float> values;
    };
    struct Params {
        std::array<Band, kLightColorCount> colors;
        std::array<Band, kLightFloatCount> floats;
        std::array<float, 4> waterAlpha{0.5f, 1.0f, 0.75f, 1.0f};
        float glow = 0.0f;
        std::uint32_t skyboxId = 0; // LightParams byte offset 8: LightSkybox.dbc id
    };
    struct Light {
        std::uint32_t id;
        glm::dvec3 position;                 // world coordinates
        double inner, outer;                 // yards
        std::array<std::uint32_t, 8> params; // LightParams ids: 0 clear weather, 1 underwater, .., 4 death
    };

    LightState evaluateParams(std::uint32_t paramsId, std::uint32_t halfMinutes) const;
    void accumulateSkyboxes(LightState& out, std::uint32_t defaultParams,
                            const std::vector<std::pair<std::uint32_t, float>>& locals,
                            std::uint32_t halfMinutes) const;

    std::unordered_map<std::uint32_t, std::vector<Light>> m_lights; // per map; default light (radius 0) included
    std::unordered_map<std::uint32_t, Params> m_params;
    std::unordered_map<std::uint32_t, SkyboxDef> m_skyboxes;
    std::unordered_map<std::string, std::uint32_t> m_mapIds; // lower-case directory -> id
};

// Where the sky draws the sun and the moons at a time of day (0..1), as the original computes them:
// directions from the camera and sprite sizes at 12 units. Only the sky uses these; the world is
// lit from lightDirection(), which is not the sun.
struct SkyBodies {
    glm::vec3 sun{0, 0, 1}, moon{0, 0, -1}, moon2{0, 0, -1};
    float sunSize = 1.0f, moonSize = 1.75f, moon2Size = 1.0f;
};
SkyBodies skyBodies(float timeOfDay, float dayCount = 0.0f);

// The second moon's position in its own 1.7-day cycle, from the client's fixed-point clock at
// 0x007EF3A1..0x007EF44C (orig: Sky_UpdateSunMoonPosition 0x007EECC0, `*0x00D38B08`/`*0x00D38E84`).
[[nodiscard]] float secondMoonPhase(float dayCount, float timeOfDay);

// Direction towards the world's directional light (terrain, models, WMO exteriors), unit length.
// It is not the sun: the light stays above the horizon all day, always from the north-west
// (azimuth 225°), and only its elevation moves, between about 37° (00:00, 12:00) and 20° (06:00,
// 18:00). Matches the original exactly, including its cubic cosine (docs/re/lighting.md).
glm::vec3 lightDirection(float timeOfDay);

// A directional light as the client's CGxLight keeps one: the direction it shines in (not towards it), its
// ambient and its diffuse colour (colour times intensity).
struct GxDirectionalLight {
    glm::vec3 direction{0.0f, 0.0f, -1.0f};
    glm::vec3 ambient{0.0f};
    glm::vec3 diffuse{0.0f};
};

// A point light as the client's CGxLight keeps one for the scene's nearest four: a world position and its diffuse
// colour times intensity (its ambient and specular are zero, FUN_008353D0). The glue backgrounds' M2 lights are
// sampled from their tracks every frame (CM2Model_AnimateBones 0x0082F0F0); docs/re/lighting.md.
struct GxPointLight {
    glm::vec3 position{0.0f};
    glm::vec3 color{0.0f};
};

// The client's fixed D3D attenuation for glue-model point lights: 1 / (0.7 * d + 0.03 * d * d).
// wowdev.wiki/M2 "Lights" and the constants at 0x009E2EC0/0x009F23C8 (FUN_008353D0).
constexpr float kPointLightLinearAttenuation = 0.7f;
constexpr float kPointLightQuadraticAttenuation = 0.03f;

[[nodiscard]] constexpr float pointLightAttenuation(float distance) {
    return kPointLightLinearAttenuation * distance + kPointLightQuadraticAttenuation * distance * distance;
}

// What a model is lit with: one direction (towards the light, as LightState::lightDirection), the direct
// colour along it and the ambient.
struct ModelLight {
    glm::vec3 towards{0.0f, 0.0f, 1.0f};
    glm::vec3 direct{0.0f};
    glm::vec3 ambient{0.0f};
};

// Directional lights merged into one, as the client's light set does (orig: CGxLightSet_AddLight 0x00834F60 with
// 0x00834DC0, finalised by 0x00835280): the ambients add up; the direction is the lights' directions weighted by
// their diffuse luminance (0.2127 r + 0.7152 g + 0.0722 b; straight down when that sums to nothing); with f the
// diffuse colours projected on it (sum of diffuse * dot(direction, merged)) and S their sum, the direct colour is
// 1.25 f - 0.25 S and 0.25 (S - f) goes to the ambient. docs/re/lighting.md "Merged lights".
ModelLight mergeDirectionalLights(std::span<const GxDirectionalLight> lights);

// A WMO doodad's entity casts its own link ray from its placement + 1.5 yards (0x00A41B18 in CMapEntity_LinkColor
// 0x007C1C40, doodad entity vtable 0x00A40318 +0xC). Game objects start theirs from the box top instead (0x007C2E70).
inline glm::dvec3 doodadLinkStart(const glm::dvec3& position) { return {position.x, position.y, position.z + 1.5}; }

// A game object standing on an interior WMO group is lit with that group's vertex colour under it, not the zone light
// (docs/re/lighting.md "Game objects indoors"). The triangle its link ray met: corners (model space), their MOCV
// colours (BGRA) and the triangle's MOPY flags.
struct WmoTriangleColors {
    std::array<glm::vec3, 3> corners{};
    std::array<std::uint32_t, 3> colors{};
    std::uint8_t faceFlags = 0;
};
// The colour there (BGRA) and whether it fades towards the outdoor light by its alpha (MOPY 0x01).
struct EntityColor {
    std::uint32_t bgra = 0;
    bool blendOutdoor = false;
};
// orig: 0x007C7FE0: the corners' colours by fixed-point barycentrics (1/256) of `point` in the plane of the normal's
// largest axis, doubled, plus MOHD's ambient when MOHD flags 0x2 (`addAmbient`), each channel at most 255; the alpha
// is the interpolated one.
EntityColor wmoColorAt(const WmoTriangleColors& triangle, const glm::vec3& point, std::uint32_t rootAmbient,
                       bool addAmbient);
// orig: 0x007C1AD0 splits the colour into a diffuse raised to a largest channel of at least 168 and an ambient
// lowered to one of at most 96; MOPY 0x01 fades both towards the outdoor light's (`outdoor`, as the client's bytes)
// by the alpha (0x007C1C40 with 0x006ACC50); 0x007C1150 lights the model with them from a fixed direction.
ModelLight interiorEntityLight(EntityColor color, const ModelLight& outdoor);

} // namespace ow::world
