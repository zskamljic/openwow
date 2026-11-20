/// @file group_test.cpp
/// SMSG_GROUP_LIST (0x7D) and SMSG_PARTY_COMMAND_RESULT (0x7F): the four party slots, the qu
/// giver refresh the original does when they change, and the errors a command result posts.
#include "session_fixture.hpp"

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
