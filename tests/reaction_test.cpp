#include "ow/app/reaction.hpp"

#include <doctest/doctest.h>

TEST_CASE("reactionColor: hostile/unfriendly/neutral/friendly colors") {
    const auto hostile = ow::app::reactionColor(1, false);
    CHECK(hostile.r == doctest::Approx(1.0f));
    CHECK(hostile.g == doctest::Approx(0.15f));
    CHECK(hostile.b == doctest::Approx(0.1f));
    CHECK(hostile.a == doctest::Approx(1.0f));

    const auto unfriendly = ow::app::reactionColor(2, false);
    CHECK(unfriendly.r == doctest::Approx(1.0f));
    CHECK(unfriendly.g == doctest::Approx(0.5f));
    CHECK(unfriendly.b == doctest::Approx(0.0f));
    CHECK(unfriendly.a == doctest::Approx(1.0f));

    const auto neutral = ow::app::reactionColor(3, false);
    CHECK(neutral.r == doctest::Approx(1.0f));
    CHECK(neutral.g == doctest::Approx(1.0f));
    CHECK(neutral.b == doctest::Approx(0.0f));
    CHECK(neutral.a == doctest::Approx(1.0f));

    const auto friendlyNpc = ow::app::reactionColor(4, false);
    CHECK(friendlyNpc.r == doctest::Approx(0.25f));
    CHECK(friendlyNpc.g == doctest::Approx(1.0f));
    CHECK(friendlyNpc.b == doctest::Approx(0.25f));
    CHECK(friendlyNpc.a == doctest::Approx(1.0f));

    const auto friendlyPlayer = ow::app::reactionColor(4, true);
    CHECK(friendlyPlayer.r == doctest::Approx(0.35f));
    CHECK(friendlyPlayer.g == doctest::Approx(0.6f));
    CHECK(friendlyPlayer.b == doctest::Approx(1.0f));
    CHECK(friendlyPlayer.a == doctest::Approx(1.0f));
}

TEST_CASE("reactionColor: values <= hostile are hostile") {
    const auto h1 = ow::app::reactionColor(1, false);
    const auto h0 = ow::app::reactionColor(0, true);
    CHECK(h1.r == doctest::Approx(h0.r));
    CHECK(h1.g == doctest::Approx(h0.g));
}
