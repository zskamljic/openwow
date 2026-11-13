#include "ow/world/particles.hpp"

#include <doctest/doctest.h>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>

using namespace ow::world;
using ow::formats::M2ParticleEmitter;
using ow::formats::M2Track;

namespace {

// A track with one constant key in sequence 0.
template <typename T> M2Track<T> constant(T v) {
    M2Track<T> t;
    t.sequences.push_back({{0}, {v}});
    return t;
}

M2ParticleEmitter fountain() {
    M2ParticleEmitter e;
    e.emitterType = 1; // plane
    e.flags = 0x20000; // head quads
    e.speed = constant(0.0f);
    e.lifespan = constant(100.0f);
    e.emissionRate = constant(10.0f);
    return e;
}

const AnimTime kTime{};

} // namespace

TEST_CASE("particles: the emission rate over time") {
    const auto e = fountain();
    ParticleEmitterState s;
    const auto params = sampleEmitter(e, kTime, {});
    for (int i = 0; i < 100; ++i) {
        s.update(e, params, glm::mat4(1.0f), 0.1f, 0.0f);
    }
    // 10 per second for 10 s; the accumulator may run one ahead.
    CHECK(s.particles().size() >= 99);
    CHECK(s.particles().size() <= 101);
}

// Creature\\Imp\\Imp.m2 keys its flames' tracks for sequence 0 (Walk) only and stands in sequence 1; the original's
// imp burns standing (the character screen, T-0405): a track without keys for the sequence reads sequence 0's.
TEST_CASE("particles: an emitter track keyed for sequence 0 only applies to every sequence") {
    const auto e = fountain();
    const auto standing = sampleEmitter(e, AnimTime{.sequence = 1, .time = 300, .global = 0}, {});
    CHECK(standing.rate == doctest::Approx(10.0f));
    CHECK(standing.lifespan == doctest::Approx(100.0f));

    auto two = fountain(); // keyed in two sequences: the playing one's own keys
    two.emissionRate.sequences.push_back({.times = {0}, .values = {4.0f}});
    CHECK(sampleEmitter(two, AnimTime{.sequence = 1, .time = 0, .global = 0}, {}).rate == doctest::Approx(4.0f));
}

TEST_CASE("particles: emission stops with file flag 0x8000 and when the track says off") {
    auto e = fountain();
    e.flags |= 0x8000;
    ParticleEmitterState s;
    s.update(e, sampleEmitter(e, kTime, {}), glm::mat4(1.0f), 1.0f, 0.0f);
    CHECK(s.particles().empty());

    auto f = fountain();
    f.enabled = constant<std::uint8_t>(0);
    ParticleEmitterState t;
    t.update(f, sampleEmitter(f, kTime, {}), glm::mat4(1.0f), 1.0f, 0.0f);
    CHECK(t.particles().empty());
}

TEST_CASE("particles: they die at the end of their life") {
    auto e = fountain();
    e.lifespan = constant(0.5f);
    ParticleEmitterState s;
    const auto params = sampleEmitter(e, kTime, {});
    for (int i = 0; i < 20; ++i) {
        s.update(e, params, glm::mat4(1.0f), 0.1f, 0.0f);
    }
    for (const auto& p : s.particles()) {
        CHECK(p.age < p.life);
    }
    CHECK(s.particles().size() <= 6); // 10/s alive for 0.5 s
}

TEST_CASE("particles: gravity is integrated exactly") {
    auto e = fountain();
    e.emissionRate = constant(1.0f);
    e.gravity = constant(10.0f);
    ParticleEmitterState s;
    const auto params = sampleEmitter(e, kTime, {});
    s.update(e, params, glm::mat4(1.0f), 0.05f, 0.0f); // the first particle
    REQUIRE(s.particles().size() == 1);
    const float age0 = s.particles()[0].age;
    e.emissionRate = constant(0.0f);
    const auto quiet = sampleEmitter(e, kTime, {});
    s.update(e, quiet, glm::mat4(1.0f), 0.95f, 0.0f); // several sub-steps of <= 0.1 s
    REQUIRE(s.particles().size() == 1);
    const auto& p = s.particles()[0];
    // It spawned with a random age a0 inside the first step and has been moved for (age - a0)
    // seconds; the sub-steps integrate gravity exactly: z = -g T^2 / 2, vz = -g T.
    const float simulated = p.age - (age0 - 0.05f);
    CHECK(p.position.z == doctest::Approx(-0.5f * 10.0f * simulated * simulated).epsilon(1e-4));
    CHECK(p.velocity.z == doctest::Approx(-10.0f * simulated).epsilon(1e-4));
}

TEST_CASE("particles: a plane emitter with no vertical range shoots straight up") {
    auto e = fountain();
    e.speed = constant(5.0f);
    e.verticalRange = constant(0.0f);
    e.horizontalRange = constant(6.28f);
    ParticleEmitterState s;
    s.update(e, sampleEmitter(e, kTime, {}), glm::mat4(1.0f), 1.0f, 0.0f);
    REQUIRE_FALSE(s.particles().empty());
    for (const auto& p : s.particles()) {
        CHECK(p.velocity.x == doctest::Approx(0.0f).epsilon(1e-4));
        CHECK(p.velocity.y == doctest::Approx(0.0f).epsilon(1e-4));
        CHECK(p.velocity.z == doctest::Approx(5.0f));
    }
}

