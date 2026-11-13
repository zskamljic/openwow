/// @file screen_effect_test.cpp
/// The player's ScreenEffect row (orig: 0x004F88B0) and what the world does with it (0x004F7020), T-0407,
/// docs/re/glow.md. Rows from ScreenEffect.dbc: 1 "Ghost Screen Effect" (type 1, slot 4), 81 "Invis Screen Effect"
/// (type 2, slot 4), 21 "Arthas Memory Events" (type 3, slot -1).
#include "ow/app/screen_effect.hpp"
#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <map>

using namespace ow::app;

namespace {

ow::client::Aura auraOf(std::uint32_t spellId) {
    ow::client::Aura a;
    a.slot.spellId = spellId;
    return a;
}

struct Spells {
    std::map<std::uint32_t, SpellInfo> rows;
    void add(std::uint32_t id, std::uint32_t effect, std::uint32_t auraName, std::int32_t misc) {
        SpellInfo s;
        s.id = id;
        s.auraName[effect] = auraName;
        s.miscValue[effect] = misc;
        rows[id] = s;
    }
    const SpellInfo* operator()(std::uint32_t id) const {
        auto const it = rows.find(id);
        return it == rows.end() ? nullptr : &it->second;
    }
};

} // namespace

TEST_CASE("screen effect: the player's row") {
    Spells spells;
    spells.add(100, 0, 4, 0);     // some other aura
    spells.add(200, 1, 260, 21);  // SCREEN_EFFECT in its second effect
    spells.add(300, 2, 260, 141); // another one
    std::flat_map<std::uint8_t, ow::client::Aura> auras;
    PlayerScreenState s;
    const auto pick = [&] { return playerScreenEffect(s, [&](std::uint32_t id) { return spells(id); }); };

    CHECK(pick() == 0u);
    s.bytes2Flags = 0x40;
    CHECK(pick() == kInvisScreenEffect);
    s.ghost = true;
    CHECK(pick() == kGhostScreenEffect); // the ghost before the invisibility
    s.inArena = true;
    CHECK(pick() == kInvisScreenEffect); // no ghost effect in an arena
    s.inArena = false;

    s.auras = &auras;
    auras[0] = auraOf(100);
    auras[3] = auraOf(999); // not in Spell.dbc: skipped
    CHECK(pick() == kGhostScreenEffect);
    auras[1] = auraOf(200);
    CHECK(pick() == 21u); // an aura's row comes first
    auras[5] = auraOf(300);
    CHECK(pick() == 141u); // the client walks its array from the end
}

TEST_CASE("screen effect: what the world does with a row") {
    const auto none = worldScreenEffect(std::nullopt);
    CHECK(none.effect == ow::gx::ScreenEffect::Glow);
    CHECK_FALSE(none.lightParamsSlot.has_value());

    const auto ghost =
        worldScreenEffect(ScreenEffectRow{.type = 1, .lightParamsSlot = 4, .ambience = 462, .music = 36});
    CHECK(ghost.effect == ow::gx::ScreenEffect::Death);
    CHECK(ghost.lightParamsSlot == 4u);

    const auto special = worldScreenEffect(ScreenEffectRow{.type = 3, .lightParamsSlot = -1});
    CHECK(special.effect == ow::gx::ScreenEffect::Glow); // ffxSpecial is not drawn yet
    CHECK_FALSE(special.lightParamsSlot.has_value());
    CHECK_FALSE(worldScreenEffect(ScreenEffectRow{.type = 0, .lightParamsSlot = 8}).lightParamsSlot.has_value());
}

TEST_CASE("screen effect: ScreenEffect.dbc rows" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const auto ghost = screenEffectRow(db, kGhostScreenEffect);
    REQUIRE(ghost.has_value());
    CHECK(ghost->type == 1u);
    CHECK(ghost->lightParamsSlot == 4);
    CHECK(ghost->ambience == 462u);
    CHECK(ghost->music == 36u);
    const auto arthas = screenEffectRow(db, 21);
    REQUIRE(arthas.has_value());
    CHECK(arthas->type == 3u);
    CHECK(arthas->lightParamsSlot == -1);
    CHECK_FALSE(screenEffectRow(db, 0).has_value());
    CHECK_FALSE(screenEffectRow(db, 2).has_value());
}
