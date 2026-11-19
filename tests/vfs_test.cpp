#include "ow/core/bytes.hpp"
#include "test_env.hpp"

#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <string>
#include <vector>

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
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);

    // Present in every 3.3.5a install; case and separator must not matter.
    CHECK(fs.exists("DBFilesClient\\Map.dbc"));
    CHECK(fs.exists("dbfilesclient/map.dbc"));

    const auto map = fs.read("DBFilesClient\\Map.dbc");
    REQUIRE(map.has_value());
    REQUIRE(map->size() > 20);
    CHECK(ow::core::asChars(*map).substr(0, 4) == "WDBC");

    CHECK(fs.read("no\\such\\file.txt").error() == ow::vfs::ReadError::NotFound);
}

TEST_CASE("vfs: the archive that wins is the one the original reads" * doctest::skip(!ow::test::clientDir())) {
    // Observed in the original client (T-0026, hook OW_TRACE_FILE): of 8566 files present in more
    // than one archive, every one was served from the archive clientArchiveOrder() ranks highest.
    // These files differ in size between the archives that hold them, so the size names the winner.
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto size = [&](std::string_view path) { return fs.read(path).value_or(std::vector<std::uint8_t>{}).size(); };
    // patch 1523936, patch-2 1518800, patch-3 1518736: patch-3 wins
    CHECK(size("Character\\Human\\Female\\HumanFemale.m2") == 1518736u);
    // patch 22592, patch-2 22496: patch-2 wins over patch.MPQ
    CHECK(size("Character\\Draenei\\Female\\DraeneiFemale0062-00.anim") == 22496u);
    // locale-enUS 465049, patch-enUS 974946, -2 1020924, -3 1045678: patch-enUS-3 wins
    CHECK(size("DBFilesClient\\Achievement_Criteria.dbc") == 1045678u);
}

TEST_CASE("vfs: a patch's delete marker removes the file" * doctest::skip(!ow::test::clientDir())) {
    // patch-3.MPQ deletes the old Hyjal tiles Kalimdor_45..50_12..16 that patch.MPQ and common-2.MPQ
    // still hold in full (460992 bytes), and patch.MPQ deletes Creature\Nefarian (now
    // Creature\Dragon). The client's lookup stops at the marker (SFile_LookupFile 0x0045FA10).
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    for (const auto* gone : {R"(World\Maps\Kalimdor\Kalimdor_47_14.adt)", "Creature\\Nefarian\\DragonNefarian.m2"}) {
        CAPTURE(gone);
        CHECK_FALSE(fs.exists(gone));
        CHECK(fs.read(gone).error() == ow::vfs::ReadError::NotFound);
    }
    std::size_t listed = 0;
    fs.list(R"(World\Maps\Kalimdor\Kalimdor_4?_1?.adt)", [&](std::string_view name) {
        ++listed;
        CHECK(name.find("Kalimdor_47_14") == std::string_view::npos);
    });
    CHECK(listed > 0);
    // Its neighbour outside the deleted block is still there.
    CHECK(fs.read("World\\Maps\\Kalimdor\\Kalimdor_44_14.adt").value_or(std::vector<std::uint8_t>{}).size() == 460992u);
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
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    std::size_t dbcs = 0;
    fs.list("DBFilesClient\\*.dbc", [&](std::string_view) { ++dbcs; });
    CHECK(dbcs == 245); // 246 listed; patch-enUS.MPQ deletes CharVariations.dbc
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

TEST_CASE("vfs: prefetched bytes are handed to the next read") {
    ow::vfs::FileSystem const fs; // nothing mounted: only the cache can answer
    CHECK_FALSE(fs.read("World\\Fake.m2").has_value());
    fs.keep("world/FAKE.m2", {1, 2, 3});
    const auto bytes = fs.read("World\\Fake.m2"); // case and separators don't matter
    REQUIRE(bytes.has_value());
    CHECK(*bytes == std::vector<std::uint8_t>{1, 2, 3});
    CHECK_FALSE(fs.read("World\\Fake.m2").has_value()); // taken, not copied

    // The cache is bounded: old entries go first.
    const std::vector<std::uint8_t> big(ow::vfs::FileSystem::kPrefetchBudget / 4, 7);
    for (int i = 0; i < 5; ++i) {
        fs.keep("big" + std::to_string(i), big);
    }
    CHECK_FALSE(fs.read("big0").has_value());
    CHECK(fs.read("big4").has_value());
}

// The client's loose files (T-0244): SimpleHTML's file="tos.html" is Data/enUS/tos.html, and CreditsFrame's
// "credits.html" is Credits.html there - the client runs on Windows, where case does not matter.
TEST_CASE("vfs: loose files under Data/<locale>" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    CHECK_FALSE(fs.readLoose("tos.html").has_value()); // nothing before mountClient
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto tos = ow::test::requireValue(fs.readLoose("tos.html"));
    REQUIRE(tos.size() > 3);
    CHECK(tos[0] == 0xEF); // a UTF-8 byte order mark, then <html>
    CHECK(fs.readLoose("CREDITS.HTML").has_value());
    CHECK_FALSE(fs.readLoose("..\\Wow.exe").has_value());
    CHECK_FALSE(fs.readLoose("nothing.html").has_value());
}

TEST_CASE("vfs: readLoose does not throw on an unreadable subdirectory") {
    namespace fsys = std::filesystem;
    const auto root = ow::test::tempDir("vfs-readloose-perms");
    const auto data = root / "Data";
    fsys::create_directories(data / "Blocked");
    // No read/execute permission: opening this directory for iteration must fail without throwing.
    std::error_code ec;
    fsys::permissions(data / "Blocked", fsys::perms::none, fsys::perm_options::replace, ec);

    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(root) == 0);
    CHECK_FALSE(fs.readLoose("Blocked/secret.txt").has_value());

    // Restore so the next run's tempDir cleanup can remove it.
    fsys::permissions(data / "Blocked", fsys::perms::owner_all, fsys::perm_options::replace, ec);
    fsys::remove_all(root, ec);
}
