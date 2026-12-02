// The client's own track evaluator against ours (T-0549). The expected bits are what the original's samplers and
// mixers returned on these inputs, called on its main thread (x87 control word 0x027F) by the hook's
// OW_TRACE_ANIM_EVAL oracle: hook/dll/hooks/anim_eval.cpp holds the same inputs and the addresses
// (0x00828680, 0x0082B460, 0x00982460, 0x00982570). Recipe: docs/re/m2-animation.md "Live oracle".
#include "ow/formats/m2.hpp"
#include "ow/world/m2_animation.hpp"

#include <doctest/doctest.h>

#include <glm/gtc/quaternion.hpp>

#include <array>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <span>

using namespace ow::formats;
using ow::world::AnimTime;
using ow::world::sampleTrack;

namespace {

using Bits4 = std::array<std::uint32_t, 4>;
using Bits3 = std::array<std::uint32_t, 3>;

// The client's results, in the order of the inputs below (log lines "animeval main ...").
// clang-format off
constexpr auto kQuatStep = std::to_array<Bits4>({
    {0x37800000, 0x37800000, 0x37800000, 0x3f800000},
    {0x37800000, 0x37800000, 0x37800000, 0x3f800000},
    {0x37800000, 0x37800000, 0x37800000, 0x3f800000},
    {0x37800000, 0x37800000, 0x37800000, 0x3f800000},
    {0x3e6204e2, 0xbdacf8ad, 0xbec77ec8, 0x3f54c1d5},
    {0x3e6204e2, 0xbdacf8ad, 0xbec77ec8, 0x3f54c1d5},
    {0x3e6204e2, 0xbdacf8ad, 0xbec77ec8, 0x3f54c1d5},
    {0x3e6204e2, 0xbdacf8ad, 0xbec77ec8, 0x3f54c1d5},
    {0xbf31dfb2, 0x3f06a187, 0x37800000, 0xbf58efd9},
    {0x3f800000, 0xbf800000, 0x37800000, 0x37800000},
    {0x3f800000, 0xbf800000, 0x37800000, 0x37800000},
    {0x37800000, 0xbec77ec8, 0x3ebf22bf, 0x3e6204e2},
    {0x37800000, 0xbec77ec8, 0x3ebf22bf, 0x3e6204e2},
    {0x37800000, 0x37800000, 0x37800000, 0x3f800000},
    {0x3f800000, 0xbf800000, 0x37800000, 0x37800000},
    {0xbec77ec8, 0x3e6204e2, 0xbdacf8ad, 0x3f06a187},
    {0xbec77ec8, 0x3e6204e2, 0xbdacf8ad, 0x3f06a187},
    {0x3e6204e2, 0xbdacf8ad, 0xbec77ec8, 0x3f54c1d5},
});
constexpr auto kQuatLinear = std::to_array<Bits4>({
    {0x377fe836, 0x377fe836, 0x377fe836, 0x3f7fe836},
    {0x3a14a7ad, 0xb94d7607, 0xba7b62b1, 0x3f7fe9f5},
    {0x3def844e, 0xbd374160, 0xbe5362d8, 0x3f785bbe},
    {0x3e6dd787, 0xbdb604ec, 0xbed1ee39, 0x3f608fb7},
    {0x3e6e64ab, 0xbdb670f8, 0xbed26ad2, 0x3f6067bf},
    {0x3e6d8b04, 0xbdb4d9f0, 0xbed2c647, 0x3f606754},
    {0xbf14da28, 0x3f0a9987, 0xbef4a8ee, 0xbca40a02},
    {0xbf050acc, 0x3ec97313, 0xb9f93b6d, 0xbf22147c},
    {0x3f24a35f, 0xbf340b42, 0x379f9b05, 0xbe9a90e2},
    {0x3eef2a7c, 0xbeef2a7c, 0x36ef2a7c, 0x36ef2a7c},
    {0x3ab01dc3, 0xbf2b0c73, 0x3f238ed7, 0x3ec16881},
    {0x37db4198, 0xbf2adc93, 0x3f23b3b3, 0x3ec19417},
    {0x37db4198, 0xbf2adc93, 0x3f23b3b3, 0x3ec19417},
    {0x3d6a5fd4, 0xbcb33b33, 0xbdcecd84, 0x3f7e3353},
    {0x3efc46db, 0xbf4cc55b, 0x3e96af55, 0x3e32305b},
    {0xbf0f5f0b, 0x3ea26ee3, 0xbdf89e65, 0x3f4182b0},
    {0xbf0f5f0b, 0x3ea26ee3, 0xbdf89e65, 0x3f4182b0},
    {0xbf14da28, 0x3f0a9987, 0xbef4a8ee, 0xbca40a02},
});
constexpr auto kQuatFade = std::to_array<Bits4>({
    {0xbf123a74, 0x3f237f4d, 0xbede9cc2, 0xbd8cfd7c},
    {0xbf090dac, 0x3f3e39ec, 0xbeb8a703, 0xbe063080},
    {0x3f21d1c0, 0xbf094242, 0x3d82a33c, 0xbf0e4463},
    {0x3ea6a6b3, 0xbe0e5611, 0xb7c5d7bf, 0x3f6f80fa},
    {0x3a4b6a3b, 0xbf2a316e, 0x3f22a6fd, 0x3ec766b0},
});
constexpr auto kQuatGlobal = std::to_array<Bits4>({
    {0xbe629690, 0x3cdf80d1, 0x37dcd1ba, 0xbf7923f8},
});
constexpr auto kSplineLinear = std::to_array<Bits3>({
    {0x3f800000, 0x40000000, 0x40400000},
    {0x3e800000, 0x40300000, 0x40180000},
    {0xbf000000, 0x40600000, 0x3fe00000},
    {0xbfff9db2, 0x409fe76d, 0x3f00a3d6},
    {0xc0000000, 0x40a00000, 0x3f000000},
    {0xbffef9db, 0x409fced9, 0x3f0147ae},
    {0x40666666, 0x3f4ccccc, 0x40800000},
    {0x411fdf3b, 0xc07f9db2, 0x40ffd70a},
    {0x41200000, 0xc0800000, 0x41000000},
    {0x41200000, 0xc0800000, 0x41000000},
});
constexpr auto kSplineFadeLinear = std::to_array<Bits3>({
    {0x3fcb851f, 0x3ffc28f6, 0x4041999a},
});
constexpr auto kSplineBezier = std::to_array<Bits3>({
    {0x3f800000, 0x40000000, 0x40400000},
    {0x40200000, 0x3f6c0000, 0x3ffd0000},
    {0x40200000, 0x3fd00000, 0x3f500000},
    {0xbffe14e1, 0x409fcecd, 0x3efdb3f4},
    {0xc0000000, 0x40a00000, 0x3f000000},
    {0xc00082d5, 0x409fced6, 0x3f0352d0},
    {0xbfa9fbe7, 0x3ee7324a, 0x4070de18},
    {0x411fb648, 0xc07fbe6b, 0x40ff812e},
    {0x41200000, 0xc0800000, 0x41000000},
    {0x41200000, 0xc0800000, 0x41000000},
});
constexpr auto kSplineFadeBezier = std::to_array<Bits3>({
    {0x3f780347, 0x3f3bd6db, 0x402c3f3d},
});
constexpr auto kSplineHermite = std::to_array<Bits3>({
    {0x3f800000, 0x40000000, 0x40400000},
    {0x3f740000, 0x400c0000, 0x403c0000},
    {0xbec00000, 0x40400000, 0x40080000},
    {0xc00030d7, 0x409fe764, 0x3f004207},
    {0xc0000000, 0x40a00000, 0x3f000000},
    {0xc0004132, 0x40a00ad1, 0x3f013213},
    {0x401f403f, 0x3fb93af0, 0x4098d291},
    {0x411ffd32, 0xc07fe9f9, 0x40fffe94},
    {0x41200000, 0xc0800000, 0x41000000},
    {0x41200000, 0xc0800000, 0x41000000},
});
constexpr auto kSplineFadeHermite = std::to_array<Bits3>({
    {0x3fc899cc, 0x3ff21793, 0x406b0eda},
});
constexpr auto kNormalize = std::to_array<Bits4>({
    {0x00000000, 0x00000000, 0x00000000, 0x3f7fe836},
    {0x3e9da24c, 0x3e522dbb, 0x3dd22dbb, 0x3f6c7371},
    {0x3f25359c, 0x3f25359c, 0x3e042ae3, 0x3ec64055},
    {0x3e3a2eec, 0x3eba2eec, 0x3f0ba331, 0x3f3a2eec},
    {0x3eeb1bff, 0x3eeb1bff, 0x3eeb1bff, 0x3eeb1bff},
});
constexpr auto kSlerp = std::to_array<Bits4>({
    {0x3e2406d1, 0x00000000, 0x00000000, 0x3f7cb1c4},
    {0x00000000, 0x00000000, 0xbea1e89b, 0x3f72dce9},
    {0x3dccccc5, 0x3e4cccc5, 0x3e999994, 0x3f6d6790},
});
// clang-format on

constexpr auto kQuatTimes = std::to_array<std::uint32_t>({0, 400, 1000, 1700, 3000});
constexpr auto kQuatKeys = std::to_array<std::array<std::uint16_t, 4>>({
    {32768, 32768, 32768, 65535},
    {40000, 30000, 20000, 60000},
    {10000, 50000, 32768, 5000},
    {65535, 0, 32768, 32768},
    {32768, 20000, 45000, 40000},
});
constexpr std::array<std::uint16_t, 4> kQuatKey1 = {20000, 40000, 30000, 50000};
// (sequence, time) in this order: the key cache carries over between calls as in the client.
constexpr auto kQuatSamples = std::to_array<std::array<std::uint32_t, 2>>({
    {0, 0},
    {0, 1},
    {0, 200},
    {0, 399},
    {0, 400},
    {0, 401},
    {0, 700},
    {0, 999},
    {0, 1500},
    {0, 1700},
    {0, 2999},
    {0, 3000},
    {0, 5000},
    {0, 100},
    {0, 2500},
    {1, 0},
    {1, 50},
    {5, 700},
});
struct Fade {
    std::uint32_t seq, time, sourceSeq, sourceTime;
    float weight;
};
constexpr auto kQuatFades = std::to_array<Fade>({
    {.seq = 0, .time = 700, .sourceSeq = 0, .sourceTime = 2500, .weight = 0.3f},
    {.seq = 0, .time = 700, .sourceSeq = 0, .sourceTime = 2500, .weight = 0.7f},
    {.seq = 0, .time = 1500, .sourceSeq = 1, .sourceTime = 0, .weight = 0.5f},
    {.seq = 0, .time = 200, .sourceSeq = 0, .sourceTime = 1200, .weight = 1.0f},
    {.seq = 0, .time = 3000, .sourceSeq = 0, .sourceTime = 100, .weight = 0.01f},
});
constexpr auto kSplineTimes = std::to_array<std::uint32_t>({0, 1000, 2500});
// value, in-tangent, out-tangent per key.
constexpr auto kSplineKeys = std::to_array<std::array<float, 9>>({
    {1, 2, 3, 0, 0, 0, 4, -1, 2},
    {-2, 5, 0.5f, 3, 3, -1, -6, 2, 7},
    {10, -4, 8, 1, -2, 0.25f, 0, 0, 0},
});
constexpr auto kSplineSampleTimes =
    std::to_array<std::uint32_t>({0, 250, 500, 999, 1000, 1001, 1700, 2499, 2500, 3000});
constexpr Fade kSplineFade = {.seq = 0, .time = 250, .sourceSeq = 0, .sourceTime = 1700, .weight = 0.4f};
constexpr auto kNormalizeInputs = std::to_array<std::array<float, 4>>({
    {0, 0, 0, 1},
    {0.3f, 0.2f, 0.1f, 0.9f},
    {0.5f, 0.5f, 0.1f, 0.3f},
    {0.1f, 0.2f, 0.3f, 0.4f},
    {0.6f, 0.6f, 0.6f, 0.6f},
});
// a (x, y, z, w), b, t.
constexpr auto kSlerpInputs = std::to_array<std::array<float, 9>>({
    {0, 0, 0, 1, 0.6f, 0, 0, 0.8f, 0.25f},
    {0, 0, 0, 1, 0, 0, 0.6f, -0.8f, 0.5f},
    {0.1f, 0.2f, 0.3f, 0.927362f, 0.1f, 0.2f, 0.3f, 0.927362f, 0.4f},
});

// The parser's decode of a compressed component (src/formats/src/m2.cpp decompress, orig 0x00828680).
float component(std::uint16_t u) {
    constexpr double kScale = std::bit_cast<float>(0x38000080u);
    return static_cast<float>((static_cast<double>(u) * kScale) - 1.0);
}
M2Quat quat(const std::array<std::uint16_t, 4>& k) {
    return {component(k[0]), component(k[1]), component(k[2]), component(k[3])};
}

M2Track<M2Quat> quatTrack(std::uint16_t interpolation, std::int16_t globalSequence = -1) {
    M2Track<M2Quat> t;
    t.interpolation = interpolation;
    t.globalSequence = globalSequence;
    t.sequences.resize(2);
    for (std::size_t i = 0; i < std::size(kQuatTimes); ++i) {
        t.sequences[0].times.push_back(kQuatTimes[i]);
        t.sequences[0].values.push_back(quat(kQuatKeys[i]));
    }
    t.sequences[1] = {.times = {0}, .values = {quat(kQuatKey1)}};
    return t;
}

M2Track<M2Vec3> splineTrack(std::uint16_t interpolation) {
    M2Track<M2Vec3> t;
    t.interpolation = interpolation;
    t.sequences.resize(1);
    auto& keys = t.sequences[0];
    for (std::size_t i = 0; i < std::size(kSplineTimes); ++i) {
        const auto& k = kSplineKeys[i];
        keys.times.push_back(kSplineTimes[i]);
        keys.values.push_back({k[0], k[1], k[2]});
        keys.inTangents.push_back({k[3], k[4], k[5]});
        keys.outTangents.push_back({k[6], k[7], k[8]});
    }
    return t;
}

// Distance in units in the last place (same-sign floats; 0 and -0 alike).
std::uint32_t ulps(float ours, std::uint32_t client) {
    const auto a = std::bit_cast<std::int32_t>(ours);
    const auto b = static_cast<std::int32_t>(client);
    const auto key = [](std::int32_t v) { return v < 0 ? std::int32_t{INT32_MIN} - v : v; };
    return static_cast<std::uint32_t>(std::abs(static_cast<std::int64_t>(key(a)) - key(b)));
}

template <std::size_t N>
std::uint32_t worst(const std::array<float, N>& ours, const std::array<std::uint32_t, N>& client) {
    std::uint32_t w = 0;
    for (std::size_t i = 0; i < N; ++i) {
        w = std::max(w, ulps(ours[i], client[i]));
    }
    return w;
}
std::array<float, 4> xyzw(const glm::quat& q) { return {q.x, q.y, q.z, q.w}; }
std::array<float, 3> xyz(const glm::vec3& v) { return {v.x, v.y, v.z}; }

constexpr glm::quat kIdentity(1.0f, 0.0f, 0.0f, 0.0f);

} // namespace

