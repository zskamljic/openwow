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

TEST_CASE("quest: CMSG_QUESTGIVER_REQUEST_REWARD is the npc's guid then the quest id") {
    // 0x006D4DD0 writes the guid and the u32 quest, the same layout as CMSG_QUESTGIVER_COMPLETE_QUEST (0x006D4D40).
    const auto reward = ow::net::buildQuestGiverRequestReward(0xF130000337000325ULL, 5544);
    CHECK(reward == std::vector<std::uint8_t>{0x25, 0x03, 0x00, 0x37, 0x03, 0x00, 0x30, 0xf1, 0xa8, 0x15, 0x00, 0x00});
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

// --- When the givers are asked again (T-0276): the field callbacks that end in 0x006D50C0 / 0x006DC5A0 / 0x0071F8F0.

namespace {

namespace uf = ow::net::uf;
using ow::net::opcode::CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY;
using ow::net::opcode::CMSG_QUESTGIVER_STATUS_QUERY;

// How many 0x417 the session sent since the last call.
std::size_t multipleQueries(ow::test::SessionFixture& f) {
    const auto n = f.sent(CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY).size();
    f.transport().clearSent();
    return n;
}

// The questcache record of `quest`, needing item `item` (the layout quest_dialog_test.cpp builds).
std::vector<std::uint8_t> questNeedingItem(std::uint32_t quest, std::uint32_t item) {
    ByteWriter q;
    q.put(quest);
    for (int i = 0; i < 17; ++i) {
        q.put(std::uint32_t{0});
    }
    q.put(0.0f);
    for (int i = 0; i < 2 + 5 + 8 + 12 + 15; ++i) {
        q.put(std::uint32_t{0});
    }
    q.put(std::uint32_t{0}).put(0.0f).put(0.0f).put(std::uint32_t{0});
    q.cstring("Bandana Thieves").cstring("Bring 14 bandanas.").cstring("Details").cstring("").cstring("Done");
    for (int i = 0; i < 4 * 4; ++i) {
        q.put(std::uint32_t{0});
    }
    for (int i = 0; i < 6; ++i) { // the required items and their counts, in pairs
        q.put(std::uint32_t{i == 0 ? item : 0U}).put(std::uint32_t{i == 0 ? 14U : 0U});
    }
    for (int i = 0; i < 4; ++i) {
        q.cstring("");
    }
    return std::move(q).data();
}

} // namespace

TEST_CASE("session: coming back to life and the ghost bit ask the givers, as the capture's deaths do") {
    // Our player's fields in captures/2026-10-11-185601.owpk around its deaths (health, PLAYER_FLAGS); each step
    // checks the 0x417 the original sent right after that update (0, 1, 1, 3 and 2 of them).
    ow::test::SessionFixture f(
        {{uf::UNIT_FIELD_HEALTH, 0}, {uf::UNIT_FIELD_MAXHEALTH, 100}, {uf::PLAYER_FLAGS, 0x4000}});
    using Self = ow::test::SessionFixture;
    CHECK(multipleQueries(f) == 0);
    f.setValues(Self::kSelf, {{uf::UNIT_FIELD_HEALTH, 0x37}}); // 585.5 s: alive (0x0073F330 -> 0x0073D530)
    CHECK(multipleQueries(f) == 1);
    f.setValues(Self::kSelf, {{uf::UNIT_FIELD_HEALTH, 0}}); // 586.5 s: dead again, nothing
    CHECK(multipleQueries(f) == 0);
    f.setValues(Self::kSelf, {{uf::UNIT_FIELD_HEALTH, 0x1B}, {uf::PLAYER_FLAGS, 0}}); // 663.6 s: alive, no ghost bit
    CHECK(multipleQueries(f) == 1);
    f.setValues(Self::kSelf, {{uf::UNIT_FIELD_HEALTH, 0}, {uf::PLAYER_FLAGS, 0x4000}}); // 671.7 s: dead
    CHECK(multipleQueries(f) == 0);
    // 797.7 s: released - health 1 (alive again) and the ghost bit (0x006DF710: 0x006DC5A0, then 0x0071F8F0).
    f.setValues(Self::kSelf, {{uf::UNIT_FIELD_HEALTH, 1}, {uf::PLAYER_FLAGS, 0x10}});
    CHECK(multipleQueries(f) == 3);
    f.setValues(Self::kSelf, {{uf::UNIT_FIELD_HEALTH, 0x1B}, {uf::PLAYER_FLAGS, 0}}); // 1102 s: resurrected
    CHECK(multipleQueries(f) == 2);
}

TEST_CASE("session: the quest log, daily quests, money and a profession's skill ask the givers again") {
    ow::test::SessionFixture f;
    using Self = ow::test::SessionFixture;
    f.transport().clearSent();
    f.setValues(Self::kSelf, {{uf::PLAYER_QUEST_LOG_1_1 + (5 * 3), 783}}); // a quest in slot 3 (0x006DF370)
    CHECK(multipleQueries(f) == 1);
    f.setValues(Self::kSelf, {{uf::PLAYER_QUEST_LOG_1_1 + (5 * 3) + 1, 1}}); // its state field: no callback
    CHECK(multipleQueries(f) == 0);
    f.setValues(Self::kSelf, {{uf::PLAYER_QUEST_LOG_1_1 + (5 * 3), 783}}); // sent again unchanged: nothing
    CHECK(multipleQueries(f) == 0);
    f.setValues(Self::kSelf, {{uf::PLAYER_FIELD_DAILY_QUESTS_1 + 24, 11}}); // 0x006D9F20
    CHECK(multipleQueries(f) == 1);
    f.setValues(Self::kSelf, {{uf::PLAYER_FIELD_COINAGE, 125}}); // 0x006DA070
    CHECK(multipleQueries(f) == 1);
    // Two fields in one block: two callbacks, two queries (the client does not merge them).
    f.setValues(Self::kSelf, {{uf::PLAYER_FIELD_COINAGE, 0}, {uf::PLAYER_QUEST_LOG_1_1, 7}});
    CHECK(multipleQueries(f) == 2);

    // Skills (0x006DA4A0): slot 0 Cooking (185, a secondary skill), slot 1 Frost (6, a class's own, category 7).
    const auto skill = [](std::uint16_t slot, int field) {
        return static_cast<std::uint16_t>(uf::PLAYER_SKILL_INFO_1_1 + (slot * 3) + field);
    };
    f.setValues(Self::kSelf, {{skill(0, 0), 185}, {skill(1, 0), 6}});
    CHECK(multipleQueries(f) == 0); // the skill ids alone run no callback
    f.setValues(Self::kSelf, {{skill(0, 1), (75U << 16) | 2}});
    CHECK(multipleQueries(f) == 0); // without SkillLine.dbc nothing is known about it
    f.session().setSkillCategoryLookup([](std::uint32_t line) -> std::optional<std::uint32_t> {
        if (line == 185) {
            return 9U;
        }
        return line == 6 ? std::optional(7U) : std::nullopt;
    });
    f.setValues(Self::kSelf, {{skill(0, 1), (75U << 16) | 3}});
    CHECK(multipleQueries(f) == 1);
    f.setValues(Self::kSelf, {{skill(0, 1), (150U << 16) | 3}}); // only the maximum changed: no callback
    CHECK(multipleQueries(f) == 0);
    f.setValues(Self::kSelf, {{skill(1, 1), (75U << 16) | 4}}); // Frost: not a profession
    CHECK(multipleQueries(f) == 0);
}

TEST_CASE("session: a giver hostile to us is not asked, and a reaction change asks again or clears") {
    ow::test::SessionFixture f;
    using Self = ow::test::SessionFixture;
    constexpr std::uint64_t kFriend = 0xF130000337000325ULL;
    constexpr std::uint64_t kFoe = 0xF130000337000326ULL;
    constexpr std::uint32_t kHostileTemplate = 14;
    // The app's reaction (Hud::reaction): a unit of template 14 is hostile both ways, the rest friendly.
    f.session().setUnitReactionLookup([](const ow::object::Object& unit, const ow::object::Object& other) {
        const bool hostile = unit.u32(uf::UNIT_FIELD_FACTIONTEMPLATE) == kHostileTemplate ||
                             other.u32(uf::UNIT_FIELD_FACTIONTEMPLATE) == kHostileTemplate;
        return hostile ? 1 : 4;
    });
    f.transport().clearSent();
    const auto giver = [](std::uint32_t factionTemplate) {
        return ow::test::Fields{{uf::UNIT_NPC_FLAGS, 0x2}, {uf::UNIT_FIELD_FACTIONTEMPLATE, factionTemplate}};
    };
    f.create(kFriend, ow::net::ObjectTypeId::Unit, giver(35));
    f.create(kFoe, ow::net::ObjectTypeId::Unit, giver(kHostileTemplate));
    // 0x00729F40 on create: only the friendly giver is asked.
    auto queries = f.sent(CMSG_QUESTGIVER_STATUS_QUERY);
    REQUIRE(queries.size() == 1);
    CHECK(queries.front() == ow::net::buildQuestGiverStatusQuery(kFriend));
    f.transport().clearSent();

    // The foe turns friendly (its faction template, 0x00723680 -> 0x0071F8F0 -> vtable +0x50): it is asked now.
    f.setValues(kFoe, {{uf::UNIT_FIELD_FACTIONTEMPLATE, 35}});
    queries = f.sent(CMSG_QUESTGIVER_STATUS_QUERY);
    REQUIRE(queries.size() == 1);
    CHECK(queries.front() == ow::net::buildQuestGiverStatusQuery(kFoe));
    CHECK(multipleQueries(f) == 0);

    // The friend turns hostile: its status is cleared instead of asked.
    ByteWriter status;
    status.put(kFriend).put(std::uint8_t{8});
    f.deliver(ow::net::opcode::SMSG_QUESTGIVER_STATUS, std::move(status).data());
    REQUIRE(f.session().questGiverStatus(kFriend) == 8);
    f.transport().clearSent();
    f.setValues(kFriend, {{uf::UNIT_FIELD_FACTIONTEMPLATE, kHostileTemplate}});
    CHECK(f.sent(CMSG_QUESTGIVER_STATUS_QUERY).empty());
    CHECK(f.session().questGiverStatus(kFriend) == 0);
    // UNIT_FIELD_FLAGS bits outside 0x180 are no reaction change; 0x100 is.
    f.setValues(kFoe, {{uf::UNIT_FIELD_FLAGS, 0x8}});
    CHECK(f.sent(CMSG_QUESTGIVER_STATUS_QUERY).empty());
    f.setValues(kFoe, {{uf::UNIT_FIELD_FLAGS, 0x108}});
    CHECK(f.sent(CMSG_QUESTGIVER_STATUS_QUERY).size() == 1);
    f.transport().clearSent();

    // Our own faction changing (0x0071F8F0 on our player -> 0x006DC5A0): the givers we cannot talk to lose their
    // status, then one 0x417.
    status = {};
    status.put(kFoe).put(std::uint8_t{8});
    f.deliver(ow::net::opcode::SMSG_QUESTGIVER_STATUS, std::move(status).data());
    REQUIRE(f.session().questGiverStatus(kFoe) == 8);
    f.setValues(Self::kSelf, {{uf::UNIT_FIELD_FACTIONTEMPLATE, kHostileTemplate}});
    CHECK(multipleQueries(f) == 1);
    CHECK(f.session().questGiverStatus(kFoe) == 0);
    // SMSG_SET_FORCED_REACTIONS ends in the same (0x005D15D0).
    f.deliver(ow::net::opcode::SMSG_SET_FORCED_REACTIONS, std::vector<std::uint8_t>{0, 0, 0, 0});
    CHECK(multipleQueries(f) == 1);
}

TEST_CASE("session: an item a quest in the log needs asks the givers again once the game UI is in the world") {
    ow::test::SessionFixture f;
    using Self = ow::test::SessionFixture;
    constexpr std::uint32_t kQuest = 38;
    constexpr std::uint32_t kBandana = 752;
    constexpr std::uint32_t kLinen = 2589;
    constexpr std::uint64_t kItem = 0x4000000000001001ULL;
    constexpr std::uint64_t kOther = 0x4000000000001002ULL;
    f.setValues(Self::kSelf, {{uf::PLAYER_QUEST_LOG_1_1, kQuest}});
    (void)f.session().quest(kQuest); // the quest log asks the questcache
    f.deliver(ow::net::opcode::SMSG_QUEST_QUERY_RESPONSE, questNeedingItem(kQuest, kBandana));
    REQUIRE(f.session().quest(kQuest).record != nullptr);
    const auto item = [](std::uint32_t entry, std::uint32_t count) {
        return ow::test::Fields{
            {uf::OBJECT_FIELD_ENTRY, entry},
            {uf::ITEM_FIELD_OWNER, static_cast<std::uint32_t>(Self::kSelf)},
            {uf::ITEM_FIELD_STACK_COUNT, count},
        };
    };
    (void)multipleQueries(f);
    // The login's items come before GameUI_EnterWorld: nothing (0x0070AA40 tests 0x00BD0792).
    f.createStill(kItem, ow::net::ObjectTypeId::Item, item(kBandana, 1));
    CHECK(multipleQueries(f) == 0);
    // Its count changing asks (0x00707720), whenever it happens.
    f.setValues(kItem, {{uf::ITEM_FIELD_STACK_COUNT, 2}});
    CHECK(multipleQueries(f) == 1);
    f.session().setGameUiInWorld();
    f.createStill(kOther, ow::net::ObjectTypeId::Item, item(kLinen, 1)); // no quest needs it
    CHECK(multipleQueries(f) == 0);
    ByteWriter destroy;
    destroy.put(kItem).put(std::uint8_t{0});
    f.deliver(ow::net::opcode::SMSG_DESTROY_OBJECT, std::move(destroy).data()); // 0x0070AFC0
    CHECK(multipleQueries(f) == 1);
    f.createStill(kItem, ow::net::ObjectTypeId::Item, item(kBandana, 1));
    CHECK(multipleQueries(f) == 1);
}

TEST_CASE("quest: CMSG_TAXINODE_STATUS_QUERY is the npc's guid, SMSG_TAXINODE_STATUS a guid and a byte") {
    constexpr std::uint64_t kNpc = 0xF130000000000123ULL;
    ByteWriter guid;
    guid.put(kNpc);
    CHECK(ow::net::buildTaxiNodeStatusQuery(kNpc) == guid.data());

    // AzerothCore's SendTaxiStatus: the guid, then 1 when we know the node.
    ByteWriter w;
    w.put(kNpc).put(std::uint8_t{1});
    const auto read = ow::net::parseTaxiNodeStatus(w.data());
    CHECK_FALSE(read.truncated);
    CHECK(read.status.guid == kNpc);
    CHECK(read.status.known == 1);

    // 0x006D5FC0's reads give zeros past the end: the guid alone is an unknown node, still taken.
    const auto shortRead = ow::net::parseTaxiNodeStatus(guid.data());
    CHECK(shortRead.truncated);
    CHECK(shortRead.status.guid == kNpc);
    CHECK(shortRead.status.known == 0);
}

TEST_CASE("session: a flight master asks for its taxi node where a quest giver asks, and keeps the answer") {
    ow::test::SessionFixture f;
    using Self = ow::test::SessionFixture;
    using ow::net::opcode::CMSG_TAXINODE_STATUS_QUERY;
    using ow::net::opcode::SMSG_TAXINODE_STATUS;
    constexpr std::uint64_t kFlight = 0xF130000000000352ULL;
    constexpr std::uint64_t kBoth = 0xF130000000000353ULL;
    constexpr std::uint64_t kPlain = 0xF130000000000354ULL;
    constexpr std::uint32_t kHostileTemplate = 14;
    f.session().setUnitReactionLookup([](const ow::object::Object& unit, const ow::object::Object& other) {
        const bool hostile = unit.u32(uf::UNIT_FIELD_FACTIONTEMPLATE) == kHostileTemplate ||
                             other.u32(uf::UNIT_FIELD_FACTIONTEMPLATE) == kHostileTemplate;
        return hostile ? 1 : 4;
    });
    f.transport().clearSent();
    const auto npc = [](std::uint32_t flags) {
        return ow::test::Fields{{uf::UNIT_NPC_FLAGS, flags}, {uf::UNIT_FIELD_FACTIONTEMPLATE, 35}};
    };
    const auto status = [&f](std::uint64_t guid, std::uint8_t known) {
        ByteWriter w;
        w.put(guid).put(known);
        f.deliver(SMSG_TAXINODE_STATUS, std::move(w).data());
    };

    // 0x00729F40 on create: a flight master (0x2000) sends 0x1AA, a quest giver that is one sends both, a plain
    // creature neither.
    f.create(kFlight, ow::net::ObjectTypeId::Unit, npc(0x2000 | 0x1));
    f.create(kBoth, ow::net::ObjectTypeId::Unit, npc(0x2000 | 0x2));
    f.create(kPlain, ow::net::ObjectTypeId::Unit, npc(0x1));
    auto taxi = f.sent(CMSG_TAXINODE_STATUS_QUERY);
    REQUIRE(taxi.size() == 2);
    CHECK(taxi[0] == ow::net::buildTaxiNodeStatusQuery(kFlight));
    CHECK(taxi[1] == ow::net::buildTaxiNodeStatusQuery(kBoth));
    const auto quest = f.sent(CMSG_QUESTGIVER_STATUS_QUERY);
    REQUIRE(quest.size() == 1);
    CHECK(quest.front() == ow::net::buildQuestGiverStatusQuery(kBoth));
    f.transport().clearSent();

    // 0x006D5FC0: an unknown node is 7, a known one 0; a unit that is no flight master keeps nothing.
    CHECK(f.session().taxiNodeStatus(kFlight) == 0);
    status(kFlight, 0);
    CHECK(f.session().taxiNodeStatus(kFlight) == 7);
    status(kBoth, 1);
    CHECK(f.session().taxiNodeStatus(kBoth) == 0);
    status(kPlain, 0);
    CHECK(f.session().taxiNodeStatus(kPlain) == 0);
    status(0x1234, 0); // a guid we cannot see
    CHECK(f.session().taxiNodeStatus(0x1234) == 0);

    // Our own reaction changing (0x006DC5A0 -> 0x006D51F0): every flight master we can talk to asks again, then
    // one 0x417.
    f.setValues(Self::kSelf, {{uf::UNIT_FIELD_BYTES_2, 0x100}});
    CHECK(f.sent(CMSG_TAXINODE_STATUS_QUERY).size() == 2);
    CHECK(multipleQueries(f) == 1);

    // The flight master turns hostile: its status is cleared, nothing asked (0x00729F40).
    f.setValues(kFlight, {{uf::UNIT_FIELD_FACTIONTEMPLATE, kHostileTemplate}});
    CHECK(f.sent(CMSG_TAXINODE_STATUS_QUERY).empty());
    CHECK(f.session().taxiNodeStatus(kFlight) == 0);
    // Friendly again: it asks; the answer is kept; and goes with the unit.
    f.setValues(kFlight, {{uf::UNIT_FIELD_FACTIONTEMPLATE, 35}});
    CHECK(f.sent(CMSG_TAXINODE_STATUS_QUERY).size() == 1);
    status(kFlight, 0);
    CHECK(f.session().taxiNodeStatus(kFlight) == 7);
    ByteWriter destroy;
    destroy.put(kFlight).put(std::uint8_t{0});
    f.deliver(ow::net::opcode::SMSG_DESTROY_OBJECT, std::move(destroy).data());
    CHECK(f.session().taxiNodeStatus(kFlight) == 0);
}

namespace {

// SMSG_SET_FACTION_STANDING with the given (index, standing) entries: f32 bonus, u8 show, u32 count, entries.
std::vector<std::uint8_t> factionStanding(std::initializer_list<std::pair<std::uint32_t, std::int32_t>> entries) {
    ByteWriter w;
    w.put(0.0f).put(std::uint8_t{1}).put(static_cast<std::uint32_t>(entries.size()));
    for (const auto& [index, standing] : entries) {
        w.put(index).put(standing);
    }
    return std::move(w).data();
}

std::vector<std::uint8_t> factionAtWar(std::uint32_t index, std::uint8_t flags) {
    ByteWriter w;
    w.put(index).put(flags);
    return std::move(w).data();
}

} // namespace

TEST_CASE("session: a faction standing whose rank or at-war bit changes asks the givers again, once a packet") {
    ow::test::SessionFixture f;
    using ow::net::opcode::SMSG_SET_FACTION_STANDING;
    // Index 5 has a Faction.dbc row with base 0, index 6 one with base 2900; the rest none (rank 3 always).
    f.session().setReputationBaseLookup(
        [](std::uint32_t index, std::uint8_t, std::uint8_t) -> std::optional<std::int32_t> {
            if (index == 5) {
                return 0;
            }
            return index == 6 ? std::optional(2900) : std::nullopt;
        });
    f.session().setGameUiInWorld(); // GameUI_EnterWorld takes the bases (0x005D2BC0)
    f.transport().clearSent();
    const auto& standings = f.session().loginState().factionStandings;

    // 0 -> 100 stays neutral: no reaction change, but the faction becomes visible (neither visible nor hidden).
    f.deliver(SMSG_SET_FACTION_STANDING, factionStanding({{5, 100}}));
    CHECK(multipleQueries(f) == 0);
    CHECK(standings[5].standing == 100);
    CHECK(standings[5].flags == 0x1);
    CHECK(f.session().reputationRank(5) == 3);
    // 3000 is friendly (0x005D0600): the rank changed, our player's reaction changes, one 0x417.
    f.deliver(SMSG_SET_FACTION_STANDING, factionStanding({{5, 3000}}));
    CHECK(f.session().reputationRank(5) == 4);
    CHECK(multipleQueries(f) == 1);
    // Down to hostile (-3500, rank 1): at war is set, one 0x417; further down within hostile changes nothing.
    f.deliver(SMSG_SET_FACTION_STANDING, factionStanding({{5, -3500}}));
    CHECK(f.session().reputationRank(5) == 1);
    CHECK((standings[5].flags & 0x2) != 0);
    CHECK(multipleQueries(f) == 1);
    f.deliver(SMSG_SET_FACTION_STANDING, factionStanding({{5, -3200}}));
    CHECK(multipleQueries(f) == 0);
    // Back up to unfriendly (-100, rank 2): the rank rose, so at war is cleared.
    f.deliver(SMSG_SET_FACTION_STANDING, factionStanding({{5, -100}}));
    CHECK((standings[5].flags & 0x2) == 0);
    CHECK(multipleQueries(f) == 1);

    // Index 6's base counts: 100 more makes it friendly. Index 9 has no row: always neutral, never a change.
    // Both in one packet: one 0x417 after the entries.
    f.deliver(SMSG_SET_FACTION_STANDING, factionStanding({{6, 100}, {9, -5000}, {5, 3000}}));
    CHECK(f.session().reputationRank(6) == 4);
    CHECK(f.session().reputationRank(9) == 3);
    CHECK(multipleQueries(f) == 1);

    // An index past the client's 128 records is refused (it would write past its table); the others are taken.
    const auto errors = f.session().stats().parseErrors;
    f.deliver(SMSG_SET_FACTION_STANDING, factionStanding({{200, -9000}, {5, 9000}}));
    CHECK(f.session().stats().parseErrors == errors + 1);
    CHECK(standings[5].standing == 9000);
    CHECK(multipleQueries(f) == 1);
}

TEST_CASE("session: SMSG_SET_FACTION_ATWAR sets the at-war bit and always asks the givers again") {
    ow::test::SessionFixture f;
    using ow::net::opcode::SMSG_SET_FACTION_ATWAR;
    f.transport().clearSent();
    const auto& standings = f.session().loginState().factionStandings;
    f.deliver(SMSG_SET_FACTION_ATWAR, factionAtWar(12, 0x3));
    CHECK(standings[12].flags == 0x2); // only bit 0x2 is taken from the packet
    CHECK(multipleQueries(f) == 1);
    f.deliver(SMSG_SET_FACTION_ATWAR, factionAtWar(12, 0x0));
    CHECK(standings[12].flags == 0x0);
    CHECK(multipleQueries(f) == 1);
    // Unchanged still asks (0x005D0850 does not compare).
    f.deliver(SMSG_SET_FACTION_ATWAR, factionAtWar(12, 0x0));
    CHECK(multipleQueries(f) == 1);
    // An index of 128 or more is refused: the client would write past its table.
    const auto errors = f.session().stats().parseErrors;
    f.deliver(SMSG_SET_FACTION_ATWAR, factionAtWar(128, 0x2));
    CHECK(f.session().stats().parseErrors == errors + 1);
    CHECK(multipleQueries(f) == 0);
}
