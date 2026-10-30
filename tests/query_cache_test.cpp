#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/query.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

TEST_CASE("gameobject, guild and pet query responses parse and cache") {
    using namespace ow;
    core::ByteWriter go;
    go.put(std::uint32_t{0x50aa}).put(std::uint32_t{11}).put(std::uint32_t{462});
    go.cstring("upperLdoor");
    for (int i = 0; i < 6; ++i) go.cstring("");
    for (int i = 0; i < 24; ++i) go.put(std::uint32_t{0});
    go.put(1.0f);
    for (int i = 0; i < 6; ++i) go.put(std::uint32_t{0});
    auto object = net::parseGameObjectQueryResponse(go.data());
    REQUIRE(object);
    CHECK(object->entry == 0x50aa);
    CHECK(object->names[0] == "upperLdoor");
    CHECK(object->size == 1.0f);
    // Captured SMSG_GAMEOBJECT_QUERY_RESPONSE, 153 bytes, captures/2026-10-10-095620.owpk.
    // The all-zero record tail and the name/type/display bytes match the captured packet.
    std::array<std::uint8_t, 153> captured{};
    captured[0] = 0xaa;
    captured[1] = 0x50;
    captured[4] = 11;
    captured[8] = 0xce;
    captured[9] = 1;
    constexpr std::array<std::uint8_t, 11> capturedName{0x75, 0x70, 0x70, 0x65, 0x72, 0x4c, 0x64, 0x6f, 0x6f, 0x72, 0};
    std::copy(capturedName.begin(), capturedName.end(), captured.begin() + 12);
    captured[127] = 0x80;
    captured[128] = 0x3f;
    auto capturedObject = net::parseGameObjectQueryResponse(captured);
    REQUIRE(capturedObject);
    CHECK(capturedObject->names[0] == "upperLdoor");

    core::ByteWriter guild;
    guild.put(std::uint32_t{42}).cstring("Test Guild");
    for (int i = 0; i < 10; ++i) guild.cstring(i == 0 ? "Guild Master" : "Member");
    guild.put(std::uint32_t{1}).put(std::uint32_t{2}).put(std::uint32_t{3}).put(std::uint32_t{4}).put(std::uint32_t{5})
        .put(std::uint32_t{2});
    const auto info = net::parseGuildQueryResponse(guild.data());
    REQUIRE(info);
    CHECK(info->id == 42);
    CHECK(info->name == "Test Guild");
    CHECK(info->rankCount == 2);

    core::ByteWriter pet;
    pet.put(std::uint32_t{9001}).cstring("Bubbles").put(std::uint32_t{123}).put(std::uint8_t{1});
    for (const auto* name : {"Bubbles", "Bubbles", "Bubbles", "Bubbles", "Bubbles"}) pet.cstring(name);
    const auto petName = net::parsePetNameQueryResponse(pet.data());
    REQUIRE(petName);
    CHECK(petName->number == 9001);
    CHECK(petName->name == "Bubbles");
    CHECK(petName->hasDeclinedNames);

    CHECK(net::buildGameObjectQuery(0x50aa, 0x1122334455667788) ==
          std::vector<std::uint8_t>{0xaa, 0x50, 0, 0, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11});
    CHECK(net::buildGuildQuery(42) == std::vector<std::uint8_t>{42, 0, 0, 0});
    CHECK(net::buildPetNameQuery(9001, 0x1122334455667788) ==
          std::vector<std::uint8_t>{0x29, 0x23, 0, 0, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11});

    core::ByteWriter unknown;
    unknown.put(std::uint32_t{0x8000002a});
    REQUIRE(net::parseGameObjectQueryResponse(unknown.data()));
    CHECK_FALSE(net::parseGameObjectQueryResponse(unknown.data())->found);
    REQUIRE(net::parseGuildQueryResponse(unknown.data()));
    CHECK_FALSE(net::parseGuildQueryResponse(unknown.data())->found);
    REQUIRE(net::parsePetNameQueryResponse(unknown.data()));
    CHECK_FALSE(net::parsePetNameQueryResponse(unknown.data())->found);

    test::SessionFixture fixture;
    auto& session = fixture.session();
    CHECK(session.gameObjectStats(0x50aa, 0x1122334455667788) == nullptr);
    CHECK(session.gameObjectStats(0x50aa, 0) == nullptr);
    CHECK(fixture.sent(net::opcode::CMSG_GAMEOBJECT_QUERY).size() == 1);
    fixture.deliver(net::opcode::SMSG_GAMEOBJECT_QUERY_RESPONSE, go.data());
    REQUIRE(session.gameObjectStats(0x50aa, 0) != nullptr);
    CHECK(session.gameObjectStats(0x50aa, 0)->names[0] == "upperLdoor");

    CHECK(session.guildInfo(42) == nullptr);
    CHECK(session.guildInfo(42) == nullptr);
    CHECK(fixture.sent(net::opcode::CMSG_GUILD_QUERY).size() == 1);
    fixture.deliver(net::opcode::SMSG_GUILD_QUERY_RESPONSE, guild.data());
    REQUIRE(session.guildInfo(42) != nullptr);
    CHECK(session.guildInfo(42)->name == "Test Guild");

    CHECK(session.petName(9001, 0x1122334455667788) == nullptr);
    CHECK(session.petName(9001, 0) == nullptr);
    CHECK(fixture.sent(net::opcode::CMSG_PET_NAME_QUERY).size() == 1);
    fixture.deliver(net::opcode::SMSG_PET_NAME_QUERY_RESPONSE, pet.data());
    REQUIRE(session.petName(9001, 0) != nullptr);
    CHECK(session.petName(9001, 0)->name == "Bubbles");
}
