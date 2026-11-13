#pragma once

// The player's screen effect in the world (T-0406, T-0407; docs/re/glow.md "The ghost's effect"): which
// ScreenEffect.dbc row applies (orig: CGWorldFrame_UpdatePlayerScreenEffect 0x004F88B0) and what the world does with
// it (CGWorldFrame_SetScreenEffect 0x004F7020): the full-screen effect and the light's LightParams slot. Pure
// functions of the player's state and the row, so they are tested without a session (tests/screen_effect_test.cpp).

#include "ow/app/spellbook.hpp"
#include "ow/client/spells.hpp"
#include "ow/core/function_ref.hpp"
#include "ow/gx/glow.hpp"

#include <cstddef>
#include <cstdint>
#include <flat_map>
#include <optional>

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

// What the world shows for a row (orig: 0x004F7020).
struct WorldScreenEffect {
    gx::ScreenEffect effect = gx::ScreenEffect::Glow;
    std::optional<std::size_t> lightParamsSlot; // World::setLightParamsSlot
};
[[nodiscard]] WorldScreenEffect worldScreenEffect(const std::optional<ScreenEffectRow>& row);

} // namespace ow::app
