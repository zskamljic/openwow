/// @file runes_test.cpp
/// A death knight's runes (T-0255): the rune packets, the client's rune state and the rune cost check, as
/// docs/re/spell-rules.md "Runes" lays them out from the binary.
#include "ow/app/spell_rules.hpp"
#include "ow/app/spellbook.hpp"
#include "ow/client/runes.hpp"
#include "ow/core/bytes.hpp"
#include "ow/net/spell.hpp"

#include <doctest/doctest.h>

#include <cstdint>

using ow::client::RuneState;
using ow::core::ByteWriter;

namespace {

constexpr RuneState::Regen kBaseRegen{0.1f, 0.1f, 0.1f, 0.1f}; // ten seconds a rune

ow::net::RuneList spend(std::uint8_t before, std::uint8_t after) {
    return ow::net::RuneList{.before = before, .after = after, .regenerated = {}};
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("runes: the rune packets") {
    ByteWriter resync;
    resync.put(std::uint32_t{6});
    for (std::uint8_t i = 0; i < 6; ++i) {
        resync.put(static_cast<std::uint8_t>(i / 2)).put(static_cast<std::uint8_t>(i * 50));
    }
    const auto r = ow::net::parseResyncRunes(resync.data());
    REQUIRE(r);
    REQUIRE(r->runes.size() == 6);
    CHECK(r->runes[5].type == 2);
    CHECK(r->runes[5].regenerated == 250);

    ByteWriter tooMany;
    tooMany.put(std::uint32_t{7});
    CHECK_FALSE(ow::net::parseResyncRunes(tooMany.data()));
    ByteWriter shortResync; // says two runes, carries one
    shortResync.put(std::uint32_t{2}).put(std::uint8_t{0}).put(std::uint8_t{255});
    CHECK_FALSE(ow::net::parseResyncRunes(shortResync.data()));

    ByteWriter convert;
    convert.put(std::uint8_t{1}).put(std::uint8_t{3});
    const auto c = ow::net::parseConvertRune(convert.data());
    REQUIRE(c);
    CHECK(c->index == 1);
    CHECK(c->type == 3);
    ByteWriter shortConvert; // the index without the type
    shortConvert.put(std::uint8_t{1});
    CHECK_FALSE(ow::net::parseConvertRune(shortConvert.data()));

    ByteWriter power;
    power.put(std::uint32_t{0x12});
    const auto p = ow::net::parseAddRunePower(power.data());
    REQUIRE(p);
    CHECK(p->mask == 0x12);
    CHECK_FALSE(ow::net::parseAddRunePower(std::span<const std::uint8_t>{}));
}

// orig: 0x005EDEF0, 0x005EE240, 0x005EE140, 0x00728A20, 0x005EE520, 0x005EE440, 0x005EE020.
TEST_CASE("runes: spent, regenerating and ready again, as the client keeps them") {
    RuneState runes;
    CHECK(runes.ready(RuneState::kBlood) == 2); // two of each, all ready
    CHECK(runes.ready(RuneState::kFrost) == 2);

    // Icy Touch spends frost rune 4 at t = 1000; it had not regenerated at all: ready ten seconds later.
    runes.spent(spend(0x3F, 0x2F), 1000, kBaseRegen);
    CHECK(runes.ready(RuneState::kFrost) == 1);
    CHECK(runes.readyAt(4) == 11000);
    runes.update(10999);
    CHECK(runes.ready(RuneState::kFrost) == 1);
    runes.update(11000);
    CHECK(runes.ready(RuneState::kFrost) == 2);
    CHECK(runes.readyAt(4) == 0);

    // How far it had regenerated shortens the wait; haste (a faster rate) too.
    auto list = spend(0x3F, 0x3E);
    list.regenerated[0] = 51; // a fifth
    runes.spent(list, 0, kBaseRegen);
    CHECK(runes.readyAt(0) == 8000);
    RuneState hasted;
    hasted.spent(spend(0x3F, 0x3E), 0, {0.125f, 0.1f, 0.1f, 0.1f});
    CHECK(hasted.readyAt(0) == 8000);

    // A rune the server says came back forgets its time; ADD_RUNE_POWER finishes one now.
    runes.spent(spend(0x3E, 0x3F), 2000, kBaseRegen);
    CHECK(runes.readyAt(0) == 0);
    CHECK(runes.ready(RuneState::kBlood) == 2);
    runes.spent(spend(0x3F, 0x3D), 3000, kBaseRegen); // blood rune 1 spent
    runes.addPower(ow::net::RunePower{.mask = 0x2}, 4000, kBaseRegen);
    runes.update(4000);
    CHECK(runes.ready(RuneState::kBlood) == 2);

    // Blood Tap / Death Rune Mastery: a rune turns into a death rune and back.
    runes.convert({.index = 1, .type = RuneState::kDeath});
    CHECK(runes.ready(RuneState::kBlood) == 1);
    CHECK(runes.ready(RuneState::kDeath) == 1);
    runes.convert({.index = 9, .type = RuneState::kDeath}); // out of range: nothing
    CHECK(runes.ready(RuneState::kDeath) == 1);

    // A resync sets the types and restarts the times of the runes that are not ready; the mask stays.
    runes.spent(spend(0x3F, 0x3B), 5000, kBaseRegen); // unholy rune 2
    ow::net::RuneResync resync;
    for (std::uint8_t i = 0; i < 6; ++i) {
        resync.runes.push_back({.type = static_cast<std::uint8_t>(i / 2), .regenerated = 0});
    }
    resync.runes[2].regenerated = 255;
    runes.resync(resync, 6000, kBaseRegen);
    CHECK(runes.type(1) == RuneState::kBlood);
    CHECK(runes.ready(RuneState::kUnholy) == 1);
    runes.update(6000); // fully regenerated: ready at once
    CHECK(runes.ready(RuneState::kUnholy) == 2);
}

// orig: 0x005EE5B0, behind Spell_C_HasPower for power type 5.
TEST_CASE("runes: the rune cost check") {
    ow::app::SpellInfo plague; // Plague Strike: one unholy rune
    plague.powerType = 5;
    plague.runeCost = {0, 1, 0};
    plague.schoolMask = 1;
    ow::app::UnitState dk;
    CHECK(ow::app::hasPower(plague, dk)); // no rune state: not checked
    RuneState runes;
    dk.runes = &runes;
    CHECK(ow::app::hasPower(plague, dk));

    runes.spent(spend(0x3F, 0x33), 0, kBaseRegen); // both unholy spent
    CHECK_FALSE(ow::app::hasPower(plague, dk));
    runes.convert({.index = 0, .type = RuneState::kDeath}); // a ready death rune stands in
    CHECK(ow::app::hasPower(plague, dk));

    ow::app::SpellInfo obliterate; // one frost and one unholy
    obliterate.powerType = 5;
    obliterate.runeCost = {0, 1, 1};
    obliterate.schoolMask = 1;
    CHECK(ow::app::hasPower(obliterate, dk));       // unholy from the death rune, frost ready
    runes.spent(spend(0x31, 0x01), 0, kBaseRegen);  // only the death rune left
    CHECK_FALSE(ow::app::hasPower(obliterate, dk)); // two missing, one death rune

    // A cost percentage above 100 scales the counts; 0% makes it free.
    dk.costModifier[0] = 100;                   // 200%
    CHECK_FALSE(ow::app::hasPower(plague, dk)); // two unholy needed, one death rune
    dk.costModifier[0] = -100;                  // 0%
    CHECK(ow::app::hasPower(obliterate, dk));
}
// NOLINTEND(readability-function-cognitive-complexity) doctest CHECK expansions
