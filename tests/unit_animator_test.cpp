#include "ow/formats/m2.hpp"
#include "ow/world/player.hpp"
#include "ow/world/unit_animator.hpp"

#include <doctest/doctest.h>

using namespace ow::world;
using namespace ow::formats;

namespace {

M2Model makeTestModel() {
    M2Model m;
    m.sequences.push_back(M2Sequence{.id = 0, .duration = 1000, .blendTime = 150});
    m.sequences.push_back(M2Sequence{.id = 4, .duration = 800, .blendTime = 200});
    m.sequences.push_back(M2Sequence{.id = 17, .duration = 1200, .blendTime = 100});
    m.sequences.push_back(M2Sequence{.id = 18, .duration = 1500, .blendTime = 100});
    return m;
}

} // namespace

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("unit animator: missing animation falls back to Stand") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    const bool found = animator.setAnimation(99);
    CHECK_FALSE(found);
    CHECK(animator.isPlaying());
    CHECK(animator.sequence() == 0);
    CHECK(animator.duration() == 1000);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("unit animator: missing animation without Stand fails") {
    M2Model noStand;
    noStand.sequences.push_back(M2Sequence{.id = 4, .duration = 800});
    UnitAnimator noStandAnim(noStand);

    CHECK_FALSE(noStandAnim.setAnimation(99));
    CHECK_FALSE(noStandAnim.isPlaying());
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("unit animator: advance tracks time") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    CHECK(animator.setAnimation(4, false, 1.0f));
    animator.advance(300.0);
    CHECK(animator.time() == doctest::Approx(300.0));
    CHECK_FALSE(animator.isLooping());
    CHECK(animator.rate() == 1.0f);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("unit animator: same id updates loop and rate only") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    CHECK(animator.setAnimation(4, false, 1.0f));
    animator.advance(300.0);
    CHECK(animator.setAnimation(4, true, 2.5f));
    CHECK(animator.time() == doctest::Approx(300.0));
    CHECK(animator.isLooping());
    CHECK(animator.rate() == 2.5f);
    CHECK(animator.blendWeight() == 0.0f);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("unit animator: one-shot clamps and reports finished") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    CHECK(animator.setAnimation(4, false, 1.0f));
    CHECK_FALSE(animator.finished());

    animator.advance(1000.0); // duration 800 ms
    CHECK(animator.time() == doctest::Approx(800.0));
    CHECK(animator.finished());

    animator.advance(200.0); // should stay clamped
    CHECK(animator.time() == doctest::Approx(800.0));
    CHECK(animator.finished());
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("unit animator: loop wraps and does not finish") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    CHECK(animator.setAnimation(4, true, 1.0f));
    animator.advance(1000.0); // duration 800 ms
    CHECK(animator.time() == doctest::Approx(200.0));
    CHECK_FALSE(animator.finished());

    animator.advance(800.0);
    CHECK(animator.time() == doctest::Approx(200.0));
    CHECK_FALSE(animator.finished());
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("unit animator: blend weight runs down over blendTime") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    CHECK(animator.setAnimation(0, true, 1.0f));
    animator.advance(300.0);

    // Switch to Walk (blendTime = 200 ms)
    CHECK(animator.setAnimation(4, true, 1.0f));
    CHECK(animator.blendWeight() == doctest::Approx(1.0f));

    const auto blend = animator.animBlend(0);
    CHECK(blend.has_value());
    if (blend.has_value()) {
        CHECK(blend.value().from.sequence == 0);
        CHECK(blend.value().from.time == 300);
        CHECK(blend.value().weight == doctest::Approx(1.0f));
    }

    animator.advance(50.0);
    CHECK(animator.blendWeight() == doctest::Approx(0.75f));

    animator.advance(150.0);
    CHECK(animator.blendWeight() == 0.0f);
    CHECK_FALSE(animator.animBlend(0).has_value());
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("unit animator: swing animations with dual attacks") {
    M2Model m2;
    m2.sequences.push_back(M2Sequence{.id = anim::kAttack2});
    m2.sequences.push_back(M2Sequence{.id = anim::kAttack1});
    const UnitAnimator a2(m2);
    CHECK(a2.swingAnimations() == std::pair<std::uint16_t, std::uint16_t>{anim::kAttack2, anim::kAttack1});

    M2Model mOnly2;
    mOnly2.sequences.push_back(M2Sequence{.id = anim::kAttack2});
    const UnitAnimator aOnly2(mOnly2);
    CHECK(aOnly2.swingAnimations() == std::pair<std::uint16_t, std::uint16_t>{anim::kAttack2, anim::kAttack2});
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("unit animator: swing animations with single attack or none") {
    M2Model m1U;
    m1U.sequences.push_back(M2Sequence{.id = anim::kAttack1});
    m1U.sequences.push_back(M2Sequence{.id = anim::kAttackUnarmed});
    const UnitAnimator a1U(m1U);
    CHECK(a1U.swingAnimations() == std::pair<std::uint16_t, std::uint16_t>{anim::kAttack1, anim::kAttackUnarmed});

    M2Model mOnlyU;
    mOnlyU.sequences.push_back(M2Sequence{.id = anim::kAttackUnarmed});
    const UnitAnimator aOnlyU(mOnlyU);
    CHECK(aOnlyU.swingAnimations() ==
          std::pair<std::uint16_t, std::uint16_t>{anim::kAttackUnarmed, anim::kAttackUnarmed});

    const M2Model mNone;
    const UnitAnimator aNone(mNone);
    CHECK(aNone.swingAnimations() == std::pair<std::uint16_t, std::uint16_t>{0, 0});
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("unit animator: pending async key loading deferred") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    const bool found =
        animator.setAnimation(4, false, 1.5f, [](std::size_t) { return UnitAnimator::KeyStatus::Pending; });
    CHECK(found);
    CHECK(animator.hasPending());
    const auto& p = animator.pending();
    CHECK(p.has_value());
    if (p.has_value()) {
        CHECK(p.value().animation == 4);
        CHECK(p.value().rate == 1.5f);
        CHECK_FALSE(p.value().loop);
    }
    CHECK_FALSE(animator.isPlaying());

    animator.advance(500.0);
    CHECK_FALSE(animator.isPlaying());
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("unit animator: pending async key loading starts on ready") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    animator.setAnimation(4, false, 1.5f, [](std::size_t) { return UnitAnimator::KeyStatus::Pending; });
    CHECK(animator.startPending());
    CHECK_FALSE(animator.hasPending());
    CHECK(animator.isPlaying());
    CHECK(animator.sequence() == 1);
    CHECK(animator.rate() == 1.5f);
    CHECK_FALSE(animator.isLooping());
}
