#include "test_env.hpp"

#include "ow/app/frame_clock.hpp"

#include <doctest/doctest.h>

#include <chrono>

using namespace std::chrono_literals;

TEST_CASE("frame clock: wall clock passes through real time") {
    const auto start = std::chrono::steady_clock::now();
    ow::app::FrameClock clock{0.0f, start};
    const auto t1 = start + 10ms;
    const auto f1 = clock.next(t1);
    CHECK(f1.t == doctest::Approx(std::chrono::duration<float>(t1 - start).count()));
    CHECK(f1.dt == doctest::Approx(0.01f));

    const auto t2 = t1 + 15ms;
    const auto f2 = clock.next(t2);
    CHECK(f2.t == doctest::Approx(std::chrono::duration<float>(t2 - start).count()));
    CHECK(f2.dt == doctest::Approx(0.015f));
}

TEST_CASE("frame clock: pinned advances exactly N ms per frame and accumulates") {
    const auto start = std::chrono::steady_clock::now();
    ow::app::FrameClock clock{16.666666f, start}; // ~60fps
    const float dt = 16.666666f / 1000.0f;

    const auto f1 = clock.next(start + 500ms); // wall time jumps, but pinned ignores it
    CHECK(f1.dt == doctest::Approx(dt));
    CHECK(f1.t == doctest::Approx(dt));

    const auto f2 = clock.next(start + 999ms);
    CHECK(f2.dt == doctest::Approx(dt));
    CHECK(f2.t == doctest::Approx(dt * 2.0f));

    const auto f3 = clock.next(start + 1000ms);
    CHECK(f3.dt == doctest::Approx(dt));
    CHECK(f3.t == doctest::Approx(dt * 3.0f));
}

TEST_CASE("frame clock: pinned mode ignores gaps in wall time") {
    const auto start = std::chrono::steady_clock::now();
    ow::app::FrameClock clock{33.0f, start};
    const float dt = 0.033f;
    (void)clock.next(start + 1h);
    const auto f = clock.next(start + 2h);
    CHECK(f.t == doctest::Approx(dt * 2.0f));
    CHECK(f.dt == doctest::Approx(dt));
}
