#pragma once
/// @file quest_text.hpp
/// The client's QuestTextParser (orig: 0x00579590, the codes at 0x00578F20): the `$` codes in gossip and quest
/// texts, filled in for the player. docs/re/gossip.md "Text codes".

#include <string>
#include <string_view>

namespace ow::ui {

/// Who the codes are about: the player (the client looks up the active player's unit).
struct QuestTextSubject {
    std::string name;      ///< $N
    std::string className; ///< $C, in the player's sex (ChrClasses)
    std::string raceName;  ///< $R, in the player's sex (ChrRaces)
    int sex = 0;           ///< UNIT_FIELD_BYTES_0 byte 2: 0 male, 1 female, 2 none ($G, $T)
};

/// Fills in a text's codes as 0x00579590 does: `$` and any digits after it, then the code letter.
/// - `$N` the name; `$C`/`$c` the class, `$R`/`$r` the race (lower case for the small letter); `$B` a new line;
/// - `$Gmale:female;` the part for the player's sex (male for 0, the other for anything else); the client's
///   third part (`$Ga:b:Cc;`, chosen by class or race) is read as the female part here, its selector is not;
/// - `$Tmale:female;` the same: the client first looks for the player's PvP rank title (PVP_RANK_<rank>_<sex>),
///   which no character of 3.3.5 has, and we skip that lookup;
/// - any other letter (and `$A`, `$D`, `$E`, `$K`, `$W`, which the client fills from spell and time data we do
///   not pass yet) gives a `$` and the letter stays as text, as the client does for a letter it does not know.
/// The result is cut at the client's 3000-byte buffer.
[[nodiscard]] std::string expandQuestText(std::string_view text, const QuestTextSubject& who);

/// The client's string compare for its sorted lists (0x0076EC80: the quest log, the trainer's services): letters
/// compared without case, the first case difference deciding between otherwise equal strings.
[[nodiscard]] int compareText(std::string_view a, std::string_view b);

} // namespace ow::ui
