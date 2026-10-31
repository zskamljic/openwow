#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/death.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/update_object.hpp"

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
    w.put(std::uint8_t{0}); // a player heals us: no resurrection sickness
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
                                             0xFF, 0,    0, 0,             // says 255 bytes of name
                                             'a',  'b'};                   // two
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

TEST_CASE("net: death extras parse locations, delays, corpse queries and packed resurrection guids") {
    // Captured from build 12340 in captures/2026-10-11-185601.owpk: reclaim delay at 390.349 s,
    // release location and pre-resurrect at 797.742 s, corpse query at 798.744 s.
    const std::vector<std::uint8_t> capturedReleaseLocation = {0x00, 0x00, 0x00, 0x00, 0xF6, 0x72, 0x15, 0xC6,
                                                               0x73, 0x78, 0x17, 0xC4, 0x7B, 0xC3, 0x69, 0x42};
    const auto capturedLocation = parseDeathReleaseLocation(capturedReleaseLocation);
    REQUIRE(capturedLocation);
    CHECK(capturedLocation->map == 0);
    const std::vector<std::uint8_t> capturedNoMapLocation = {0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0,
                                                             0,    0,    0,    0,    0, 0, 0, 0};
    const auto noMapLocation = parseDeathReleaseLocation(capturedNoMapLocation);
    REQUIRE(noMapLocation);
    CHECK(noMapLocation->map == 0xFFFFFFFF);
    const std::vector<std::uint8_t> capturedDelay = {0x30, 0x75, 0x00, 0x00};
    CHECK(parseCorpseReclaimDelay(capturedDelay).value() == 30000);
    const std::vector<std::uint8_t> capturedCorpseQuery = {0x01, 0x00, 0x00, 0x00, 0x00, 0xF6, 0x72, 0x15, 0xC6,
                                                           0x73, 0x78, 0x17, 0xC4, 0x7B, 0xC3, 0x69, 0x42, 0x00,
                                                           0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    REQUIRE(parseCorpseQueryResponse(capturedCorpseQuery));
    const std::vector<std::uint8_t> capturedPreResurrect = {0x03, 0xEA, 0x03};
    CHECK(parsePreResurrect(capturedPreResurrect).value() == 0x3EA);

    ow::core::ByteWriter location;
    location.put(std::uint32_t{530}).put(1.25f).put(-2.5f).put(3.75f);
    const auto parsedLocation = parseDeathReleaseLocation(location.data());
    REQUIRE(parsedLocation);
    CHECK(parsedLocation->map == 530);
    CHECK(parsedLocation->x == doctest::Approx(1.25f));
    CHECK(parsedLocation->y == doctest::Approx(-2.5f));
    CHECK(parsedLocation->z == doctest::Approx(3.75f));

    ow::core::ByteWriter delay;
    delay.put(std::uint32_t{9000});
    CHECK(parseCorpseReclaimDelay(delay.data()).value() == 9000);
    CHECK_FALSE(parseCorpseReclaimDelay(std::span<const std::uint8_t>{}));

    ow::core::ByteWriter query;
    query.put(std::uint8_t{1}).put(std::uint32_t{0}).put(10.0f).put(20.0f).put(30.0f);
    query.put(std::uint32_t{1}).put(std::uint32_t{0});
    const auto parsedQuery = parseCorpseQueryResponse(query.data());
    REQUIRE(parsedQuery);
    CHECK(parsedQuery->found);
    CHECK(parsedQuery->map == 0);
    CHECK(parsedQuery->corpseMap == 1);
    ow::core::ByteWriter missing;
    missing.put(std::uint8_t{0});
    const auto noCorpse = parseCorpseQueryResponse(missing.data());
    REQUIRE(noCorpse);
    CHECK_FALSE(noCorpse->found);

    ow::core::ByteWriter preResurrect;
    writePackedGuid(preResurrect, 0xF1300002D1000300ull);
    const auto guid = parsePreResurrect(preResurrect.data());
    REQUIRE(guid);
    CHECK(*guid == 0xF1300002D1000300ull);
    CHECK(buildCorpseQuery().empty());
    CHECK_FALSE(parseDeathReleaseLocation(std::span<const std::uint8_t>{}));
}
