// Click-to-move (docs/re/click-to-move.md): the state machine of 0x00727400 / 0x007317A0 / 0x0072B3A0.

#include "ow/app/click_to_move.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>
#include <utility>

using namespace ow::app;

// NOLINTBEGIN(readability-function-cognitive-complexity,bugprone-unchecked-optional-access) doctest CHECK

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr std::uint64_t kCorpse = 0xF130000001000001ULL;

// A mover that does what the steps ask: turns as told, runs 7 yards a second along its facing.
struct Walker {
    ClickToMove::Mover mover;
    std::uint32_t now = 1000;

    ClickToMove::Step frame(ClickToMove& ctm, const glm::vec3& target, std::uint32_t ms = 20) {
        now += ms;
        const auto step = ctm.update(mover, target, now);
        if (step.facing) {
            mover.facing = *step.facing;
        }
        mover.moving = step.forward;
        if (step.forward) {
            const float d = 7.0f * static_cast<float>(ms) * 0.001f;
            mover.position += glm::vec3(std::cos(mover.facing), std::sin(mover.facing), 0.0f) * d;
        }
        return step;
    }
};

} // namespace

TEST_CASE("click-to-move: the action table (0x00ADAAB8)") {
    const auto& loot = kClickToMoveRules[std::to_underlying(ClickToMoveAction::Loot)];
    CHECK(loot.moves);
    CHECK(loot.maxDistanceSq == 6400.0f); // 0x45C80000: 80 yards
    CHECK(loot.stuckCheck);
    CHECK_FALSE(loot.noArrival);
    CHECK(kClickToMoveRules[std::to_underlying(ClickToMoveAction::Follow)].maxDistanceSq == 900.0f); // 0x44610000
    CHECK_FALSE(kClickToMoveRules[std::to_underlying(ClickToMoveAction::Follow)].stuckCheck);
    CHECK_FALSE(kClickToMoveRules[2].moves);
    CHECK(kClickToMoveRules[8].noArrival); // bytes 01 01 at +8
}

TEST_CASE("click-to-move: where the walk ends (0x0071B3B0)") {
    CHECK(clickToMoveNpcArrival(1.5f) == doctest::Approx(2.75f)); // reach * 0.5 + 2
    CHECK(clickToMoveLootArrival(5.0f) == doctest::Approx(5.0f - 4.0f / 3.0f));
    CHECK(clickToMoveSkinArrival(5.0f) == doctest::Approx(4.5f)); // 0.9 of the spell's range
}

TEST_CASE("click-to-move: refused at 80 yards or more, in 3D") {
    ClickToMove ctm;
    const ClickToMove::Mover at{};
    CHECK_FALSE(ctm.start(ClickToMoveAction::Loot, kCorpse, {80.0f, 0.0f, 0.0f}, 3.0f, at, 0));
    CHECK_FALSE(ctm.active());
    CHECK_FALSE(ctm.start(ClickToMoveAction::Loot, kCorpse, {60.0f, 0.0f, 60.0f}, 3.0f, at, 0)); // 84.9 with the height
    CHECK(ctm.start(ClickToMoveAction::Loot, kCorpse, {79.0f, 0.0f, 0.0f}, 3.0f, at, 0));
    CHECK(ctm.active());
    CHECK(ctm.target() == kCorpse);
    // A second start ends the first even when it is refused.
    CHECK_FALSE(ctm.start(ClickToMoveAction::Loot, kCorpse, {90.0f, 0.0f, 0.0f}, 3.0f, at, 0));
    CHECK_FALSE(ctm.active());
}

