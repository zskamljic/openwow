#include "test_env.hpp"

#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

TEST_CASE("vfs: path normalisation uses backslashes") {
    CHECK(ow::vfs::FileSystem::normalize("DBFilesClient/Spell.dbc") == "DBFilesClient\\Spell.dbc");
}

TEST_CASE("vfs: locale patches have the highest priority") {
    const auto order = ow::vfs::clientArchiveOrder("enUS");
    REQUIRE_FALSE(order.empty());
    CHECK(order.front() == "common.MPQ");
    CHECK(order.back() == "enUS/patch-enUS-3.MPQ");
}

TEST_CASE("vfs: reads from the real client" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);

    // Present in every 3.3.5a install; case and separator must not matter.
    CHECK(fs.exists("DBFilesClient\\Map.dbc"));
    CHECK(fs.exists("dbfilesclient/map.dbc"));

    const auto map = fs.read("DBFilesClient\\Map.dbc");
    REQUIRE(map.has_value());
    REQUIRE(map->size() > 20);
    CHECK(std::string_view(reinterpret_cast<const char*>(map->data()), 4) == "WDBC");

    CHECK(fs.read("no\\such\\file.txt").error() == ow::vfs::ReadError::NotFound);
}
