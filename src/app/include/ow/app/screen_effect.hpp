#pragma once

// The player's screen effect in the world (T-0406, T-0407, T-0410; docs/re/glow.md "The ghost's effect", "Nether
// world"): which ScreenEffect.dbc row applies (orig: CGWorldFrame_UpdatePlayerScreenEffect 0x004F88B0) and what the
// world does with it (CGWorldFrame_SetScreenEffect 0x004F7020): the full-screen effect, the fog and the light's
// LightParams slot; and the nether world's motion from frame to frame. Pure functions of the player's state and the
// row, so they are tested without a session (tests/screen_effect_test.cpp).

#include "ow/app/spellbook.hpp"
#include "ow/client/spells.hpp"
#include "ow/core/function_ref.hpp"
#include "ow/gx/glow.hpp"
#include "ow/world/lighting.hpp"

#include <glm/vec3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <flat_map>
#include <optional>
#include <random>

namespace ow::db {
class Database;
}

namespace ow::app {

inline constexpr std::uint32_t kGhostScreenEffect = 1;  // ScreenEffect.dbc "Ghost Screen Effect"
inline constexpr std::uint32_t kInvisScreenEffect = 81; // "Invis Screen Effect"
inline constexpr std::uint32_t kAuraScreenEffect = 260; // SPELL_AURA_SCREEN_EFFECT: EffectMiscValue is the row

// One ScreenEffect.dbc row, the fields 0x004F7020 reads.
struct ScreenEffectRow {
    std::uint32_t type = 0;            // +0x08: 0 glow, 1 death (ffxDeath), 2 nether world, 3 special
    std::uint32_t color = 0;           // +0x0C: type 3's colour, ARGB
    std::int32_t fogDecay = 0;         // +0x10: type 3's fog alpha lost a frame, / 255
    std::int32_t desaturate = 0;       // +0x14: type 3's desaturation of the scene, in percent
    std::int32_t lightParamsSlot = -1; // +0x1C
    std::uint32_t ambience = 0;        // +0x20, SoundAmbience.dbc
    std::uint32_t music = 0;           // +0x24, ZoneMusic.dbc
};

// The row `id`; nullopt for 0 or an id the table does not have.
[[nodiscard]] std::optional<ScreenEffectRow> screenEffectRow(const db::Database& db, std::uint32_t id);

// What the player's state 0x004F88B0 reads.
struct PlayerScreenState {
    const std::flat_map<std::uint8_t, client::Aura>* auras = nullptr; // the player's, by slot; null for none
    bool ghost = false;                                               // PLAYER_FLAGS 0x10
    bool inArena = false;         // *0x00BEA570 == 4: the active battleground's map is an arena (Map.dbc InstanceType)
    std::uint8_t bytes2Flags = 0; // PLAYER_FIELD_BYTES2's top byte (0x40: the invisibility glow)
};

// The ScreenEffect row for the player, 0 for none (orig: 0x004F88B0): the misc value of the first SCREEN_EFFECT
// (260) aura effect found going down the slots, else 1 for a ghost outside an arena, else 81 while the invisibility
// glow bit is set.
[[nodiscard]] std::uint32_t playerScreenEffect(const PlayerScreenState& state,
                                               core::FunctionRef<const SpellInfo*(std::uint32_t)> spell);

// Type 3's parameters as its SetParams turns them into constants (orig: 0x007E9010).
struct SpecialSettings {
    std::array<float, 4> color{}; // rgba from the row's ARGB
    float decay = 0.0f;           // int1 / 255 (0x00A45564)
    float desaturate = 0.0f;      // int2 * 0.01 (0x009F1968)
};

// What the world shows for a row (orig: 0x004F7020).
struct WorldScreenEffect {
    gx::ScreenEffect effect = gx::ScreenEffect::Glow;
    std::optional<std::size_t> lightParamsSlot; // World::setLightParamsSlot
    std::optional<world::FogOverride> fog;      // World::setFogOverride: type 2's
    SpecialSettings special;                    // type 3's
};
// `fullScreenEffects`: whether the renderer runs them (gx::Renderer::fullScreenEffects); type 2's fog is white with
// them (the nether world tints it) and grey-blue without.
[[nodiscard]] WorldScreenEffect worldScreenEffect(const std::optional<ScreenEffectRow>& row, bool fullScreenEffects);

// The CVar that switches an effect off ("ffxDeath", "ffxNetherWorld", "ffxSpecial"); null for the glow, which the world
// does not gate yet. With the CVar 0 the effect is disabled and the client applies no full-screen effect at all
// (0x008C1270).
[[nodiscard]] const char* screenEffectCVar(gx::ScreenEffect effect);

// The angle the nether world's blur field turns with: the world's +x axis seen from the camera, (x, y) / z in view
// space (x right, y up, z forward), normalised, as an angle in [0, 2 pi) (orig: 0x007E9B10 reads row 0 of the view
// matrix, *0x00B24AE0).
[[nodiscard]] float netherCameraAngle(const glm::vec3& right, const glm::vec3& up, const glm::vec3& forward);

// The nether world's state between frames (orig: its blur pass 0x007E9B10 and its combine pass 0x007E8C80 keep it):
// a field of 36 values drifting between random key frames, a clock for the field's sway, and the fade in.
class NetherWorldMotion {
public:
    NetherWorldMotion(); // three key frames of random values (orig: 0x007E8990)
    // The effect stopped being the active one: the next activation fades in from 0 (orig: 0x007E8E20).
    void deactivate() { m_alpha = 0.0f; }
    // One frame of `dt` seconds with the camera at `cameraAngle` (netherCameraAngle).
    [[nodiscard]] gx::NetherParams update(float dt, float cameraAngle);

private:
    static constexpr std::size_t kValues = gx::NetherParams::kGridVertices;
    using Keys = std::array<float, kValues>;
    void refill(Keys& keys);
    std::array<Keys, 3> m_keys{};
    std::array<std::size_t, 3> m_order{0, 1, 2}; // from, to, next
    float m_t = 0.0f;                            // between m_order[0] and [1] (+0x280)
    float m_clock = 0.0f;                        // the sway's clock, 0 .. 2 pi (*0x00D38150)
    float m_alpha = 0.0f;                        // the combine's fade in (+0x3C)
    // The client's seed (0x007E8990), though not its CRandom: the field differs, its statistics do not.
    // NOLINTNEXTLINE(bugprone-random-generator-seed,cert-msc32-c,cert-msc51-cpp) the client fixes it
    std::minstd_rand m_random{0xABCDEF01};
};

// The special effect's state between frames (orig: its first pass 0x007E92A0 counts the noise rows, its combine
// pass 0x007E9670 the fade): which noise row goes in next and the three-second fade of the scene's desaturation and
// brightening.
class SpecialMotion {
public:
    // The row's effect was applied (orig: SetParams 0x007E9010 and the clear flag 0x007E7FE0, both from 0x004F7020):
    // the fade restarts and the fog image starts empty.
    void activate(const SpecialSettings& settings);
    // One frame of `dt` seconds.
    [[nodiscard]] gx::SpecialParams update(float dt);

private:
    SpecialSettings m_settings;
    float m_fade = 0.0f;          // seconds left of the fade in (+0x58), from 3
    std::uint32_t m_noiseRow = 0; // +0x30 of the first pass: 0..256, then 0 again
    bool m_reset = false;
};

} // namespace ow::app
