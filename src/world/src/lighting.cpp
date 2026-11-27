#include "ow/world/lighting.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <utility>

namespace ow::world {
namespace {

constexpr double kMapHalf = 32.0 * 1600.0 / 3.0; // 17066.67: centre of the 64x64 tile grid
constexpr double kUnitsPerYard = 36.0;           // Light.dbc and LightFloatBand distances
constexpr std::uint32_t kDayHalfMinutes = 2880;

// The second moon's clock (Sky_UpdateSunMoonPosition 0x007EECC0, raw disasm 0x007EF3A1..0x007EF44C).
// The client turns days and the time of day into 16.16 fixed-point ticks: *0x009EBE2C = 65536.0,
// then a x87 FISTP of (ticks - 0.5) rounds to the nearest integer. Its period is *0x00D38E84,
// set by Sky_Init 0x007F2790 from the float 1.7 at 0x00A241A0.
constexpr float kSkyClockTicksPerDay = 65536.0f;
constexpr float kSkyClockTickScale = 1.0f / kSkyClockTicksPerDay; // *0x00A41C5C = 1/65536
constexpr float kSecondMoonPeriod = 1.7f;

// Band record: ID, key count, 16 times, 16 values (u32 colour 0xRRGGBB or float).
constexpr std::size_t kBandCountOffset = db::schema::LightIntBand::kCount;
constexpr std::size_t kBandTimesOffset = db::schema::LightIntBand::kTimes;
constexpr std::size_t kBandValuesOffset = db::schema::LightIntBand::kValues;
static_assert(kBandCountOffset == db::schema::LightFloatBand::kCount &&
              kBandTimesOffset == db::schema::LightFloatBand::kTimes &&
              kBandValuesOffset == db::schema::LightFloatBand::kValues);

glm::vec3 unpackColor(std::uint32_t c) { return glm::vec3((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF) / 255.0f; }

// The client stores each band colour as a CImVector byte. Its weather fade (CImVector_Fade 0x006ACC50) works on
// those bytes, so convert back and round the same way as its x87 fistp before blending.
std::uint8_t colorByte(float c) {
    return static_cast<std::uint8_t>(std::clamp(std::nearbyint(c * 255.0f), 0.0f, 255.0f));
}

// orig: CImVector_Fade @ 0x006ACC50: each rgb byte += ((to - from) * alpha) >> 8; alpha 255 copies `to` exactly.
std::uint8_t fadeColorByte(std::uint8_t from, std::uint8_t to, int alpha) {
    if (alpha >= 255) {
        return to;
    }
    const int delta = (static_cast<int>(to) - static_cast<int>(from)) * alpha;
    return static_cast<std::uint8_t>((static_cast<int>(from) + (delta >> 8)) & 0xFF);
}

// orig: FUN_007EC220 @ 0x007EC220, applied to the default light's share before the local lights are added. The
// colours go through CImVector_Fade's byte operation; fog/scalar, glow and water alpha use a float mix. The fade
// never touches +8 (SkyTop) and cloud density (+0x5C) is not part of the call at all.
void fadeWeather(LightState& out, const LightState& clear, const LightState& storm, float weight, int alpha) {
    for (std::size_t b = 0; b < kLightColorCount; ++b) {
        if (b == std::to_underlying(LightColor::SkyTop)) {
            continue; // no CImVector_Fade call for +8 in 0x007EC220's disassembly
        }
        for (int c = 0; c < 3; ++c) {
            const auto from = colorByte(clear.colors[b][c]);
            const auto to = colorByte(storm.colors[b][c]);
            out.colors[b][c] +=
                (static_cast<float>(fadeColorByte(from, to, alpha)) - static_cast<float>(from)) / 255.0f * weight;
        }
    }
    const float t = static_cast<float>(alpha) / 255.0f * weight;
    out.fogEnd += (storm.fogEnd - clear.fogEnd) * t;
    out.fogStart += (storm.fogStart - clear.fogStart) * t;
    out.glow += (storm.glow - clear.glow) * t;
    for (std::size_t k = 0; k < out.waterAlpha.size(); ++k) {
        out.waterAlpha[k] += (storm.waterAlpha[k] - clear.waterAlpha[k]) * t;
    }
}

// orig: FUN_007ED4C0 @ 0x007ED4C0's tail: a local light's skybox goes into the first slot with the same id,
// or the first empty one, and its opacity accumulates up to 1. A zero id is not a skybox.
void addSkybox(LightState& out, std::uint32_t id, float weight) {
    if (id == 0 || weight <= 0.0f) {
        return;
    }
    for (auto& slot : out.skyboxes) {
        if (slot.id == id) {
            slot.opacity = std::min(1.0f, slot.opacity + weight);
            return;
        }
        if (slot.id == 0) {
            slot.id = id;
            slot.opacity = std::min(1.0f, weight);
            return;
        }
    }
}

// Keyframe interpolation over a circular day. Returns {index a, index b, t}.
struct Lerp {
    std::size_t a = 0, b = 0;
    float t = 0;
};
Lerp keyframes(const std::vector<std::uint32_t>& times, std::uint32_t now) {
    const std::size_t n = times.size();
    if (n <= 1) {
        return {};
    }
    std::size_t next = 0;
    while (next < n && times[next] <= now) {
        ++next;
    }
    const std::size_t a = (next + n - 1) % n;
    const std::size_t b = next % n;
    const std::uint32_t ta = times[a];
    const std::uint32_t tb = times[b];
    const std::uint32_t span = (tb + kDayHalfMinutes - ta) % kDayHalfMinutes;
    const std::uint32_t into = (now + kDayHalfMinutes - ta) % kDayHalfMinutes;
    return {.a = a, .b = b, .t = span == 0 ? 0.0f : static_cast<float>(into) / static_cast<float>(span)};
}

// The x87 store at 0x007EF3BE/0x007EF3DC/0x007EF41D: round(ticks - 0.5) to an i32, read back as u32.
std::uint32_t skyClockTicks(float value) {
    const float shifted = value * kSkyClockTicksPerDay - 0.5f;
    return static_cast<std::uint32_t>(static_cast<std::int64_t>(std::nearbyint(shifted)));
}

} // namespace

SkyboxAnimation skyboxAnimation(std::uint32_t durationMs, std::uint64_t timeMs) {
    // orig: FUN_007ECF20 @ 0x007ECF20: ROUND(timeMs * *0x009F9878 * duration), with *0x009F9878 = 1/1440,
    // then CM2Model_SetAnimation(..., frame, *0x00A24884 * duration, 1, 1) with *0x00A24884 = 1/86400.
    constexpr double kFramePerMs = 1.0 / 1440.0;
    constexpr double kRateScale = 1.0 / 86400.0;
    const double frame = std::round(static_cast<double>(timeMs) * kFramePerMs * static_cast<double>(durationMs));
    return {
        .frame = static_cast<std::uint32_t>(frame),
        .rate = static_cast<float>(static_cast<double>(durationMs) * kRateScale),
    };
}

namespace {

// The client's cheap cosine (0x007EEA90): a = x·π with f = x − floor(x), cos ≈ 1 − 6f² + 4f³, negated
// for odd whole parts. Its error is up to ~2%; it is reproduced because it sets the light's angle.
float clientCos(float angle) {
    constexpr float kInvPi = 0.31830987f; // NOLINT(modernize-use-std-numbers) exact client bits (0x00A1E8D4)
    // The split (0x005FE800) is floor-based: f in [0, 1) also for negative angles.
    const float x = angle * kInvPi;
    const float whole = std::floor(x);
    const float f = x - whole;
    const float c = 1.0f - (6.0f - 4.0f * f) * f * f;
    return (static_cast<std::int64_t>(whole) & 1) != 0 ? -c : c;
}

// A keyframe table the way LightBand_Interpolate (0x007ED3B0) reads it: linear between keys,
// wrapping from the last key to the first across midnight.
struct Key {
    float time, value;
};
float sampleDay(std::span<const Key> keys, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    std::size_t next = 0;
    while (next < keys.size() && keys[next].time <= t) {
        ++next;
    }
    const std::size_t a = (next + keys.size() - 1) % keys.size();
    const std::size_t b = next % keys.size();
    float span = keys[b].time - keys[a].time;
    if (span < 0.0f) {
        span += 1.0f;
    }
    float into = t - keys[a].time;
    if (into < 0.0f) {
        into += 1.0f;
    }
    return span > 1e-6f ? keys[a].value + (keys[b].value - keys[a].value) * (into / span) : keys[a].value;
}

// (cos θ sin φ, sin θ sin φ, cos φ) with the client's cosine: the shape both the light direction
// and the sky bodies use.
glm::vec3 spherical(float phi, float theta) {
    constexpr float kHalfPi = std::numbers::pi_v<float> / 2.0f;
    const float sinPhi = clientCos(phi - kHalfPi);
    return {clientCos(theta) * sinPhi, sinPhi * clientCos(theta - kHalfPi), clientCos(phi)};
}

} // namespace

// orig: Sky_UpdateSunMoonPosition 0x007EECC0 (docs/re/lighting.md "Sun and moon"), the clock at
// 0x007EF3A1..0x007EF44C: elapsed ticks in the current period, divided by the period. The elapsed
// ticks are the day counter's plus today's, minus the ticks at the start of the current period;
// like the client the subtraction is on wrapping 32-bit fixed-point values.
float secondMoonPhase(float dayCount, float timeOfDay) {
    const std::uint32_t total = skyClockTicks(dayCount) + skyClockTicks(timeOfDay);
    const double cycles = std::floor((static_cast<double>(dayCount) + static_cast<double>(timeOfDay)) /
                                     static_cast<double>(kSecondMoonPeriod));
    const std::uint32_t periodStart =
        skyClockTicks(static_cast<float>(cycles * static_cast<double>(kSecondMoonPeriod)));
    const std::uint32_t elapsed = periodStart <= total ? total - periodStart : 0;
    return static_cast<float>(elapsed) * kSkyClockTickScale / kSecondMoonPeriod;
}

// orig: Sky_UpdateSunMoonPosition 0x007EECC0 (docs/re/lighting.md "Sun and moon"): keyframed polar
// angles, a fixed azimuth of 45° (north-west), positions 12 units from the camera.
SkyBodies skyBodies(float t, float dayCount) {
    static constexpr auto kSunPhi = std::to_array<Key>({
        {.time = 0.2291667f, .value = 1.7453293f},
        {.time = 0.4965278f, .value = 0.0872665f},
        {.time = 0.5f, .value = 0.0872665f},
        {.time = 0.5034722f, .value = 0.0872665f},
        {.time = 0.8958333f, .value = 1.7453293f},
    });
    static constexpr auto kMoonPhi = std::to_array<Key>({
        {.time = 0.0f, .value = 0.6108652f},
        {.time = 0.0034722f, .value = 0.6108652f},
        {.time = 0.1666667f, .value = 1.7453293f},
        {.time = 0.9166667f, .value = 1.7453293f},
        {.time = 0.9965278f, .value = 0.6108652f},
    });
    static constexpr auto kMoonSizeKeys = std::to_array<Key>({
        {.time = 0.0416667f, .value = 1.0f},
        {.time = 0.1666667f, .value = 1.5f},
        {.time = 0.9166667f, .value = 1.5f},
        {.time = 0.9993056f, .value = 1.0f},
    });
    // Second moon: same phi table at 0x00D39160 and the same size table at 0x00D39108, but its own
    // azimuth table 0x00D39148 (135/150/165 degrees) and size multiplier 0x00D38E80 = 1.0.
    static constexpr auto kMoon2Theta = std::to_array<Key>({
        {.time = 0.0f, .value = 2.3561945f},
        {.time = 0.1666667f, .value = 2.6179938f},
        {.time = 0.9166667f, .value = 2.8797934f},
    });
    constexpr float kTheta = 0.7853982f;         // 0x009EA28C, every key of both azimuth tables
    constexpr float kSunSize = 1.0f;             // g_sunSize, Sky_Init 0x007F2790
    constexpr float kMoonSize = 1.75f;           // g_moonSize (0x00A1EA74)
    constexpr float kMoon2SizeMultiplier = 1.0f; // *0x00D38E80, Sky_Init 0x007F2790
    SkyBodies b;
    b.sun = glm::normalize(spherical(sampleDay(kSunPhi, t), kTheta));
    b.moon = glm::normalize(spherical(sampleDay(kMoonPhi, t), kTheta));
    b.sunSize = kSunSize;
    b.moonSize = kMoonSize * sampleDay(kMoonSizeKeys, t);
    const float phase = secondMoonPhase(dayCount, t);
    b.moon2 = glm::normalize(spherical(sampleDay(kMoonPhi, phase), sampleDay(kMoon2Theta, phase)));
    b.moon2Size = kMoon2SizeMultiplier * sampleDay(kMoonSizeKeys, phase);
    return b;
}

// orig: FUN_007EEA90 (DayNight light direction, see docs/re/lighting.md). The polar angle phi is
// keyframed over the day, linearly and wrapping at midnight; the azimuth theta is the same at
// every key. The client stores the direction the light travels, (cos θ sin φ, sin θ sin φ, cos φ);
// this returns the opposite, towards the light.
glm::vec3 lightDirection(float t) {
    static constexpr auto kPhi = std::to_array<Key>({
        {.time = 0.0f, .value = 2.2165682f},
        {.time = 0.25f, .value = 1.9198623f},
        {.time = 0.5f, .value = 2.2165682f},
        {.time = 0.75f, .value = 1.9198623f},
    });                                  // 0x00A41C4C/0x00A41C48
    constexpr float kTheta = 3.9269910f; // 0x00A41C44
    return -glm::normalize(spherical(sampleDay(kPhi, t), kTheta));
}

std::expected<LightSystem, std::string> LightSystem::load(const db::Database& db) {
    auto t = db.tables<db::schema::Light, db::schema::LightParams, db::schema::LightIntBand, db::schema::LightFloatBand,
                       db::schema::Map, db::schema::LightSkybox>();
    if (!t) {
        return std::unexpected(t.error());
    }
    const auto& [lights, params, ints, floats, maps, skyboxes] = *t;

    LightSystem sys;
    for (auto const row : maps) {
        sys.m_mapIds[core::toLowerAscii(row.getString(db::schema::Map::kDirectory))] =
            row.getUInt32(db::schema::Map::kId);
    }

    using L = db::schema::Light;
    for (auto const row : lights) {
        Light l{};
        l.id = row.getUInt32(L::kId);
        // Placement space (x, y = up, z) in 1/36 yards, like ADT placements.
        const double px = row.getFloat(L::kX) / kUnitsPerYard;
        const double py = row.getFloat(L::kY) / kUnitsPerYard;
        const double pz = row.getFloat(L::kZ) / kUnitsPerYard;
        l.position = {kMapHalf - pz, kMapHalf - px, py};
        l.inner = row.getFloat(L::kFalloffStart) / kUnitsPerYard;
        l.outer = row.getFloat(L::kFalloffEnd) / kUnitsPerYard;
        for (std::size_t k = 0; k < l.params.size(); ++k) {
            l.params[k] = row.getUInt32(L::kParamStandard0 + static_cast<std::uint32_t>(k * 4));
        }
        sys.m_lights[row.getUInt32(L::kContinentId)].push_back(l);
    }

    for (auto const row : params) {
        const std::uint32_t id = row.getUInt32(db::schema::LightParams::kId);
        Params p;
        for (std::size_t b = 0; b < kLightColorCount; ++b) {
            auto rec = ints.find(id * kLightColorCount - (kLightColorCount - 1) + static_cast<std::uint32_t>(b));
            if (!rec) {
                continue;
            }
            const auto n = std::min<std::uint32_t>(rec->getUInt32(kBandCountOffset), 16);
            for (std::size_t k = 0; k < n; ++k) {
                p.colors[b].times.push_back(rec->getUInt32(kBandTimesOffset + k * 4));
                p.colors[b].colors.push_back(unpackColor(rec->getUInt32(kBandValuesOffset + k * 4)));
            }
        }
        for (std::size_t b = 0; b < kLightFloatCount; ++b) {
            auto rec = floats.find(id * kLightFloatCount - (kLightFloatCount - 1) + static_cast<std::uint32_t>(b));
            if (!rec) {
                continue;
            }
            const auto n = std::min<std::uint32_t>(rec->getUInt32(kBandCountOffset), 16);
            for (std::size_t k = 0; k < n; ++k) {
                p.floats[b].times.push_back(rec->getUInt32(kBandTimesOffset + k * 4));
                p.floats[b].values.push_back(rec->getFloat(kBandValuesOffset + k * 4));
            }
        }
        using P = db::schema::LightParams;
        p.waterAlpha = {
            row.getFloat(P::kWaterShallowAlpha),
            row.getFloat(P::kWaterDeepAlpha),
            row.getFloat(P::kOceanShallowAlpha),
            row.getFloat(P::kOceanDeepAlpha),
        };
        p.glow = row.getFloat(P::kGlow);
        p.skyboxId = row.getUInt32(P::kLightSkyboxId);
        sys.m_params.emplace(id, std::move(p));
    }

    using S = db::schema::LightSkybox;
    for (auto const row : skyboxes) {
        sys.m_skyboxes.emplace(row.getUInt32(S::kId), SkyboxDef{
                                                          .model = std::string(row.getString(S::kModelPath)),
                                                          .flags = row.getUInt32(S::kFlags),
                                                      });
    }
    log::debug("lighting: {} lights, {} parameter sets, {} skyboxes", lights.size(), sys.m_params.size(),
               sys.m_skyboxes.size());
    return sys;
}

std::optional<std::uint32_t> LightSystem::mapId(std::string_view directory) const {
    auto const it = m_mapIds.find(core::toLowerAscii(directory));
    if (it == m_mapIds.end()) {
        return std::nullopt;
    }
    return it->second;
}

LightState LightSystem::evaluateParams(std::uint32_t paramsId, std::uint32_t halfMinutes) const {
    LightState s;
    auto const it = m_params.find(paramsId);
    if (it == m_params.end()) {
        return s;
    }
    const auto& p = it->second;
    for (std::size_t b = 0; b < kLightColorCount; ++b) {
        const auto& band = p.colors[b];
        if (band.colors.empty()) {
            continue;
        }
        const auto l = keyframes(band.times, halfMinutes);
        s.colors[b] = glm::mix(band.colors[l.a], band.colors[l.b], l.t);
    }
    auto const value = [&](LightFloat f, float fallback) {
        const auto& band = p.floats[static_cast<std::size_t>(f)];
        if (band.values.empty()) {
            return fallback;
        }
        const auto l = keyframes(band.times, halfMinutes);
        return std::lerp(band.values[l.a], band.values[l.b], l.t);
    };
    s.fogEnd = value(LightFloat::FogEnd, 18000.0f) / static_cast<float>(kUnitsPerYard);
    // orig: LightParams_Evaluate 0x007EBFF0 clamps the start scalar to [0, 1] (FUN_007ECD80 0x007ECD80 then uses
    // the clamped scalar for its specular fog). Params 10's -0.5 becomes a start of 0, not a negative distance.
    s.fogStart = s.fogEnd * std::clamp(value(LightFloat::FogStartScalar, 0.25f), 0.0f, 1.0f);
    s.cloudDensity = value(LightFloat::CloudDensity, 1.0f);
    s.waterAlpha = p.waterAlpha;
    s.glow = p.glow;
    // orig: LightParams_Evaluate 0x007EBFF0 copies row +8 to out +0x7C and writes 1.0f at +0x80.
    s.skyboxes[0] = {.id = p.skyboxId, .opacity = p.skyboxId != 0 ? 1.0f : 0.0f};
    return s;
}

std::optional<LightState> LightSystem::params(std::uint32_t paramsId, float timeOfDay) const {
    if (!m_params.contains(paramsId)) {
        return std::nullopt;
    }
    const auto now = static_cast<std::uint32_t>(std::fmod(std::fmod(timeOfDay, 1.0f) + 1.0f, 1.0f) * kDayHalfMinutes) %
                     kDayHalfMinutes;
    return evaluateParams(paramsId, now);
}

std::optional<SkyboxDef> LightSystem::skybox(std::uint32_t id) const {
    auto const it = m_skyboxes.find(id);
    if (it == m_skyboxes.end()) {
        return std::nullopt;
    }
    return it->second;
}

// orig: DayNight_UpdateLight 0x007F3230 keeps the map default's LightParams skybox in slot 0 and FUN_007ED4C0
// @ 0x007ED4C0 adds each local light's id to a matching or empty slot with its weight (capped at 1).
void LightSystem::accumulateSkyboxes(LightState& out, std::uint32_t defaultParams,
                                     const std::vector<std::pair<std::uint32_t, float>>& locals,
                                     std::uint32_t halfMinutes) const {
    out.skyboxes = evaluateParams(defaultParams, halfMinutes).skyboxes;
    for (const auto& [params, w] : locals) {
        const auto s = evaluateParams(params, halfMinutes);
        addSkybox(out, s.skyboxes[0].id, w);
    }
}

LightState LightSystem::evaluate(std::uint32_t mapId, const glm::dvec3& position, float timeOfDay,
                                 std::optional<std::size_t> paramsSlot, float weatherIntensity, float dayCount) const {
    const auto now = static_cast<std::uint32_t>(std::fmod(std::fmod(timeOfDay, 1.0f) + 1.0f, 1.0f) * kDayHalfMinutes) %
                     kDayHalfMinutes;
    auto const it = m_lights.find(mapId);
    std::uint32_t defaultParams = 12; // Azeroth's default, if a map has none
    const Light* defaultLight = nullptr;
    // Weighted local lights: full weight inside the inner radius, fading to 0 at the outer one.
    std::vector<std::pair<std::uint32_t, float>> weighted;
    std::vector<std::pair<std::uint32_t, float>> localWeights; // same order, for the skybox slots
    float total = 0;
    if (it != m_lights.end()) {
        for (const auto& l : it->second) {
            if (l.outer <= 0.0) {
                defaultParams = l.params[0];
                defaultLight = &l;
                continue;
            }
            const double d = glm::length(position - l.position);
            if (d >= l.outer) {
                continue;
            }
            float w = d <= l.inner ? 1.0f : static_cast<float>((l.outer - d) / (l.outer - l.inner));
            w = std::min(w, 1.0f - total);
            if (w <= 0) {
                continue;
            }
            weighted.emplace_back(l.params[0], w);
            localWeights.emplace_back(l.params[0], w);
            total += w;
        }
    }
    const float defaultWeight = 1.0f - total;
    if (defaultWeight > 0.0f) {
        weighted.emplace_back(defaultParams, defaultWeight);
    }

    LightState out;
    out.colors.fill(glm::vec3(0));
    out.fogEnd = out.fogStart = out.cloudDensity = 0;
    out.waterAlpha.fill(0.0f);
    for (const auto& [params, w] : weighted) {
        const auto s = evaluateParams(params, now);
        for (std::size_t b = 0; b < kLightColorCount; ++b) {
            out.colors[b] += s.colors[b] * w;
        }
        out.fogEnd += s.fogEnd * w;
        out.fogStart += s.fogStart * w;
        out.cloudDensity += s.cloudDensity * w;
        for (std::size_t k = 0; k < out.waterAlpha.size(); ++k) {
            out.waterAlpha[k] += s.waterAlpha[k] * w;
        }
        out.glow += s.glow * w;
    }
    // The default's LightParams skybox stays in slot 0 even where local lights cover the point.
    accumulateSkyboxes(out, defaultParams, localWeights, now);
    // orig: DayNight_UpdateLight 0x007F3230 evaluates the default light (*0x00D3900C[0]) in slot 0, then while
    // *0x00D38B88 > 0 re-evaluates it in slot 2 and fades it in with FUN_007EC220 before 0x007F1360 adds the local
    // lights. Only the default's share changes; a fully covered point has no weather contribution.
    const int weatherAlpha = static_cast<int>(std::nearbyint(std::clamp(weatherIntensity, 0.0f, 1.0f) * 255.0f)) & 0xFF;
    if (weatherAlpha != 0 && defaultWeight > 0.0f && defaultLight != nullptr &&
        m_params.contains(defaultLight->params[2])) {
        fadeWeather(out, evaluateParams(defaultParams, now), evaluateParams(defaultLight->params[2], now),
                    defaultWeight, weatherAlpha);
    }
    // orig: 0x007F3230 evaluates the default light's (*0x00D3900C[0]) params in slot *0x00D38B58 straight into the
    // DayNight state and copies back from the blended result only the glow (+0x58), the water alphas (+0x6C..+0x78)
    // and what follows them (skybox, cloud type: not modelled here). A slot without a LightParams row changes
    // nothing. The slot's own LightSkybox replaces the evaluated one, as in FUN_007F30C0's main instance.
    if (paramsSlot && *paramsSlot < 8 && defaultLight != nullptr &&
        m_params.contains(defaultLight->params[*paramsSlot])) {
        const auto s = evaluateParams(defaultLight->params[*paramsSlot], now);
        out.colors = s.colors;
        out.fogEnd = s.fogEnd;
        out.fogStart = s.fogStart;
        out.cloudDensity = s.cloudDensity;
        // The slot's own LightSkybox replaces the evaluated one (DayNight_UpdateLight 0x007F3552..0x007F3568).
        out.skyboxes[0] = s.skyboxes[0];
    }
    const auto bodies = skyBodies(timeOfDay, dayCount);
    out.sunDirection = bodies.sun;
    out.moonDirection = bodies.moon;
    out.moon2Direction = bodies.moon2;
    out.sunSize = bodies.sunSize;
    out.moonSize = bodies.moonSize;
    out.moon2Size = bodies.moon2Size;
    out.lightDirection = lightDirection(timeOfDay);
    return out;
}

ModelLight mergeDirectionalLights(std::span<const GxDirectionalLight> lights) {
    // orig: 0x00834DC0's luminance weights (0x00A45634..0x00A4563C), 0x00835280's 1e-5, 1.25 and 0.25.
    constexpr glm::vec3 kLuminance(0.212671f, 0.71516f, 0.072169f);
    constexpr float kMinLengthSq = 1.0e-5f;
    constexpr float kDirect = 1.25f;
    constexpr float kSpill = 0.25f;
    glm::vec3 ambient(0.0f);
    glm::vec3 weighted(0.0f);
    glm::vec3 sum(0.0f);
    glm::mat3 byChannel(0.0f); // row c: the sum of diffuse[c] * direction
    for (const auto& light : lights) {
        ambient += light.ambient;
        weighted += glm::dot(light.diffuse, kLuminance) * light.direction;
        sum += light.diffuse;
        for (int c = 0; c < 3; ++c) {
            byChannel[c] += light.diffuse[c] * light.direction;
        }
    }
    const glm::vec3 merged =
        glm::dot(weighted, weighted) <= kMinLengthSq ? glm::vec3(0.0f, 0.0f, -1.0f) : glm::normalize(weighted);
    const glm::vec3 projected(glm::dot(byChannel[0], merged), glm::dot(byChannel[1], merged),
                              glm::dot(byChannel[2], merged));
    return ModelLight{
        .towards = -merged,
        .direct = projected * kDirect - sum * kSpill,
        .ambient = ambient + (sum - projected) * kSpill,
    };
}

namespace {

// A colour's byte k (BGRA: 0 blue, 1 green, 2 red, 3 alpha).
constexpr std::uint32_t channel(std::uint32_t bgra, int k) { return (bgra >> (8 * k)) & 0xFFu; }
constexpr std::uint32_t withChannel(std::uint32_t bgra, int k, std::uint32_t value) {
    return (bgra & ~(0xFFu << (8 * k))) | ((value & 0xFFu) << (8 * k));
}

// The client's x87 rounding of (v - 0.5): to nearest, ties to even (ROUND(v * 256 - 0.5) and the like).
int roundDown(float v) { return static_cast<int>(std::nearbyint(v - 0.5f)); }

glm::vec3 rgbOf(std::uint32_t bgra) {
    return glm::vec3(static_cast<float>(channel(bgra, 2)), static_cast<float>(channel(bgra, 1)),
                     static_cast<float>(channel(bgra, 0))) /
           255.0f;
}

// A light colour as the client's DayNight keeps it, one byte per channel (BGRA, alpha 0).
std::uint32_t bgraOf(const glm::vec3& rgb) {
    // The client truncates v * 255 + 0.5 (ties up), not round-to-even.
    const auto byte = [](float v) {
        return static_cast<std::uint32_t>(std::floor(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f));
    };
    return byte(rgb.b) | (byte(rgb.g) << 8) | (byte(rgb.r) << 16);
}

// orig: 0x006ACC50: each colour channel moved towards `to` by alpha / 256 (all the way at 255), the alpha kept.
std::uint32_t fadeTowards(std::uint32_t from, std::uint32_t to, std::uint32_t alpha) {
    if (alpha == 0xFF) {
        return (from & 0xFF000000u) | (to & 0x00FFFFFFu);
    }
    std::uint32_t out = from;
    for (int k = 0; k < 3; ++k) {
        const auto c = static_cast<int>(channel(from, k));
        const int step = ((static_cast<int>(channel(to, k)) - c) * static_cast<int>(alpha)) >> 8;
        out = withChannel(out, k, static_cast<std::uint32_t>(c + step));
    }
    return out;
}

} // namespace

EntityColor wmoColorAt(const WmoTriangleColors& triangle, const glm::vec3& point, std::uint32_t rootAmbient,
                       bool addAmbient) {
    const auto& [a, b, c] = triangle.corners;
    // orig: 0x009829B0 on the face normal: the axis it is largest along (z on a tie), and the plane across it
    // (table 0x00D2DC00: (y, z), (z, x), (x, y)).
    const glm::vec3 n = glm::abs(glm::cross(b - a, c - a));
    int axis = 2;
    if (n.x <= n.y) {
        if (n.z < n.y) {
            axis = 1;
        }
    } else if (n.z < n.x) {
        axis = 0;
    }
    constexpr std::array<std::array<int, 2>, 3> kPlane{{{1, 2}, {2, 0}, {0, 1}}};
    const auto [u, v] = kPlane.at(static_cast<std::size_t>(axis));
    const float e1u = b[u] - a[u];
    const float e1v = b[v] - a[v];
    const float e2u = c[u] - a[u];
    const float e2v = c[v] - a[v];
    const float pu = point[u] - a[u];
    const float pv = point[v] - a[v];
    const float det = e2v * e1u - e1v * e2u;
    if (det == 0.0f) {
        // A degenerate triangle: the client divides by zero here; take the first corner's colour.
        return EntityColor{.bgra = triangle.colors[0], .blendOutdoor = (triangle.faceFlags & 0x01) != 0};
    }
    const float inv = 1.0f / det;
    constexpr float kOne = 256.0f;
    int wb = roundDown((e2v * pu - pv * e2u) * inv * kOne);
    int wc = roundDown((pv * e1u - e1v * pu) * inv * kOne);
    int wa = 256 - wc - wb;
    // A point outside the triangle: a negative weight is shared out over the other two (each denominator is above
    // 256 then, never zero).
    if (wb < 0) {
        const int k = (wc * wb) / (wc + wa);
        wc += k;
        wa += wb - k;
        wb = 0;
    }
    if (wc < 0) {
        const int k = (wc * wb) / (wa + wb);
        wb += k;
        wa += wc - k;
        wc = 0;
    }
    if (wa < 0) {
        // wb and wc are non-negative here and wa = 256 - wb - wc, so their sum is above 256, never zero.
        const int sum = wc + wb;
        if (sum == 0) {
            return EntityColor{.bgra = triangle.colors[0], .blendOutdoor = (triangle.faceFlags & 0x01) != 0};
        }
        const int k = (wa * wb) / sum;
        wc += wa - k;
        wb += k;
        wa = 0;
    }
    std::uint32_t out = 0;
    for (int k = 0; k < 4; ++k) {
        const auto mixed = (channel(triangle.colors[1], k) * static_cast<std::uint32_t>(wb) +
                            channel(triangle.colors[0], k) * static_cast<std::uint32_t>(wa) +
                            channel(triangle.colors[2], k) * static_cast<std::uint32_t>(wc)) >>
                           8;
        out = withChannel(out, k, mixed);
    }
    for (int k = 0; k < 3; ++k) {
        std::uint32_t lit = channel(out, k) * 2 + (addAmbient ? channel(rootAmbient, k) : 0);
        out = withChannel(out, k, std::min(lit, 0xFFu));
    }
    return EntityColor{.bgra = out, .blendOutdoor = (triangle.faceFlags & 0x01) != 0};
}

ModelLight interiorEntityLight(EntityColor color, const ModelLight& outdoor) {
    // orig: 0x007C1AD0 with 168 and 96 (0x007C1C40).
    constexpr std::uint32_t kDiffuseFloor = 0xA8;
    constexpr std::uint32_t kAmbientCeiling = 0x60;
    const std::uint32_t c = color.bgra;
    std::uint32_t largest = std::max({channel(c, 0), channel(c, 1), channel(c, 2)});
    if (largest == 0) {
        largest = 1;
    }
    // The diffuse: the colour's value (HSV) raised so its largest channel is 168, the hue and saturation kept.
    std::uint32_t diffuse = c;
    if (largest < kDiffuseFloor) {
        const float scale = static_cast<float>(kDiffuseFloor) / static_cast<float>(largest);
        for (int k = 0; k < 3; ++k) {
            const float raised = static_cast<float>(channel(c, k)) * scale;
            diffuse = withChannel(diffuse, k, static_cast<std::uint32_t>(std::min(raised + 0.5f, 255.0f)));
        }
    }
    // The ambient: lowered so its largest channel is 96 (0x009E30C0 = 255, 0x00AEEDEC = 0.5).
    std::uint32_t ambient = c;
    if (largest > kAmbientCeiling) {
        const auto f = static_cast<std::uint32_t>(
            roundDown(static_cast<float>(kAmbientCeiling) * 255.0f / static_cast<float>(largest)));
        for (int k = 0; k < 3; ++k) {
            ambient = withChannel(ambient, k, (channel(c, k) * f + 0xFF) >> 8);
        }
    }
    if (color.blendOutdoor) {
        if (const std::uint32_t alpha = channel(c, 3); alpha != 0) {
            diffuse = fadeTowards(diffuse, bgraOf(outdoor.direct), alpha);
            ambient = fadeTowards(ambient, bgraOf(outdoor.ambient), alpha);
        }
    }
    // orig: 0x007C1150 lights from 0x00AEEDF0, the direction the light travels: (-0.3082, -0.3082, -0.9).
    constexpr glm::vec3 kTowards(0.30822f, 0.30822f, 0.9f);
    return ModelLight{.towards = kTowards, .direct = rgbOf(diffuse), .ambient = rgbOf(ambient)};
}

} // namespace ow::world
