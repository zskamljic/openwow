// CGUnit_C::CanAttack (0x00729740) from either side: the HUD's name colours ask whether the other
// unit can attack us, not only whether we can attack it. The object fields are the client's, and the
// session fixture creates real objects through SMSG_UPDATE_OBJECT.

#include "session_fixture.hpp"

#include "ow/app/targeting.hpp"
#include "ow/net/group.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

namespace {

namespace uf = ow::net::uf;
namespace flag = ow::net::unit_flag;
using ow::app::Factions;
using ow::object::Object;
using ow::test::Fields;
using ow::test::SessionFixture;

constexpr std::uint64_t kOther = 0xA01;
constexpr std::uint64_t kNpc = 0xA02;
constexpr std::uint64_t kThird = 0xA03;
// UNIT_FIELD_BYTES_2 byte 1, as in 0x00729740 / 0x007293D0.
constexpr std::uint8_t kPvp = 0x1;
constexpr std::uint8_t kDuel = 0x2;
constexpr std::uint8_t kFfa = 0x4;
constexpr std::uint8_t kSanctuary = 0x8;
constexpr std::uint32_t kGhost = 0x10;            // PLAYER_FLAGS
constexpr std::uint32_t kCannotAttack = 0x080000; // PLAYER_FLAGS

ow::app::Factions factions() {
    ow::app::Factions out;
    // Group 1 is friendly to itself and at war with group 2; 16 is a monster hostile to players.
    out.add(1, {.faction = 1, .factionGroup = 1, .friendGroup = 1, .enemyGroup = 2});
    out.add(2, {.faction = 2, .factionGroup = 2, .friendGroup = 2, .enemyGroup = 1});
    out.add(16, {.faction = 14, .factionGroup = 8, .enemyGroup = 1});
    out.add(4, {.faction = 4, .factionGroup = 16, .enemyGroup = 8}); // hostile to monsters, neutral to us
    out.add(3, {.faction = 3});
    return out;
}

Fields playerFields(std::uint32_t tmpl, std::uint8_t pvp = 0, std::uint32_t unitFlags = flag::PlayerControlled,
                    std::uint32_t playerFlags = 0) {
    return {
        {uf::UNIT_FIELD_HEALTH, 100},
        {uf::UNIT_FIELD_MAXHEALTH, 100},
        {uf::UNIT_FIELD_FACTIONTEMPLATE, tmpl},
        {uf::UNIT_FIELD_FLAGS, unitFlags},
        {uf::UNIT_FIELD_BYTES_2, static_cast<std::uint32_t>(pvp) << 8},
        {uf::PLAYER_FLAGS, playerFlags},
    };
}

Fields npcFields(std::uint32_t tmpl, std::uint32_t unitFlags = 0, std::uint8_t pvp = 0) {
    return {
        {uf::UNIT_FIELD_HEALTH, 100},
        {uf::UNIT_FIELD_MAXHEALTH, 100},
        {uf::UNIT_FIELD_FACTIONTEMPLATE, tmpl},
        {uf::UNIT_FIELD_FLAGS, unitFlags},
        {uf::UNIT_FIELD_BYTES_2, static_cast<std::uint32_t>(pvp) << 8},
    };
}

const Object& objectAt(SessionFixture& f, std::uint64_t guid) {
    const Object* o = f.session().objects().find(guid);
    REQUIRE(o != nullptr);
    return *o;
}

bool attack(const Factions& fs, SessionFixture& f, std::uint64_t from, std::uint64_t at) {
    return ow::app::canAttack(fs, objectAt(f, from), objectAt(f, at), f.session());
}

// SMSG_GROUP_LIST with one member, in the layout parsed by tests/group_test.cpp.
std::vector<std::uint8_t> groupList(std::uint64_t member) {
    ow::core::ByteWriter w;
    w.put(std::uint8_t{0}).put(std::uint8_t{0}).put(std::uint8_t{0}).put(std::uint8_t{0});
    w.put(std::uint64_t{0x45}).put(std::uint32_t{1}).put(std::uint32_t{1});
    w.cstring("Member").put(member).put(std::uint8_t{1}).put(std::uint8_t{0}).put(std::uint8_t{0}).put(std::uint8_t{0});
    w.put(member);
    w.put(std::uint8_t{3})
        .put(std::uint64_t{0})
        .put(std::uint8_t{2})
        .put(std::uint8_t{0})
        .put(std::uint8_t{0})
        .put(std::uint8_t{0});
    return std::move(w).data();
}

} // namespace

