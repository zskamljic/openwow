/// @file game_error_sounds.cpp
/// The four UI sound names in the game error table (T-0547; docs/re/sound.md "Game errors").

#include "ow/ui/game_error_sounds.hpp"

#include <array>

namespace ow::ui {
namespace {

struct SoundRow {
    std::string_view key;   // error table +0: a GlobalStrings key
    std::string_view sound; // error table +8: a SoundEntries name
};

// Extracted from Wow.exe at 0x00AC8AF0 + row * 0x14. Each of these rows has speech id 0x44 and display kind 0
// (a SYSTEM line); all other rows' +8 points at the literal string "NONE" at 0x009EB604.
constexpr std::array<SoundRow, 4> kSounds{
    {
        {.key = "ERR_RECEIVE_ITEM_S", .sound = "ITEMGENERICSOUND"},       // row 0x29
        {.key = "ERR_DECLINE_GROUP_S", .sound = "igPlayerInviteDecline"}, // row 0x4C
        {.key = "ERR_GUILD_CREATE_S", .sound = "LEVELUP"},                // row 0x56
        {.key = "ERR_INVITED_TO_GUILD_SSS", .sound = "LEVELUP"},          // row 0x58
    },
};

} // namespace

std::string_view gameErrorSound(std::string_view key) noexcept {
    for (const SoundRow& row : kSounds) {
        if (key == row.key) {
            return row.sound;
        }
    }
    return {};
}

} // namespace ow::ui
