#include "ow/net/capture.hpp"

#include <doctest/doctest.h>

TEST_CASE("capture: serialize/parse round trip") {
    ow::net::Capture c;
    c.build = 12340;
    c.startUnixTime = 1'791'600'000;
    c.packets.push_back({ow::net::Direction::ServerToClient, 5, 0x1EC, {1, 2, 3, 4}});
    c.packets.push_back({ow::net::Direction::ClientToServer, 9, 0x1ED, {}});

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
    c.packets.push_back({ow::net::Direction::ClientToServer, 1, 0x37, {7, 7}});
    c.packets.push_back({ow::net::Direction::ClientToServer, 2, 0x37, {8, 8, 8}});
    auto bytes = ow::net::serializeCapture(c);
    bytes.resize(bytes.size() - 2);
    auto parsed = ow::net::parseCapture(bytes);
    REQUIRE(parsed.has_value());
    CHECK(parsed->packets.size() == 1);
}

TEST_CASE("capture: rejects bad magic") {
    CHECK_FALSE(ow::net::parseCapture({'N', 'O', 'P', 'E', 1, 0, 0, 0}).has_value());
}
