#include "test_env.hpp"

#include "ow/core/file.hpp"
#include "ow/net/capture.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace ow;

TEST_CASE("core: writeBytes writes bytes to stream") {
    std::ostringstream out;
    const std::vector<std::uint8_t> data{0x48, 0x65, 0x6C, 0x6C, 0x6F};
    CHECK(core::writeBytes(out, data));
    CHECK(out.str() == "Hello");
}

TEST_CASE("core: writeBytes reports failure on bad stream") {
    std::ostringstream out;
    out.setstate(std::ios::badbit);
    const std::vector<std::uint8_t> data{1, 2, 3};
    CHECK_FALSE(core::writeBytes(out, data));
}

TEST_CASE("core: writeFile creates and writes a file") {
    const auto dir = test::tempDir("core-file");
    const auto path = dir / "test.bin";

    const std::vector<std::uint8_t> data{0xDE, 0xAD, 0xBE, 0xEF};
    const auto result = core::writeFile(path, data);
    REQUIRE(result.has_value());

    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    std::vector<std::uint8_t> const readBack((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(readBack == data);
}

TEST_CASE("core: writeFile reports cannot create branch on bad path") {
    const auto badPath = std::filesystem::path("/nonexistent_directory_openwow_12345/test.bin");
    const std::vector<std::uint8_t> data{1, 2, 3};
    const auto result = core::writeFile(badPath, data);
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().starts_with("cannot create "));
}

// /dev/full opens, and fails every write with ENOSPC.
TEST_CASE("core: writeFile reports cannot write branch on un-writable stream") {
    if (!std::filesystem::exists("/dev/full")) {
        return;
    }
    const std::vector<std::uint8_t> data{1, 2, 3, 4};
    const auto result = core::writeFile("/dev/full", data);
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().starts_with("cannot write "));
}

TEST_CASE("net: a capture whose header cannot be written is not created") {
    if (!std::filesystem::exists("/dev/full")) {
        return;
    }
    const auto writer = net::CaptureFileWriter::create("/dev/full");
    REQUIRE_FALSE(writer.has_value());
    CHECK(writer.error().starts_with("cannot write "));
    const auto missing = net::CaptureFileWriter::create("/proc/openwow-no-such-dir/c.owpk");
    REQUIRE_FALSE(missing.has_value()); // and does not throw from create_directories
    CHECK(missing.error().starts_with("cannot create "));
}
