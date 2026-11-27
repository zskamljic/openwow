/// @file group_test.cpp
/// SMSG_GROUP_LIST (0x7D) and SMSG_PARTY_COMMAND_RESULT (0x7F): the four party slots, the qu
/// giver refresh the original does when they change, and the errors a command result posts.
#include "session_fixture.hpp"

#include "ow/app/minimap_party.hpp"
#include "ow/net/group.hpp"
#include "ow/net/opcodes.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace opcode = ow::net::opcode;
using ow::core::ByteWriter;
using ow::net::GroupEvent;
using ow::test::SessionFixture;

struct WireMember {
    std::string name;
    std::uint64_t guid = 0;
    std::uint8_t status = 1;
    std::uint8_t subgroup = 0;
    std::uint8_t flags = 0;
    std::uint8_t role = 0;
};

WireMember wire(std::string_view name, std::uint64_t guid, std::uint8_t status, std::uint8_t subgroup,
                std::uint8_t flags, std::uint8_t role) {
    return {
        .name = std::string(name),
        .guid = guid,
        .status = status,
        .subgroup = subgroup,
        .flags = flags,
        .role = role,
    };
}

std::vector<std::uint8_t> groupList(std::uint64_t groupGuid, std::uint32_t counter,
                                    const std::vector<WireMember>& members, std::uint64_t leader,
                                    std::uint8_t method = 3, std::uint64_t master = 0, std::uint8_t threshold = 2,
                                    std::uint8_t ownRole = 0, std::uint8_t flags = 0) {
    ByteWriter w;
    w.put(flags).put(std::uint8_t{0}).put(std::uint8_t{0}).put(ownRole);
    if ((flags & 0x08) != 0) {
        w.put(std::uint8_t{7}).put(std::uint32_t{99});
    }
    w.put(groupGuid).put(counter).put(static_cast<std::uint32_t>(members.size()));
    for (const auto& m : members) {
        w.cstring(m.name).put(m.guid).put(m.status).put(m.subgroup).put(m.flags).put(m.role);
    }
    w.put(leader);
    if (!members.empty()) {
        w.put(method).put(master).put(threshold).put(std::uint8_t{0}).put(std::uint8_t{0}).put(std::uint8_t{0});
    }
    return std::move(w).data();
}

std::vector<std::uint8_t> partyResult(std::uint32_t operation, std::string_view name, std::uint32_t result,
                                      std::uint32_t extra = 0) {
    ByteWriter w;
    w.put(operation).cstring(name).put(result).put(extra);
    return std::move(w).data();
}

} // namespace

TEST_CASE("net: SMSG_GROUP_LIST parses the live party layout") {
    const auto bytes = groupList(0x45, 7, {wire("Owbot", 1002, 1, 0, 0, 0x02)}, 1002, 3, 0, 2, 0);
    const auto list = ow::net::parseGroupList(bytes);
    REQUIRE(list.has_value());
    CHECK_FALSE(list->raid);
    CHECK_FALSE(list->extended);
    CHECK(list->groupGuid == 0x45);
    CHECK(list->counter == 7);
    REQUIRE(list->members.size() == 1);
    CHECK(list->members[0].name == "Owbot");
    CHECK(list->members[0].guid == 1002);
    CHECK(list->members[0].online());
    CHECK(list->members[0].subgroup == 0);
    CHECK(list->members[0].flags == 0);
    CHECK(list->members[0].role == 0x02);
    CHECK(list->leaderGuid == 1002);
    CHECK(list->lootMethod == 3);
    CHECK(list->lootMaster == 0);
    CHECK(list->lootThreshold == 2);
}

TEST_CASE("net: flags bit 0x08 adds the optional group-list header fields") {
    const auto bytes = groupList(0x45, 7, {}, 0, 3, 0, 2, 0, 0x08);
    const auto list = ow::net::parseGroupList(bytes);
    REQUIRE(list.has_value());
    CHECK(list->extended);
    CHECK(list->extendedByte == 7);
    CHECK(list->extendedData == 99);
    CHECK(list->groupGuid == 0x45);
    CHECK(list->members.empty());
}

