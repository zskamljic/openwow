// client::Session's combat, spell and life-state handlers through SessionFixture (T-0172): packets
// built against the wire layouts in docs/protocol/{combat,spell,death,mirror-timer}.md, delivered
// with deliver(), asserted on what Session reports (events, state) and what it sends. The parsers
// themselves are tested in combat_test.cpp / spell_test.cpp / death_test.cpp /
// mirror_timer_test.cpp; the login and stand-state cases are in session_test.cpp.

#include "combat_builder.hpp"
#include "session_fixture.hpp"

#include "ow/client/spells.hpp"
#include "ow/core/bytes.hpp"
#include "ow/net/mirror_timer.hpp"
#include "ow/net/movement.hpp" // writePackedGuid
#include "ow/net/opcodes.hpp"
#include "ow/net/spell.hpp" // target_flag, aura_flag, action_*
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp" // update_flag, ObjectTypeId, UpdateType

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

using ow::test::SessionFixture;
using ow::test::StateUpdateBuilder;
namespace opcode = ow::net::opcode;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kWolf = 0xF130000000000123ull;
constexpr std::uint64_t kMage = 0x0000000000000011ull;

// SMSG_SPELL_START/GO and friends' SpellCastTargets for a unit target.
void unitTarget(ow::core::ByteWriter& w, std::uint64_t guid) {
    w.put(ow::net::target_flag::Unit);
    ow::net::writePackedGuid(w, guid);
}

// The header of SMSG_SPELL_START / _GO (shared reader, FUN_0080FEE0): packed cast item, packed
// caster, u8 cast count, u32 spell, u32 cast flags.
void spellHeader(ow::core::ByteWriter& w, std::uint64_t caster, std::uint8_t count, std::uint32_t spell,
                 std::uint32_t flags = 0) {
    ow::net::writePackedGuid(w, caster); // cast item: the caster again (no item)
    ow::net::writePackedGuid(w, caster);
    w.put(count).put(spell).put(flags);
}

// A SMSG_START_MIRROR_TIMER payload: type, value, max, scale (i32), paused, spell (21 bytes).
std::vector<std::uint8_t> startMirrorTimer(std::uint32_t type, std::uint32_t value, std::uint32_t max,
                                           std::int32_t scale, std::uint8_t paused = 0, std::uint32_t spellId = 0) {
    ow::core::ByteWriter w;
    w.put(type).put(value).put(max).put(scale).put(paused).put(spellId);
    return std::move(w).data();
}

// SMSG_UPDATE_OBJECT creating a CORPSE object owned by `owner` - what Corpse::UpdateToPlayer sends
// to the owner alone after a death, and what checkLifeState looks for. A corpse has no living
// movement block, only a stationary position.
void deliverCorpseCreate(SessionFixture& f, std::uint64_t guid, std::uint64_t owner) {
    ow::core::ByteWriter w;
    w.put(std::uint32_t{1}); // one block
    w.put(static_cast<std::uint8_t>(ow::net::UpdateType::CreateObject2));
    ow::net::writePackedGuid(w, guid);
    w.put(static_cast<std::uint8_t>(ow::net::ObjectTypeId::Corpse));
    w.put(static_cast<std::uint16_t>(ow::net::update_flag::StationaryPosition));
    w.put(SessionFixture::kX).put(SessionFixture::kY).put(SessionFixture::kZ).put(0.0f);
    ow::test::writeValues(w, {
                                 {uf::CORPSE_FIELD_OWNER, static_cast<std::uint32_t>(owner)},
                                 {uf::CORPSE_FIELD_OWNER + 1, static_cast<std::uint32_t>(owner >> 32)},
                             });
    f.deliver(opcode::SMSG_UPDATE_OBJECT, std::move(w).data());
}

// SMSG_RESURRECT_REQUEST as AzerothCore's Spell::SendResurrectRequest writes it: full u64 guid, u32
// name length (its terminator included), name, u8 sickness (death.md).
std::vector<std::uint8_t> resurrectRequest(std::uint64_t resurrector, std::string_view name, std::uint8_t sickness) {
    ow::core::ByteWriter w;
    w.put(resurrector).put(static_cast<std::uint32_t>(name.size() + 1));
    w.chars(name).put(std::uint8_t{0}); // the terminator the length covers
    w.put(sickness);
    return std::move(w).data();
}

// SMSG_ATTACKSTART with full u64 guids, starting `attacker`'s fight with `target`.
std::vector<std::uint8_t> attackStart(std::uint64_t attacker, std::uint64_t target) {
    ow::core::ByteWriter w;
    w.put(attacker).put(target);
    return std::move(w).data();
}

// SMSG_SPELL_FAILURE / _FAILED_OTHER (0x133 / 0x2A6): packed caster, u8 count, u32 spell, u8 reason.
std::vector<std::uint8_t> spellFailurePacked(std::uint64_t caster, std::uint8_t count, std::uint32_t spell,
                                             std::uint8_t reason) {
    ow::core::ByteWriter w;
    ow::net::writePackedGuid(w, caster);
    w.put(count).put(spell).put(reason);
    return std::move(w).data();
}

} // namespace

TEST_CASE("session: attack sends CMSG_ATTACKSWING; stopping an attack sends CMSG_ATTACKSTOP") {
    SessionFixture f;
    auto& s = f.session();
    CHECK_FALSE(s.attacking());

    // Not attacking: attack(0) and stopAttack() send nothing (nothing to stop).
    s.attack(0);
    s.stopAttack();
    CHECK(f.sent(opcode::CMSG_ATTACKSTOP).empty());

    // Attacking: the target's guid unpacked (docs/protocol/combat.md: a packed guid here makes
    // AzerothCore throw a ByteBufferException).
    s.attack(kWolf);
    const auto swings = f.sent(opcode::CMSG_ATTACKSWING);
    REQUIRE(swings.size() == 1);
    ow::core::ByteReader r(swings[0]);
    CHECK(r.get<std::uint64_t>() == kWolf);
    CHECK(r.remaining() == 0);
    // 0x006E2610 makes the target ours before the server answers (GameUI_SetTarget on our unit, +0xA20).
    CHECK(s.attackTarget() == kWolf);

    // The server started our attack: attack(0) and stopAttack() both ask it to stop.
    f.deliver(opcode::SMSG_ATTACKSTART, attackStart(SessionFixture::kSelf, kWolf));
    REQUIRE(s.attacking());
    s.attack(0);
    const auto stops = f.sent(opcode::CMSG_ATTACKSTOP);
    REQUIRE(stops.size() == 1);
    CHECK(stops[0].empty()); // CMSG_ATTACKSTOP carries nothing at all

    // stopAttack() while still attacking asks again (attacksState is only cleared by the server's
    // SMSG_ATTACKSTOP, as in the client).
    f.transport().clearSent();
    s.stopAttack();
    REQUIRE(f.sent(opcode::CMSG_ATTACKSTOP).size() == 1);
    CHECK(s.attacking());
}

TEST_CASE("session: SMSG_ATTACKSTOP (packed guids) clears the attacker it names") {
    SessionFixture f;
    const auto& s = f.session();

    // Another unit went for us; the server stops it again (packed attacker, packed target, u32).
    f.deliver(opcode::SMSG_ATTACKSTART, attackStart(kWolf, SessionFixture::kSelf));
    CHECK(s.attackTargetOf(kWolf) == SessionFixture::kSelf);

    ow::core::ByteWriter stop;
    ow::net::writePackedGuid(stop, kWolf);
    ow::net::writePackedGuid(stop, SessionFixture::kSelf);
    stop.put(std::uint32_t{1}); // nowDead
    f.deliver(opcode::SMSG_ATTACKSTOP, std::move(stop).data());
    CHECK(s.attackTargetOf(kWolf) == 0);
}

