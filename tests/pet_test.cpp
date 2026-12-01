// The pet bar's packets (T-0196): SMSG_PET_SPELLS as the client reads it (0x005D6B90) and CMSG_PET_ACTION
// as it writes it (0x005D4210), and Session keeping the bar and pressing it.

#include "test_env.hpp"

#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/pet.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

using namespace ow::net;

namespace {

constexpr std::uint64_t kImp = 0xF140000001000001; // a pet's guid
constexpr std::uint32_t kFirebolt = 3110;

std::uint32_t command(std::uint8_t id) { return (std::uint32_t{pet_action::Command} << 24) | id; }
std::uint32_t reaction(std::uint8_t id) { return (std::uint32_t{pet_action::Reaction} << 24) | id; }

// An imp's bar as AzerothCore sends it: attack/follow/stay, Firebolt on autocast, three empty, the modes.
std::vector<std::uint8_t> impSpells() {
    ow::core::ByteWriter w;
    w.put(kImp);
    w.put(std::uint16_t{23});            // family: imp
    w.put(std::uint32_t{0});             // permanent
    w.put(std::uint32_t{1 | (1u << 8)}); // defensive, following
    w.put(command(pet_action::kCommandAttack)).put(command(pet_action::kCommandFollow));
    w.put(command(pet_action::kCommandStay));
    w.put((std::uint32_t{0xC1} << 24) | kFirebolt); // an enabled autocast spell
    w.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0});
    w.put(reaction(2)).put(reaction(1)).put(reaction(0));
    w.put(std::uint8_t{1}).put((std::uint32_t{0xC1} << 24) | kFirebolt); // one spell
    w.put(std::uint8_t{1});                                              // one cooldown
    w.put(kFirebolt).put(std::uint16_t{0}).put(std::uint32_t{1500}).put(std::uint32_t{0x80000000u | 500});
    return std::move(w).data();
}

} // namespace

TEST_CASE("pet: SMSG_PET_SPELLS gives the bar, the spells and their cooldowns") {
    const auto parsed = parsePetSpells(impSpells());
    REQUIRE(parsed);
    CHECK(parsed->pet == kImp);
    CHECK(parsed->family == 23);
    CHECK(parsed->reactState() == 1);
    CHECK(parsed->commandState() == 1);
    CHECK(petActionKind(parsed->actions[0]) == pet_action::Command);
    CHECK(petActionId(parsed->actions[0]) == pet_action::kCommandAttack);
    CHECK(isPetSpellAction(parsed->actions[3]));
    CHECK(petActionId(parsed->actions[3]) == kFirebolt);
    CHECK_FALSE(isPetSpellAction(parsed->actions[4])); // empty
    CHECK_FALSE(isPetSpellAction(parsed->actions[7])); // a mode
    REQUIRE(parsed->spells.size() == 1);
    REQUIRE(parsed->cooldowns.size() == 1);
    CHECK(parsed->cooldowns[0].cooldownMs == 1500);
    CHECK(parsed->cooldowns[0].categoryCooldownMs == 500);
    CHECK(parsed->cooldowns[0].onHold);
}

TEST_CASE("pet: the spell-kind test includes an empty spell slot (T-0512)") {
    // Owhunt's boar has slot 7 = 0x01000000 (kind 1, id 0). The original's slot-usable and cooldown functions
    // (0x005D3FD0 / 0x005D5280) switch on the kind alone: the slot is not usable (spell 0 is not in the book) yet
    // its cooldown reads as enabled. isPetSpellAction, used to press the bar, still refuses the empty id.
    constexpr std::uint32_t kEmptySpellSlot = 0x01000000;
    CHECK(petActionKindIsSpell(petActionKind(kEmptySpellSlot)));
    CHECK_FALSE(isPetSpellAction(kEmptySpellSlot));
    CHECK(petActionKindIsSpell(1));
    CHECK(petActionKindIsSpell(8));
    CHECK(petActionKindIsSpell(0x11));
    CHECK_FALSE(petActionKindIsSpell(0));
    CHECK_FALSE(petActionKindIsSpell(pet_action::Command));
    CHECK_FALSE(petActionKindIsSpell(pet_action::Reaction));
    CHECK_FALSE(petActionKindIsSpell(0x12));
}

