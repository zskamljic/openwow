#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/death.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

using namespace ow::net;

// A payload exactly as AzerothCore's Spell::SendResurrectRequest writes it (Spell.cpp:5401): the
// healer's full u64 guid, the name length, the name with its terminator, the resurrection-sickness
// byte. The client reads it in FUN_006DBD00 with GetGuid64, GetUInt32, a string of that length and two
// bytes.
TEST_CASE("net: SMSG_RESURRECT_REQUEST carries the healer and their name") {
    ow::core::ByteWriter w;
    w.put(std::uint64_t{0x00000000000003EB}); // a player's guid is a plain number
    w.put(std::uint32_t{7});                  // "Chetta" plus its terminator: 7 bytes
    w.cstring("Chetta");
    w.put(std::uint8_t{0});                   // a player heals us: no resurrection sickness
    const auto payload = std::move(w).data();

    const auto parsed = parseResurrectRequest(payload);
    REQUIRE(parsed);
    CHECK(parsed->resurrector == 0x3EB);
    CHECK(parsed->resurrectorName == "Chetta"); // the terminator is not part of the name
    CHECK(parsed->resurrectionSickness == 0);
    CHECK(parsed->delayMs == 0);
}

TEST_CASE("net: SMSG_RESURRECT_REQUEST from an NPC heal carries the sickness flag") {
    // Same shape with an empty name (an item or a scripted spell) and the sickness flag set.
    ow::core::ByteWriter w;
    w.put(std::uint64_t{0xF1300002D1000300});
    w.put(std::uint32_t{1});
    w.cstring("");
    w.put(std::uint8_t{1});
    const auto parsed = parseResurrectRequest(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->resurrector == 0xF1300002D1000300);
    CHECK(parsed->resurrectorName.empty());
    CHECK(parsed->resurrectionSickness == 1);
}

TEST_CASE("net: SMSG_RESURRECT_REQUEST takes the optional resurrection delay") {
    // AzerothCore appends a u32 delay for an instant resurrection (a no-timer spell), and the client
    // only ever reads a second byte there - so the tail is optional and must not break the parse.
    ow::core::ByteWriter w;
    w.put(std::uint64_t{0x3EB});
    w.put(std::uint32_t{1});
    w.cstring("");
    w.put(std::uint8_t{0});
    w.put(std::uint32_t{2000});
    const auto parsed = parseResurrectRequest(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->delayMs == 2000);
}

TEST_CASE("net: SMSG_RESURRECT_REQUEST rejects a truncated packet") {
    const std::vector<std::uint8_t> empty{};
    CHECK_FALSE(parseResurrectRequest(empty).has_value());
    // A name longer than the rest of the packet.
    const std::vector<std::uint8_t> lying = {0xEB, 0x03, 0, 0, 0, 0, 0, 0, // the guid
                                             0xFF, 0, 0, 0,             // says 255 bytes of name
                                             'a', 'b'};               // two
    CHECK_FALSE(parseResurrectRequest(lying).has_value());
}

TEST_CASE("net: CMSG_REPOP_REQUEST is the one byte the client sends") {
    // FUN_006D2950: PutUInt32(0x15A) then PutUInt8(confirm). Both 0 and 1 occur in the client; the
    // server skips the byte (AzerothCore's read_skip<uint8>), so it is ours to guess and cheap.
    CHECK(buildReleaseSpirit().size() == 1);
    CHECK(buildReleaseSpirit()[0] == 0);
    const auto confirm = buildReleaseSpirit(1);
    REQUIRE(confirm.size() == 1);
    CHECK(confirm[0] == 1);
}

TEST_CASE("net: CMSG_RESURRECT_RESPONSE is the healer's full guid and a status byte") {
    // FUN_006D1D30: PutUInt32(0x15C), PutUInt64(guid), PutUInt8(status).
    const auto accept = buildResurrectResponse(0x00000000000003EB, 1);
    REQUIRE(accept.size() == 9);
    ow::core::ByteReader r(accept);
    CHECK(r.get<std::uint64_t>() == 0x3EB);
    CHECK(r.get<std::uint8_t>() == 1);
    CHECK(r.remaining() == 0);

    const auto decline = buildResurrectResponse(0x00000000000003EB, 0);
    REQUIRE(decline.size() == 9);
    CHECK(decline[8] == 0);
}