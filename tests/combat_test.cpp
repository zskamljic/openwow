#include "combat_builder.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/combat.hpp"
#include "ow/net/movement.hpp" // writePackedGuid
#include "ow/net/opcodes.hpp"
#include "ow/net/update_object.hpp" // readPackedGuid

#include <doctest/doctest.h>

using namespace ow::net;
using ow::test::StateUpdateBuilder;

TEST_CASE("net: SMSG_ATTACKSTART carries the attacker and the target") {
    // The real payloads from a live capture (2026-10-17) are 16 bytes: two full u64s.
    const std::vector<std::uint8_t> payload = {0xeb, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, //
                                               0xb7, 0x03, 0x00, 0x45, 0x00, 0x00, 0x30, 0xf1};
    const auto parsed = parseAttackStart(payload);
    REQUIRE(parsed);
    CHECK(parsed->attacker == 0x3EB);
    CHECK(parsed->target == 0xF1300000450003B7);
    CHECK(payload.size() == 16);
    // A packed reading of the same bytes must fail rather than silently produce wrong guids.
    CHECK_FALSE(parseAttackStart(std::vector<std::uint8_t>(payload.begin(), payload.begin() + 12)).has_value());
}

TEST_CASE("net: SMSG_ATTACKSTOP packs its guids and adds nowDead") {
    // The real payloads from a live capture (2026-10-17): a 6-byte packed guid for the wolf, a
    // 3-byte one for us, then the u32 - 13 bytes in all. The attack start above is full u64s.
    const std::vector<std::uint8_t> payload = {0xcb, 0xb7, 0x03, 0x45, 0x30, 0xf1, //
                                               0x03, 0xeb, 0x03,                   //
                                               0x01, 0x00, 0x00, 0x00};
    const auto parsed = parseAttackStop(payload);
    REQUIRE(parsed);
    CHECK(parsed->attacker == 0xF1300000450003B7);
    CHECK(parsed->target == 0x3EB);
    CHECK(parsed->nowDead == 1);
}

TEST_CASE("net: the swing refusals map to their opcodes") {
    CHECK(swingError(opcode::SMSG_ATTACKSWING_NOTINRANGE) == SwingError::NotInRange);
    CHECK(swingError(opcode::SMSG_ATTACKSWING_BADFACING) == SwingError::BadFacing);
    CHECK(swingError(opcode::SMSG_ATTACKSWING_DEADTARGET) == SwingError::DeadTarget);
    CHECK(swingError(opcode::SMSG_ATTACKSWING_CANT_ATTACK) == SwingError::CantAttack);
    CHECK_FALSE(swingError(opcode::SMSG_ATTACKSTART).has_value());
}

TEST_CASE("net: CMSG_ATTACKSWING carries the target guid unpacked") {
    const auto payload = buildAttackSwing(0x0000F1300000002A);
    // Eight bytes, little-endian, NOT packed: the server reads it with `recvData >> guid` on an
    // ObjectGuid (AzerothCore) and the client writes PutUInt64 (FUN_006E2610). A packed guid here
    // makes the server throw a ByteBufferException (measured live, 2026-10-17).
    REQUIRE(payload.size() == 8);
    ow::core::ByteReader r(payload);
    CHECK(r.get<std::uint64_t>() == 0x0000F1300000002A);
    CHECK(r.remaining() == 0);
}

TEST_CASE("net: SMSG_ATTACKERSTATEUPDATE, a plain hit") {
    auto w = StateUpdateBuilder(hit_flag::CriticalHit, 0xF1300000002A, 0xF13000000003);
    w.damage(42).school(0x1 /* physical */, 42.0f, 42).tail(1 /* hurt */);

    const auto parsed = parseAttackerStateUpdate(w.done());
    REQUIRE(parsed);
    CHECK(parsed->hitInfo == hit_flag::CriticalHit);
    CHECK(parsed->attacker == 0xF1300000002A);
    CHECK(parsed->target == 0xF13000000003);
    CHECK(parsed->damage == 42);
    REQUIRE(parsed->schoolCount == 1);
    CHECK(parsed->schools[0].mask == 0x1);
    CHECK(parsed->schools[0].damage == doctest::Approx(42.0f));
    CHECK(parsed->schools[0].amount == 42);
    CHECK(parsed->victimState == 1);
    CHECK(parsed->crit());
    CHECK_FALSE(parsed->miss());
}

