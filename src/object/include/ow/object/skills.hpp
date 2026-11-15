#pragma once

// The player's skills as the client reads them out of PLAYER_SKILL_INFO: 128 slots of three fields (skill id and
// step; value and maximum; temporary and permanent bonus, two shorts each).

#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace ow::object {

inline constexpr std::uint16_t kSkillSlots = 128;

// The first field of skill slot `slot`.
inline std::uint16_t skillField(std::uint16_t slot) {
    return static_cast<std::uint16_t>(net::uf::PLAYER_SKILL_INFO_1_1 + (slot * 3));
}

// The player's skill slot holding `skill`; nullopt for none.
inline std::optional<std::uint16_t> skillSlot(const Object& player, std::uint32_t skill) {
    for (std::uint16_t s = 0; s < kSkillSlots; ++s) {
        if ((player.u32(skillField(s)) & 0xFFFF) == skill) {
            return s;
        }
    }
    return std::nullopt;
}

// A slot's step (the skill's tier).
inline int skillStep(const Object& player, std::uint16_t slot) {
    return static_cast<int>(player.u32(skillField(slot)) >> 16);
}

// A slot's value with the permanent bonus; 0 stays 0. orig: 0x0051A250.
inline int skillValue(const Object& player, std::uint16_t slot) {
    const auto base = skillField(slot);
    const auto value = static_cast<int>(player.u32(static_cast<std::uint16_t>(base + 1)) & 0xFFFF);
    const auto permanent = static_cast<int>(player.u32(static_cast<std::uint16_t>(base + 2)) >> 16);
    return value != 0 ? value + permanent : 0;
}

// A slot's maximum with the permanent bonus; 0 stays 0. orig: 0x00594710.
inline int skillMax(const Object& player, std::uint16_t slot) {
    const auto base = skillField(slot);
    const auto max = static_cast<int>(player.u32(static_cast<std::uint16_t>(base + 1)) >> 16);
    const auto permanent = static_cast<int>(player.u32(static_cast<std::uint16_t>(base + 2)) >> 16);
    return max != 0 ? max + permanent : 0;
}

// The player's value in `skill` as a spell of that skill reads it: skillValue plus the temporary bonus (a signed
// short), never below 0; 0 without the skill. orig: 0x006DC2C0.
inline int skillWithBonuses(const Object& player, std::uint32_t skill) {
    const auto slot = skillSlot(player, skill);
    if (!slot) {
        return 0;
    }
    const auto bonus = player.u32(static_cast<std::uint16_t>(skillField(*slot) + 2));
    const auto temporary = static_cast<std::int16_t>(bonus & 0xFFFF);
    return std::max(0, skillValue(player, *slot) + temporary);
}

} // namespace ow::object
