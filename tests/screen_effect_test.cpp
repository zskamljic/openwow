/// @file screen_effect_test.cpp
/// The player's ScreenEffect row (orig: 0x004F88B0) and what the world does with it (0x004F7020), T-0407,
/// docs/re/glow.md. Rows from ScreenEffect.dbc: 1 "Ghost Screen Effect" (type 1, slot 4), 81 "Invis Screen Effect"
/// (type 2, slot 4), 21 "Arthas Memory Events" (type 3, slot -1).
#include "ow/app/screen_effect.hpp"
#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <string_view>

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
    const auto none = worldScreenEffect(std::nullopt, true);
    CHECK(none.effect == ow::gx::ScreenEffect::Glow);
    CHECK_FALSE(none.lightParamsSlot.has_value());

    const auto ghost =
        worldScreenEffect(ScreenEffectRow{.type = 1, .lightParamsSlot = 4, .ambience = 462, .music = 36}, true);
    CHECK(ghost.effect == ow::gx::ScreenEffect::Death);
    CHECK(ghost.lightParamsSlot == 4u);

    // Type 3: the special effect, SetParams(3, row + 0xC) (0x007E9010). 43 "ZP - Zombie-Vision": 0xC7FF0000, 4, 0.
    const auto special = worldScreenEffect(
        ScreenEffectRow{.type = 3, .color = 0xC7FF0000, .fogDecay = 4, .desaturate = 40, .lightParamsSlot = -1}, true);
    CHECK(special.effect == ow::gx::ScreenEffect::Special);
    CHECK_FALSE(special.lightParamsSlot.has_value());
    CHECK_FALSE(special.fog.has_value());
    CHECK(special.special.color[0] == 1.0f); // red
    CHECK(special.special.color[1] == 0.0f);
    CHECK(special.special.color[2] == 0.0f);
    CHECK(special.special.color[3] * 255.0f == doctest::Approx(199.0f));
    CHECK(special.special.decay * 255.0f == doctest::Approx(4.0f));
    CHECK(special.special.desaturate == doctest::Approx(0.4f));
    CHECK_FALSE(worldScreenEffect(ScreenEffectRow{.type = 0, .lightParamsSlot = 8}, true).lightParamsSlot.has_value());
    CHECK_FALSE(ghost.fog.has_value());

    // Type 2 (invisibility): the nether world and a 150-yard fog, white with full-screen effects (0x004F7020).
    const auto invis = worldScreenEffect(ScreenEffectRow{.type = 2, .lightParamsSlot = -1}, true);
    CHECK(invis.effect == ow::gx::ScreenEffect::NetherWorld);
    REQUIRE(invis.fog.has_value());
    CHECK(invis.fog->end == 150.0f);
    CHECK(invis.fog->startScalar == doctest::Approx(0.7f));
    CHECK(invis.fog->color == glm::vec3(1.0f));
    const auto plain = worldScreenEffect(ScreenEffectRow{.type = 2, .lightParamsSlot = -1}, false);
    REQUIRE(plain.fog.has_value());
    CHECK(plain.fog->color.b * 255.0f == doctest::Approx(99.0f)); // 0xFF4C4C63
    CHECK(plain.fog->color.r * 255.0f == doctest::Approx(76.0f));

    CHECK(std::string_view(screenEffectCVar(ow::gx::ScreenEffect::NetherWorld)) == "ffxNetherWorld");
    CHECK(std::string_view(screenEffectCVar(ow::gx::ScreenEffect::Death)) == "ffxDeath");
    CHECK(std::string_view(screenEffectCVar(ow::gx::ScreenEffect::Special)) == "ffxSpecial");
    CHECK(screenEffectCVar(ow::gx::ScreenEffect::Glow) == nullptr);
}

TEST_CASE("screen effect: the nether world's camera angle") {
    constexpr float kPi = std::numbers::pi_v<float>;
    // The world's +x in view space is (right.x, up.x, forward.x). Facing +y, level: z = 0, no divide.
    CHECK(netherCameraAngle({1, 0, 0}, {0, 0, 1}, {0, 1, 0}) == doctest::Approx(0.0f));
    CHECK(netherCameraAngle({-1, 0, 0}, {0, 0, 1}, {0, -1, 0}) == doctest::Approx(kPi));
    // Up has a -x part (pitched down while facing +x): y < 0 wraps to 2 pi - angle; the divide by z keeps the
    // direction when z > 0 and flips it when z < 0.
    const float a = netherCameraAngle({0.6f, 0.0f, 0.0f}, {-0.8f, 0.0f, 0.6f}, {0.5f, 0.0f, 0.0f});
    CHECK(a == doctest::Approx(2.0f * kPi - std::acos(0.6f)));
    const float flipped = netherCameraAngle({0.6f, 0.0f, 0.0f}, {-0.8f, 0.0f, 0.6f}, {-0.5f, 0.0f, 0.0f});
    CHECK(flipped == doctest::Approx(kPi - std::acos(0.6f)));
}

