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
    CHECK(order.back() == "enUS/patch-enUS-4.MPQ");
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

TEST_CASE("vfs: wildcard masks") {
    using ow::vfs::FileSystem;
    CHECK(FileSystem::matchMask("DBFilesClient\\*.dbc", "dbfilesclient\\map.dbc"));
    CHECK(FileSystem::matchMask("dbfilesclient/*.DBC", "DBFilesClient\\Map.dbc"));
    CHECK_FALSE(FileSystem::matchMask("DBFilesClient\\*.dbc", "DBFilesClient\\Map.dbc.bak"));
    CHECK(FileSystem::matchMask("*", "anything\\at\\all"));
    CHECK(FileSystem::matchMask("World\\*\\*.adt", "World\\Maps\\Azeroth\\Azeroth_32_48.adt"));
    CHECK(FileSystem::matchMask("?ap.dbc", "map.dbc"));
    CHECK_FALSE(FileSystem::matchMask("?ap.dbc", "mmap.dbc"));
}

TEST_CASE("vfs: index lists every DBC exactly once" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    std::size_t dbcs = 0;
    fs.list("DBFilesClient\\*.dbc", [&](std::string_view) { ++dbcs; });
    CHECK(dbcs == 246);
    CHECK(fs.indexedFileCount() > 200000);
}

TEST_CASE("vfs: custom patch names") {
    using ow::vfs::isCustomPatchName;
    CHECK(isCustomPatchName("patch-B.MPQ", "patch-"));
    CHECK(isCustomPatchName("patch-z.mpq", "patch-"));
    CHECK(isCustomPatchName("patch-5.MPQ", "patch-"));
    CHECK(isCustomPatchName("patch-enUS-T.MPQ", "patch-enus-"));
    CHECK_FALSE(isCustomPatchName("patch-2.MPQ", "patch-"));
    CHECK_FALSE(isCustomPatchName("patch-enUS.MPQ", "patch-"));
    CHECK_FALSE(isCustomPatchName("patch-AB.MPQ", "patch-"));
    CHECK_FALSE(isCustomPatchName("patch-_.MPQ", "patch-"));
}
