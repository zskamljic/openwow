/// @file ui_game_error_sounds_test.cpp
/// The four named sound rows of GameError_Show's error table (T-0547; docs/re/sound.md "Game errors").

#include "ow/ui/game_error_sounds.hpp"

#include <doctest/doctest.h>

using ow::ui::gameErrorSound;

TEST_CASE("ui: only the named game errors ask for a UI sound") {
    // Rows 0x29, 0x4C, 0x56 and 0x58 of 0x00AC8AF0, read straight out of Wow.exe.
    CHECK(gameErrorSound("ERR_RECEIVE_ITEM_S") == "ITEMGENERICSOUND");
    CHECK(gameErrorSound("ERR_DECLINE_GROUP_S") == "igPlayerInviteDecline");
    CHECK(gameErrorSound("ERR_GUILD_CREATE_S") == "LEVELUP");
    CHECK(gameErrorSound("ERR_INVITED_TO_GUILD_SSS") == "LEVELUP");

    // Rows 0 and 1 hold the literal "NONE"; the spell refusals are all "NONE" too.
    CHECK(gameErrorSound("ERR_INV_FULL").empty());
    CHECK(gameErrorSound("ERR_BANK_FULL").empty());
    CHECK(gameErrorSound("ERR_SPELL_FAILED_S").empty());
    // The keys are GlobalStrings identifiers, not the case-insensitive SoundEntries names.
    CHECK(gameErrorSound("err_guild_create_s").empty());
    CHECK(gameErrorSound("").empty());
}
