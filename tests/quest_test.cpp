/// @file quest_test.cpp
/// Quest giver status (T-0191): SMSG_QUESTGIVER_STATUS (0x183) and SMSG_QUESTGIVER_STATUS_MULTIPLE (0x418), whose
/// readers are the quest-giver dispatcher 0x006D7F10's branches 0x006D11C0 and 0x006D1230, plus the query the client
/// sends for each quest giver it creates (CMSG_QUESTGIVER_STATUS_QUERY, 0x182) and Session's per-npc state.
#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/quest.hpp"
#include "ow/net/update_fields.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace {

using ow::core::ByteWriter;

// SMSG_QUESTGIVER_STATUS, 9 bytes, from captures/2026-10-11-185601.owpk: creature 0xF130000337000325, status 8.
constexpr std::array<std::uint8_t, 9> kGiver8{0x25, 0x03, 0x00, 0x37, 0x03, 0x00, 0x30, 0xf1, 0x08};
// ... and creature 0xF1300000FD000486 with status 1 (unavailable), from the same capture.
constexpr std::array<std::uint8_t, 9> kGiver1{0x86, 0x04, 0x00, 0xfd, 0x00, 0x00, 0x30, 0xf1, 0x01};

// SMSG_QUESTGIVER_STATUS_MULTIPLE, 121 bytes with 13 entries, from captures/2026-10-13-165914.owpk.
constexpr std::array<std::uint8_t, 121> kMultiple{
    0x0d, 0x00, 0x00, 0x00, 0x68, 0x1a, 0x00, 0xe9, 0x17, 0x00, 0x30, 0xf1, 0x00, 0xf6, 0x17, 0x00, 0x48, 0x01,
    0x00, 0x30, 0xf1, 0x00, 0xf7, 0x17, 0x00, 0x7a, 0x1a, 0x00, 0x30, 0xf1, 0x00, 0xaa, 0x17, 0x00, 0xa4, 0x2e,
    0x00, 0x30, 0xf1, 0x00, 0xe3, 0x17, 0x00, 0x9f, 0x03, 0x00, 0x30, 0xf1, 0x00, 0xf8, 0x17, 0x00, 0x27, 0x01,
    0x00, 0x30, 0xf1, 0x00, 0xf9, 0x17, 0x00, 0x79, 0x01, 0x00, 0x30, 0xf1, 0x00, 0xfc, 0x17, 0x00, 0xfd, 0x00,
    0x00, 0x30, 0xf1, 0x01, 0xe4, 0x17, 0x00, 0xf1, 0x00, 0x00, 0x30, 0xf1, 0x01, 0xec, 0x17, 0x00, 0xf0, 0x00,
    0x00, 0x30, 0xf1, 0x01, 0xeb, 0x17, 0x00, 0x91, 0x03, 0x00, 0x30, 0xf1, 0x00, 0x6f, 0x17, 0x00, 0x95, 0x03,
    0x00, 0x30, 0xf1, 0x00, 0xee, 0x17, 0x00, 0x02, 0x02, 0x00, 0x30, 0xf1, 0x00,
};

// A creature with UNIT_NPC_FLAGS 0x2, the quest-giver flag the original checks before it stores a status.
ow::test::Fields questNpc() { return {{ow::net::uf::UNIT_NPC_FLAGS, 0x2}}; }

std::vector<std::uint8_t> bytesOf(std::span<const std::uint8_t> data) { return {data.begin(), data.end()}; }

} // namespace

TEST_CASE("quest: CMSG_QUESTGIVER_STATUS_QUERY is the npc's guid") {
    // The original's 0x182 right after entering the world (captures/2026-10-13-165914.owpk, 664 s).
    const auto query = ow::net::buildQuestGiverStatusQuery(0xF1300002020017EEULL);
    CHECK(query == std::vector<std::uint8_t>{0xee, 0x17, 0x00, 0x02, 0x02, 0x00, 0x30, 0xf1});
}

TEST_CASE("quest: SMSG_QUESTGIVER_STATUS is a guid and a status byte") {
    const auto giver = ow::net::parseQuestGiverStatus(kGiver8);
    REQUIRE(giver.has_value());
    CHECK(giver->guid == 0xF130000337000325ULL);
    CHECK(giver->status == 8);

    const auto unavailable = ow::net::parseQuestGiverStatus(kGiver1);
    REQUIRE(unavailable.has_value());
    CHECK(unavailable->guid == 0xF1300000FD000486ULL);
    CHECK(unavailable->status == 1);
}