TEST_CASE("session: the swing refusals become takeSwingErrors, shown once and cleared") {
    SessionFixture f;
    auto& s = f.session();
    f.deliver(opcode::SMSG_ATTACKSWING_NOTINRANGE, {});
    f.deliver(opcode::SMSG_ATTACKSWING_BADFACING, {});
    f.deliver(opcode::SMSG_ATTACKSWING_CANT_ATTACK, {});
    f.deliver(opcode::SMSG_ATTACKSWING_DEADTARGET, {});
    const auto errors = s.takeSwingErrors();
    REQUIRE(errors.size() == 4);
    CHECK(errors[0] == ow::net::SwingError::NotInRange);
    CHECK(errors[1] == ow::net::SwingError::BadFacing);
    CHECK(errors[2] == ow::net::SwingError::CantAttack);
    CHECK(errors[3] == ow::net::SwingError::DeadTarget);
    CHECK(s.takeSwingErrors().empty()); // each refusal shown once
}

TEST_CASE("session: each attacker state update queues the swing NetClient_HandleCombat plays (T-0631)") {
    SessionFixture f;
    auto& s = f.session();
    (void)s.takeMeleeSwings();
    using ow::net::hit_flag::Miss, ow::net::hit_flag::NoAnimation, ow::net::hit_flag::Offhand;
    f.deliver(opcode::SMSG_ATTACKERSTATEUPDATE,
              StateUpdateBuilder(0, kWolf, SessionFixture::kSelf).damage(6).school(0x1, 6.0f, 6).tail(1).done());
    // A miss swings too (the original's live trace: hitInfo 0x10 played Attack1H).
    f.deliver(opcode::SMSG_ATTACKERSTATEUPDATE,
              StateUpdateBuilder(Miss | Offhand, kWolf, SessionFixture::kSelf).damage(0).tail(6).done());
    // 0x00755130 skips hitInfo & 0x40000 and a melee spell's hit (state +0x5C).
    f.deliver(opcode::SMSG_ATTACKERSTATEUPDATE,
              StateUpdateBuilder(NoAnimation, kWolf, SessionFixture::kSelf).damage(0).tail(1).done());
    f.deliver(opcode::SMSG_ATTACKERSTATEUPDATE,
              StateUpdateBuilder(0, kWolf, SessionFixture::kSelf).damage(0).tail(1, 78).done());
    const auto swings = s.takeMeleeSwings();
    REQUIRE(swings.size() == 4);
    CHECK(swings[0].attacker == kWolf);
    CHECK_FALSE(swings[0].offhand);
    CHECK(swings[0].plays);
    CHECK(swings[1].offhand);
    CHECK(swings[1].plays);
    CHECK_FALSE(swings[2].plays);
    CHECK_FALSE(swings[3].plays);
    CHECK(s.takeMeleeSwings().empty());
}

TEST_CASE("session: a swing lands as a combat event; a refused swing only notes the attacker") {
    SessionFixture f;
    auto& s = f.session();
    (void)s.takeCombatEvents();

    // The wolf's hit on us: damage, victim state, as the live capture (combat.md) showed.
    const auto hit = StateUpdateBuilder(ow::net::hit_flag::RageGain, kWolf, SessionFixture::kSelf)
                         .damage(6)
                         .school(0x1 /* physical */, 6.0f, 6)
                         .tail(1 /* hurt */)
                         .done();
    f.deliver(opcode::SMSG_ATTACKERSTATEUPDATE, hit);
    // The swing gives the attacker no attack target: NetClient_HandleCombat 0x00756800's case 0x14A never writes
    // +0xA20 (SMSG_ATTACKSTART's case 0x143 does). The event carries what the text shows.
    CHECK(s.attackTargetOf(kWolf) == 0);
    auto events = s.takeCombatEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].attacker == kWolf);
    CHECK(events[0].target == SessionFixture::kSelf);
    CHECK(events[0].damage == 6);
    CHECK(events[0].victimState == 1);
    CHECK_FALSE(events[0].crit);   // a field on CombatEvent (the parser's crit() is the swing's)
    CHECK(events[0].spellId == 0); // a melee swing
    CHECK(s.takeCombatEvents().empty());
    CHECK(s.attackOffhand(kWolf) == std::optional<bool>{false}); // hitInfo & 0x4 is clear

    // The next report is the off hand's (0x00755130 picks AttackOff/AttackOffPierce for it, T-0459).
    const auto offhand =
        StateUpdateBuilder(ow::net::hit_flag::Offhand, kWolf, SessionFixture::kSelf).damage(3).tail(1).done();
    f.deliver(opcode::SMSG_ATTACKERSTATEUPDATE, offhand);
    CHECK(s.attackOffhand(kWolf) == std::optional<bool>{true});
    (void)s.takeCombatEvents();

    // A refused swing (a miss with no damage) is not an event to draw.
    const auto miss =
        StateUpdateBuilder(ow::net::hit_flag::Miss, kWolf, SessionFixture::kSelf).damage(0).tail(2).done();
    f.deliver(opcode::SMSG_ATTACKERSTATEUPDATE, miss);
    CHECK(s.takeCombatEvents().empty());

    // A crit is marked.
    const auto crit = StateUpdateBuilder(ow::net::hit_flag::CriticalHit, kWolf, SessionFixture::kSelf)
                          .damage(42)
                          .school(0x1, 42.0f, 42)
                          .tail(1)
                          .done();
    f.deliver(opcode::SMSG_ATTACKERSTATEUPDATE, crit);
    events = s.takeCombatEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].crit);
    CHECK(events[0].damage == 42);
}

TEST_CASE("session: SMSG_CANCEL_COMBAT stops our own swing (the client sends the stop itself)") {
    SessionFixture f;
    const auto& s = f.session();
    f.deliver(opcode::SMSG_ATTACKSTART, attackStart(SessionFixture::kSelf, kWolf));
    CHECK(s.attacking());

    f.deliver(opcode::SMSG_CANCEL_COMBAT, {}); // empty packet (AzerothCore's Unit::CombatStop)
    const auto stops = f.sent(opcode::CMSG_ATTACKSTOP);
    REQUIRE(stops.size() == 1);
    CHECK(stops[0].empty());
}

TEST_CASE("session: the login spell packets fill the spell book and the action bar") {
    SessionFixture f;
    const auto& s = f.session();

    // SMSG_INITIAL_SPELLS (0x12A): dropped u8, spell list, cooldown list with its flag bit.
    ow::core::ByteWriter w;
    w.put(std::uint8_t{0}).put(std::uint16_t{2});
    w.put(std::uint32_t{133}).put(std::uint16_t{0}); // Fireball
    w.put(std::uint32_t{168}).put(std::uint16_t{0}); // Frost Armor
    w.put(std::uint16_t{1});
    w.put(std::uint32_t{122})
        .put(std::uint16_t{0})
        .put(std::uint16_t{0})
        .put(std::uint32_t{0})
        .put(std::uint32_t{0x80000000u | 12000}); // category cooldown, flag in the top bit
    f.deliver(opcode::SMSG_INITIAL_SPELLS, std::move(w).data());
    CHECK(s.spells().known() == std::vector<std::uint32_t>{133, 168});
    CHECK_FALSE(s.spells().knows(999));

    // SMSG_ACTION_BUTTONS (0x129): u8 state, then 144 x u32 (id low 24 bits, type top byte: 0 spell,
    // 0x40 macro, 0x80 item - docs/protocol/spell.md).
    ow::core::ByteWriter b;
    b.put(std::uint8_t{1});
    for (std::size_t i = 0; i < ow::net::kActionButtons; ++i) {
        if (i == 0) {
            b.put(std::uint32_t{133}); // a spell
        } else if (i == 1) {
            b.put(std::uint32_t{0x40000000u | 7}); // a macro, its id in the low 28 bits
        } else {
            b.put(std::uint32_t{0});
        }
    }
    f.deliver(opcode::SMSG_ACTION_BUTTONS, std::move(b).data());
    CHECK(ow::net::actionType(s.spells().actionBar()[0]) == ow::net::action_type::Spell);
    CHECK(ow::net::actionId(s.spells().actionBar()[0]) == 133);
    CHECK(ow::net::actionType(s.spells().actionBar()[1]) == ow::net::action_type::Macro);
    CHECK(ow::net::actionId(s.spells().actionBar()[1]) == 7);
    CHECK(s.spells().actionBar()[2] == 0);
}

