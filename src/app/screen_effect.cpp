#include "ow/app/screen_effect.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <ranges>

namespace ow::app {

std::optional<ScreenEffectRow> screenEffectRow(const db::Database& db, std::uint32_t id) {
    using S = db::schema::ScreenEffect;
    const auto table = db.table<S>();
    if (id == 0 || !table) {
        return std::nullopt;
    }
    const auto row = table->get().find(id);
    if (!row) {
        return std::nullopt;
    }
    return ScreenEffectRow{
        .type = row->getUInt32(S::kEffect),
        .color = row->getUInt32(S::kParam0),
        .fogDecay = row->getInt32(S::kParam1),
        .desaturate = row->getInt32(S::kParam2),
        .lightParamsSlot = row->getInt32(S::kLightParamsSlot),
        .ambience = row->getUInt32(S::kSoundAmbienceId),
        .music = row->getUInt32(S::kZoneMusicId),
    };
}

// orig: CGWorldFrame_UpdatePlayerScreenEffect @ 0x004F88B0 (docs/re/glow.md)
std::uint32_t playerScreenEffect(const PlayerScreenState& state,
                                 core::FunctionRef<const SpellInfo*(std::uint32_t)> spell) {
    // The client walks its aura array from the last entry down; each entry's Spell.dbc row, effects 0..2.
    if (state.auras != nullptr) {
        for (const auto& aura : *state.auras | std::views::values | std::views::reverse) {
            if (aura.slot.spellId == 0) {
                continue;
            }
            const SpellInfo* info = spell(aura.slot.spellId);
            if (info == nullptr) {
                continue;
            }
            for (std::size_t e = 0; e < info->auraName.size(); ++e) {
                if (info->auraName[e] == kAuraScreenEffect) {
                    return static_cast<std::uint32_t>(info->miscValue[e]);
                }
            }
        }
    }
    constexpr std::uint8_t kInvisibilityGlow = 0x40; // descriptor +0x10E7 & 0x40
    if (state.ghost && !state.inArena) {
        return kGhostScreenEffect;
    }
    if ((state.bytes2Flags & kInvisibilityGlow) != 0) {
        return kInvisScreenEffect;
    }
    return 0;
}

// orig: CGWorldFrame_SetScreenEffect @ 0x004F7020 (docs/re/glow.md). Type 3 runs the special effect only when the
// device's +0x1B4 (0x00682D20) is non-zero, else the glow; it is 1 on the D3D9 device the original runs with under
// Wine (read live, T-0411), so we always run it. Not done here: the row's ambience and music (0x004C8FA0).
WorldScreenEffect worldScreenEffect(const std::optional<ScreenEffectRow>& row, bool fullScreenEffects) {
    WorldScreenEffect out;
    if (!row) {
        return out; // the glow, the light's fog, no light slot (0x007ED820, 0x007ECEE0)
    }
    if (row->type == 1) {
        out.effect = gx::ScreenEffect::Death;
    } else if (row->type == 2) {
        // DayNight_OverrideFog(0.7 (0x009E2EC0), 150 (0x009F989C), colour, 0): white when the device runs full-screen
        // effects (*(*0x00D45774 + 0x30)), else 0xFF4C4C63.
        out.effect = gx::ScreenEffect::NetherWorld;
        out.fog = world::FogOverride{
            .color = fullScreenEffects ? glm::vec3(1.0f) : glm::vec3(0x4C, 0x4C, 0x63) / 255.0f,
            .end = 150.0f,
            .startScalar = 0.7f,
        };
    } else if (row->type == 3) {
        // SetParams(3, row + 0xC) (0x007E9010): the colour as given, int1 / 255 and int2 * 0.01.
        out.effect = gx::ScreenEffect::Special;
        const auto channel = [&](unsigned shift) { return static_cast<float>((row->color >> shift) & 0xFFU) / 255.0f; };
        out.special = SpecialSettings{
            .color = {channel(16), channel(8), channel(0), channel(24)},
            .decay = static_cast<float>(row->fogDecay) * (1.0f / 255.0f),
            .desaturate = static_cast<float>(row->desaturate) * 0.01f,
        };
    }
    // DayNight_SetLightParamsSlot (0x007ECEC0): 0..7, anything else none.
    if (row->lightParamsSlot >= 0 && row->lightParamsSlot <= 7) {
        out.lightParamsSlot = static_cast<std::size_t>(row->lightParamsSlot);
    }
    return out;
}

const char* screenEffectCVar(gx::ScreenEffect effect) {
    switch (effect) {
    case gx::ScreenEffect::Death: return "ffxDeath";             // 0x007EA260
    case gx::ScreenEffect::NetherWorld: return "ffxNetherWorld"; // 0x007EA470
    case gx::ScreenEffect::Special: return "ffxSpecial";         // 0x007EA5F0
    case gx::ScreenEffect::Glow: break;
    }
    return nullptr;
}

// orig: part of PassNetherBlur render @ 0x007E9B10
float netherCameraAngle(const glm::vec3& right, const glm::vec3& up, const glm::vec3& forward) {
    // Row 0 of the view matrix: the world's +x in view space. The client divides by z when |z| > 1e-4 (0x009E8CD0).
    float x = right.x;
    float y = up.x;
    const float z = forward.x;
    if (std::abs(z) > 1e-4f) {
        x /= z;
        y /= z;
    }
    const float length = std::hypot(x, y);
    if (length == 0.0f) {
        return 0.0f;
    }
    const float angle = std::acos(std::clamp(x / length, -1.0f, 1.0f));
    return y / length < 0.0f ? 2.0f * std::numbers::pi_v<float> - angle : angle;
}

// orig: PassNetherBlur constructor @ 0x007E8990
NetherWorldMotion::NetherWorldMotion() {
    for (auto& keys : m_keys) {
        refill(keys);
    }
}

void NetherWorldMotion::refill(Keys& keys) {
    // Uniform in (-1, 1) (0x007E8990: 1 - 2 (r - 1) for r in [1, 2), then fmod 1).
    std::uniform_real_distribution<float> value(-1.0f, 1.0f);
    for (float& v : keys) {
        v = value(m_random);
    }
}

// orig: PassNetherBlur render @ 0x007E9B10, PassNetherCombine render @ 0x007E8C80
gx::NetherParams NetherWorldMotion::update(float dt, float cameraAngle) {
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    constexpr float kKeyRate = 1.5f;   // key frames per second (0x00A41B18)
    constexpr float kMaxAlpha = 0.75f; // 0x00A4179C
    m_clock = std::fmod(m_clock + 2.0f * dt, kTwoPi);
    gx::NetherParams out;
    out.baseAngle = 0.5f * std::cos(m_clock) + cameraAngle;
    if (m_t > 1.0f) { // the next key frame: from <- to <- next <- (from, refilled)
        m_t = std::fmod(m_t, 1.0f);
        m_order = {m_order[1], m_order[2], m_order[0]};
        refill(m_keys.at(m_order[2]));
    }
    const Keys& from = m_keys.at(m_order[0]);
    const Keys& to = m_keys.at(m_order[1]);
    for (std::size_t i = 0; i < kValues; ++i) {
        const float v = to.at(i) * m_t + (1.0f - m_t) * from.at(i);
        // The vertex colour byte (0x008C0DE0: round((v + 1) * 127.5)).
        const auto byte = static_cast<std::uint32_t>(std::lround(std::clamp((v + 1.0f) * 127.5f, 0.0f, 255.0f)));
        out.grid.at(i / 4) |= byte << (8 * (i % 4));
    }
    m_t += dt * kKeyRate;
    m_alpha = std::min(m_alpha + dt, kMaxAlpha);
    out.alpha = m_alpha;
    return out;
}

void SpecialMotion::activate(const SpecialSettings& settings) {
    m_settings = settings;
    m_fade = 3.0f; // 0x009EBBC4
    m_reset = true;
}

// orig: the counter of 0x007E92A0, the fade of PassFogCombine render @ 0x007E9670
gx::SpecialParams SpecialMotion::update(float dt) {
    // k = 1 - t / 3 while t > 0 (t taken before this frame's dt comes off), else 1.
    float k = 1.0f;
    if (m_fade > 0.0f) {
        k = 1.0f - (m_fade * (1.0f / 3.0f)); // 0x00A12098
        m_fade = std::max(m_fade - dt, 0.0f);
    }
    const gx::SpecialParams out{
        .color = m_settings.color,
        .decay = m_settings.decay,
        .desaturate = m_settings.desaturate * k,
        .brighten = 0.1f * k, // 0x009E3004
        .noiseRow = m_noiseRow,
        .reset = m_reset,
    };
    m_reset = false;
    // The row is used, then counted on: 0..256 (the noise texture's height), then 0.
    m_noiseRow = m_noiseRow < gx::kSpecialNoiseSize ? m_noiseRow + 1 : 0;
    return out;
}

} // namespace ow::app