TEST_CASE("net: SMSG_PARTY_COMMAND_RESULT and its GlobalStrings mapping") {
    const auto bytes = partyResult(0, "Owbot", 5);
    const auto result = ow::net::parsePartyCommandResult(bytes);
    REQUIRE(result.has_value());
    CHECK(result->operation == 0);
    CHECK(result->name == "Owbot");
    CHECK(result->result == 5);
    CHECK(ow::net::partyErrorInfo(5, 0).key == "ERR_ALREADY_IN_GROUP_S");
    CHECK(ow::net::partyErrorInfo(5, 0).name);
    CHECK(ow::net::partyErrorInfo(0, 2).key.empty()); // leave is handled by Session
    CHECK(ow::net::partyErrorInfo(0xE, 4).key == "ERR_GROUP_SWAP_FAILED");
    CHECK(ow::net::partyErrorInfo(0xE, 0).key == "ERR_INVITE_IN_COMBAT");
}

TEST_CASE("session: a group list fills the four slots, asks for stats and refreshes the givers") {
    SessionFixture f;
    f.transport().clearSent();

    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 1, {wire("Owbot", 1002, 1, 0, 0, 0x02)}, 1002, 3, 0, 2));

    REQUIRE(f.session().partyCount() == 1);
    const auto* member = f.session().partyMember(1002);
    REQUIRE(member != nullptr);
    CHECK(member->name == "Owbot");
    CHECK(member->online());
    CHECK(member->role == 0x02);
    CHECK(f.session().partyLeader() == 1002);
    CHECK(f.session().partyLootMethod() == 3);
    CHECK(f.session().partyLootThreshold() == 2);
    // The original capture's first list: 0x417 (clear), 0x27F (no object), 0x417 (0x0052D410's player path).
    CHECK(f.sent(opcode::CMSG_PARTY_MEMBER_STATS_QUERY).size() == 1);
    CHECK(f.sent(opcode::CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY).size() == 2);
    std::vector<std::uint32_t> asked;
    for (const auto& s : f.transport().sent()) {
        asked.push_back(s.opcode);
    }
    CHECK(asked == std::vector<std::uint32_t>{
                       opcode::CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY, opcode::CMSG_PARTY_MEMBER_STATS_QUERY,
                       opcode::CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY, opcode::MSG_RAID_TARGET_UPDATE});
    REQUIRE(f.sent(opcode::MSG_RAID_TARGET_UPDATE).size() == 1);
    CHECK(f.sent(opcode::MSG_RAID_TARGET_UPDATE)[0] == std::vector<std::uint8_t>{0xFF});

    const auto events = f.session().takeGroupEvents();
    REQUIRE(events.size() == 2);
    CHECK(events[0] == GroupEvent::LeaderChanged);
    CHECK(events[1] == GroupEvent::MembersChanged);
    CHECK(f.session().takeGroupEvents().empty());
}

TEST_CASE("session: a member with an object gets the original's second 0x417 on the first list") {
    SessionFixture f;
    f.create(1002, ow::net::ObjectTypeId::Player,
             {{ow::net::uf::UNIT_FIELD_HEALTH, 100}, {ow::net::uf::UNIT_FIELD_MAXHEALTH, 100}});
    f.transport().clearSent();

    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 1, {wire("Owbot", 1002, 1, 0, 0, 0)}, 1002, 3, 0, 2));

    // 0x0052D6E0's clear, then 0x0052D410's player refresh for the member while the old party flag was 0.
    CHECK(f.sent(opcode::CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY).size() == 2);
    CHECK(f.sent(opcode::CMSG_PARTY_MEMBER_STATS_QUERY).empty());
    CHECK(f.sent(opcode::MSG_RAID_TARGET_UPDATE).size() == 1);
    f.session().takeGroupEvents();

    // The duplicate filter of 0x006D8880 drops the same guid and counter for 60 seconds.
    f.transport().clearSent();
    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 1, {wire("Owbot", 1002, 1, 0, 0, 0)}, 1002, 3, 0, 2));
    CHECK(f.session().partyCount() == 1);
    CHECK(f.sent(opcode::CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY).empty());
    CHECK(f.session().takeGroupEvents().empty());
}

