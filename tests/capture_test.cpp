#include "test_env.hpp"

#include "ow/net/capture.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

TEST_CASE("capture: serialize/parse round trip") {
    ow::net::Capture c;
    c.build = 12340;
    c.startUnixTime = 1'791'600'000;
    c.packets.push_back(
        {.direction = ow::net::Direction::ServerToClient, .timeMs = 5, .opcode = 0x1EC, .payload = {1, 2, 3, 4}});
    c.packets.push_back({.direction = ow::net::Direction::ClientToServer, .timeMs = 9, .opcode = 0x1ED, .payload = {}});

    auto parsed = ow::net::parseCapture(ow::net::serializeCapture(c));
    REQUIRE(parsed.has_value());
    CHECK(parsed->build == 12340);
    CHECK(parsed->startUnixTime == c.startUnixTime);
    REQUIRE(parsed->packets.size() == 2);
    CHECK(parsed->packets[0].direction == ow::net::Direction::ServerToClient);
    CHECK(parsed->packets[0].opcode == 0x1EC);
    CHECK(parsed->packets[0].payload == std::vector<std::uint8_t>{1, 2, 3, 4});
    CHECK(parsed->packets[1].timeMs == 9);
    CHECK(parsed->packets[1].payload.empty());
}

TEST_CASE("capture: a truncated tail keeps the complete records") {
    ow::net::Capture c;
    c.packets.push_back(
        {.direction = ow::net::Direction::ClientToServer, .timeMs = 1, .opcode = 0x37, .payload = {7, 7}});
    c.packets.push_back(
        {.direction = ow::net::Direction::ClientToServer, .timeMs = 2, .opcode = 0x37, .payload = {8, 8, 8}});
    auto bytes = ow::net::serializeCapture(c);
    bytes.resize(bytes.size() - 2);
    auto parsed = ow::net::parseCapture(bytes);
    REQUIRE(parsed.has_value());
    CHECK(parsed->packets.size() == 1);
}

TEST_CASE("capture: rejects bad magic") {
    CHECK_FALSE(ow::net::parseCapture({'N', 'O', 'P', 'E', 1, 0, 0, 0}).has_value());
}

TEST_CASE("capture: CaptureFileWriter.append and readCapture round trip through a file") {
    const auto path = ow::test::tempDir("capture") / "append-round.owpk";
    const std::vector<std::uint8_t> hello{1, 2, 3};
    {
        auto writer = ow::net::CaptureFileWriter::create(path, 12340);
        REQUIRE(writer.has_value());
        writer->append(ow::net::Direction::ServerToClient, 0x01EC, hello);
        writer->append(ow::net::Direction::ClientToServer, 0x0037, {});
    } // the writer is gone, so the file is closed and flushed

    const auto parsed = ow::net::readCapture(path);
    REQUIRE(parsed.has_value());
    CHECK(parsed->build == 12340);
    REQUIRE(parsed->packets.size() == 2);
    CHECK(parsed->packets[0].direction == ow::net::Direction::ServerToClient);
    CHECK(parsed->packets[0].opcode == 0x01EC);
    CHECK(parsed->packets[0].payload == hello);
    CHECK(parsed->packets[0].timeMs <= 10'000); // written ms since the capture started
    CHECK(parsed->packets[1].direction == ow::net::Direction::ClientToServer);
    CHECK(parsed->packets[1].payload.empty());
    CHECK_FALSE(ow::net::readCapture(path.parent_path() / "openwow-no-such.owpk").has_value());
}

TEST_CASE("capture: loadOpcodeNames reads an Opcodes.h snippet") {
    const auto path = ow::test::tempDir("capture") / "Opcodes.h";
    {
        std::ofstream out(path);
        out << "#ifndef DEFINES_MISC_H\n"
               "#define DEFINES_MISC_H\n"
               "\n"
               "enum OpcodesList\n"
               "{\n"
               "    CMSG_PING                  = 0x001EE2,\n"
               "\n"
               "    SMSG_AUTH_CHALLENGE        = 0x1DC1,\n"
               "    // MSG_MOVE_JUMP        = 0x0BB, commented out: not a definition\n"
               "    MSG_MOVE_HEARTBEAT         = 0x1D9,\n"
               "};\n";
    }
    const auto names = ow::net::loadOpcodeNames(path);
    REQUIRE(names.has_value());
    REQUIRE(names->size() == 3);
    CHECK(names->at(0x1EE2) == "CMSG_PING");
    CHECK(names->at(0x1DC1) == "SMSG_AUTH_CHALLENGE");
    CHECK(names->at(0x1D9) == "MSG_MOVE_HEARTBEAT");

    const auto empty = ow::test::tempDir("capture") / "Opcodes-empty.h";
    {
        std::ofstream out(empty);
        out << "// no definitions here: UNIT_GUID = 0x1 does not count\n";
    }
    CHECK_FALSE(ow::net::loadOpcodeNames(empty).has_value());

    // More than 8 hex digits does not fit an opcode: the line is not a definition (it used to wrap to 0).
    const auto wide = ow::test::tempDir("capture") / "Opcodes-wide.h";
    {
        std::ofstream out(wide);
        out << "    CMSG_TOO_WIDE = 0x123456789,\n    SMSG_FINE = 0x2A,\n";
    }
    const auto narrow = ow::net::loadOpcodeNames(wide);
    REQUIRE(narrow.has_value());
    CHECK(narrow->size() == 1);
    CHECK(narrow->at(0x2A) == "SMSG_FINE");
    CHECK_FALSE(narrow->contains(0));
    CHECK_FALSE(ow::net::loadOpcodeNames(ow::test::tempDir("capture") / "openwow-no-such.h").has_value());
}