TEST_CASE("session: castSpell counts casts from 1 and cancelCast stops only a real cast") {
    SessionFixture f;
    auto& s = f.session();
    f.transport().clearSent();

    ow::net::SpellTargets targets;
    targets.mask = ow::net::target_flag::Unit;
    targets.unit = kWolf;
    s.castSpell(133, targets); // count 1, what the server's answers echo
    s.castSpell(1459, {});     // count 2, the caster itself
    const auto casts = f.sent(opcode::CMSG_CAST_SPELL);
    REQUIRE(casts.size() == 2);
    CHECK(casts[0][0] == 1);
    CHECK(casts[1][0] == 2);

    // Nothing running: cancelCast sends nothing.
    s.cancelCast();
    CHECK(f.sent(opcode::CMSG_CANCEL_CAST).empty());

    // The server started a 1.5 s cast of ours: now cancelCast names the spell (0x12F: u8 0, u32).
    ow::core::ByteWriter start;
    spellHeader(start, SessionFixture::kSelf, 1, 133, 0x2);
    start.put(std::uint32_t{1500}); // cast time
    unitTarget(start, kWolf);
    f.deliver(opcode::SMSG_SPELL_START, std::move(start).data());
    REQUIRE(s.spells().castOf(SessionFixture::kSelf));
    s.cancelCast();
    CHECK(s.spells().castOf(SessionFixture::kSelf)); // only the server ends the cast
    const auto cancels = f.sent(opcode::CMSG_CANCEL_CAST);
    REQUIRE(cancels.size() == 1);
    ow::core::ByteReader c(cancels[0]);
    CHECK(c.get<std::uint8_t>() == 0); // the client always writes a 0 counter (FUN_00808200)
    CHECK(c.get<std::uint32_t>() == 133);
    CHECK(c.remaining() == 0);
}

TEST_CASE("session: our cast's SMSG_SPELL_START and SMSG_SPELL_GO arrive as spell events") {
    SessionFixture f;
    const auto& s = f.session();

    // A 1.5 s cast of ours at the wolf.
    ow::core::ByteWriter start;
    spellHeader(start, SessionFixture::kSelf, 3, 133, 0x2);
    start.put(std::uint32_t{1500});
    unitTarget(start, kWolf);
    f.deliver(opcode::SMSG_SPELL_START, std::move(start).data());
    auto events = s.spellEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == ow::client::SpellEvent::Kind::Start);
    CHECK(events[0].ours);
    CHECK(events[0].spellId == 133);
    CHECK(events[0].castTime == 1500);
    CHECK(events[0].target == kWolf);
    REQUIRE(s.spells().castOf(SessionFixture::kSelf));
    CHECK(s.spells().castOf(SessionFixture::kSelf)->duration == 1500);

    // The spell went off; it hit the wolf: the cast bar drops, a Go event reports the hits (0x132 go
    // body: u32 server time, hit guids as full u64s, miss list, targets).
    ow::core::ByteWriter go;
    spellHeader(go, SessionFixture::kSelf, 4, 133, 0x100);
    go.put(std::uint32_t{123456}); // server time
    go.put(std::uint8_t{1}).put(kWolf);
    go.put(std::uint8_t{0}); // no misses
    unitTarget(go, kWolf);
    f.deliver(opcode::SMSG_SPELL_GO, std::move(go).data());
    events = s.spellEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == ow::client::SpellEvent::Kind::Go);
    CHECK(events[0].ours);
    CHECK(events[0].spellId == 133);
    CHECK(events[0].target == kWolf);
    CHECK(s.spells().castOf(SessionFixture::kSelf) == nullptr); // the cast is over
}

TEST_CASE("session: a minion's SMSG_SPELL_GO is marked as the pet's, not ours") {
    SessionFixture f;
    const auto& s = f.session();
    constexpr std::uint64_t kCharmed = 0xF130000000000124ull;
    constexpr std::uint64_t kSummoned = 0xF130000000000125ull;
    const auto self = SessionFixture::kSelf;
    f.createStill(kCharmed, ow::net::ObjectTypeId::Unit,
                  {
                      {uf::UNIT_FIELD_CHARMEDBY, static_cast<std::uint32_t>(self)},
                      {uf::UNIT_FIELD_CHARMEDBY + 1, static_cast<std::uint32_t>(self >> 32)},
                  });
    f.createStill(kSummoned, ow::net::ObjectTypeId::Unit,
                  {
                      {uf::UNIT_FIELD_SUMMONEDBY, static_cast<std::uint32_t>(self)},
                      {uf::UNIT_FIELD_SUMMONEDBY + 1, static_cast<std::uint32_t>(self >> 32)},
                  });
    const auto go = [&](std::uint64_t caster, std::uint32_t spell) {
        ow::core::ByteWriter w;
        spellHeader(w, caster, 1, spell);
        w.put(std::uint32_t{123456});                // server clock
        w.put(std::uint8_t{0}).put(std::uint8_t{0}); // no hits or misses
        w.put(std::uint32_t{0});                     // no targets
        f.deliver(opcode::SMSG_SPELL_GO, std::move(w).data());
        const auto events = s.spellEvents();
        REQUIRE(events.size() == 1);
        return events[0];
    };

    const auto charmed = go(kCharmed, 17253);
    CHECK(charmed.pet);
    CHECK_FALSE(charmed.ours);
    CHECK(charmed.caster == kCharmed);
    CHECK(charmed.spellId == 17253);
    CHECK(go(kSummoned, 3110).pet); // SUMMONEDBY is checked when CHARMEDBY is empty
    const auto other = go(kMage, 133);
    CHECK_FALSE(other.pet);
    CHECK_FALSE(other.ours);
    CHECK(go(self, 133).ours);
    CHECK_FALSE(go(self, 133).pet);
}

TEST_CASE("session: MSG_CHANNEL_START and _UPDATE, only for a unit that is in the world") {
    SessionFixture f;
    const auto& s = f.session();
    const auto packet = [](std::uint64_t caster, std::initializer_list<std::uint32_t> words) {
        ow::core::ByteWriter w;
        ow::net::writePackedGuid(w, caster);
        for (const auto word : words) {
            w.put(word);
        }
        return std::move(w).data();
    };
    f.deliver(opcode::MSG_CHANNEL_START, packet(kMage, {5143, 5000})); // nobody we know
    CHECK(s.spells().channelOf(kMage) == nullptr);
    CHECK(s.spellEvents().empty());

    f.deliver(opcode::MSG_CHANNEL_START, packet(SessionFixture::kSelf, {5143, 5000}));
    REQUIRE(s.spells().channelOf(SessionFixture::kSelf));
    CHECK(s.spells().channelOf(SessionFixture::kSelf)->spellId == 5143);
    auto events = s.spellEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == ow::client::SpellEvent::Kind::ChannelStart);

    f.deliver(opcode::MSG_CHANNEL_UPDATE, packet(SessionFixture::kSelf, {0}));
    CHECK(s.spells().channelOf(SessionFixture::kSelf) == nullptr);
    events = s.spellEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == ow::client::SpellEvent::Kind::ChannelStop);
}

