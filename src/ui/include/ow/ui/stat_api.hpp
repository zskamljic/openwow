#pragma once

// The weapon-skill arithmetic shared by UnitAttackBothHands and UnitRangedAttack (T-0452, docs/re/paperdoll.md).

namespace ow::ui {

/// A weapon skill's base value and its modifier: the skill value, its temporary bonus and the whole points of the
/// weapon-skill ratings (orig: 0x006DC230, 0x006E0C30, 0x006E0D30).
struct WeaponSkill {
    int base = 0;
    int modifier = 0;
};

/// Combine the skill's value, its temporary bonus and the ratings' whole points. The both-hands function raises the
/// modifier to -base when base + modifier is negative (orig: 0x00610450); the ranged function does not (0x006107D0).
[[nodiscard]] constexpr WeaponSkill weaponSkillValues(int skill, int temporary, int ratingPoints, int handRatingPoints,
                                                      bool clamp) noexcept {
    const int modifier = temporary + ratingPoints + handRatingPoints;
    return WeaponSkill{.base = skill, .modifier = clamp && skill + modifier < 0 ? -skill : modifier};
}

} // namespace ow::ui