TEST_CASE("unitReaction: a group member skips the free-for-all hostility (orig 0x007251C0)") {
    const auto fs = factions();
    SessionFixture f(playerFields(1, kFfa));
    f.create(kOther, ow::net::ObjectTypeId::Player, playerFields(1, kFfa));
    const auto reaction = [&](std::uint64_t from, std::uint64_t to) {
        return ow::app::unitReaction(fs, objectAt(f, from), objectAt(f, to), f.session());
    };
    CHECK(reaction(SessionFixture::kSelf, kOther) == ow::app::kReactionHostile); // both free-for-all
    CHECK(reaction(kOther, SessionFixture::kSelf) == ow::app::kReactionHostile);

    f.deliver(ow::net::opcode::SMSG_GROUP_LIST, groupList(kOther));
    REQUIRE(f.session().isGroupMember(kOther));
    CHECK(reaction(SessionFixture::kSelf, kOther) == ow::app::kReactionFriendly); // ReactionByTemplate
    CHECK(reaction(kOther, SessionFixture::kSelf) == ow::app::kReactionFriendly);
}

TEST_CASE("canAttack: a hostile player or NPC can attack us (T-0379)") {
    const auto fs = factions();
    SessionFixture f(playerFields(1, kPvp));
    f.create(kOther, ow::net::ObjectTypeId::Player, playerFields(2, kPvp));
    f.create(kNpc, ow::net::ObjectTypeId::Unit, npcFields(16));

    CHECK(attack(fs, f, SessionFixture::kSelf, kOther)); // the old HudWorld path
    CHECK(attack(fs, f, kOther, SessionFixture::kSelf)); // what the name colour asks
    CHECK(attack(fs, f, kNpc, SessionFixture::kSelf));   // an NPC's own faction says neutral
    CHECK(attack(fs, f, SessionFixture::kSelf, kNpc));
}

TEST_CASE("canAttack: PvP flag, sanctuary and free-for-all (T-0379)") {
    const auto fs = factions();
    SessionFixture f(playerFields(1, kPvp));
    f.create(kOther, ow::net::ObjectTypeId::Player, playerFields(2));
    CHECK(attack(fs, f, kOther, SessionFixture::kSelf));       // the target's PvP flag is enough
    CHECK_FALSE(attack(fs, f, SessionFixture::kSelf, kOther)); // an unflagged target is refused
    f.create(kThird, ow::net::ObjectTypeId::Player, playerFields(2, kPvp | kSanctuary));
    CHECK_FALSE(attack(fs, f, kThird, SessionFixture::kSelf));
    CHECK_FALSE(attack(fs, f, SessionFixture::kSelf, kThird));
}

TEST_CASE("canAttack: two free-for-all players may attack without PvP flags (T-0379)") {
    const auto fs = factions();
    SessionFixture f(playerFields(1, kFfa));
    f.create(kOther, ow::net::ObjectTypeId::Player, playerFields(2, kFfa));
    CHECK(attack(fs, f, kOther, SessionFixture::kSelf));
    CHECK(attack(fs, f, SessionFixture::kSelf, kOther));

    // A single FFA unit cannot attack an unflagged target; a PvP-flagged target is a different case
    // (the client only checks sanctuary once the target's PvP bit is set).
    SessionFixture onlyOne(playerFields(1));
    onlyOne.create(kOther, ow::net::ObjectTypeId::Player, playerFields(2, kFfa));
    CHECK_FALSE(attack(fs, onlyOne, kOther, SessionFixture::kSelf));
}