TEST_CASE("session: a later list keeps the member and clears the target of one who left") {
    SessionFixture f;
    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 1, {wire("Owbot", 1002, 1, 0, 0, 0)}, 1002, 3, 0, 2));
    f.session().takeGroupEvents();
    f.transport().clearSent();

    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 2, {wire("Owbot", 1002, 1, 0, 0, 0)}, 1002, 3, 0, 2));

    CHECK(f.session().partyCount() == 1);
    // The old party flag is set now, so the add refreshes no player: only the clear's 0x417 remains.
    CHECK(f.sent(opcode::CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY).size() == 1);
    CHECK(f.session().takeGroupTargetClears().empty());

    f.transport().clearSent();
    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 3, {}, 0));
    CHECK(f.session().partyCount() == 0);
    CHECK(f.session().partyLeader() == 0);
    CHECK(f.sent(opcode::CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY).size() == 1);
    const auto cleared = f.session().takeGroupTargetClears();
    REQUIRE(cleared.size() == 1);
    CHECK(cleared[0] == 1002);
}

TEST_CASE("session: an offline member loses its target") {
    SessionFixture f;
    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 1, {wire("Owbot", 1002, 1, 0, 0, 0)}, 1002, 3, 0, 2));
    f.session().takeGroupEvents();
    f.session().takeGroupTargetClears();

    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 2, {wire("Owbot", 1002, 0, 0, 0, 0)}, 1002, 3, 0, 2));
    const auto cleared = f.session().takeGroupTargetClears();
    REQUIRE(cleared.size() == 1);
    CHECK(cleared[0] == 1002);
    REQUIRE(f.session().partyMember(1002) != nullptr);
    CHECK_FALSE(f.session().partyMember(1002)->online());
}

TEST_CASE("session: a successful leave clears the party and posts the client's error") {
    SessionFixture f;
    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 1, {wire("Owbot", 1002, 1, 0, 0, 0)}, 1002, 3, 0, 2));
    f.session().takeGroupEvents();
    f.session().takeChatLines();

    f.deliver(opcode::SMSG_PARTY_COMMAND_RESULT, partyResult(2, {}, 0));

    CHECK(f.session().partyCount() == 0);
    CHECK(f.session().partyLeader() == 0);
    const auto events = f.session().takeGroupEvents();
    REQUIRE(events.size() == 3);
    CHECK(events[0] == GroupEvent::MembersChanged);
    CHECK(events[1] == GroupEvent::RolesAssigned);
    CHECK(events[2] == GroupEvent::InviteCancel);
    const auto lines = f.session().takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].origin == ow::client::Session::ChatLine::Origin::ChatError);
    CHECK(lines[0].notice == "ERR_LEFT_GROUP_YOU");
    CHECK(lines[0].errorInChat);
}

TEST_CASE("session: a failed invite posts the game error with the name") {
    SessionFixture f;
    f.deliver(opcode::SMSG_PARTY_COMMAND_RESULT, partyResult(0, "Owbot", 5));
    auto lines = f.session().takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].notice == "ERR_ALREADY_IN_GROUP_S");
    CHECK(lines[0].noticeArg == "Owbot");
    CHECK(lines[0].errorInChat); // the table at 0x00AC8AF0 has kind 0 for this one

    // Result 8's table entry has kind 2, so the client raises UI_ERROR_MESSAGE instead of a chat line.
    f.deliver(opcode::SMSG_PARTY_COMMAND_RESULT, partyResult(0, "Owbot", 8));
    lines = f.session().takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].notice == "ERR_PLAYER_WRONG_FACTION");
    CHECK_FALSE(lines[0].errorInChat);
    CHECK_FALSE(lines[0].infoMessage);
    CHECK(f.session().takeGroupEvents().empty());
}