TEST_CASE("pet: a zero guid is no pet, and a cut-off bar is refused") {
    ow::core::ByteWriter none;
    none.put(std::uint64_t{0});
    const auto gone = parsePetSpells(std::move(none).data());
    REQUIRE(gone);
    CHECK(gone->pet == 0);
    auto bytes = impSpells();
    for (std::size_t n = 0; n < bytes.size(); ++n) {
        CHECK_MESSAGE(!parsePetSpells(std::span<const std::uint8_t>(bytes.data(), n)), "accepted ", n, " bytes");
    }
}

TEST_CASE("pet: server cooldowns go to the pet list once SMSG_PET_SPELLS names the pet") {
    ow::test::SessionFixture f;
    const auto& s = f.session();
    ow::core::ByteWriter other;
    other.put(kImp).put(std::uint8_t{0}).put(std::uint32_t{3110}).put(std::uint32_t{5000});
    f.deliver(opcode::SMSG_SPELL_COOLDOWN, std::move(other).data()); // no bar yet: no pet list to find
    CHECK(s.spells().petCooldownOf(3110) == nullptr);

    f.deliver(opcode::SMSG_PET_SPELLS, impSpells());
    REQUIRE(s.spells().petCooldownOf(3110) == nullptr); // the packet's on-hold entry is deferred

    ow::core::ByteWriter cd;
    cd.put(kImp).put(std::uint8_t{0}).put(std::uint32_t{3110}).put(std::uint32_t{5000});
    f.deliver(opcode::SMSG_SPELL_COOLDOWN, std::move(cd).data());
    REQUIRE(s.spells().petCooldownOf(3110));
    CHECK(s.spells().petCooldownOf(3110)->duration == 5000);
    CHECK(s.spells().cooldownOf(3110) == nullptr); // still not on our list
}

TEST_CASE("pet: CMSG_PET_ACTION is the pet, the slot as it is, the target") {
    const auto bytes = buildPetAction(kImp, command(pet_action::kCommandAttack), 0x1234);
    ow::core::ByteReader r(bytes);
    CHECK(r.getOr<std::uint64_t>(0) == kImp);
    CHECK(r.getOr<std::uint32_t>(0) == command(pet_action::kCommandAttack));
    CHECK(r.getOr<std::uint64_t>(0) == 0x1234);
    CHECK(r.remaining() == 0);
}

TEST_CASE("pet: Session keeps the bar, presses it, and shows a new mode at once") {
    ow::test::SessionFixture f;
    auto& s = f.session();
    CHECK_FALSE(s.pet());
    f.deliver(opcode::SMSG_PET_SPELLS, impSpells());
    REQUIRE(s.pet());

    s.petAction(0, 0x1234); // attack our target
    const auto sent = f.sent(opcode::CMSG_PET_ACTION);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0] == buildPetAction(kImp, command(pet_action::kCommandAttack), 0x1234));

    s.petAction(2, 0); // stay
    CHECK(ow::test::requireValue(s.pet()).commandState() == pet_action::kCommandStay);
    s.petAction(9, 0); // passive
    CHECK(ow::test::requireValue(s.pet()).reactState() == 0);
    s.petAction(5, 0); // an empty slot sends nothing
    CHECK(f.sent(opcode::CMSG_PET_ACTION).size() == 3);

    ow::core::ByteWriter none;
    none.put(std::uint64_t{0});
    f.deliver(opcode::SMSG_PET_SPELLS, std::move(none).data());
    CHECK_FALSE(s.pet());
}
