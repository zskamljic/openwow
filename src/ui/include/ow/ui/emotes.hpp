#pragma once
/// @file emotes.hpp
/// The two ends of a text emote: the name -> EmotesText.dbc lookup DoEmote does, and the
/// EmotesTextData.dbc line the client builds when SMSG_TEXT_EMOTE arrives (T-0365).
///
/// Both tables are read out of Wow.exe 12340: Script_DoEmote 0x00500980 scans EmotesText.dbc's names,
/// and 0x00503660 picks one of its eight text ids and fills its "%s" placeholders.

#include "ow/ui/game_world.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ow::db {
class Database;
}

namespace ow::ui {

/// The EmotesText.dbc id for an emote name, case-insensitively as __strnicmp does in Script_DoEmote;
/// null for a name the client would silently ignore.
[[nodiscard]] std::optional<std::uint32_t> textEmoteId(const db::Database& db, std::string_view name);

/// The chat line the client fires for one SMSG_TEXT_EMOTE: the formatted text and the sender's name
/// from the object manager. Null when the emote id or its text is unknown, when the client fires no
/// CHAT_MSG_TEXT_EMOTE either.
struct TextEmoteLine {
    std::string text;
    std::string senderName;
};
[[nodiscard]] std::optional<TextEmoteLine> textEmoteLine(const db::Database& db, const GameWorld& world,
                                                         std::uint64_t sender, std::uint32_t emoteId,
                                                         std::string_view targetName);

} // namespace ow::ui