TEST_CASE("click-to-move: turns at 800 degrees a second, runs, arrives and faces the target") {
    ClickToMove ctm;
    Walker w;
    const glm::vec3 corpse{0.0f, 20.0f, 0.0f}; // 90 degrees to our left
    REQUIRE(ctm.start(ClickToMoveAction::Loot, kCorpse, corpse, 3.0f, w.mover, w.now));

    // 0x007317A0 multiplies the rate by the frame time before 0x00731650 chooses the rate, so the first step is
    // still at the initial pi a second; from the second on it is 800 degrees a second (16 degrees in 20 ms).
    auto step = w.frame(ctm, corpse);
    REQUIRE(step.facing);
    CHECK(*step.facing == doctest::Approx(kPi * 0.02f).epsilon(0.001));
    CHECK(step.forward); // it runs while it turns
    CHECK_FALSE(step.arrival);
    step = w.frame(ctm, corpse);
    REQUIRE(step.facing);
    CHECK(*step.facing == doctest::Approx(kPi * 0.02f + 16.0f * kPi / 180.0f).epsilon(0.001));

    int frames = 1;
    for (; frames < 1000 && !step.arrival; ++frames) {
        step = w.frame(ctm, corpse);
    }
    REQUIRE(step.arrival);
    CHECK(step.arrival->action == ClickToMoveAction::Loot);
    CHECK(step.arrival->guid == kCorpse);
    CHECK_FALSE(step.forward);
    CHECK_FALSE(ctm.active());
    const float left = glm::distance(glm::vec2(w.mover.position), glm::vec2(corpse));
    CHECK(left <= 3.0f);
    CHECK(left > 3.0f - 7.0f * 0.02f - 0.01f); // stopped on the first frame inside
    CHECK(frames < 150);                       // about 17 yards at 7 yards a second
}

TEST_CASE("click-to-move: a target behind us is turned to at 1200 degrees a second") {
    ClickToMove ctm;
    Walker w;
    const glm::vec3 behind{-20.0f, 0.0f, 0.0f};
    REQUIRE(ctm.start(ClickToMoveAction::Loot, kCorpse, behind, 3.0f, w.mover, w.now));
    auto step = w.frame(ctm, behind); // the first step at pi a second, see above; 180 degrees counts as left
    REQUIRE(step.facing);
    CHECK(*step.facing == doctest::Approx(kPi * 0.02f).epsilon(0.001));
    step = w.frame(ctm, behind);
    REQUIRE(step.facing);
    CHECK(*step.facing == doctest::Approx(kPi * 0.02f + 24.0f * kPi / 180.0f).epsilon(0.001));
}

TEST_CASE("click-to-move: gives up when the target is gone, too far, or we do not move") {
    ClickToMove ctm;
    Walker w;
    const glm::vec3 corpse{20.0f, 0.0f, 0.0f};
    SUBCASE("gone") {
        REQUIRE(ctm.start(ClickToMoveAction::Loot, kCorpse, corpse, 3.0f, w.mover, w.now));
        const auto step = ctm.update(w.mover, std::nullopt, w.now + 20);
        CHECK_FALSE(ctm.active());
        CHECK_FALSE(step.forward);
        CHECK_FALSE(step.arrival);
    }
    SUBCASE("80 yards away by now") {
        REQUIRE(ctm.start(ClickToMoveAction::Loot, kCorpse, corpse, 3.0f, w.mover, w.now));
        w.frame(ctm, {0.0f, 80.0f, 0.0f});
        CHECK_FALSE(ctm.active());
    }
    SUBCASE("only the flat distance counts on foot") {
        REQUIRE(ctm.start(ClickToMoveAction::Loot, kCorpse, corpse, 3.0f, w.mover, w.now));
        const auto step = w.frame(ctm, {2.0f, 0.0f, 40.0f}); // 2 yards away on the map, far above
        CHECK(step.arrival);
    }
    SUBCASE("swimming, the height counts") {
        w.mover.swimsOrFlies = true;
        REQUIRE(ctm.start(ClickToMoveAction::Loot, kCorpse, corpse, 3.0f, w.mover, w.now));
        const auto step = w.frame(ctm, {2.0f, 0.0f, 40.0f});
        CHECK_FALSE(step.arrival);
        CHECK(ctm.active());
    }
    SUBCASE("running into a wall: the fifth update standing still ends it") {
        REQUIRE(ctm.start(ClickToMoveAction::Loot, kCorpse, corpse, 3.0f, w.mover, w.now));
        ClickToMove::Mover blocked = w.mover; // facing the corpse already, flagged as moving, never advancing
        blocked.moving = true;
        std::uint32_t now = w.now;
        // The counter (0x00CA11D4) goes 1..4; the update that makes it 5 stops.
        for (int i = 0; i < 4; ++i) {
            CHECK(ctm.update(blocked, corpse, now += 20).forward);
            CHECK(ctm.active());
        }
        CHECK_FALSE(ctm.update(blocked, corpse, now += 20).forward);
        CHECK_FALSE(ctm.active());
    }
}