TEST_CASE("session: SMSG_CAST_FAILED refuses our cast; SMSG_SPELL_FAILURE interrupts another's") {
    SessionFixture f;
    const auto& s = f.session();

    // The server refused a cast of ours (0x130): count, spell, result, then args only while there.
    ow::core::ByteWriter fail;
    fail.put(std::uint8_t{1}).put(std::uint32_t{133}).put(std::uint8_t{0x61}); // OUT_OF_RANGE
    f.deliver(opcode::SMSG_CAST_FAILED, std::move(fail).data());
    auto events = s.spellEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == ow::client::SpellEvent::Kind::Failed);
    CHECK(events[0].result == 0x61);
    CHECK(events[0].ours);
    CHECK(events[0].spellId == 133);

    // A caster we watch is mid-cast, then interrupted (a spell goes off against their result).
    ow::core::ByteWriter start;
    spellHeader(start, kMage, 7, 300, 0);
    start.put(std::uint32_t{2000});
    unitTarget(start, SessionFixture::kSelf);
    f.deliver(opcode::SMSG_SPELL_START, std::move(start).data());
    CHECK(s.spells().castOf(kMage));

    f.deliver(opcode::SMSG_SPELL_FAILURE, spellFailurePacked(kMage, 7, 300, 0x28));
    events = s.spellEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == ow::client::SpellEvent::Kind::Interrupted);
    CHECK(events[0].caster == kMage);
    CHECK(s.spells().castOf(kMage) == nullptr);

    // SMSG_SPELL_FAILED_OTHER is the same shape and interruption (the interrupt while *their* result).
    ow::core::ByteWriter start2;
    spellHeader(start2, kMage, 8, 300, 0);
    start2.put(std::uint32_t{2000});
    unitTarget(start2, SessionFixture::kSelf);
    f.deliver(opcode::SMSG_SPELL_START, std::move(start2).data());
    f.deliver(opcode::SMSG_SPELL_FAILED_OTHER, spellFailurePacked(kMage, 8, 300, 0x28));
    CHECK(s.spells().castOf(kMage) == nullptr);
}

TEST_CASE("session: cooldowns set, deferred, event-started and cleared (ours only)") {
    SessionFixture f;
    const auto& s = f.session();

    // SMSG_SPELL_COOLDOWN (0x134): u64 guid (ours or our pet's, else ignored), u8 flags, pairs.
    ow::core::ByteWriter w;
    w.put(SessionFixture::kSelf).put(std::uint8_t{0});
    w.put(std::uint32_t{122}).put(std::uint32_t{25000}); // Frost Nova, 25 s
    f.deliver(opcode::SMSG_SPELL_COOLDOWN, std::move(w).data());
    REQUIRE(s.spells().cooldownOf(122));
    CHECK(s.spells().cooldownOf(122)->duration == 25000);

    // Somebody else's cooldown lands on their spells, not ours.
    ow::core::ByteWriter other;
    other.put(kWolf).put(std::uint8_t{0}).put(std::uint32_t{122}).put(std::uint32_t{9});
    f.deliver(opcode::SMSG_SPELL_COOLDOWN, std::move(other).data());
    CHECK(s.spells().cooldownOf(122)->duration == 25000);

    // Flag 1: the cooldown starts only at its SMSG_COOLDOWN_EVENT.
    ow::core::ByteWriter deferred;
    deferred.put(SessionFixture::kSelf).put(std::uint8_t{1});
    deferred.put(std::uint32_t{543}).put(std::uint32_t{30000});
    f.deliver(opcode::SMSG_SPELL_COOLDOWN, std::move(deferred).data());
    CHECK(s.spells().cooldownOf(543) == nullptr);

    ow::core::ByteWriter evented; // 0x135: u32 spell, u64 guid
    evented.put(std::uint32_t{543}).put(SessionFixture::kSelf);
    f.deliver(opcode::SMSG_COOLDOWN_EVENT, std::move(evented).data());
    REQUIRE(s.spells().cooldownOf(543));
    CHECK(s.spells().cooldownOf(543)->duration == 30000);

    // SMSG_CLEAR_COOLDOWN (0x1DE) is the same shape; it wipes the cooldown.
    ow::core::ByteWriter clear;
    clear.put(std::uint32_t{543}).put(SessionFixture::kSelf);
    f.deliver(opcode::SMSG_CLEAR_COOLDOWN, std::move(clear).data());
    CHECK(s.spells().cooldownOf(543) == nullptr);
}

namespace {

// Two cooldowns as our own SPELL_GO starts them: Counterspell's at once, Presence of Mind's at its event.
void startTwoCooldowns(ow::client::Session& s) {
    s.startCooldown(2139, {.item = 0, .start = 1000000000, .recovery = 24000, .category = 0, .categoryRecovery = 0});
    s.startCooldown(
        12043,
        {.item = 0, .start = 1000000000, .recovery = 120000, .category = 0, .categoryRecovery = 0, .onEvent = true});
}

void cooldownPacket(SessionFixture& f, std::uint16_t op, std::uint32_t spell) {
    ow::core::ByteWriter w; // u32 spell, u64 guid
    w.put(spell).put(SessionFixture::kSelf);
    f.deliver(op, std::move(w).data());
}

} // namespace

// orig 0x00802970: an event starts only the entries waiting for it, and starts nothing for a spell without one.
TEST_CASE("session: SMSG_COOLDOWN_EVENT starts only the cooldowns we started that wait for it") {
    SessionFixture f;
    startTwoCooldowns(f.session());
    cooldownPacket(f, opcode::SMSG_COOLDOWN_EVENT, 2139);  // not waiting for an event: untouched
    cooldownPacket(f, opcode::SMSG_COOLDOWN_EVENT, 12043); // starts now
    cooldownPacket(f, opcode::SMSG_COOLDOWN_EVENT, 7);     // nothing of ours: nothing starts
    const auto& started = f.session().spells().startedCooldowns();
    REQUIRE(started.size() == 2);
    CHECK(started.at(2139).start == 1000000000);
    CHECK_FALSE(started.at(12043).onEvent);
    CHECK(started.at(12043).start != 1000000000);
    CHECK(f.session().spells().cooldownOf(7) == nullptr);
}

// orig 0x00802970 with its clear flag: every entry of the spell goes.
TEST_CASE("session: SMSG_CLEAR_COOLDOWN removes a cooldown we started") {
    SessionFixture f;
    startTwoCooldowns(f.session());
    cooldownPacket(f, opcode::SMSG_CLEAR_COOLDOWN, 2139);
    const auto& started = f.session().spells().startedCooldowns();
    CHECK_FALSE(started.contains(2139));
    CHECK(started.contains(12043));
}

TEST_CASE("session: SMSG_AURA_UPDATE gives a unit's aura a slot") {
    SessionFixture f;
    f.create(kWolf, ow::net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_HEALTH, 50}});
    const auto& s = f.session();

    // 0x496: packed unit guid, one aura (NotCaster: no caster guid, the wolf cast it on itself),
    // then a slot emptied by spell id 0 (spell.md).
    ow::core::ByteWriter w;
    ow::net::writePackedGuid(w, kWolf);
    w.put(std::uint8_t{3}).put(std::uint32_t{133}); // slot 3: the wolf burns
    w.put(std::uint8_t{ow::net::aura_flag::Negative | ow::net::aura_flag::NotCaster})
        .put(std::uint8_t{80})
        .put(std::uint8_t{0});
    w.put(std::uint8_t{4}).put(std::uint32_t{0}); // slot 4: nothing
    f.deliver(opcode::SMSG_AURA_UPDATE, std::move(w).data());
    const auto* auras = s.spells().aurasOf(kWolf);
    REQUIRE(auras);
    REQUIRE(auras->contains(3));
    CHECK(auras->at(3).slot.spellId == 133);
    CHECK(auras->at(3).slot.caster == kWolf); // NotCaster: its own
    CHECK_FALSE(auras->contains(4));          // spell 0 in a slot empties it
}

