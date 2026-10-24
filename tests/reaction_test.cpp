#include "test_env.hpp"

#include "ow/app/reaction.hpp"

#include <doctest/doctest.h>

TEST_CASE("reactionColor: hostile/unfriendly/neutral/friendly colors") {
    const auto hostile = ow::app::reactionColor(1, false);
    CHECK(hostile.r > 0.5f);
    CHECK(hostile.g < 0.3f);

    const auto unfriendly = ow::app::reactionColor(2, false);
    CHECK(unfriendly.r > 0.5f);

    const auto neutral = ow::app::reactionColor(3, false);
    CHECK(neutral.r > 0.8f);
    CHECK(neutral.g > 0.8f);

    const auto friendlyNpc = ow::app::reactionColor(4, false);
    CHECK(friendlyNpc.g > 0.5f);

    const auto friendlyPlayer = ow::app::reactionColor(4, true);
    CHECK(friendlyPlayer.b > 0.5f);
}

TEST_CASE("reactionColor: values <= hostile are hostile") {
    const auto h1 = ow::app::reactionColor(1, false);
    const auto h0 = ow::app::reactionColor(0, true);
    CHECK(h1.r == doctest::Approx(h0.r));
    CHECK(h1.g == doctest::Approx(h0.g));
}
