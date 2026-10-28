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

TEST_CASE("frame limiter: the cap follows maxFPS and, in the background, a lower maxFPSBk") {
    using L = ow::app::FrameLimiter;
    CHECK(L::cap(200, 30, false) == 200);
    CHECK(L::cap(200, 30, true) == 30);
    CHECK(L::cap(20, 30, true) == 20);  // maxFPSBk only lowers the cap
    CHECK(L::cap(0, 30, false) == 0);   // maxFPS 0: none in the foreground
    CHECK(L::cap(0, 30, true) == 30);   // but maxFPSBk still holds in the background
    CHECK(L::cap(200, 0, true) == 200); // maxFPSBk 0 caps nothing
    CHECK(L::cap(0, 0, true) == 0);
    CHECK(L::cap(3, 30, false) == 8); // below 8 reads as 8
    CHECK(L::cap(200, 1, true) == 8);
}

TEST_CASE("frame limiter: frames start 1000 / cap ms after the last wake") {
    const auto start = std::chrono::steady_clock::now();
    ow::app::FrameLimiter limiter;
    CHECK(limiter.next(start, 30) == start); // the first frame waits for nothing
    // A quick frame waits out the rest of its 33 ms; a slow one goes on at once.
    CHECK(limiter.next(start + 5ms, 30) == start + 33ms);
    CHECK(limiter.next(start + 33ms + 50ms, 30) == start + 83ms);
    // The wait was set when the last frame started, at that frame's cap.
    CHECK(limiter.next(start + 84ms, 200) == start + 116ms);
    // No cap: right away, and the next capped frame counts from there.
    CHECK(limiter.next(start + 122ms, 0) == start + 122ms);
    CHECK(limiter.next(start + 123ms, 30) == start + 123ms);
    // A deadline a second or more away (the clock went back) is not waited for.
    CHECK(limiter.next(start - 2s, 30) == start - 2s);
}