TEST_CASE("particles: distant emitters thin out to a quarter") {
    const auto e = fountain();
    const auto params = sampleEmitter(e, kTime, {});
    ParticleEmitterState near;
    ParticleEmitterState far;
    for (int i = 0; i < 100; ++i) {
        near.update(e, params, glm::mat4(1.0f), 0.1f, 10.0f);
        far.update(e, params, glm::mat4(1.0f), 0.1f, 500.0f);
    }
    CHECK(far.particles().size() == doctest::Approx(near.particles().size() / 4.0).epsilon(0.1));
}

TEST_CASE("particles: life curves interpolate linearly over the particle's life") {
    auto e = fountain();
    e.color = {.times = {0.0f, 0.5f, 1.0f}, .values = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}}};
    e.alpha = {.times = {0.0f, 1.0f}, .values = {1.0f, 0.0f}};
    e.scale = {.times = {0.0f, 1.0f}, .values = {{1.0f, 1.0f}, {3.0f, 3.0f}}};
    e.headCell = {.times = {0.0f, 1.0f}, .values = {0, 16}};
    Particle p;
    p.life = 2.0f;
    p.age = 0.5f; // a quarter of its life
    const auto look = particleLook(e, p);
    CHECK(look.color.r == doctest::Approx(0.5f));
    CHECK(look.color.g == doctest::Approx(0.5f));
    CHECK(look.color.b == doctest::Approx(0.0f));
    CHECK(look.color.a == doctest::Approx(0.75f));
    CHECK(look.size.x == doctest::Approx(1.5f));
    CHECK(look.headCell == 4);
}

TEST_CASE("particles: file flag 0x20 scales the size with the model") {
    auto e = fountain();
    e.scale = {.times = {0.0f}, .values = {{2.0f, 2.0f}}};
    Particle const p;
    CHECK(particleLook(e, p, 1.5f).size.x == doctest::Approx(2.0f));
    e.flags |= 0x20;
    CHECK(particleLook(e, p, 1.5f).size.x == doctest::Approx(3.0f));
}

TEST_CASE("particles: a particle colour packs as bytes, red lowest, channels clamped to 0..1") {
    CHECK(detail::packColor({1.0f, 1.0f, 1.0f, 1.0f}) == 0xFFFFFFFFu);
    CHECK(detail::packColor({0.0f, 0.0f, 0.0f, 0.0f}) == 0u);
    CHECK(detail::packColor({1.0f, 0.0f, 0.0f, 0.5f}) == 0x800000FFu); // 0.5 rounds to 128
    CHECK(detail::packColor({0.25f, 0.75f, 0.5f, 0.0f}) == 0x0080BF40u);
    CHECK(detail::packColor({-1.0f, 2.0f, 0.5f, 1.0f}) == 0xFF80FF00u); // out of range clamps: r 0, g 255
}

TEST_CASE("particles: head quads face the camera, or lie in particle space's XY plane with file flag 0x1000") {
    // Tradeskill_FishSchool_01's ripple emitter (flags 0x21139, model space) under a school turned 90 degrees
    // about z at twice the size: its quads lie flat on the water, not standing up toward the camera.
    const glm::vec3 right(0.0f, 0.6f, 0.8f);
    const glm::vec3 up(0.0f, -0.8f, 0.6f);
    glm::mat4 toOrigin =
        glm::rotate(glm::scale(glm::mat4(1.0f), glm::vec3(2.0f)), glm::half_pi<float>(), glm::vec3(0.0f, 0.0f, 1.0f));
    toOrigin[3] = glm::vec4(5.0f, 6.0f, 7.0f, 1.0f);

    const auto billboard = detail::headAxes(0x20139, true, toOrigin, 2.0f, right, up);
    CHECK(billboard.right == right);
    CHECK(billboard.up == up);

    const auto flat = detail::headAxes(0x21139, true, toOrigin, 2.0f, right, up);
    CHECK(flat.right.x == doctest::Approx(0.0f));
    CHECK(flat.right.y == doctest::Approx(1.0f)); // the school's x axis, scale removed
    CHECK(flat.right.z == doctest::Approx(0.0f));
    CHECK(flat.up.x == doctest::Approx(-1.0f));
    CHECK(flat.up.y == doctest::Approx(0.0f));
    CHECK(flat.up.z == doctest::Approx(0.0f));

    // World-space particles: the world's own x and y; a zero model scale is not divided by.
    const auto world = detail::headAxes(0x21129, false, toOrigin, 2.0f, right, up);
    CHECK(world.right == glm::vec3(1.0f, 0.0f, 0.0f));
    CHECK(world.up == glm::vec3(0.0f, 1.0f, 0.0f));
    CHECK(detail::headAxes(0x21139, true, glm::mat4(1.0f), 0.0f, right, up).right == glm::vec3(1.0f, 0.0f, 0.0f));
}
