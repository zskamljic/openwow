#include "ow/world/shadow_bias.hpp"

#include <doctest/doctest.h>

using namespace ow::world;

TEST_CASE("shadow bias: the client's per-cascade depth offsets") {
    // FUN_007BAC10 @ 0x007BAC10, disassembly 0x007BAF4E..0x007BAFC0: matrix+0x38 is set to
    // base - (distance * 0.2 + (pcf ? 0.5 : 0)). Distances are the floats at 0x00A4040C (2.0),
    // 0x009E8D2C (4.0) and 0x009E2EC8 (8.0), the scalar 0.2 is at 0x009E8D84 and the half-texel
    // 0.5 is at 0x009E2EC4. The PCF term is gated by *0x00D43014 (hwPCF callback 0x0078E070).
    CHECK(shadowDepthBias(0, false) == doctest::Approx(0.4F).epsilon(1e-6));
    CHECK(shadowDepthBias(1, false) == doctest::Approx(0.8F).epsilon(1e-6));
    CHECK(shadowDepthBias(2, false) == doctest::Approx(1.6F).epsilon(1e-6));
    CHECK(shadowDepthBias(0, true) == doctest::Approx(0.9F).epsilon(1e-6));
    CHECK(shadowDepthBias(1, true) == doctest::Approx(1.3F).epsilon(1e-6));
    CHECK(shadowDepthBias(2, true) == doctest::Approx(2.1F).epsilon(1e-6));

    // The client's dispatch has no case past 2: it falls through to the 2.0 distance.
    CHECK(shadowDepthBias(3, false) == shadowDepthBias(0, false));
    CHECK(shadowDepthBias(3, true) == shadowDepthBias(0, true));
}
