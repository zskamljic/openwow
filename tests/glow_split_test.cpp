/// @file glow_split_test.cpp
/// The four FFX effects' pass parameters (docs/re/glow.md, T-0417). These are the exact values the recording code
/// pushes into the shaders; the same test runs before and after the split of the single Glow class into four effect
/// classes over shared targets, so a changed push constant is a behaviour change.
#include "ow/gx/glow.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>

using namespace ow::gx;

TEST_CASE("glow split: the composite push keeps each effect's parameters") {
    const GlowParams glow{.glow = 0.65f, .blurAmount = 0.125f};
    NetherParams nether;
    nether.alpha = 0.75f;

    const auto lit = detail::compositePlan(ScreenEffect::Glow, glow, nether);
    CHECK(lit.glow == doctest::Approx(0.65f));
    CHECK(lit.blurAmount == doctest::Approx(0.125f));

    // PassDeath ignores blurAmount (glowDeath.frag), but the original still pushes the frame's value for both
    // composite passes (0x008C27B0 and 0x007E87B0 use the same quad colour layout).
    const auto death = detail::compositePlan(ScreenEffect::Death, glow, nether);
    CHECK(death.glow == doctest::Approx(0.65f));
    CHECK(death.blurAmount == doctest::Approx(0.125f));

    // PassNetherCombine puts its fade in the glow slot and has no drunk blur (0x007E8C80).
    const auto netherWorld = detail::compositePlan(ScreenEffect::NetherWorld, glow, nether);
    CHECK(netherWorld.glow == doctest::Approx(0.75f));
    CHECK(netherWorld.blurAmount == 0.0f);

    // The special effect does not use the composite pass; its parameters go to its own three passes below.
    const FfxParams frame;
    CHECK(frame.effect == ScreenEffect::Glow);
    CHECK(frame.glow.glow == 0.0f);
    CHECK(frame.glow.blurAmount == 0.0f);
    CHECK(frame.nether.alpha == 0.0f);
    CHECK(frame.special.noiseRow == 0u);
}

TEST_CASE("glow split: the nether blur keeps its field, step and camera angle") {
    NetherParams nether;
    nether.grid = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u};
    nether.baseAngle = 1.25f;
    nether.alpha = 0.5f;

    const auto plan = detail::netherBlurPlan(nether, 1024u, 768u);
    CHECK(plan.grid == nether.grid);
    CHECK(plan.step[0] == doctest::Approx(8.0f / 1024.0f));
    CHECK(plan.step[1] == doctest::Approx(8.0f / 768.0f));
    CHECK(plan.baseAngle == doctest::Approx(1.25f));
    // Plan computation is pure: the following frame's state is untouched.
    CHECK(nether.alpha == doctest::Approx(0.5f));
}

TEST_CASE("glow split: the special effect keeps its inject, propagate and combine pushes") {
    SpecialParams special;
    special.color = {0.25f, 0.5f, 0.75f, 1.0f};
    special.noiseRow = 123u;
    special.decay = 4.0f / 255.0f;
    special.desaturate = 0.4f;
    special.brighten = 0.1f;
    special.reset = true; // clearing the fog is pass state, not a push constant

    const auto plan = detail::specialPlan(special, 256u, 128u);
    CHECK(plan.color == special.color);
    CHECK(plan.noiseRow == 123u);
    CHECK(plan.decay == doctest::Approx(4.0f / 255.0f));
    CHECK(plan.desaturate == doctest::Approx(0.4f));
    CHECK(plan.brighten == doctest::Approx(0.1f));
    CHECK(plan.fogTexel[0] == doctest::Approx(1.0f / 256.0f));
    CHECK(plan.fogTexel[1] == doctest::Approx(1.0f / 128.0f));
}
