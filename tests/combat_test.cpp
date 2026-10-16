#include "ow/core/bytes.hpp"
#include "ow/net/combat.hpp"
#include "ow/net/movement.hpp" // writePackedGuid
#include "ow/net/opcodes.hpp"
#include "ow/net/update_object.hpp" // readPackedGuid

#include <doctest/doctest.h>

using namespace ow::net;

namespace {

// Builds a payload the way the server does (AzerothCore's Unit::SendAttackStateUpdate), so the
// tests are written against the wire layout and not against our own reader. The parts are collected
// and assembled by done(), because the school count precedes the school list.
struct StateUpdateBuilder {
    struct School {
        std::uint32_t mask;
        float damage;
        std::uint32_t amount;
    };

    explicit StateUpdateBuilder(std::uint32_t info, std::uint64_t from, std::uint64_t to)
        : hitInfo(info), attacker(from), target(to) {}

    StateUpdateBuilder& damage(std::uint32_t amount, std::uint32_t overkill = 0) {
        m_damage = amount;
        m_overkill = overkill;
        return *this;
    }
    StateUpdateBuilder& school(std::uint32_t mask, float damage, std::uint32_t amount) {
        m_schools.push_back({mask, damage, amount});
        return *this;
    }
    StateUpdateBuilder& absorbed(std::uint32_t amount) {
        m_absorbed.push_back(amount);
        return *this;
    }
    StateUpdateBuilder& resisted(std::uint32_t amount) {
        m_resisted.push_back(amount);
        return *this;
    }
    StateUpdateBuilder& tail(std::uint8_t state, std::uint32_t spellId = 0) {
        m_victimState = state;
        m_spellId = spellId;
        return *this;
    }
    StateUpdateBuilder& blocked(std::uint32_t amount) {
        m_blocked = amount;
        return *this;
    }
    // The debug tail (hit_flag::Debug): a u32, twelve floats and a u32.
    StateUpdateBuilder& debugTail() {
        m_debug = true;
        return *this;
    }
    std::vector<std::uint8_t> done() const {
        ow::core::ByteWriter w;
        w.put(hitInfo);
        writePackedGuid(w, attacker);
        writePackedGuid(w, target);
        w.put(m_damage);
        w.put(m_overkill);
        w.put(static_cast<std::uint8_t>(m_schools.size()));
        for (const auto& s : m_schools) w.put(s.mask).put(s.damage).put(s.amount);
        for (const auto a : m_absorbed) w.put(a);
        for (const auto r : m_resisted) w.put(r);
        w.put(m_victimState);
        w.put(std::uint32_t{0}); // attacker state
        w.put(m_spellId);
        if (hitFlag(hit_flag::Block)) w.put(m_blocked);
        if (hitFlag(hit_flag::RageGain)) w.put(std::uint32_t{0});
        if (m_debug) {
            w.put(std::uint32_t{0});
            for (int i = 0; i < 12; ++i) w.put(0.5f);
            w.put(std::uint32_t{0});
        }
        return std::move(w).data();
    }

private:
    bool hitFlag(std::uint32_t flag) const { return (hitInfo & flag) != 0; }

    std::uint32_t hitInfo = 0;
    std::uint64_t attacker = 0, target = 0;
    std::uint32_t m_damage = 0, m_overkill = 0;
    std::vector<School> m_schools;
    std::vector<std::uint32_t> m_absorbed, m_resisted;
    std::uint8_t m_victimState = 0;
    std::uint32_t m_spellId = 0, m_blocked = 0;
    bool m_debug = false;
};

// SMSG_ATTACKSTART's payload: the two packed guids and nothing else.
std::vector<std::uint8_t> attackStartPayload(std::uint64_t attacker, std::uint64_t target) {
    ow::core::ByteWriter w;
    writePackedGuid(w, attacker);
    writePackedGuid(w, target);
    return std::move(w).data();
}

} // namespace

TEST_CASE("net: SMSG_ATTACKSTART carries the attacker and the target") {
    const auto payload = attackStartPayload(0x0000F1300000002A, 0x0000F13000000003);
    const auto parsed = parseAttackStart(payload);
    REQUIRE(parsed);
    CHECK(parsed->attacker == 0x0000F1300000002A);
    CHECK(parsed->target == 0x0000F13000000003);
}

TEST_CASE("net: SMSG_ATTACKSTOP adds nowDead") {
    ow::core::ByteWriter w;
    writePackedGuid(w, 0xF1300000002A);
    writePackedGuid(w, 0xF13000000003);
    w.put(std::uint32_t{1}); // nowDead
    const auto parsed = parseAttackStop(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->attacker == 0xF1300000002A);
    CHECK(parsed->target == 0xF13000000003);
    CHECK(parsed->nowDead == 1);
}

TEST_CASE("net: the swing refusals map to their opcodes") {
    CHECK(swingError(opcode::SMSG_ATTACKSWING_NOTINRANGE) == SwingError::NotInRange);
    CHECK(swingError(opcode::SMSG_ATTACKSWING_BADFACING) == SwingError::BadFacing);
    CHECK(swingError(opcode::SMSG_ATTACKSWING_DEADTARGET) == SwingError::DeadTarget);
    CHECK(swingError(opcode::SMSG_ATTACKSWING_CANT_ATTACK) == SwingError::CantAttack);
    CHECK_FALSE(swingError(opcode::SMSG_ATTACKSTART).has_value());
}

TEST_CASE("net: CMSG_ATTACKSWING is just the packed target guid") {
    const auto payload = buildAttackSwing(0x0000F1300000002A);
    // Packed guids are variable-length, so check it round-trips rather than its size.
    ow::core::ByteReader r(payload);
    CHECK(readPackedGuid(r) == 0x0000F1300000002A);
    CHECK(r.ok());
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
    CHECK(parsed->schoolCount == 1);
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
    CHECK(withAbsorb->absorbed[0] == 7);
    CHECK(withAbsorb->resisted[0] == 0); // the flag was not set: nothing was read

    auto both = StateUpdateBuilder(hit_flag::PartialAbsorb | hit_flag::PartialResist, 0xF1300000002A, 0xF13000000003);
    both.damage(5).school(0x1, 5.0f, 5).absorbed(3).resisted(2).tail(1);
    const auto withBoth = parseAttackerStateUpdate(both.done());
    REQUIRE(withBoth);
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
    auto w = StateUpdateBuilder(hit_flag::Debug, 0xF1300000002A, 0xF13000000003);
    w.damage(0).tail(1).debugTail();
    const auto parsed = parseAttackerStateUpdate(w.done());
    REQUIRE(parsed); // consumed exactly: a wrong float count shows up as trailing bytes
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
    (void)r.get<std::uint32_t>();            // hitInfo
    (void)readPackedGuid(r);                 // attacker
    (void)readPackedGuid(r);                 // target
    (void)r.get<std::uint32_t>();            // damage
    (void)r.get<std::uint32_t>();            // overkill
    const auto countAt = r.position();
    REQUIRE(r.ok());
    payload[countAt] = 200;                   // more schools than any swing carries
    CHECK_FALSE(parseAttackerStateUpdate(payload).has_value());
}