TEST_CASE("screen effect: the nether world's motion") {
    NetherWorldMotion motion;
    // The fade: +dt a frame up to 0.75 (0x007E8C80), from 0 again after a deactivation (0x007E8E20).
    CHECK(motion.update(0.25f, 0.0f).alpha == doctest::Approx(0.25f));
    CHECK(motion.update(0.25f, 0.0f).alpha == doctest::Approx(0.5f));
    CHECK(motion.update(1.0f, 0.0f).alpha == doctest::Approx(0.75f));
    motion.deactivate();
    CHECK(motion.update(0.1f, 0.0f).alpha == doctest::Approx(0.1f));

    // The sway: base = camera + 0.5 cos T, T += 2 dt.
    NetherWorldMotion sway;
    CHECK(sway.update(0.5f, 1.0f).baseAngle == doctest::Approx(1.0f + 0.5f * std::cos(1.0f)));

    // The field moves smoothly between key frames: each vertex byte changes little over a short frame, and the bytes
    // cover the range.
    NetherWorldMotion field;
    const auto bytes = [](const ow::gx::NetherParams& p) {
        std::array<int, ow::gx::NetherParams::kGridVertices> out{};
        for (std::size_t i = 0; i < out.size(); ++i) {
            out.at(i) = static_cast<int>((p.grid.at(i / 4) >> (8 * (i % 4))) & 0xFFu);
        }
        return out;
    };
    auto previous = bytes(field.update(0.01f, 0.0f));
    int lowest = 255;
    int highest = 0;
    for (int frame = 0; frame < 500; ++frame) {
        const auto now = bytes(field.update(0.01f, 0.0f));
        for (std::size_t i = 0; i < now.size(); ++i) {
            CHECK(std::abs(now.at(i) - previous.at(i)) <= 8); // 255 * 1.5 * 0.01 * 2 at most
            lowest = std::min(lowest, now.at(i));
            highest = std::max(highest, now.at(i));
        }
        previous = now;
    }
    CHECK(lowest < 40);
    CHECK(highest > 215);
}

// The special effect's fade and noise rows (orig: 0x007E9670, 0x007E92A0): k = 1 - t / 3 with t from 3 s, taken
// before the frame's dt comes off; the noise row runs 0..256 and starts again.
TEST_CASE("screen effect: the special effect's motion") {
    SpecialMotion motion;
    motion.activate(SpecialSettings{.color = {1, 0, 0, 1}, .decay = 0.5f, .desaturate = 0.4f});
    auto p = motion.update(1.0f);
    CHECK(p.reset);
    CHECK(p.noiseRow == 0u);
    CHECK(p.desaturate == doctest::Approx(0.0f)); // t = 3: k = 0
    CHECK(p.brighten == doctest::Approx(0.0f));
    CHECK(p.decay == 0.5f);
    p = motion.update(1.0f);
    CHECK_FALSE(p.reset);
    CHECK(p.noiseRow == 1u);
    CHECK(p.desaturate == doctest::Approx(0.4f / 3.0f)); // t = 2
    CHECK(p.brighten == doctest::Approx(0.1f / 3.0f));
    (void)motion.update(1.0f); // t = 1
    p = motion.update(1.0f);   // t = 0: done
    CHECK(p.desaturate == doctest::Approx(0.4f));
    CHECK(p.brighten == doctest::Approx(0.1f));
    for (int i = 0; i < 253; ++i) {
        p = motion.update(0.01f);
    }
    CHECK(p.noiseRow == 256u);
    CHECK(motion.update(0.01f).noiseRow == 0u);
    // Applied again: the fade restarts and the fog is cleared; the noise row carries on.
    motion.activate(SpecialSettings{});
    p = motion.update(0.01f);
    CHECK(p.reset);
    CHECK(p.brighten == doctest::Approx(0.0f));
    CHECK(p.noiseRow == 1u);
}

// The noise texture (orig: 0x007E8E40, 0x00985580): texels checked against a second implementation of the decompiled
// hash and interpolation (Python, T-0411 log).
TEST_CASE("screen effect: the special effect's noise") {
    CHECK(ow::gx::specialNoiseValue(0.0f, 0.0f) == doctest::Approx(0.0143953).epsilon(1e-4));
    CHECK(ow::gx::specialNoiseValue(4.25f, 8.25f) == doctest::Approx(-0.1073557).epsilon(1e-4));
    const auto noise = ow::gx::specialNoise();
    REQUIRE(noise.size() == 256u * 256u);
    const auto at = [&](std::size_t x, std::size_t y) { return noise[(y * 256) + x]; };
    CHECK(at(0, 0) == 193);
    CHECK(at(1, 0) == 187);
    CHECK(at(17, 33) == 185);
    CHECK(at(128, 64) == 201);
    CHECK(at(255, 255) == 200);
    CHECK(at(200, 3) == 188);
    CHECK(*std::ranges::min_element(noise) == 136);
    CHECK(*std::ranges::max_element(noise) == 244);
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
    const auto zombie = screenEffectRow(db, 43); // "ZP - Zombie-Vision"
    REQUIRE(zombie.has_value());
    CHECK(zombie->color == 0xC7FF0000u);
    CHECK(zombie->fogDecay == 4);
    CHECK(zombie->desaturate == 0);
    CHECK_FALSE(screenEffectRow(db, 0).has_value());
    CHECK_FALSE(screenEffectRow(db, 2).has_value());
}