TEST_CASE("net: SMSG_ATTACKERSTATEUPDATE, a miss carries no schools") {
    auto w = StateUpdateBuilder(hit_flag::Miss, 0xF1300000002A, 0xF13000000003);
    w.damage(0).tail(2 /* dodged */); // no school list at all
    const auto parsed = parseAttackerStateUpdate(w.done());
    REQUIRE(parsed);
    CHECK(parsed->miss());
    CHECK(parsed->damage == 0);
    CHECK(parsed->schoolCount == 0);
    CHECK(parsed->victimState == 2);
}

TEST_CASE("net: SMSG_ATTACKERSTATEUPDATE, absorbed and resisted only when the flags are set") {
    // FullAbsorb: the absorb list follows the schools, the resist list does not.
    auto absorb = StateUpdateBuilder(hit_flag::FullAbsorb, 0xF1300000002A, 0xF13000000003);
    absorb.damage(3).school(0x1, 3.0f, 3).absorbed(7).tail(1);
    const auto withAbsorb = parseAttackerStateUpdate(absorb.done());
    REQUIRE(withAbsorb);
    REQUIRE(withAbsorb->schoolCount == 1);
    CHECK(withAbsorb->absorbed[0] == 7);
    CHECK(withAbsorb->resisted[0] == 0); // the flag was not set: nothing was read

    auto both = StateUpdateBuilder(hit_flag::PartialAbsorb | hit_flag::PartialResist, 0xF1300000002A, 0xF13000000003);
    both.damage(5).school(0x1, 5.0f, 5).absorbed(3).resisted(2).tail(1);
    const auto withBoth = parseAttackerStateUpdate(both.done());
    REQUIRE(withBoth);
    REQUIRE(withBoth->schoolCount == 1);
    CHECK(withBoth->absorbed[0] == 3);
    CHECK(withBoth->resisted[0] == 2);
}

TEST_CASE("net: SMSG_ATTACKERSTATEUPDATE, a block adds the blocked amount") {
    auto w = StateUpdateBuilder(hit_flag::Block | hit_flag::Miss, 0xF1300000002A, 0xF13000000003);
    w.damage(0).tail(5 /* blocked */).blocked(19);
    const auto parsed = parseAttackerStateUpdate(w.done());
    REQUIRE(parsed);
    CHECK(parsed->blocked == 19);
    CHECK(parsed->victimState == 5);
}

TEST_CASE("net: SMSG_ATTACKERSTATEUPDATE, the debug tail is consumed when the flag is set") {
    // When hit_flag::Debug is set, the parser must consume the 52-byte debug tail
    // (u32 + 12 floats). Consuming too few bytes would fail trailing-byte rejection;
    // consuming too many would fail as truncation.
    auto w = StateUpdateBuilder(hit_flag::Debug, 0xF1300000002A, 0xF13000000003);
    w.damage(0).tail(1).debugTail();
    const auto parsed = parseAttackerStateUpdate(w.done());
    REQUIRE(parsed);
    CHECK(parsed->hit(hit_flag::Debug));
}

TEST_CASE("net: SMSG_ATTACKERSTATEUPDATE rejects a truncated payload") {
    auto w = StateUpdateBuilder(0, 0xF1300000002A, 0xF13000000003);
    w.damage(0).tail(1);
    auto payload = w.done();
    payload.pop_back();
    CHECK_FALSE(parseAttackerStateUpdate(payload).has_value());
}

TEST_CASE("net: SMSG_ATTACKERSTATEUPDATE rejects trailing bytes") {
    auto w = StateUpdateBuilder(0, 0xF1300000002A, 0xF13000000003);
    w.damage(0).tail(1);
    auto payload = w.done();
    payload.push_back(0xAB); // something the layout does not account for
    CHECK_FALSE(parseAttackerStateUpdate(payload).has_value());
}

