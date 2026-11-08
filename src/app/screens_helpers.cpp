// The front end's display names (tests/screens_test.cpp): pure functions over DBC data and a realm,
// so the DBC-backed ones take the database instead of living on FrontEnd.

#include "ow/app/screens_helpers.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

#include <array>
#include <format>
#include <iterator>

namespace ow::app {

namespace {

// The name of `id` in a table whose localised names are plain + female + male: the 3.3.5a data
// leaves the two gendered ones empty (checked in ChrRaces/ChrClasses of the reference client), so
// the plain one is the answer unless a gender-specific name really exists.
std::string locName(const db::RecordView& record, std::uint32_t plain, std::uint32_t female, std::uint32_t male,
                    std::uint8_t gender) {
    for (const std::uint32_t offset : {gender == 1 ? female : male, plain}) {
        const auto name = record.getLocString(offset);
        if (!name.empty()) return std::string(name);
    }
    return {};
}

} // namespace

std::string populationName(float population) {
    if (population < 0.25f) return "low";
    if (population < 0.5f) return "medium";
    if (population < 0.75f) return "high";
    return "full";
}

std::string raceName(const db::Database& db, std::uint8_t race, std::uint8_t gender) {
    const auto table = db.table<db::schema::ChrRaces>();
    if (table) {
        if (const auto rec = table->get().find(race)) {
            auto name = locName(*rec, db::schema::ChrRaces::kName, db::schema::ChrRaces::kNameFemale,
                                db::schema::ChrRaces::kNameMale, gender);
            if (!name.empty()) return name;
        }
    }
    return std::format("race {}", race);
}

std::string className(const db::Database& db, std::uint8_t cls, std::uint8_t gender) {
    const auto table = db.table<db::schema::ChrClasses>();
    if (table) {
        if (const auto rec = table->get().find(cls)) {
            auto name = locName(*rec, db::schema::ChrClasses::kName, db::schema::ChrClasses::kNameFemale,
                                db::schema::ChrClasses::kNameMale, gender);
            if (!name.empty()) return name;
        }
    }
    return std::format("class {}", cls);
}

std::string zoneName(const db::Database& db, std::uint32_t area) {
    const auto table = db.table<db::schema::AreaTable>();
    if (table) {
        if (const auto rec = table->get().find(area)) {
            const auto name = rec->getLocString(db::schema::AreaTable::kAreaName);
            if (!name.empty()) return std::string(name);
        }
    }
    return std::format("area {}", area);
}

std::string realmDetail(const net::Realm& realm) {
    static constexpr std::array<const char*, 4> kTypes{"normal", "PvP", "RP", "RP-PvP"};
    const std::string type = realm.type < std::size(kTypes) ? kTypes[realm.type] : "?";
    return std::format("{} · population {} · {} character{}", type, populationName(realm.population), realm.characters,
                       realm.characters == 1 ? "" : "s");
}

} // namespace ow::app