TEST_CASE("session: SMSG_AURA_UPDATE_ALL replaces the unit's whole aura list") {
    SessionFixture f;
    f.create(kWolf, ow::net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_HEALTH, 50}});
    const auto& s = f.session();

    ow::core::ByteWriter w; // the partial update gives the wolf slot 3
    ow::net::writePackedGuid(w, kWolf);
    w.put(std::uint8_t{3}).put(std::uint32_t{133});
    w.put(std::uint8_t{ow::net::aura_flag::Negative | ow::net::aura_flag::NotCaster})
        .put(std::uint8_t{80})
        .put(std::uint8_t{0});
    f.deliver(opcode::SMSG_AURA_UPDATE, std::move(w).data());
    REQUIRE(s.spells().aurasOf(kWolf));
    CHECK(s.spells().aurasOf(kWolf)->contains(3));

    // 0x497: the same per-slot layout, but slots absent from the payload are dropped.
    ow::core::ByteWriter all;
    ow::net::writePackedGuid(all, kWolf);
    all.put(std::uint8_t{5}).put(std::uint32_t{57});                     // slot 5: the wolf gets buffed
    all.put(std::uint8_t{0}).put(std::uint8_t{75}).put(std::uint8_t{0}); // flags, caster level, stack
    ow::net::writePackedGuid(all, SessionFixture::kSelf);                // no NotCaster: the caster guid follows
    f.deliver(opcode::SMSG_AURA_UPDATE_ALL, std::move(all).data());
    const auto* auras = s.spells().aurasOf(kWolf);
    REQUIRE(auras);
    CHECK_FALSE(auras->contains(3)); // not in the full list any more
    REQUIRE(auras->contains(5));
    CHECK(auras->at(5).slot.spellId == 57);
    CHECK(auras->at(5).slot.caster == SessionFixture::kSelf); // read from the guid this time
}

TEST_CASE("session: an out-of-range unit loses the state a destroyed unit loses") {
    SessionFixture f;
    auto& s = f.session();
    const auto populate = [&] {
        f.create(kWolf, ow::net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_HEALTH, 50}});
        ow::core::ByteWriter attack;
        attack.put(kWolf).put(SessionFixture::kSelf); // the wolf is attacking us
        f.deliver(opcode::SMSG_ATTACKSTART, std::move(attack).data());
        ow::core::ByteWriter aura;
        ow::net::writePackedGuid(aura, kWolf);
        aura.put(std::uint8_t{3}).put(std::uint32_t{133});
        aura.put(std::uint8_t{ow::net::aura_flag::Negative | ow::net::aura_flag::NotCaster})
            .put(std::uint8_t{80})
            .put(std::uint8_t{0});
        f.deliver(opcode::SMSG_AURA_UPDATE, std::move(aura).data());
        ow::core::ByteWriter control;
        ow::net::writePackedGuid(control, kWolf);
        control.put(std::uint8_t{1});
        f.deliver(opcode::SMSG_CLIENT_CONTROL_UPDATE, std::move(control).data());
        REQUIRE(s.objects().find(kWolf) != nullptr);
        REQUIRE(s.attackTargetOf(kWolf) == SessionFixture::kSelf);
        REQUIRE(s.spells().aurasOf(kWolf) != nullptr);
        REQUIRE(s.controls(kWolf));
    };
    const auto gone = [&] {
        CHECK(s.objects().find(kWolf) == nullptr);
        CHECK(s.attackTargetOf(kWolf) == 0);
        CHECK(s.spells().aurasOf(kWolf) == nullptr);
        CHECK_FALSE(s.controls(kWolf)); // the control bit is on the unit (0x0071C930)
        // The app's AuraFades must not be recreated from an update queued before the unit left.
        CHECK(std::ranges::find(s.auraUpdates(), kWolf) == s.auraUpdates().end());
    };

    populate();
    // UPDATE_OBJECT with an OUT_OF_RANGE_OBJECTS block (update type 4, one packed guid).
    ow::core::ByteWriter outOfRange;
    outOfRange.put(std::uint32_t{1}).put(static_cast<std::uint8_t>(ow::net::UpdateType::OutOfRange));
    outOfRange.put(std::uint32_t{1});
    ow::net::writePackedGuid(outOfRange, kWolf);
    f.deliver(opcode::SMSG_UPDATE_OBJECT, std::move(outOfRange).data());
    gone();

    // The same guid walking back in starts empty.
    f.create(kWolf, ow::net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_HEALTH, 50}});
    CHECK(s.attackTargetOf(kWolf) == 0);
    CHECK(s.spells().aurasOf(kWolf) == nullptr);
    CHECK_FALSE(s.controls(kWolf));

    // SMSG_DESTROY_OBJECT leaves the same state behind in neither path.
    populate();
    ow::core::ByteWriter destroy;
    destroy.put(kWolf).put(std::uint8_t{0});
    f.deliver(opcode::SMSG_DESTROY_OBJECT, std::move(destroy).data());
    gone();
}

TEST_CASE("session: SMSG_SPELLNONMELEEDAMAGELOG and SMSG_PERIODICAURALOG are combat events") {
    SessionFixture f;
    auto& s = f.session();
    (void)s.takeCombatEvents();

    // The fireball lands (0x250): packed target, packed caster, spell, damage, overkill, school,
    // absorbed, resisted, physical, dropped, blocked, hit info (crit), debug. As spell_test builds it.
    ow::core::ByteWriter w;
    ow::net::writePackedGuid(w, kWolf);
    ow::net::writePackedGuid(w, kMage);
    w.put(std::uint32_t{133}).put(std::uint32_t{17}).put(std::uint32_t{0}).put(std::uint8_t{4});
    w.put(std::uint32_t{0}).put(std::uint32_t{3}).put(std::uint8_t{0}).put(std::uint8_t{0});
    w.put(std::uint32_t{0}).put(std::uint32_t{0x2}).put(std::uint8_t{0});
    f.deliver(opcode::SMSG_SPELLNONMELEEDAMAGELOG, std::move(w).data());
    auto events = s.takeCombatEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].attacker == kMage);
    CHECK(events[0].target == kWolf);
    CHECK(events[0].damage == 17);
    CHECK(events[0].crit);
    CHECK(events[0].spellId == 133);
    CHECK(events[0].school == 4);
    CHECK(events[0].kind == ow::client::CombatEvent::Kind::Spell);

    // The rain of fire ticks (0x24E): damage and heal entries become combat events (a periodic heal
    // is marked), power gains do not (they are not combat text, as in the client's default).
    ow::core::ByteWriter p;
    ow::net::writePackedGuid(p, kWolf);
    ow::net::writePackedGuid(p, kMage);
    p.put(std::uint32_t{133}).put(std::uint32_t{3}); // spell, count
    p.put(std::uint32_t{3}).put(std::uint32_t{2}).put(std::uint32_t{0}).put(std::uint32_t{4});
    p.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint8_t{0});    // damage tick: 2, fire
    p.put(std::uint32_t{24}).put(std::uint32_t{0}).put(std::uint32_t{35}); // energize: skipped
    p.put(std::uint32_t{8}).put(std::uint32_t{12}).put(std::uint32_t{0}).put(std::uint32_t{0});
    p.put(std::uint8_t{0}); // heal tick: 12
    f.deliver(opcode::SMSG_PERIODICAURALOG, std::move(p).data());
    events = s.takeCombatEvents();
    REQUIRE(events.size() == 2);
    CHECK(events[0].spellId == 133);
    CHECK(events[0].damage == 2);
    CHECK(events[0].kind == ow::client::CombatEvent::Kind::Periodic);
    CHECK(events[1].kind == ow::client::CombatEvent::Kind::PeriodicHeal);
    CHECK(events[1].damage == 12);
}

