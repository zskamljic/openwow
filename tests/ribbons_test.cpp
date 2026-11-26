#include <doctest/doctest.h>

#include "ow/formats/m2.hpp"
#include "ow/world/m2_animation.hpp"
#include "ow/world/ribbons.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

using ow::formats::M2Ribbon;
using ow::formats::M2Track;
using ow::world::AnimTime;
using ow::world::RibbonEmitterState;
using ow::world::RibbonParams;
using ow::world::detail::sampleRibbonTrack;

namespace {
M2Ribbon basicRibbon(float lifetime = 1.0f) {
    M2Ribbon ribbon{};
    ribbon.id = 7;
    ribbon.edgesPerSecond = 4;
    ribbon.edgeLifetime = lifetime;
    ribbon.gravity = 0;
    ribbon.tileRows = 1;
    ribbon.tileColumns = 1;
    return ribbon;
}

RibbonParams basicParams() {
    RibbonParams params{};
    params.color = {1, 1, 1, 1};
    params.heightAbove = 0.5f;
    params.heightBelow = 0.5f;
    params.gravity = 0;
    return params;
}

void addKeys(M2Track<float>& track, std::vector<std::uint32_t> times, std::vector<float> values) {
    track.sequences.resize(1);
    track.sequences[0].times = std::move(times);
    track.sequences[0].values = std::move(values);
}
} // namespace

TEST_CASE("ribbons: sampled tracks clamp before/after and interpolate within the range") {
    M2Track<float> track;
    addKeys(track, {0, 1000, 2000}, {1.0f, 3.0f, 7.0f});
    CHECK_EQ(sampleRibbonTrack(track, AnimTime{.time = 0}, {}, 0.0f), doctest::Approx(1.0f));
    CHECK_EQ(sampleRibbonTrack(track, AnimTime{.time = 500}, {}, 0.0f), doctest::Approx(2.0f));
    CHECK_EQ(sampleRibbonTrack(track, AnimTime{.time = 3000}, {}, 0.0f), doctest::Approx(7.0f));
    CHECK_EQ(sampleRibbonTrack(M2Track<float>{}, AnimTime{}, {}, 9.0f), doctest::Approx(9.0f));
}

TEST_CASE("ribbons: the edge ring has the client's fixed capacity") {
    RibbonEmitterState emitter{basicRibbon(1.0f)};
    CHECK_EQ(emitter.capacity(), 5); // round(1 * ceil(4) + 1)
    CHECK(emitter.edges().empty());
}

TEST_CASE("ribbons: a ring edge lives for the full lifetime before the head advances") {
    RibbonEmitterState emitter{basicRibbon(1.0f)};
    const RibbonParams params = basicParams();

    for (int i = 0; i < 4; ++i) {
        emitter.update(params, glm::mat4{1.0f}, {0, 0, 0}, true);
    }
    REQUIRE_EQ(emitter.edges().size(), 4);
    CHECK_EQ(emitter.edges()[0].age, doctest::Approx(1.0f));
    CHECK_EQ(emitter.edges()[3].age, doctest::Approx(0.25f));

    // The client checks the head at the start of the next tick: the expired edge is dropped as
    // the new one is written, so the ring stays full instead of briefly showing one extra edge.
    emitter.update(params, glm::mat4{1.0f}, {0, 0, 0}, true);
    REQUIRE_EQ(emitter.edges().size(), 4);
    CHECK_EQ(emitter.edges()[0].age, doctest::Approx(1.0f));
    CHECK_EQ(emitter.edges()[3].age, doctest::Approx(0.25f));
    emitter.update(params, glm::mat4{1.0f}, {0, 0, 0}, true);
    REQUIRE_EQ(emitter.edges().size(), 4);
    CHECK_EQ(emitter.edges()[0].age, doctest::Approx(1.0f));
}

TEST_CASE("ribbons: strip endpoints follow the posed attachment and heights") {
    RibbonEmitterState emitter{basicRibbon(1.0f)};
    RibbonParams params = basicParams();
    params.heightAbove = 1.0f;
    params.heightBelow = 2.0f;

    const glm::mat4 pose{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 3, 4, 5, 1};
    emitter.update(params, pose, {0, 0, 0}, true);
    REQUIRE_EQ(emitter.edges().size(), 1);
    CHECK(glm::all(glm::equal(emitter.edges()[0].top, glm::vec3(3, 5, 5), glm::vec3(1e-5f))));
    CHECK(glm::all(glm::equal(emitter.edges()[0].bottom, glm::vec3(3, 2, 5), glm::vec3(1e-5f))));
}

TEST_CASE("ribbons: gravity accelerates each edge as it ages") {
    RibbonEmitterState emitter{basicRibbon(1.0f)};
    RibbonParams params = basicParams();
    params.gravity = -4.0f;

    emitter.update(params, glm::mat4{1.0f}, {0, 0, 0}, true);
    emitter.update(params, glm::mat4{1.0f}, {0, 0, 0}, true);
    REQUIRE_EQ(emitter.edges().size(), 2);
    CHECK_EQ(emitter.edges()[0].age, doctest::Approx(0.5f));
    // orig: 0x00980090 applies gravity * step * (age/2 + step) to each edge every tick.
    CHECK_EQ(emitter.edges()[0].top.y, doctest::Approx(0.5f - 0.625f));
}

TEST_CASE("ribbons: hidden emitters keep their edges frozen and resume on the next visible tick") {
    RibbonEmitterState emitter{basicRibbon(1.0f)};
    const RibbonParams params = basicParams();

    emitter.update(params, glm::mat4{1.0f}, {0, 0, 0}, false);
    CHECK(emitter.edges().empty());
    emitter.update(params, glm::mat4{1.0f}, {1, 0, 0}, true);
    REQUIRE_EQ(emitter.edges().size(), 1);
    CHECK_EQ(emitter.edges()[0].top.x, doctest::Approx(1.0f));

    emitter.update(params, glm::mat4{1.0f}, {2, 0, 0}, false);
    CHECK(emitter.edges().empty());
    emitter.update(params, glm::mat4{1.0f}, {1, 0, 0}, true);
    REQUIRE_EQ(emitter.edges().size(), 2);
    CHECK_EQ(emitter.edges()[0].top.x, doctest::Approx(1.0f));
}

TEST_CASE("ribbons: the index list walks the ring in edge order") {
    RibbonEmitterState emitter{basicRibbon(1.0f)};
    const RibbonParams params = basicParams();

    for (int i = 0; i < 3; ++i) {
        emitter.update(params, glm::mat4{1.0f}, {0, 0, 0}, true);
    }
    CHECK_EQ(emitter.indices(), std::vector<std::uint16_t>({0, 1, 1, 2}));
    emitter.update(params, glm::mat4{1.0f}, {0, 0, 0}, true);
    CHECK_EQ(emitter.indices(), std::vector<std::uint16_t>({0, 1, 1, 2, 2, 3}));
}
