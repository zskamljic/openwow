#include <doctest/doctest.h>

#include "ow/formats/m2.hpp"
#include "ow/world/m2_animation.hpp"
#include "ow/world/ribbons.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>
#include <vector>

// Expected values are worked out by hand from the client functions named in docs/re/ribbons.md:
// CRibbonEmitter_Setup 0x009808A0, CRibbonEmitter_Update 0x00980090, CRibbonEmitter_WriteEdge 0x0097FEF0,
// CRibbonEmitter_BuildEdgeVertices 0x0097F700, the pose 0x0097F940 and CRibbonEmitter_Draw 0x00980B70.

using ow::formats::M2Ribbon;
using ow::formats::M2Track;
using ow::world::AnimTime;
using ow::world::RibbonEmitterState;
using ow::world::RibbonParams;
using ow::world::detail::colorByte;
using ow::world::detail::sampleRibbonTrack;

namespace {

M2Ribbon basicRibbon(float lifetime = 1.0f, float gravity = 0.0f) {
    M2Ribbon ribbon{};
    ribbon.edgesPerSecond = 4;
    ribbon.edgeLifetime = lifetime;
    ribbon.gravity = gravity;
    return ribbon;
}

RibbonParams basicParams(bool visible = true) {
    RibbonParams params{};
    params.heightAbove = 0.5f;
    params.heightBelow = 0.25f;
    params.visible = visible;
    return params;
}

glm::mat4 at(float x, float y, float z) { return glm::translate(glm::mat4(1.0f), glm::vec3(x, y, z)); }

constexpr float kFirstStep = 0.25f + 1e-4f; // 1/ceil(4) + the 1e-4 at 0x009E8CD0

} // namespace

TEST_CASE("ribbons: the u16 slot track clamps before/after and interpolates within the range") {
    M2Track<std::uint16_t> track;
    track.sequences.resize(1);
    track.sequences[0].times = {0, 1000};
    track.sequences[0].values = {0, 4};
    CHECK_EQ(sampleRibbonTrack(track, AnimTime{.time = 0}, {}, std::uint16_t{9}), 0);
    CHECK_EQ(sampleRibbonTrack(track, AnimTime{.time = 500}, {}, std::uint16_t{9}), 2);
    CHECK_EQ(sampleRibbonTrack(track, AnimTime{.time = 2000}, {}, std::uint16_t{9}), 4);
    CHECK_EQ(sampleRibbonTrack(M2Track<std::uint16_t>{}, AnimTime{}, {}, std::uint16_t{9}), 9);
}

TEST_CASE("ribbons: untracked values take the setup defaults") {
    const auto p = ow::world::sampleRibbon(M2Ribbon(), AnimTime(), {}, 0.5f);
    CHECK_EQ(p.heightAbove, doctest::Approx(10.0f)); // 0x009E30CC
    CHECK_EQ(p.heightBelow, doctest::Approx(10.0f));
    CHECK_EQ(p.alpha, doctest::Approx(0.5f)); // times the model's alpha
    CHECK(p.visible);
    CHECK_EQ(p.color.r, doctest::Approx(1.0f));
}

TEST_CASE("ribbons: colour bytes are trunc(x * 255 + 0.5)") {
    CHECK_EQ(colorByte(1.0f), 255);
    CHECK_EQ(colorByte(0.5f), 128);
    CHECK_EQ(colorByte(0.0f), 0);
    CHECK_EQ(colorByte(2.0f), 255); // clamped (the client would overflow the byte)
}

TEST_CASE("ribbons: the ring holds ceil(lifetime * ceil(rate)) + 2 edges, lifetime at least 0.25 s") {
    CHECK_EQ(RibbonEmitterState{basicRibbon(1.0f)}.capacity(), 6);
    CHECK_EQ(RibbonEmitterState{basicRibbon(0.1f)}.capacity(), 3); // ceil(0.25 * 4) + 2
    M2Ribbon fractional = basicRibbon(1.0f);
    fractional.edgesPerSecond = 3.2f; // ceil -> 4
    CHECK_EQ(RibbonEmitterState{fractional}.capacity(), 6);
    CHECK_EQ(RibbonEmitterState{basicRibbon()}.drawnEdges(), 0);
}