TEST_CASE("session: dying, our corpse, releasing, and coming back (life state)") {
    SessionFixture f;
    auto& s = f.session();
    (void)s.takeLifeEvents();
    CHECK_FALSE(s.dead());
    CHECK_FALSE(s.ghost());
    CHECK(s.deathState().corpseGuid == 0);

    // Alive: the release key sends nothing (the client's own check, FUN_006D2950's seller).
    s.releaseSpirit();
    CHECK(f.sent(opcode::CMSG_REPOP_REQUEST).empty());

    // Our health hits 0: died, reported once.
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_HEALTH, 0}});
    CHECK(s.dead());
    auto events = s.takeLifeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == ow::client::Session::LifeEvent::Kind::Died);

    // Now the release goes out: one byte, like CMSG_REPOP_REQUEST's wire form (death.md).
    s.releaseSpirit();
    const auto reps = f.sent(opcode::CMSG_REPOP_REQUEST);
    REQUIRE(reps.size() == 1);
    CHECK(reps[0].size() == 1);
    CHECK(reps[0][0] == 0);

    // A corpse of someone else's is not ours; ours (CORPSE_FIELD_OWNER == our guid) is found.
    deliverCorpseCreate(f, 0xF120000000000005ull, 0xDEAD);
    CHECK(s.deathState().corpseGuid == 0);
    deliverCorpseCreate(f, 0xF120000000000007ull, SessionFixture::kSelf);
    CHECK(s.deathState().corpseGuid == 0xF120000000000007ull);

    // Released (a copy is a lie: the server gives the ghost health, and the flag bit arrives here).
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_HEALTH, 100}, {uf::PLAYER_FLAGS, 0x10}}); // PLAYER_FLAGS_GHOST
    CHECK(s.ghost());
    CHECK_FALSE(s.dead());
    events = s.takeLifeEvents();
    REQUIRE(events.size() == 2); // the health back first, then the spirit's bit
    CHECK(events[0].kind == ow::client::Session::LifeEvent::Kind::Health);
    CHECK(events[1].kind == ow::client::Session::LifeEvent::Kind::Ghost);

    // As a ghost, nothing to release again.
    f.transport().clearSent();
    s.releaseSpirit();
    CHECK(f.sent(opcode::CMSG_REPOP_REQUEST).empty());

    // A spirit healer asks us back; take hands it over once, answer goes as guid + status.
    f.deliver(opcode::SMSG_RESURRECT_REQUEST, resurrectRequest(0x3EB, "Chetta", 1));
    const auto request = s.takeResurrectRequest();
    REQUIRE(request.has_value());
    if (request) {
        CHECK(request.value().resurrector == 0x3EB);
        CHECK(request.value().resurrectorName == "Chetta");
        CHECK(request.value().resurrectionSickness == 1);
    }
    CHECK(s.takeResurrectRequest() == std::nullopt); // taken once

    // A zero resurrector is answered with nothing (no one to answer to).
    s.answerResurrect(0, true);
    CHECK(f.sent(opcode::CMSG_RESURRECT_RESPONSE).empty());

    s.answerResurrect(0x3EB, true);
    auto answers = f.sent(opcode::CMSG_RESURRECT_RESPONSE);
    REQUIRE(answers.size() == 1);
    ow::core::ByteReader a(answers[0]);
    CHECK(a.get<std::uint64_t>() == 0x3EB);
    CHECK(a.get<std::uint8_t>() == 1); // accepted
    CHECK(a.remaining() == 0);

    s.answerResurrect(0x3EB, false);
    answers = f.sent(opcode::CMSG_RESURRECT_RESPONSE);
    REQUIRE(answers.size() == 2);
    CHECK(answers[1][8] == 0); // declined

    // A new request, not yet taken, is withdrawn when the ghost bit is cleared (we are back).
    f.deliver(opcode::SMSG_RESURRECT_REQUEST, resurrectRequest(0x3EB, "Chetta", 0));
    f.setValues(SessionFixture::kSelf, {{uf::PLAYER_FLAGS, 0}});
    CHECK_FALSE(s.ghost());
    events = s.takeLifeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == ow::client::Session::LifeEvent::Kind::Resurrect);
    CHECK(s.takeResurrectRequest() == std::nullopt);

    // A second death starts the search again for a new corpse object: the server destroyed the old
    // one when we came back, and only a fresh create answers it.
    ow::core::ByteWriter gone;
    gone.put(0xF120000000000007ull).put(std::uint8_t{0}); // full guid, not died (movement_test)
    f.deliver(opcode::SMSG_DESTROY_OBJECT, std::move(gone).data());
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_HEALTH, 0}});
    CHECK(s.dead());
    CHECK(s.deathState().corpseGuid == 0); // reset at the death, and nothing owns it for us any more
    events = s.takeLifeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == ow::client::Session::LifeEvent::Kind::Died);
    deliverCorpseCreate(f, 0xF120000000000011ull, SessionFixture::kSelf);
    CHECK(s.deathState().corpseGuid == 0xF120000000000011ull); // the new corpse, not the old one
}

TEST_CASE("session: death extras keep graveyard, reclaim and corpse-query state") {
    SessionFixture f;
    auto& s = f.session();

    ow::core::ByteWriter location;
    location.put(std::uint32_t{530}).put(1.0f).put(2.0f).put(3.0f);
    f.deliver(opcode::SMSG_DEATH_RELEASE_LOC, std::move(location).data());
    const auto releaseLocation = s.deathState().releaseLocation;
    REQUIRE(releaseLocation.has_value());
    if (releaseLocation) {
        CHECK(releaseLocation->map == 530);
        CHECK(releaseLocation->z == doctest::Approx(3.0f));
    }

    ow::core::ByteWriter delay;
    delay.put(std::uint32_t{5000});
    f.deliver(opcode::SMSG_CORPSE_RECLAIM_DELAY, std::move(delay).data());
    const auto reclaimDelay = s.deathState().corpseReclaimDelay;
    REQUIRE(reclaimDelay.has_value());
    if (reclaimDelay) {
        CHECK(reclaimDelay->first == 5000);
        CHECK(reclaimDelay->second == s.now());
    }

    ow::core::ByteWriter query;
    query.put(std::uint8_t{1}).put(std::uint32_t{0}).put(4.0f).put(5.0f).put(6.0f);
    query.put(std::uint32_t{0}).put(std::uint32_t{0});
    f.deliver(opcode::MSG_CORPSE_QUERY, std::move(query).data());
    const auto corpseQuery = s.deathState().corpseQuery;
    REQUIRE(corpseQuery.has_value());
    if (corpseQuery) {
        CHECK(corpseQuery->found);
        CHECK(corpseQuery->x == doctest::Approx(4.0f));
    }

    ow::core::ByteWriter preResurrect;
    ow::net::writePackedGuid(preResurrect, SessionFixture::kSelf);
    f.deliver(opcode::SMSG_PRE_RESURRECT, std::move(preResurrect).data());
    const auto preResurrectGuid = s.deathState().preResurrectGuid;
    REQUIRE(preResurrectGuid.has_value());
    if (preResurrectGuid) {
        CHECK(*preResurrectGuid == SessionFixture::kSelf);
    }

    s.queryCorpse();
    const auto sent = f.sent(opcode::MSG_CORPSE_QUERY);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].empty());
}

