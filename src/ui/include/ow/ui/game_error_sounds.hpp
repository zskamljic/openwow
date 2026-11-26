#pragma once

// orig: GameError_Show @ 0x005216F0 (docs/re/sound.md "Game errors"): a game error's row in the table at
// 0x00AC8AF0 carries a UI sound name at +8. Only four of the 0x2DA rows name one; every other row holds the
// literal "NONE". The client plays the name as a SoundEntries kit when the row's speech id (+0xC) is 0x44.

#include <string_view>

namespace ow::ui {

// The sound name of the game error `key` (a GlobalStrings key), empty for every other error. The names are
// extracted from Wow.exe's error table; the case is theirs. The lookup is deliberately exact: GlobalStrings
// keys are identifiers, not the case-insensitive SoundEntries names.
[[nodiscard]] std::string_view gameErrorSound(std::string_view key) noexcept;

} // namespace ow::ui