TEST_CASE("net: SMSG_PARTY_MEMBER_STATS(_FULL) reads the fields its mask names up to the position (T-0516)") {
    // orig: 0x006CF9B0: [FULL: u8] packed guid, u32 mask, then per bit in order.
    ByteWriter w;
    w.put(std::uint8_t{0});
    ow::net::writePackedGuid(w, 1002);
    w.put(std::uint32_t{0x1 | 0x2 | 0x40 | 0x80 | 0x100});
    w.put(std::uint16_t{0x0001}).put(std::uint32_t{250}).put(std::uint16_t{12}).put(std::uint16_t{12});
    w.put(std::int16_t{-9337}).put(std::int16_t{150});
    const auto s = ow::net::parsePartyMemberStats(opcode::SMSG_PARTY_MEMBER_STATS_FULL, w.data());
    REQUIRE(s.has_value());
    CHECK(s->full);
    CHECK(s->guid == 1002);
    CHECK(s->status == 1);
    CHECK(s->health == 250);
    CHECK(s->level == 12);
    CHECK(s->zone == 12); // Elwynn Forest
    CHECK(s->x == -9337);
    CHECK(s->y == 150);
    // A mask naming a field the payload lacks is an error, not a silent zero.
    ByteWriter cut;
    ow::net::writePackedGuid(cut, 1002);
    cut.put(std::uint32_t{0x100}).put(std::int16_t{5});
    CHECK_FALSE(ow::net::parsePartyMemberStats(opcode::SMSG_PARTY_MEMBER_STATS, cut.data()).has_value());
}

TEST_CASE("net: the party aura mask 0x200 carries a 64-bit mask and spell/flag pairs (T-0367)") {
    // 0x006CF9B0: GetGuid64 then a u32 spell id and u8 flags for each set bit, into 64 slots.
    ByteWriter w;
    ow::net::writePackedGuid(w, 1002);
    w.put(std::uint32_t{0x200}).put(std::uint64_t{(1ULL << 1) | (1ULL << 40)});
    w.put(std::uint32_t{21562}).put(std::uint8_t{0x10});
    w.put(std::uint32_t{12345}).put(std::uint8_t{0x80});
    const auto s = ow::net::parsePartyMemberStats(opcode::SMSG_PARTY_MEMBER_STATS, w.data());
    REQUIRE(s.has_value());
    CHECK(s->auraSpells[0] == 0);
    CHECK(s->auraSpells[1] == 21562);
    CHECK(s->auraFlags[1] == 0x10);
    CHECK(s->auraSpells[40] == 12345);
    CHECK(s->auraFlags[40] == 0x80);
    CHECK(s->auraSpells[41] == 0);
    // A missing flags byte is an error, not a silent zero.
    ByteWriter cut;
    ow::net::writePackedGuid(cut, 1002);
    cut.put(std::uint32_t{0x200}).put(std::uint64_t{1}).put(std::uint32_t{21562});
    CHECK_FALSE(ow::net::parsePartyMemberStats(opcode::SMSG_PARTY_MEMBER_STATS, cut.data()).has_value());
}

