// The eviction policy behind TextureCache and the model caches (T-0053), without a GPU.
#include "ow/world/residency.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using ow::world::Residency;

TEST_CASE("residency: a key goes idle with its last user and is freed after the grace period") {
    Residency<int> r;
    r.acquire(1);
    r.acquire(1);
    r.release(1, 10);
    CHECK(r.refs(1) == 1);
    CHECK(r.idleCount() == 0);
    r.release(1, 12);
    CHECK(r.idleCount() == 1);
    CHECK(r.collect(100, 2, 100).empty()); // idle for 88 frames: still in its grace period
    CHECK(r.collect(112, 2, 100) == std::vector{1});
    CHECK(r.size() == 0);
    r.release(1, 113); // a key already freed is ignored
    CHECK(r.idleCount() == 0);
}

TEST_CASE("residency: a user taking an idle key back keeps it") {
    Residency<std::string> r;
    r.acquire("a");
    r.release("a", 5);
    r.acquire("a"); // the creature came back
    CHECK(r.idleCount() == 0);
    CHECK(r.collect(1000, 2, 10).empty());
    r.release("a", 1000);
    CHECK(r.collect(1009, 2, 10).empty());
    CHECK(r.collect(1010, 2, 10) == std::vector<std::string>{"a"});
}

TEST_CASE("residency: under pressure the oldest go early, but never while a frame in flight may use them") {
    Residency<int> r;
    for (int k = 1; k <= 4; ++k) {
        r.acquire(k);
    }
    r.release(3, 20);
    r.release(1, 21);
    r.release(2, 22);
    // At frame 23 with two frames in flight, frames up to 21 have finished: 3 and 1 may go, 2 not yet.
    CHECK(r.collect(23, 2, 1000, 5) == std::vector{3, 1});
    CHECK(r.collect(23, 2, 1000, 5).empty());
    CHECK(r.collect(24, 2, 1000, 1) == std::vector{2});
    CHECK(r.refs(4) == 1); // still held
    CHECK(r.collect(100000, 2, 10, 9).empty());
}