TEST_CASE("quest: SMSG_QUESTGIVER_STATUS built the way the server builds it") {
    ByteWriter w;
    w.put(std::uint64_t{0xF1300000FD000486ULL}).put(std::uint8_t{1});
    const auto built = ow::net::parseQuestGiverStatus(w.data());
    REQUIRE(built.has_value());
    CHECK(built->guid == 0xF1300000FD000486ULL);
    CHECK(built->status == 1);
}

TEST_CASE("quest: a truncated or short status packet is an error") {
    CHECK_FALSE(ow::net::parseQuestGiverStatus({}).has_value());
    CHECK_FALSE(ow::net::parseQuestGiverStatus(std::span{kGiver8}.first(8)).has_value());
    // Extra bytes after the status are the server's business; the original reads what it needs.
    auto longer = bytesOf(kGiver8);
    longer.push_back(0xff);
    CHECK(ow::net::parseQuestGiverStatus(longer).has_value());
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("quest: SMSG_QUESTGIVER_STATUS_MULTIPLE from a capture") {
    const auto givers = ow::net::parseQuestGiverStatusMultiple(kMultiple);
    REQUIRE(givers.has_value());
    REQUIRE(givers->size() == 13);
    // A sample of the entries: the first, the three the server marked unavailable, and the last.
    CHECK((*givers)[0].guid == 0xF1300017E9001A68ULL);
    CHECK((*givers)[0].status == 0);
    CHECK((*givers)[7].guid == 0xF1300000FD0017FCULL);
    CHECK((*givers)[7].status == 1);
    CHECK((*givers)[8].status == 1);
    CHECK((*givers)[9].status == 1);
    CHECK((*givers)[12].guid == 0xF1300002020017EEULL);
    CHECK((*givers)[12].status == 0);
    CHECK(std::ranges::count_if(*givers, [](const auto& g) { return g.status == 1; }) == 3);
    for (const auto& g : *givers) {
        CHECK(g.guid != 0);
    }
}

TEST_CASE("quest: an empty status list") {
    ByteWriter empty;
    empty.put(std::uint32_t{0});
    const auto none = ow::net::parseQuestGiverStatusMultiple(empty.data());
    REQUIRE(none.has_value());
    CHECK(none->empty());
}

TEST_CASE("quest: a status list whose count lies about its bytes is refused") {
    // Four bytes are the count and nothing else: not even the count itself can be read.
    CHECK_FALSE(ow::net::parseQuestGiverStatusMultiple({}).has_value());

    // The count is bounded by the bytes that follow, so a lying one is refused instead of read past.
    ByteWriter lying;
    lying.put(std::uint32_t{0xFFFFFFFFu}).put(std::uint64_t{0x1}).put(std::uint8_t{0});
    const auto refused = ow::net::parseQuestGiverStatusMultiple(lying.data());
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().find("4294967295") != std::string::npos); // the message names the count

    // A count that fits the bytes but whose last entry is cut short is a truncation, not a bad count.
    const auto shortList = bytesOf(std::span{kMultiple}.first(kMultiple.size() - 1));
    CHECK_FALSE(ow::net::parseQuestGiverStatusMultiple(shortList).has_value());
}

TEST_CASE("session: a quest giver asks for its status as it is made, and keeps the answer") {
    ow::test::SessionFixture f;
    // Entering the world asks nothing at once: the original sends 0x417 only on quest events (T-0276).
    CHECK(f.sent(ow::net::opcode::CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY).empty());

    // Each quest giver created asks with its guid (vtable +0x50 -> 0x006D5000); a plain creature does not.
    constexpr std::uint64_t kNpc8 = 0xF130000337000325ULL;
    f.create(kNpc8, ow::net::ObjectTypeId::Unit, questNpc());
    f.create(0xF130000000000999ULL, ow::net::ObjectTypeId::Unit, {});
    const auto queries = f.sent(ow::net::opcode::CMSG_QUESTGIVER_STATUS_QUERY);
    REQUIRE(queries.size() == 1);
    CHECK(queries.front() == ow::net::buildQuestGiverStatusQuery(kNpc8));
    CHECK(queries.front().size() == 8);

    // The answer: the npc keeps it until the object goes.
    CHECK(f.session().questGiverStatus(kNpc8) == 0); // nothing said about it yet
    f.deliver(ow::net::opcode::SMSG_QUESTGIVER_STATUS, bytesOf(kGiver8));
    CHECK(f.session().questGiverStatus(kNpc8) == 8);
    CHECK(f.session().questGiverStatus(0x1234) == 0); // an npc we were never told about
}