TEST_CASE("click-to-move: a follow stops at 3 yards, runs again past 4.5, and ends at 30") {
    constexpr std::uint64_t kLeader = 0x0000000000000042ULL;
    ClickToMove ctm;
    Walker w;
    glm::vec3 leader{10.0f, 0.0f, 0.0f};
    REQUIRE(ctm.start(ClickToMoveAction::Follow, kLeader, leader, kFollowArrival, w.mover, w.now));
    // Facing it already: run until within 3 yards (2D), then stand - but the follow goes on (0x0072B3A0's default).
    for (int i = 0; i < 200 && w.frame(ctm, leader).forward; ++i) {
    }
    CHECK(ctm.active());
    CHECK_FALSE(w.mover.moving);
    CHECK(glm::distance(w.mover.position, leader) <= 3.0f);
    CHECK(glm::distance(w.mover.position, leader) > 2.8f);
    // The leader walks off: no run between 3 and 4.5 yards (the run speed 7 / 7 x 4.5), a run beyond.
    const glm::vec3 stood = w.mover.position;
    leader = stood + glm::vec3(4.4f, 0.0f, 0.0f);
    const auto step = w.frame(ctm, leader);
    CHECK_FALSE(step.forward);
    CHECK_FALSE(step.arrival.has_value());
    leader = stood + glm::vec3(4.6f, 0.0f, 0.0f);
    CHECK(w.frame(ctm, leader).forward);
    // Faster (a mount at 14): the restart distance doubles, to 9 yards.
    ClickToMove fast;
    Walker m;
    m.mover.speed = 14.0f;
    REQUIRE(fast.start(ClickToMoveAction::Follow, kLeader, glm::vec3(2.0f, 0, 0), kFollowArrival, m.mover, m.now));
    CHECK_FALSE(m.frame(fast, glm::vec3(8.9f, 0.0f, 0.0f)).forward);
    CHECK(m.frame(fast, glm::vec3(9.1f, 0.0f, 0.0f)).forward);
    // 30 yards or more: it ends, and says so once.
    CHECK_FALSE(ctm.takeFollowEnded());
    leader = w.mover.position + glm::vec3(30.0f, 0.0f, 0.0f);
    w.frame(ctm, leader);
    CHECK_FALSE(ctm.active());
    CHECK(ctm.takeFollowEnded());
    CHECK_FALSE(ctm.takeFollowEnded());
}

TEST_CASE("click-to-move: a follow is refused from 30 yards; another walk ends it") {
    ClickToMove ctm;
    const Walker w;
    CHECK_FALSE(ctm.start(ClickToMoveAction::Follow, 1, glm::vec3(30.0f, 0, 0), kFollowArrival, w.mover, w.now));
    CHECK_FALSE(ctm.takeFollowEnded());
    REQUIRE(ctm.start(ClickToMoveAction::Follow, 1, glm::vec3(29.0f, 0, 0), kFollowArrival, w.mover, w.now));
    REQUIRE(ctm.start(ClickToMoveAction::Loot, kCorpse, glm::vec3(10.0f, 0, 0), 3.67f, w.mover, w.now));
    CHECK(ctm.takeFollowEnded());
    ctm.stop();
    CHECK_FALSE(ctm.takeFollowEnded()); // a loot walk's end is no follow's
}

// NOLINTEND(readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