TEST_CASE("session: mirror timers start, pause, resume, stop; types beyond 3 are ignored") {
    SessionFixture f;
    const auto& s = f.session();

    // Breath under water (type 1 as in the live capture in docs/protocol/mirror-timer.md).
    f.deliver(opcode::SMSG_START_MIRROR_TIMER, startMirrorTimer(1, 60000, 60000, -1));
    const auto& breath = s.mirrorTimers()[1];
    REQUIRE(breath.has_value());
    if (breath) {
        CHECK(breath.value().max == 60000);
        CHECK(breath.value().scale == -1);
        CHECK_FALSE(breath.value().paused);
    }

    // Paused: the value it had reached is held (MirrorTimerFrame stops reading while paused).
    ow::core::ByteWriter pause;
    pause.put(std::uint32_t{1}).put(std::uint8_t{1});
    f.deliver(opcode::SMSG_PAUSE_MIRROR_TIMER, std::move(pause).data());
    REQUIRE(s.mirrorTimers()[1].has_value());
    if (const auto& paused = s.mirrorTimers()[1]) {
        CHECK(paused.value().paused);
        CHECK(paused.value().progressAt(s.now()) == paused.value().value);
        CHECK(paused.value().progressAt(0x7fffffff) == paused.value().value); // holds
    }

    // Resumed (the same packet with 0): it runs on from where it held, as the client rebases it.
    ow::core::ByteWriter resume;
    resume.put(std::uint32_t{1}).put(std::uint8_t{0});
    f.deliver(opcode::SMSG_PAUSE_MIRROR_TIMER, std::move(resume).data());
    REQUIRE(s.mirrorTimers()[1].has_value());
    if (const auto& resumed = s.mirrorTimers()[1]) {
        CHECK_FALSE(resumed.value().paused);
        // Runs on from where it held: a later moment sees less of the bar, deterministically.
        const auto& t = resumed.value();
        CHECK(t.progressAt(t.startedAt + 10) < t.progressAt(t.startedAt + 5));
    }

    // A pause for a timer nobody started (type 2 here) is harmless.
    ow::core::ByteWriter stray;
    stray.put(std::uint32_t{2}).put(std::uint8_t{1});
    f.deliver(opcode::SMSG_PAUSE_MIRROR_TIMER, std::move(stray).data());
    CHECK_FALSE(s.mirrorTimers()[2].has_value());

    // Surfacing: a fresh START refills from where it got to, replacing the running one.
    f.deliver(opcode::SMSG_START_MIRROR_TIMER, startMirrorTimer(1, 30000, 60000, 10));
    REQUIRE(s.mirrorTimers()[1].has_value());
    if (const auto& refill = s.mirrorTimers()[1]) {
        CHECK(refill.value().scale == 10);
        CHECK(refill.value().value == 30000);
    }

    // Full: the server stops it; the bar is gone.
    ow::core::ByteWriter stop;
    stop.put(std::uint32_t{1});
    f.deliver(opcode::SMSG_STOP_MIRROR_TIMER, std::move(stop).data());
    CHECK_FALSE(s.mirrorTimers()[1].has_value());

    // A type beyond the client's three (0..2) is only logged (NetClient_HandleMirrorTimer).
    f.deliver(opcode::SMSG_START_MIRROR_TIMER, startMirrorTimer(9, 1000, 1000, 1));
    for (const auto& slot : s.mirrorTimers()) {
        CHECK_FALSE(slot.has_value());
    }
    ow::core::ByteWriter stopStray;
    stopStray.put(std::uint32_t{9});
    f.deliver(opcode::SMSG_STOP_MIRROR_TIMER, std::move(stopStray).data()); // harmless
}

TEST_CASE("session: our own object going away stops the mirror timers (0x006E6020)") {
    SessionFixture f;
    const auto& s = f.session();
    f.deliver(opcode::SMSG_START_MIRROR_TIMER, startMirrorTimer(0, 60000, 60000, -1)); // fatigue
    REQUIRE(s.mirrorTimers()[0].has_value());

    // SMSG_DESTROY_OBJECT for us: MirrorTimer_StopAll 0x00513EA0 fires for each slot.
    ow::core::ByteWriter w;
    w.put(SessionFixture::kSelf).put(std::uint8_t{0}); // full guid, not died (movement_test)
    f.deliver(opcode::SMSG_DESTROY_OBJECT, std::move(w).data());
    for (const auto& slot : s.mirrorTimers()) {
        CHECK_FALSE(slot.has_value());
    }
}

TEST_CASE("session: malformed packets are counted, not fatal") {
    SessionFixture f;
    auto& s = f.session();
    const auto errorsAtStart = s.stats().parseErrors;

    // A truncated swing and a truncated resurrect request and an empty mirror start fail their
    // readers; the session logs, counts and moves on.
    f.deliver(opcode::SMSG_ATTACKERSTATEUPDATE, {0x0, 0x0, 0x0});
    f.deliver(opcode::SMSG_RESURRECT_REQUEST, {0xEB, 0x03, 0x0, 0x0});
    f.deliver(opcode::SMSG_START_MIRROR_TIMER, {0x1});
    CHECK(s.stats().parseErrors == errorsAtStart + 3);
    CHECK(s.takeCombatEvents().empty());
    CHECK(s.takeSwingErrors().empty());
    CHECK(s.mirrorTimers()[1] == std::nullopt);
}

TEST_CASE("session: threat lists, AI reactions and emotes retain packet state") {
    SessionFixture f;
    auto& s = f.session();
    constexpr std::uint64_t kUnit = 0xF1300000002A;
    constexpr std::uint64_t kVictim = 0xF13000000003;
    constexpr std::uint64_t kOtherVictim = 0xF13000000004;
    f.create(kUnit, ow::net::ObjectTypeId::Unit, {});

    ow::core::ByteWriter update;
    ow::net::writePackedGuid(update, kUnit);
    update.put(std::uint32_t{2});
    ow::net::writePackedGuid(update, kVictim);
    update.put(std::uint32_t{15});
    ow::net::writePackedGuid(update, kOtherVictim);
    update.put(std::uint32_t{27});
    f.deliver(opcode::SMSG_THREAT_UPDATE, std::move(update).data());
    REQUIRE(s.threatState().lists.contains(kUnit));
    CHECK(s.threatState().lists.at(kUnit).victims.at(kVictim) == 15);
    CHECK(s.threatState().lists.at(kUnit).highest == 0); // only a highest update names it (0x007417A0)

    ow::core::ByteWriter highest;
    ow::net::writePackedGuid(highest, kUnit);
    ow::net::writePackedGuid(highest, kVictim);
    highest.put(std::uint32_t{1});
    ow::net::writePackedGuid(highest, kVictim);
    highest.put(std::uint32_t{31});
    f.deliver(opcode::SMSG_HIGHEST_THREAT_UPDATE, std::move(highest).data());
    CHECK(s.threatState().lists.at(kUnit).highest == kVictim);
    CHECK(s.threatState().lists.at(kUnit).victims.size() == 1);
    CHECK(s.threatState().lists.at(kUnit).victims.at(kVictim) == 31);

    // A plain update where the other victim overtakes keeps the server's highest.
    ow::core::ByteWriter overtake;
    ow::net::writePackedGuid(overtake, kUnit);
    overtake.put(std::uint32_t{2});
    ow::net::writePackedGuid(overtake, kVictim);
    overtake.put(std::uint32_t{31});
    ow::net::writePackedGuid(overtake, kOtherVictim);
    overtake.put(std::uint32_t{40});
    f.deliver(opcode::SMSG_THREAT_UPDATE, std::move(overtake).data());
    CHECK(s.threatState().lists.at(kUnit).highest == kVictim);

    // Removing another victim keeps it; removing the highest zeroes it (FUN_00737750), no recount.
    ow::core::ByteWriter removeOther;
    ow::net::writePackedGuid(removeOther, kUnit);
    ow::net::writePackedGuid(removeOther, kOtherVictim);
    f.deliver(opcode::SMSG_THREAT_REMOVE, std::move(removeOther).data());
    CHECK(s.threatState().lists.at(kUnit).highest == kVictim);

    ow::core::ByteWriter remove;
    ow::net::writePackedGuid(remove, kUnit);
    ow::net::writePackedGuid(remove, kVictim);
    f.deliver(opcode::SMSG_THREAT_REMOVE, std::move(remove).data());
    CHECK(s.threatState().lists.at(kUnit).victims.empty());
    CHECK(s.threatState().lists.at(kUnit).highest == 0);

    ow::core::ByteWriter clear;
    ow::net::writePackedGuid(clear, kUnit);
    f.deliver(opcode::SMSG_THREAT_CLEAR, std::move(clear).data());
    CHECK(s.threatState().lists.at(kUnit).victims.empty());

    ow::core::ByteWriter reaction;
    reaction.put(kUnit).put(std::uint32_t{2});
    f.deliver(opcode::SMSG_AI_REACTION, std::move(reaction).data());
    // Sound only and no audio: handled (logged), nothing kept (T-0301).

    ow::core::ByteWriter emote;
    emote.put(std::uint32_t{66}).put(kUnit);
    f.deliver(opcode::SMSG_EMOTE, std::move(emote).data());
    const auto emotes = s.takeEmotes();
    REQUIRE(emotes.size() == 1);
    CHECK(emotes[0].id == 66);
    CHECK(emotes[0].unit == kUnit);
    CHECK(s.takeEmotes().empty());

    ow::core::ByteWriter unknownReaction;
    unknownReaction.put(kVictim).put(std::uint32_t{2});
    f.deliver(opcode::SMSG_AI_REACTION, std::move(unknownReaction).data());

    ow::core::ByteWriter restore;
    ow::net::writePackedGuid(restore, kUnit);
    restore.put(std::uint32_t{1});
    ow::net::writePackedGuid(restore, kOtherVictim);
    restore.put(std::uint32_t{1});
    f.deliver(opcode::SMSG_THREAT_UPDATE, std::move(restore).data());
    ow::core::ByteWriter destroy;
    destroy.put(kUnit).put(std::uint8_t{0});
    f.deliver(opcode::SMSG_DESTROY_OBJECT, std::move(destroy).data());
    CHECK_FALSE(s.threatState().lists.contains(kUnit));
}