TEST_CASE("ribbons: the first update writes one edge and the tail edge at the attachment") {
    RibbonEmitterState ribbon{basicRibbon()};
    ribbon.update(basicParams(), at(1, 2, 3), 5.0f); // dt ignored: the first step is 1/rate
    REQUIRE_EQ(ribbon.head(), 0);
    REQUIRE_EQ(ribbon.tail(), 1);
    REQUIRE_EQ(ribbon.drawnEdges(), 2);
    const auto v = ribbon.vertices();
    for (std::size_t edge = 0; edge < 2; ++edge) {
        // The frame's Y column is the height direction: below = y - 0.25, above = y + 0.5.
        CHECK_EQ(v[edge * 2].position.x, doctest::Approx(1.0f));
        CHECK_EQ(v[edge * 2].position.y, doctest::Approx(1.75f));
        CHECK_EQ(v[(edge * 2) + 1].position.y, doctest::Approx(2.5f));
        CHECK_EQ(v[(edge * 2) + 1].position.z, doctest::Approx(3.0f));
        CHECK_EQ(v[edge * 2].color, 0xFFFFFFFFu);
    }
    // owed = 0.2501 * 4 = 1.0004 -> one edge at weight 1/1.0004, age -w*step, aged by one step.
    const float weight = 1.0f / (kFirstStep * 4.0f);
    CHECK_EQ(ribbon.age(0), doctest::Approx((1.0f - weight) * kFirstStep));
    CHECK_EQ(ribbon.age(1), doctest::Approx(0.0f)); // the tail edge is not aged
    // u = age / lifetime across the 1x1 sheet; v = 0 below, 1 above.
    CHECK_EQ(v[0].uv.x, doctest::Approx(ribbon.age(0)));
    CHECK_EQ(v[0].uv.y, doctest::Approx(0.0f));
    CHECK_EQ(v[1].uv.y, doctest::Approx(1.0f));
    CHECK_EQ(v[2].uv.x, doctest::Approx(0.0f));
}

TEST_CASE("ribbons: later updates use dt and interpolate the edges between the two poses") {
    RibbonEmitterState ribbon{basicRibbon(10.0f)};
    ribbon.update(basicParams(), at(1, 0, 0), 0.0f);
    const float fraction = (kFirstStep * 4.0f) - 1.0f;
    ribbon.update(basicParams(), at(3, 0, 0), 0.5f);
    // owed = 0.5 * 4 + fraction -> 2 edges at weights (k - fraction) / 2, then the tail edge.
    REQUIRE_EQ(ribbon.drawnEdges(), 4);
    const auto v = ribbon.vertices();
    const float w1 = (1.0f - fraction) / 2.0f;
    const float w2 = (2.0f - fraction) / 2.0f;
    // The tangents are the Z column times the distance; moving along x they cancel in x.
    CHECK_EQ(v[2].position.x, doctest::Approx(1.0f + (2.0f * w1)));
    CHECK_EQ(v[4].position.x, doctest::Approx(1.0f + (2.0f * w2)));
    CHECK_EQ(v[6].position.x, doctest::Approx(3.0f));
    // ... and bend z by (2w)(1-w) - (2(1-w))w = 0.
    CHECK_EQ(v[2].position.z, doctest::Approx(0.0f));
    CHECK_EQ(ribbon.age(1), doctest::Approx((1.0f - w1) * 0.5f));
    CHECK_EQ(ribbon.age(2), doctest::Approx((1.0f - w2) * 0.5f));
}

TEST_CASE("ribbons: gravity pulls z by (2 * age + step) * gravity * step") {
    RibbonEmitterState ribbon{basicRibbon(10.0f, -2.0f)};
    ribbon.update(basicParams(), at(0, 0, 0), 0.0f);
    const float age0 = ribbon.age(0) - kFirstStep; // the written age, before the first ageing
    const float z1 = ((2.0f * age0) + kFirstStep) * -2.0f * kFirstStep;
    CHECK_EQ(ribbon.vertices()[0].position.z, doctest::Approx(z1));
    ribbon.update(basicParams(false), at(0, 0, 0), 0.1f); // hidden: no new edges, the old ones still fall
    const float z2 = z1 + (((2.0f * ribbon.age(0) - 0.2f) + 0.1f) * -2.0f * 0.1f);
    CHECK_EQ(ribbon.vertices()[0].position.z, doctest::Approx(z2));
}

TEST_CASE("ribbons: the head passes edges that would outlive the lifetime") {
    RibbonEmitterState ribbon{basicRibbon(1.0f)};
    ribbon.update(basicParams(false), at(0, 0, 0), 0.0f);
    CHECK_EQ(ribbon.drawnEdges(), 0); // hidden from the start: nothing written
    ribbon.update(basicParams(), at(0, 0, 0), 0.25f);
    REQUIRE_EQ(ribbon.drawnEdges(), 2);
    ribbon.update(basicParams(false), at(0, 0, 0), 0.6f);
    CHECK_EQ(ribbon.drawnEdges(), 2); // ages ~0.6 + 0.6 > 1 only on the next step
    ribbon.update(basicParams(false), at(0, 0, 0), 0.6f);
    CHECK_EQ(ribbon.drawnEdges(), 0);
}

TEST_CASE("ribbons: after being hidden the ribbon restarts at the new position, without a streak") {
    RibbonEmitterState ribbon{basicRibbon(10.0f)};
    ribbon.update(basicParams(), at(0, 0, 0), 0.0f);
    ribbon.update(basicParams(false), at(0, 0, 0), 0.25f);
    ribbon.update(basicParams(), at(100, 0, 0), 0.25f);
    const std::size_t tail = ribbon.tail();
    const std::size_t newest = (tail + ribbon.capacity() - 1) % ribbon.capacity();
    // The edge written on reappearing is interpolated between two poses that are both the new position.
    CHECK_EQ(ribbon.vertices()[newest * 2].position.x, doctest::Approx(100.0f));
    CHECK_EQ(ribbon.vertices()[tail * 2].position.x, doctest::Approx(100.0f));
}
