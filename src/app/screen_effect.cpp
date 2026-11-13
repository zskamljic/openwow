#include "ow/app/screen_effect.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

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

// orig: CGWorldFrame_SetScreenEffect @ 0x004F7020 (docs/re/glow.md). Not done here: type 2's fog (0x007ED870 with
// the colour 0xFF4C4C63) and full-screen effect (ffxNetherWorld, *0x00B74360), type 3's (ffxSpecial, *0x00B7435C,
// given the row's params), and the row's ambience and music (0x004C8FA0); those rows keep the glow (T-0410).
WorldScreenEffect worldScreenEffect(const std::optional<ScreenEffectRow>& row) {
    WorldScreenEffect out;
    if (!row) {
        return out; // the glow, no light slot (0x007ECEE0)
    }
    if (row->type == 1) {
        out.effect = gx::ScreenEffect::Death;
    }
    // DayNight_SetLightParamsSlot (0x007ECEC0): 0..7, anything else none.
    if (row->lightParamsSlot >= 0 && row->lightParamsSlot <= 7) {
        out.lightParamsSlot = static_cast<std::size_t>(row->lightParamsSlot);
    }
    return out;
}

} // namespace ow::app