// The client's ClientServices logout (docs/protocol/logout.md; orig: 0x006B1930, 0x006B08B0, 0x006B0900,
// 0x006B18C0, 0x006B2180).
TEST_CASE("session: a logout counts down, can be cancelled, and completes") {
    using Event = ow::client::Session::LogoutEvent;
    SessionFixture f;
    auto& s = f.session();
    const auto response = [&](std::uint32_t result, std::uint8_t instant) {
        ow::core::ByteWriter w;
        w.put(result).put(instant);
        f.deliver(opcode::SMSG_LOGOUT_RESPONSE, std::move(w).data());
    };

    s.requestLogout(false);
    s.requestLogout(false); // pending: not sent again
    CHECK(f.sent(opcode::CMSG_LOGOUT_REQUEST).size() == 1);
    response(0, 0);
    CHECK(s.takeLogoutEvents() == std::vector{Event::Camping});
    CHECK(s.takeLogoutEvents().empty());

    // CancelLogout(): sent, nothing pending, so the server's ack raises no LOGOUT_CANCEL.
    s.cancelLogout();
    CHECK(f.sent(opcode::CMSG_LOGOUT_CANCEL).size() == 1);
    CHECK_FALSE(s.logoutPending());
    f.deliver(opcode::SMSG_LOGOUT_CANCEL_ACK, {});
    CHECK(s.takeLogoutEvents().empty());

    // The server cancelling a pending logout (moving, say) does.
    s.requestLogout(true);
    response(0, 0);
    f.deliver(opcode::SMSG_LOGOUT_CANCEL_ACK, {});
    CHECK(s.takeLogoutEvents() == std::vector{Event::Quitting, Event::Cancelled});

    // A refusal (in combat): ERR_LOGOUT_FAILED, nothing pending, so a new request goes out.
    s.requestLogout(false);
    response(1, 0);
    CHECK(s.takeLogoutEvents() == std::vector{Event::Failed});
    CHECK_FALSE(s.logoutPending());

    // An instant Quit (resting): no countdown event, then the completion says to quit.
    s.requestLogout(true);
    CHECK(f.sent(opcode::CMSG_LOGOUT_REQUEST).size() == 4);
    response(0, 1);
    CHECK(s.takeLogoutEvents().empty());
    CHECK_FALSE(s.takeLogoutComplete().has_value());
    f.deliver(opcode::SMSG_LOGOUT_COMPLETE, {});
    const auto done = s.takeLogoutComplete();
    REQUIRE(done.has_value());
    CHECK(done->quit);
    CHECK_FALSE(s.takeLogoutComplete().has_value());
    // The request was still pending (a response leaves it so): leaving the world raises LOGOUT_CANCEL.
    CHECK(s.takeLogoutEvents() == std::vector{Event::Cancelled});
}

TEST_CASE("session: ForceLogout sends CMSG_PLAYER_LOGOUT; a completion while pending is a LOGOUT_CANCEL") {
    using Event = ow::client::Session::LogoutEvent;
    SessionFixture f;
    auto& s = f.session();
    s.forceLogout();
    CHECK(f.sent(opcode::CMSG_PLAYER_LOGOUT).size() == 1);
    CHECK(f.sent(opcode::CMSG_LOGOUT_REQUEST).empty());
    CHECK_FALSE(s.logoutPending());
    f.deliver(opcode::SMSG_LOGOUT_COMPLETE, {});
    CHECK(s.takeLogoutEvents().empty());
    REQUIRE(s.takeLogoutComplete().has_value());

    // orig: 0x006B2180 -> 0x006B1840 raises LOGOUT_CANCEL when a request is still pending as the world is left.
    SessionFixture g;
    auto& t = g.session();
    t.requestLogout(false);
    g.deliver(opcode::SMSG_LOGOUT_COMPLETE, {});
    CHECK(t.takeLogoutEvents() == std::vector{Event::Cancelled});
    const auto done = t.takeLogoutComplete();
    REQUIRE(done.has_value());
    CHECK_FALSE(done->quit);
}

TEST_CASE("session: Dismount takes our mount off at once, until the mount field changes (T-0517)") {
    // orig: 0x007412E0 sends CMSG_CANCEL_MOUNT_AURA (no body) and clears +0x9C0 at once; UNIT_FIELD_MOUNTDISPLAYID's
    // callback 0x007419C0 -> 0x00740450 sets it again only on a change of the field.
    SessionFixture f;
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_MOUNTDISPLAYID, 2404}});
    const auto* self = f.session().objects().find(SessionFixture::kSelf);
    REQUIRE(self != nullptr);
    CHECK(f.session().mountDisplay(*self) == 2404);

    f.session().cancelMountAura();
    const auto sent = f.sent(opcode::CMSG_CANCEL_MOUNT_AURA);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].empty());
    CHECK(f.session().mountDisplay(*self) == 0); // the server has not answered: the field still says 2404

    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_MOUNTDISPLAYID, 0}}); // its answer
    CHECK(f.session().mountDisplay(*self) == 0);
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_MOUNTDISPLAYID, 2404}}); // mounted again: shown again
    CHECK(f.session().mountDisplay(*self) == 2404);
}

TEST_CASE("session: a mount change-and-back with no query in between releases the local dismount (T-0536)") {
    // orig: 0x007419C0 runs on each change of UNIT_FIELD_MOUNTDISPLAYID, not when a reader looks at +0x9C0.
    SessionFixture f;
    auto& s = f.session();
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_MOUNTDISPLAYID, 2404}});
    const auto* self = s.objects().find(SessionFixture::kSelf);
    REQUIRE(self != nullptr);
    s.cancelMountAura();
    REQUIRE(s.mountDisplay(*self) == 0);

    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_MOUNTDISPLAYID, 0}});    // server's answer
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_MOUNTDISPLAYID, 2404}}); // mounted again, still unasked
    CHECK(s.mountDisplay(*self) == 2404); // the later 2404 is a real mount, not the hidden one

    s.cancelMountAura(); // a new local dismount hides the new field again
    CHECK(s.mountDisplay(*self) == 0);
}

TEST_CASE("session: an unchanged mount field and another unit's mount do not release our local dismount") {
    SessionFixture f;
    auto& s = f.session();
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_MOUNTDISPLAYID, 2404}});
    f.create(kWolf, ow::net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_MOUNTDISPLAYID, 999}});
    const auto* self = s.objects().find(SessionFixture::kSelf);
    REQUIRE(self != nullptr);
    s.cancelMountAura();

    f.setValues(kWolf, {{uf::UNIT_FIELD_MOUNTDISPLAYID, 1234}}); // another unit's change is not our callback
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_MOUNTDISPLAYID, 2404}}); // a resend is not a change
    CHECK(s.mountDisplay(*self) == 0);
}