TEST_CASE("net: SMSG_ATTACKERSTATEUPDATE rejects a hostile school count") {
    auto w = StateUpdateBuilder(0, 0xF1300000002A, 0xF13000000003);
    w.damage(0).tail(1);
    auto payload = w.done();
    // The count byte sits right after the two guids, the damage and the overkill.
    ow::core::ByteReader r(payload);
    (void)r.get<std::uint32_t>(); // hitInfo
    (void)readPackedGuid(r);      // attacker
    (void)readPackedGuid(r);      // target
    (void)r.get<std::uint32_t>(); // damage
    (void)r.get<std::uint32_t>(); // overkill
    const auto countAt = r.position();
    REQUIRE(r.ok());
    payload[countAt] = 200; // more schools than any swing carries
    CHECK_FALSE(parseAttackerStateUpdate(payload).has_value());
}

TEST_CASE("net: threat, AI reaction and emote packets parse their exact layouts") {
    using ow::core::ByteWriter;
    ByteWriter threat;
    writePackedGuid(threat, 0xF1300000002A);
    threat.put(std::uint32_t{2});
    writePackedGuid(threat, 0xF13000000003);
    threat.put(std::uint32_t{15});
    writePackedGuid(threat, 0xF13000000004);
    threat.put(std::uint32_t{27});
    const auto update = parseThreatUpdate(threat.data(), false);
    REQUIRE(update);
    CHECK(update->unit == 0xF1300000002A);
    CHECK_FALSE(update->hasHighest);
    REQUIRE(update->entries.size() == 2);
    CHECK(update->entries[1].victim == 0xF13000000004);
    CHECK(update->entries[1].threat == 27);

    ByteWriter highest;
    writePackedGuid(highest, 0xF1300000002A);
    writePackedGuid(highest, 0xF13000000004);
    highest.put(std::uint32_t{0});
    const auto highestUpdate = parseThreatUpdate(highest.data(), true);
    REQUIRE(highestUpdate);
    CHECK(highestUpdate->highest == 0xF13000000004);
    CHECK(highestUpdate->entries.empty());

    ByteWriter remove;
    writePackedGuid(remove, 0xF1300000002A);
    writePackedGuid(remove, 0xF13000000003);
    const auto removed = parseThreatRemove(remove.data());
    REQUIRE(removed);
    CHECK(removed->unit == 0xF1300000002A);
    CHECK(removed->victim == 0xF13000000003);
    ByteWriter clear;
    writePackedGuid(clear, 0xF1300000002A);
    CHECK(parseThreatClear(clear.data()) == 0xF1300000002A);

    ByteWriter reaction;
    reaction.put(std::uint64_t{0xF1300000002A}).put(std::uint32_t{2});
    const auto ai = parseAiReaction(reaction.data());
    REQUIRE(ai);
    CHECK(ai->unit == 0xF1300000002A);
    CHECK(ai->reaction == 2);
    ByteWriter emote;
    emote.put(std::uint32_t{66}).put(std::uint64_t{0xF1300000002A});
    const auto parsedEmote = parseEmote(emote.data());
    REQUIRE(parsedEmote);
    CHECK(parsedEmote->id == 66);
    CHECK(parsedEmote->unit == 0xF1300000002A);

    CHECK_FALSE(parseThreatUpdate(std::vector<std::uint8_t>{0x01, 0x01}, false));
    CHECK_FALSE(parseThreatUpdate(std::vector<std::uint8_t>{0x01, 0xff, 0xff, 0xff, 0xff, 0x7f}, false));
    CHECK_FALSE(parseThreatClear(std::vector<std::uint8_t>{}));
    CHECK_FALSE(parseThreatRemove(std::vector<std::uint8_t>{0x01}));
    CHECK_FALSE(parseAiReaction(std::vector<std::uint8_t>{0x01}));
    CHECK_FALSE(parseEmote(std::vector<std::uint8_t>{0x01}));
}
