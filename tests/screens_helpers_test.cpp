#include "test_env.hpp"

#include "ow/app/screens_helpers.hpp"
#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

TEST_CASE("screens: populationName buckets") {
    CHECK(ow::app::populationName(0.0f) == "low");
    CHECK(ow::app::populationName(0.24f) == "low");
    CHECK(ow::app::populationName(0.25f) == "medium");
    CHECK(ow::app::populationName(0.49f) == "medium");
    CHECK(ow::app::populationName(0.5f) == "high");
    CHECK(ow::app::populationName(0.74f) == "high");
    CHECK(ow::app::populationName(0.75f) == "full");
    CHECK(ow::app::populationName(1.0f) == "full");
}

TEST_CASE("screens: raceName/className/zoneName fall back when missing") {
    const ow::vfs::FileSystem empty; // no client data
    ow::db::Database const db(empty);
    CHECK(ow::app::raceName(db, 1, 0) == "race 1");
    CHECK(ow::app::className(db, 1, 1) == "class 1");
    CHECK(ow::app::zoneName(db, 1519) == "area 1519");
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers it at start-up
TEST_CASE("screens: raceName/className/zoneName use DBC when present" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    // The skip above keeps this off the run without client data, so the optional cannot be empty here.
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    ow::db::Database const db(fs);
    const auto race = ow::app::raceName(db, 1, 0);
    CHECK_FALSE(race.empty());
    CHECK(race != "race 1");
    const auto cls = ow::app::className(db, 1, 0);
    CHECK_FALSE(cls.empty());
    CHECK(cls != "class 1");
    const auto zone = ow::app::zoneName(db, 14); // Durotar
    CHECK_FALSE(zone.empty());
    CHECK(zone != "area 14");
}

TEST_CASE("screens: realmDetail formats type, population and character count") {
    ow::net::Realm r{};
    r.name = "Test";
    r.type = 0;
    r.population = 0.1f;
    r.characters = 1;
    CHECK(ow::app::realmDetail(r) == "normal · population low · 1 character");
    r.population = 0.8f;
    r.characters = 3;
    r.type = 1;
    CHECK(ow::app::realmDetail(r) == "PvP · population full · 3 characters");
}