TEST_CASE("session: member stats update the member's record, only for a member (T-0516)") {
    SessionFixture f;
    const auto stats = [](std::uint64_t guid, std::uint32_t mask, std::int16_t x, std::int16_t y) {
        ByteWriter w;
        ow::net::writePackedGuid(w, guid);
        w.put(mask);
        if ((mask & 0x1) != 0) {
            w.put(std::uint16_t{0x0001});
        }
        if ((mask & 0x80) != 0) {
            w.put(std::uint16_t{12});
        }
        if ((mask & 0x100) != 0) {
            w.put(x).put(y);
        }
        return std::move(w).data();
    };
    f.deliver(opcode::SMSG_PARTY_MEMBER_STATS, stats(1002, 0x100, 1, 2));
    CHECK(f.session().partyMemberStats(1002) == nullptr); // not in the group: the client keeps nothing
    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 1, {wire("Owbot", 1002, 1, 0, 0, 0)}, 1002));
    f.deliver(opcode::SMSG_PARTY_MEMBER_STATS, stats(1002, 0x1 | 0x80 | 0x100, -9337, 150));
    const auto* s = f.session().partyMemberStats(1002);
    REQUIRE(s != nullptr);
    CHECK(s->status == 1);
    CHECK(s->zone == 12);
    CHECK(s->x == -9337);
    // A later packet changes only its fields; the mask's top bit sets status 0x20 (0x006CF9B0).
    f.deliver(opcode::SMSG_PARTY_MEMBER_STATS, stats(1002, 0x80000100U, 10, 20));
    s = f.session().partyMemberStats(1002);
    REQUIRE(s != nullptr);
    CHECK(s->zone == 12);
    CHECK(s->x == 10);
    CHECK(s->status == (0x1 | 0x20));
}

TEST_CASE("session: a party aura packet replaces all 64 slots of the member's record (T-0367)") {
    SessionFixture f;
    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 1, {wire("Owbot", 1002, 1, 0, 0, 0)}, 1002));
    const auto auraStats = [](bool full, std::uint32_t spell, std::uint8_t flags, int bit) {
        ByteWriter w;
        if (full) {
            w.put(std::uint8_t{0});
        }
        ow::net::writePackedGuid(w, 1002);
        w.put(std::uint32_t{full ? 0x200U : (0x200U | 0x1U)});
        if (!full) {
            w.put(std::uint16_t{1});
        }
        w.put(std::uint64_t{1ULL << bit}).put(spell).put(flags);
        return std::move(w).data();
    };
    f.deliver(opcode::SMSG_PARTY_MEMBER_STATS, auraStats(false, 21562, 0x10, 1));
    const auto* s = f.session().partyMemberStats(1002);
    REQUIRE(s != nullptr);
    CHECK(s->auraSpells[1] == 21562);
    CHECK(s->auraFlags[1] == 0x10);
    // A FULL packet replaces the whole pair, so slot 1 does not linger.
    f.deliver(opcode::SMSG_PARTY_MEMBER_STATS_FULL, auraStats(true, 12345, 0x80, 40));
    s = f.session().partyMemberStats(1002);
    REQUIRE(s != nullptr);
    CHECK(s->auraSpells[1] == 0); // the whole pair came from the FULL packet
    CHECK(s->auraSpells[40] == 12345);
    CHECK(s->auraFlags[40] == 0x80);
}

TEST_CASE("app: the minimap's party members, in sight or from their stats (T-0516)") {
    // orig: 0x007F3F40: a member we have stands where its object is, with its class byte; one out of sight needs the
    // AreaTable row of its zone on our map (no database here: left out), as the client needs its continent.
    SessionFixture f;
    f.deliver(opcode::SMSG_GROUP_LIST, groupList(0x45, 1, {wire("Owbot", 1002, 1, 0, 0, 0)}, 1002));
    std::vector<ow::ui::MinimapBlip> blips;
    ow::app::partyMinimapBlips(f.session(), nullptr, f.session().now(), blips);
    CHECK(blips.empty());
    // 1 warrior (UNIT_FIELD_BYTES_0 byte 1): PartyRaidBlips cell 0. Players are units too (T-0425 had only Unit).
    f.create(1002, ow::net::ObjectTypeId::Player, {{ow::net::uf::UNIT_FIELD_BYTES_0, 1u << 8}});
    ow::app::partyMinimapBlips(f.session(), nullptr, f.session().now(), blips);
    REQUIRE(blips.size() == 1);
    CHECK(blips[0].icon == 0);
    CHECK(blips[0].name == "Owbot");
    CHECK(blips[0].world.x == doctest::Approx(SessionFixture::kX));
    CHECK(blips[0].world.y == doctest::Approx(SessionFixture::kY));
}