TEST_CASE("m2: compressed quaternion tracks match the client's sampler (0x00828680)") {
    for (std::uint16_t interpolation : {std::uint16_t{0}, std::uint16_t{1}}) {
        const auto track = quatTrack(interpolation);
        const auto& expected = interpolation == 0 ? kQuatStep : kQuatLinear;
        for (std::size_t i = 0; i < std::size(kQuatSamples); ++i) {
            const AnimTime t{.sequence = kQuatSamples[i][0], .time = kQuatSamples[i][1]};
            CAPTURE(interpolation);
            CAPTURE(t.sequence);
            CAPTURE(t.time);
            CHECK(worst(xyzw(sampleTrack(track, t, {}, kIdentity)), expected[i]) == 0);
        }
    }
    // A global-sequence track reads the model's clock (1234 ms) whatever the sequence.
    const std::array<std::uint32_t, 1> loops = {10000};
    const AnimTime global{.sequence = 1, .time = 99, .global = 1234};
    auto globalTrack = quatTrack(1, 0);
    globalTrack.sequences.resize(1); // as the data: one sub-array (the hook's comment says why)
    CHECK(worst(xyzw(sampleTrack(globalTrack, global, loops, kIdentity)), kQuatGlobal[0]) == 0);
}

TEST_CASE("m2: a rotation cross-fade matches the client's Quaternion_Slerp (0x00982460)") {
    // Cases 0-1 fade within sequence 0, 2 toward another sequence, 3 by the full weight, 4 barely.
    const auto track = quatTrack(1);
    for (std::size_t i = 0; i < std::size(kQuatFades); ++i) {
        const Fade& f = kQuatFades[i];
        CAPTURE(i);
        // As computeBoneMatrices blends: slerp from the current pose toward the source by the weight.
        const glm::quat current = sampleTrack(track, {.sequence = f.seq, .time = f.time}, {}, kIdentity);
        const glm::quat source = sampleTrack(track, {.sequence = f.sourceSeq, .time = f.sourceTime}, {}, kIdentity);
        CHECK(worst(xyzw(ow::world::slerp(current, source, f.weight)), kQuatFade[i]) == 0);
    }
    for (std::size_t i = 0; i < std::size(kSlerpInputs); ++i) {
        const auto& in = kSlerpInputs[i];
        const glm::quat a(in[3], in[0], in[1], in[2]);
        const glm::quat b(in[7], in[4], in[5], in[6]);
        CAPTURE(i);
        CHECK(worst(xyzw(ow::world::slerp(a, b, in[8])), kSlerp[i]) == 0);
    }
}

