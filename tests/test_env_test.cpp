#include "test_env.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

TEST_CASE("test env: scratch directory is per process and stable within it") {
    const auto dir = ow::test::tempDir("test-env-pid");
    CHECK(dir.parent_path() == std::filesystem::temp_directory_path());
    CHECK(dir.filename().string().ends_with("-" + std::to_string(::getpid())));

    const auto marker = dir / "marker";
    {
        std::ofstream out(marker, std::ios::binary);
        out << "kept";
    }
    CHECK(std::filesystem::exists(marker));

    const auto again = ow::test::tempDir("test-env-pid");
    CHECK(again == dir);
    CHECK(std::filesystem::exists(again / "marker"));

    const auto other = ow::test::tempDir("test-env-pid-other");
    CHECK(other != dir);
    CHECK_FALSE(std::filesystem::exists(other / "marker"));
}

TEST_CASE("test env: stale scratch contents are cleared on first use") {
    const auto dir =
        std::filesystem::temp_directory_path() / ("openwow-test-test-env-stale-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    {
        std::ofstream out(dir / "stale", std::ios::binary);
        out << "left by an earlier process";
    }
    REQUIRE(std::filesystem::exists(dir / "stale"));

    CHECK(ow::test::tempDir("test-env-stale") == dir);
    CHECK_FALSE(std::filesystem::exists(dir / "stale"));
}
