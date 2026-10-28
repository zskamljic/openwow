#include "ow/core/scope.hpp"

#include <doctest/doctest.h>

using ow::core::ScopeExit;

TEST_CASE("ScopeExit runs once when its scope ends, early return included") {
    int runs = 0;
    const auto leave = [&](bool early) {
        const ScopeExit undo([&] { ++runs; });
        if (early) {
            return;
        }
        CHECK(runs == 0);
    };
    leave(false);
    CHECK(runs == 1);
    leave(true);
    CHECK(runs == 2);
}