TEST_CASE("canAttack: duel teams and the unit flags (T-0379)") {
    const auto fs = factions();
    SessionFixture f(playerFields(1, kDuel));
    // Same faction, so only the duel's opposing teams make them hostile to each other.
    Fields other = playerFields(1, kDuel);
    other[uf::PLAYER_DUEL_ARBITER] = 0x33;
    other[uf::PLAYER_DUEL_TEAM] = 2;
    Fields selfDuel = playerFields(1, kDuel);
    selfDuel[uf::PLAYER_DUEL_ARBITER] = 0x33;
    selfDuel[uf::PLAYER_DUEL_TEAM] = 1;
    // The fixture's player was created in its constructor; recreate the duel state with an update.
    f.create(kOther, ow::net::ObjectTypeId::Player, other);
    CHECK_FALSE(attack(fs, f, kOther, SessionFixture::kSelf)); // not in a duel yet

    // A separate fixture with the player's own duel fields set before login makes both sides explicit.
    SessionFixture duel(selfDuel);
    duel.create(kOther, ow::net::ObjectTypeId::Player, other);
    CHECK(attack(fs, duel, kOther, SessionFixture::kSelf));
    CHECK(attack(fs, duel, SessionFixture::kSelf, kOther));

    Fields sameTeam = other;
    sameTeam[uf::PLAYER_DUEL_TEAM] = 1;
    duel.create(kThird, ow::net::ObjectTypeId::Player, sameTeam);
    CHECK_FALSE(attack(fs, duel, kThird, SessionFixture::kSelf)); // our own team is friendly

    Fields otherArbiter = other;
    otherArbiter[uf::PLAYER_DUEL_ARBITER] = 0x44;
    duel.create(kNpc, ow::net::ObjectTypeId::Player, otherArbiter);
    CHECK_FALSE(attack(fs, duel, kNpc, SessionFixture::kSelf)); // a different duel
}

TEST_CASE("canAttack: immunity, ghost and no-attack flags (T-0379)") {
    const auto fs = factions();
    SessionFixture f(playerFields(1, kPvp));
    f.create(kOther, ow::net::ObjectTypeId::Player, playerFields(2, kPvp));
    CHECK(attack(fs, f, kOther, SessionFixture::kSelf));

    for (const auto bad : {
             flag::NonAttackable,
             flag::NotAttackable1,
             flag::NotAttackable2,
             flag::TaxiFlight,
             flag::NotSelectable,
             flag::ImmuneToPc,
         }) {
        f.create(kNpc, ow::net::ObjectTypeId::Unit, npcFields(16, bad));
        CHECK_FALSE(attack(fs, f, SessionFixture::kSelf, kNpc));
    }
    f.create(kThird, ow::net::ObjectTypeId::Player, playerFields(2, kPvp, flag::PlayerControlled, kGhost));
    CHECK(objectAt(f, kThird).u32(uf::PLAYER_FLAGS) == kGhost);
    CHECK_FALSE(attack(fs, f, SessionFixture::kSelf, kThird)); // a ghost cannot be attacked

    SessionFixture disabled(playerFields(1, kPvp, flag::PlayerControlled, kCannotAttack));
    disabled.create(kOther, ow::net::ObjectTypeId::Player, playerFields(2, kPvp));
    CHECK_FALSE(attack(fs, disabled, SessionFixture::kSelf, kOther)); // the attacker's own flag
}

TEST_CASE("canAttack: neutral and friendly NPCs, and NPC against NPC (T-0379)") {
    const auto fs = factions();
    SessionFixture f(playerFields(1, kPvp));
    f.create(kNpc, ow::net::ObjectTypeId::Unit, npcFields(4));
    CHECK(attack(fs, f, SessionFixture::kSelf, kNpc)); // neutral is still attackable
    CHECK(attack(fs, f, kNpc, SessionFixture::kSelf));

    f.create(kOther, ow::net::ObjectTypeId::Unit, npcFields(1));
    CHECK_FALSE(attack(fs, f, SessionFixture::kSelf, kOther));
    CHECK_FALSE(attack(fs, f, kOther, SessionFixture::kSelf));

    f.create(kThird, ow::net::ObjectTypeId::Unit, npcFields(16));
    // Either side's hostile reaction is enough (0x00729740 calls IsHostileTo on both NPCs).
    CHECK(attack(fs, f, kThird, kNpc));
    CHECK(attack(fs, f, kNpc, kThird));
}
