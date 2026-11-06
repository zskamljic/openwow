#pragma once
/// @file spell_text.hpp
/// Spell.dbc's descriptions with their `$` tokens filled in, as the tooltips show them (T-0333; docs/re/tooltip.md
/// "Spell descriptions"): `$s1` an effect's value ("14 to 22" when it rolls), `$o2` a periodic effect's total,
/// `$d` the duration ("4 sec"), `$6136s1` another spell's, `${...}` arithmetic, `$/1000;S1` divided, `$lone:many;`
/// and `$gmale:female;`. The client's parser is not located in the binary yet: these rules are held to the
/// descriptions the original showed (tests/ui_tooltip_test.cpp, 62 spells captured with SetHyperlink).

#include <cstdint>
#include <string>
#include <string_view>

namespace ow::db {
class Database;
}

namespace ow::ui {

/// Who reads the text: the caster's level (an effect's per-level points), sex ($g), home ($z) and the stats the
/// formulas use ($AP, $RAP, $SP, $AR, $MWB/$mwb and $MWS: the main hand's max/min damage and speed in seconds).
struct SpellTextContext {
    int level = 1;
    bool female = false;
    std::string home;
    double attackPower = 0.0, rangedAttackPower = 0.0, spellPower = 0.0, armor = 0.0;
    double weaponMin = 0.0, weaponMax = 0.0, weaponSpeed = 0.0;
};

/// `text` with the tokens of spell `spellId` (and the spells it names) filled in. Unknown tokens stay as written.
[[nodiscard]] std::string formatSpellText(const db::Database& db, std::uint32_t spellId, std::string_view text,
                                          const SpellTextContext& context);

/// A spell's duration in ms at `level` (SpellDuration.dbc: base + per level, at most the maximum); -1 for none.
[[nodiscard]] int spellDurationMs(const db::Database& db, std::uint32_t spellId, int level);

/// A duration as the descriptions write one: "4 sec", "30 min", "2 hrs", "3 days" (the largest whole unit).
[[nodiscard]] std::string spellDurationText(int ms);

} // namespace ow::ui