TEST_CASE("session: a status is kept only on a quest giver we can see, as the original keeps it on the object") {
    ow::test::SessionFixture f;
    // The capture's list names npcs this session never saw: the original finds no object and drops them.
    constexpr std::uint64_t kUnseen = 0xF1300000FD0017FCULL;
    f.deliver(ow::net::opcode::SMSG_QUESTGIVER_STATUS_MULTIPLE, bytesOf(kMultiple));
    CHECK(f.session().questGiverStatus(kUnseen) == 0);

    // A creature without UNIT_NPC_FLAGS 0x2 is no quest giver (0x007192C0), so its status is dropped too.
    constexpr std::uint64_t kNpc8 = 0xF130000337000325ULL;
    f.create(kNpc8, ow::net::ObjectTypeId::Unit, {{ow::net::uf::UNIT_NPC_FLAGS, 0x1}}); // gossip only
    f.deliver(ow::net::opcode::SMSG_QUESTGIVER_STATUS, bytesOf(kGiver8));
    CHECK(f.session().questGiverStatus(kNpc8) == 0);

    // A game object of type 2 (GAMEOBJECT_BYTES_1 byte 1, 0x0070F7B0) is one; a chest (type 3) is not.
    constexpr std::uint64_t kPoster = 0xF110000000000101ULL;
    constexpr std::uint64_t kChest = 0xF110000000000102ULL;
    f.create(kPoster, ow::net::ObjectTypeId::GameObject, {{ow::net::uf::GAMEOBJECT_BYTES_1, 2U << 8}});
    f.create(kChest, ow::net::ObjectTypeId::GameObject, {{ow::net::uf::GAMEOBJECT_BYTES_1, 3U << 8}});
    ByteWriter w;
    w.put(std::uint32_t{2}).put(kPoster).put(std::uint8_t{8}).put(kChest).put(std::uint8_t{8});
    f.deliver(ow::net::opcode::SMSG_QUESTGIVER_STATUS_MULTIPLE, w.data());
    CHECK(f.session().questGiverStatus(kPoster) == 8);
    CHECK(f.session().questGiverStatus(kChest) == 0);
}

TEST_CASE("session: an npc's status goes away with the npc, and a bad packet changes nothing") {
    ow::test::SessionFixture f;
    constexpr std::uint64_t kNpc8 = 0xF130000337000325ULL;
    constexpr std::uint64_t kNpc1 = 0xF1300000FD0017FCULL;
    f.create(kNpc8, ow::net::ObjectTypeId::Unit, questNpc());
    f.create(kNpc1, ow::net::ObjectTypeId::Unit, questNpc());
    f.deliver(ow::net::opcode::SMSG_QUESTGIVER_STATUS, bytesOf(kGiver8));
    f.deliver(ow::net::opcode::SMSG_QUESTGIVER_STATUS_MULTIPLE, bytesOf(kMultiple));
    REQUIRE(f.session().questGiverStatus(kNpc8) == 8);
    REQUIRE(f.session().questGiverStatus(kNpc1) == 1);

    // The status lives on the object, so destroying the npc drops it (orig: 0x00744400 on the object).
    ByteWriter destroy;
    destroy.put(kNpc8).put(std::uint8_t{0}); // guid, "died"
    f.deliver(ow::net::opcode::SMSG_DESTROY_OBJECT, destroy.data());
    CHECK(f.session().questGiverStatus(kNpc8) == 0);
    CHECK(f.session().questGiverStatus(kNpc1) == 1); // the other one is untouched

    // A malformed packet is counted as a parse error and changes nothing.
    const auto errors = f.session().stats().parseErrors;
    f.deliver(ow::net::opcode::SMSG_QUESTGIVER_STATUS, std::vector<std::uint8_t>{0x01});
    CHECK(f.session().stats().parseErrors == errors + 1);
    CHECK(f.session().questGiverStatus(kNpc1) == 1);
}
