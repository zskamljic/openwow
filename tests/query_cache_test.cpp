#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/query.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <vector>

namespace {

std::vector<std::uint8_t> gameObjectResponse() {
    ow::core::ByteWriter packet;
    packet.put(std::uint32_t{0x50aa}).put(std::uint32_t{11}).put(std::uint32_t{462});
    packet.cstring("upperLdoor");
    for (int i = 0; i < 6; ++i) {
        packet.cstring("");
    }
    for (int i = 0; i < 24; ++i) {
        packet.put(std::uint32_t{0});
    }
    packet.put(1.0f);
    for (int i = 0; i < 6; ++i) {
        packet.put(std::uint32_t{0});
    }
    return std::move(packet).data();
}

std::vector<std::uint8_t> guildResponse() {
    ow::core::ByteWriter packet;
    packet.put(std::uint32_t{42}).cstring("Test Guild");
    for (int i = 0; i < 10; ++i) {
        packet.cstring(i == 0 ? "Guild Master" : "Member");
    }
    packet.put(std::uint32_t{1})
        .put(std::uint32_t{2})
        .put(std::uint32_t{3})
        .put(std::uint32_t{4})
        .put(std::uint32_t{5})
        .put(std::uint32_t{2});
    return std::move(packet).data();
}

std::vector<std::uint8_t> petResponse() {
    ow::core::ByteWriter packet;
    packet.put(std::uint32_t{9001}).cstring("Bubbles").put(std::uint32_t{123}).put(std::uint8_t{1});
    for (int i = 0; i < 5; ++i) {
        packet.cstring("Bubbles");
    }
    return std::move(packet).data();
}

} // namespace

TEST_CASE("net: gameobject query response parses captured bytes") {
    using namespace ow;
    const auto built = gameObjectResponse();
    const auto object = net::parseGameObjectQueryResponse(built);
    REQUIRE(object);
    CHECK(object->entry == 0x50aa);
    CHECK(object->names[0] == "upperLdoor");
    CHECK(object->size == 1.0f);

    // Captured SMSG_GAMEOBJECT_QUERY_RESPONSE, 153 bytes, captures/2026-10-10-095620.owpk.
    std::array<std::uint8_t, 153> captured{};
    captured[0] = 0xaa;
    captured[1] = 0x50;
    captured[4] = 11;
    captured[8] = 0xce;
    captured[9] = 1;
    constexpr std::array<std::uint8_t, 11> kCapturedName{0x75, 0x70, 0x70, 0x65, 0x72, 0x4c, 0x64, 0x6f, 0x6f, 0x72, 0};
    std::ranges::copy(kCapturedName, std::next(captured.begin(), 12));
    captured[127] = 0x80;
    captured[128] = 0x3f;
    const auto capturedObject = net::parseGameObjectQueryResponse(captured);
    REQUIRE(capturedObject);
    CHECK(capturedObject->names[0] == "upperLdoor");
}

TEST_CASE("net: guild and pet query response parsers") {
    using namespace ow;
    const auto guild = guildResponse();
    const auto info = net::parseGuildQueryResponse(guild);
    REQUIRE(info);
    CHECK(info->id == 42);
    CHECK(info->name == "Test Guild");
    CHECK(info->rankCount == 2);

    const auto pet = petResponse();
    const auto name = net::parsePetNameQueryResponse(pet);
    REQUIRE(name);
    CHECK(name->number == 9001);
    CHECK(name->name == "Bubbles");
    CHECK(name->hasDeclinedNames);
}

TEST_CASE("net: query builders and unknown-entry responses") {
    using namespace ow;
    CHECK(net::buildGameObjectQuery(0x50aa, 0x1122334455667788) ==
          std::vector<std::uint8_t>{0xaa, 0x50, 0, 0, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11});
    CHECK(net::buildGuildQuery(42) == std::vector<std::uint8_t>{42, 0, 0, 0});
    CHECK(net::buildPetNameQuery(9001, 0x1122334455667788) ==
          std::vector<std::uint8_t>{0x29, 0x23, 0, 0, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11});

    ow::core::ByteWriter unknown;
    unknown.put(std::uint32_t{0x8000002a});
    const auto object = net::parseGameObjectQueryResponse(unknown.data());
    const auto guild = net::parseGuildQueryResponse(unknown.data());
    const auto pet = net::parsePetNameQueryResponse(unknown.data());
    REQUIRE(object);
    REQUIRE(guild);
    REQUIRE(pet);
    CHECK_FALSE(object->found);
    CHECK_FALSE(guild->found);
    CHECK_FALSE(pet->found);
}

TEST_CASE("client: Session caches and sends gameobject, guild and pet queries once") {
    using namespace ow;
    test::SessionFixture fixture;
    auto& session = fixture.session();

    CHECK(session.gameObjectStats(0x50aa, 0x1122334455667788) == nullptr);
    CHECK(session.gameObjectStats(0x50aa, 0) == nullptr);
    CHECK(fixture.sent(net::opcode::CMSG_GAMEOBJECT_QUERY).size() == 1);
    fixture.deliver(net::opcode::SMSG_GAMEOBJECT_QUERY_RESPONSE, gameObjectResponse());
    REQUIRE(session.gameObjectStats(0x50aa, 0) != nullptr);
    CHECK(session.gameObjectStats(0x50aa, 0)->names[0] == "upperLdoor");

    CHECK(session.guildInfo(42) == nullptr);
    CHECK(session.guildInfo(42) == nullptr);
    CHECK(fixture.sent(net::opcode::CMSG_GUILD_QUERY).size() == 1);
    fixture.deliver(net::opcode::SMSG_GUILD_QUERY_RESPONSE, guildResponse());
    REQUIRE(session.guildInfo(42) != nullptr);
    CHECK(session.guildInfo(42)->name == "Test Guild");

    CHECK(session.petName(9001, 0x1122334455667788) == nullptr);
    CHECK(session.petName(9001, 0) == nullptr);
    CHECK(fixture.sent(net::opcode::CMSG_PET_NAME_QUERY).size() == 1);
    fixture.deliver(net::opcode::SMSG_PET_NAME_QUERY_RESPONSE, petResponse());
    REQUIRE(session.petName(9001, 0) != nullptr);
    CHECK(session.petName(9001, 0)->name == "Bubbles");
}
