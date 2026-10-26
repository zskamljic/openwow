#pragma once

#include "ow/net/auth_client.hpp"

#include <cstdint>
#include <string>

namespace ow::db {
class Database;
}

namespace ow::app {

// The realm list's population float as a word: below 0.25 low, 0.5 medium, 0.75 high, else full.
std::string populationName(float population);

// The display names the front end prints; the DBC row's name, or "race <id>"/"class <id>"/"area <id>"
// when the table or the row is missing.
std::string raceName(const db::Database& db, std::uint8_t race, std::uint8_t gender);
std::string className(const db::Database& db, std::uint8_t cls, std::uint8_t gender);
std::string zoneName(const db::Database& db, std::uint32_t area);

// The realms screen's one-line detail: type, population and character count.
std::string realmDetail(const net::Realm& realm);

} // namespace ow::app
