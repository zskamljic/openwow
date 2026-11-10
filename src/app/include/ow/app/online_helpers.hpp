#pragma once

#include "ow/client/movement_sender.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/world/character.hpp"
#include "ow/world/player.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace ow::db {
class Database;
}

namespace ow::app {

// Map.dbc: the directory under World\Maps for a map id.
std::optional<std::string> mapDirectory(const db::Database& db, std::uint32_t mapId);
// ChrRaces.dbc: a race's own language (BaseLanguage, a Languages.dbc id), the client's default chat language
// (orig 0x006D5E70); nullopt for a race the table lacks, or without the table.
std::optional<std::uint32_t> raceLanguage(const db::Database& db, std::uint8_t race);
// --map's value as that directory: a directory ("Azeroth", any case), a map id ("0") or a map's English name
// ("Eastern Kingdoms", any case). Unknown: an error that lists every directory. Without Map.dbc the value as given.
std::expected<std::string, std::string> resolveMap(const db::Database& db, std::string_view value);

// The race, gender and customisation a character from SMSG_CHAR_ENUM is drawn with.
world::CharacterAppearance appearanceOf(const net::CharacterInfo& c);

// What a character from SMSG_CHAR_ENUM wears.
world::Equipment equipmentOf(const net::CharacterInfo& c);

// The player controller's state in network terms.
client::MoverState moverState(const world::PlayerController& player);

} // namespace ow::app
