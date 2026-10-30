// Stand states (T-0166): the client's stand-state animations (0x0071E1F0), how a change plays out,
// the controller's use of them, and CMSG_STANDSTATECHANGE.

#include "test_env.hpp"

#include "ow/net/stand_state.hpp"
#include "ow/world/player.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

using namespace ow::world;

TEST_CASE("stand state: the client's animation for each state and the one before it") {
    // Held animations: the state again as its own previous one.
    CHECK_FALSE(standAnimation(stand::kStand, stand::kStand));
    CHECK(ow::test::requireValue(standAnimation(stand::kSit, stand::kSit)).animation == anim::kSitGround);
    CHECK(ow::test::requireValue(standAnimation(stand::kSleep, stand::kSleep)).animation == anim::kSleep);
    CHECK(ow::test::requireValue(standAnimation(stand::kKneel, stand::kKneel)).animation == anim::kKneelLoop);
    CHECK(ow::test::requireValue(standAnimation(stand::kSitLowChair, stand::kStand)).animation == anim::kSitChairLow);
    CHECK(ow::test::requireValue(standAnimation(stand::kSitMediumChair, stand::kStand)).animation ==
          anim::kSitChairMed);
    CHECK(ow::test::requireValue(standAnimation(stand::kSitHighChair, stand::kStand)).animation == anim::kSitChairHigh);
    CHECK(ow::test::requireValue(standAnimation(stand::kSit, stand::kSit)).loop);
    // Going down and coming back up are one-shots.
    const auto down = standAnimation(stand::kSit, stand::kStand);
    REQUIRE(down);
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 29.
    CHECK(down->animation == anim::kSitGroundDown);
    CHECK_FALSE(down->loop); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 29.
    CHECK(ow::test::requireValue(standAnimation(stand::kStand, stand::kSit)).animation == anim::kSitGroundUp);
    CHECK(ow::test::requireValue(standAnimation(stand::kSleep, stand::kStand)).animation == anim::kSleepDown);
    CHECK(ow::test::requireValue(standAnimation(stand::kStand, stand::kSleep)).animation == anim::kSleepUp);
    CHECK(ow::test::requireValue(standAnimation(stand::kKneel, stand::kStand)).animation == anim::kKneelStart);
    CHECK(ow::test::requireValue(standAnimation(stand::kStand, stand::kKneel)).animation == anim::kKneelEnd);
    // Sleeping from a seat skips the lying-down part: the client tests only "previous != stand".
    CHECK(ow::test::requireValue(standAnimation(stand::kSleep, stand::kSit)).animation == anim::kSleep);
    // Standing up from a chair has no animation, nor do SitChair, Dead (drawn from the health) and Submerged.
    CHECK_FALSE(standAnimation(stand::kStand, stand::kSitLowChair));
    CHECK_FALSE(standAnimation(stand::kSitChair, stand::kStand));
    CHECK_FALSE(standAnimation(stand::kDead, stand::kStand));
    CHECK_FALSE(standAnimation(stand::kSubmerged, stand::kStand));
}

TEST_CASE("stand state: a change plays its transition to the end, then the held animation") {
    StandAnimator a;
    CHECK_FALSE(a.update(stand::kStand, true, false));
    auto shown = a.update(stand::kSit, true, false);
    REQUIRE(shown);
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 51.
    CHECK(shown->animation == anim::kSitGroundDown);
    CHECK(ow::test::requireValue(a.update(stand::kSit, true, false)).animation ==
          anim::kSitGroundDown);                                                                    // still going down
    CHECK(ow::test::requireValue(a.update(stand::kSit, true, true)).animation == anim::kSitGround); // down: sit there
    CHECK(ow::test::requireValue(a.update(stand::kSit, true, true)).animation == anim::kSitGround);
    CHECK(ow::test::requireValue(a.update(stand::kStand, true, true)).animation ==
          anim::kSitGroundUp);                        // a new change starts afresh
    CHECK_FALSE(a.update(stand::kStand, true, true)); // up: just stand
}

TEST_CASE("stand state: a unit first seen sitting sits, without sitting down") {
    StandAnimator a;
    CHECK_FALSE(a.known()); // so its first state is not logged as a change (T-0180)
    CHECK(ow::test::requireValue(a.update(stand::kSit, true, false)).animation == anim::kSitGround);
    CHECK(a.known());
    CHECK(a.state() == stand::kSit);
}

TEST_CASE("stand state: while the unit is busy nothing plays, but the change is remembered") {
    StandAnimator a;
    (void)a.update(stand::kSit, true, false);
    CHECK_FALSE(a.update(stand::kStand, false, false)); // walking off: the server stood it up
    // Standing still again: the getting-up moment has passed, so it just stands.
    CHECK_FALSE(a.update(stand::kStand, true, false));
}

TEST_CASE("stand state: the controller sits while still and runs when it moves") {
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    const auto noWorld = [](const glm::dvec3&, const glm::vec3&, const glm::vec3&, std::vector<CollisionTriangle>&) {
        return false; // nothing loaded: the player keeps its height
    };
    const PlayerInput still;
    pc.update(0.016f, still, noWorld);
    CHECK(pc.animation() == anim::kStand);

    pc.setStandState(stand::kSit, false);
    pc.update(0.016f, still, noWorld);
    CHECK(pc.animation() == anim::kSitGroundDown);
    CHECK_FALSE(pc.animationLoops());
    pc.setStandState(stand::kSit, true); // the one-shot has played
    pc.update(0.016f, still, noWorld);
    CHECK(pc.animation() == anim::kSitGround);
    CHECK(pc.animationLoops());

    PlayerInput run;
    run.forward = true;
    pc.update(0.016f, run, noWorld);
    CHECK(pc.animation() == anim::kRun); // moving wins until the server's stand state arrives

    // A spell's animation wins over the seat too.
    pc.setSpellAnimation(53, false);
    pc.update(0.016f, still, noWorld);
    CHECK(pc.animation() == 53);
}

TEST_CASE("net: CMSG_STANDSTATECHANGE is the state as a u32") {
    CHECK(ow::net::buildStandStateChange(1) == std::vector<std::uint8_t>{1, 0, 0, 0});
    CHECK(ow::net::buildStandStateChange(8) == std::vector<std::uint8_t>{8, 0, 0, 0});
}