TEST_CASE("m2: the approximate normalize matches the client's (0x00982570)") {
    for (std::size_t i = 0; i < std::size(kNormalizeInputs); ++i) {
        const auto& in = kNormalizeInputs[i];
        // A linear track's lone key goes through the lerp with factor 0 and then the normalize.
        M2Track<M2Quat> lone;
        lone.interpolation = 1;
        lone.sequences = {{.times = {0}, .values = {M2Quat{in[0], in[1], in[2], in[3]}}}};
        CAPTURE(i);
        CHECK(worst(xyzw(sampleTrack(lone, {}, {}, kIdentity)), kNormalize[i]) == 0);
    }
}

TEST_CASE("m2: camera spline tracks match the client's sampler (0x0082B460)") {
    const std::array expected = {&kSplineLinear, &kSplineBezier, &kSplineHermite};
    const std::array fades = {kSplineFadeLinear[0], kSplineFadeBezier[0], kSplineFadeHermite[0]};
    for (std::uint16_t interpolation = 1; interpolation <= 3; ++interpolation) {
        const auto track = splineTrack(interpolation);
        for (std::size_t i = 0; i < std::size(kSplineSampleTimes); ++i) {
            const AnimTime t{.sequence = 0, .time = kSplineSampleTimes[i]};
            CAPTURE(interpolation);
            CAPTURE(t.time);
            CHECK(worst(xyz(sampleTrack(track, t, {}, glm::vec3(0.0f))), (*expected[interpolation - 1])[i]) == 0);
        }
        const glm::vec3 current = sampleTrack(track, {.time = kSplineFade.time}, {}, glm::vec3(0.0f));
        const glm::vec3 source = sampleTrack(track, {.time = kSplineFade.sourceTime}, {}, glm::vec3(0.0f));
        // The client fades toward the source while it is still a double on the x87 stack; ours is rounded to a
        // float first, so the fade may land 1 ulp away (it does once here, Bezier y). Cameras do not cross-fade
        // in openwow; bone translation and scale fade the same way.
        const glm::vec3 faded = current + ((source - current) * kSplineFade.weight);
        CAPTURE(interpolation);
        CHECK(worst(xyz(faded), fades[interpolation - 1]) <= 1);
    }
}
