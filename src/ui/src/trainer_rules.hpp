#pragma once
/// @file trainer_rules.hpp
/// Internal: what the trainer's state refresh and Lua functions read of a spell and of the player's skills
/// (ClassTrainerFrame.cpp, T-0336). Defined in trainer_rules.cpp.

#include "ow/db/dbc.hpp"
#include "ow/net/merchant.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/game_world.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace ow::ui::trainer {

inline constexpr std::uint32_t kAttrPassive = 0x40;    ///< Spell.dbc Attributes: a passive
inline constexpr std::uint32_t kAttrTradeskill = 0x20; ///< a profession recipe
inline constexpr std::uint32_t kEffectCreateItem = 24, kEffectLearnSpell = 36, kEffectSkillStep = 44;
inline constexpr std::uint32_t kEffectCreateItem2 = 157, kEffectCreateRandomItem = 59; ///< the icon's item effects
inline constexpr std::uint32_t kTargetPet = 5; ///< EffectImplicitTargetA: a LEARN_SPELL for the pet
inline constexpr std::uint16_t kSkillSlots = 128;

/// Spell.dbc's row for `id`; nullopt without one or without the tables.
[[nodiscard]] std::optional<db::RecordView> spellRecord(const GameWorld& world, std::uint32_t id);
/// The effect / implicit target A / trigger spell / misc value of effect `i` (0..2).
[[nodiscard]] std::uint32_t effect(const db::RecordView& spell, int i);
[[nodiscard]] std::uint32_t targetA(const db::RecordView& spell, int i);
[[nodiscard]] std::uint32_t triggerSpell(const db::RecordView& spell, int i);
[[nodiscard]] std::uint32_t miscValue(const db::RecordView& spell, int i);
/// An effect's value (0x008016C0: base points + 1 for a die; the skill step's tier).
[[nodiscard]] int effectValue(const db::RecordView& spell, int i);
/// What a service teaches (0x00594AE0): the trigger spell of its first LEARN_SPELL not for the pet, else itself.
[[nodiscard]] std::uint32_t taughtSpell(const db::RecordView& spell, std::uint32_t id);
/// SkillLine.dbc's name for `id`; empty without one.
[[nodiscard]] std::string_view skillLineName(const GameWorld& world, std::uint32_t id);

/// The player's skill slot holding `skill` (PLAYER_SKILL_INFO, 128 slots of three fields); nullopt for none.
[[nodiscard]] std::optional<std::uint16_t> skillSlot(const object::Object& player, std::uint32_t skill);
/// A slot's step (the skill's tier) and its value with the permanent bonus (0x0051A250: 0 stays 0).
[[nodiscard]] int skillStep(const object::Object& player, std::uint16_t slot);
[[nodiscard]] int skillValue(const object::Object& player, std::uint16_t slot);

/// A service's state as 0x00596B00 recomputes it: used (2) when what it teaches is known (or every skill step it
/// raises is reached); else unavailable (1) for a skill under its need, a needed spell not known, or a level under
/// its need; else available (0).
[[nodiscard]] std::uint8_t serviceState(const GameWorld& world, const net::TrainerService& service);

} // namespace ow::ui::trainer
