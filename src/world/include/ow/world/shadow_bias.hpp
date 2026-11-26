#pragma once

// The original's real-time shadow map depth bias. With extShadowQuality > 0 it replaces baked MCSH
// terrain shadows; the shadow texture matrix is built per cascade and its depth term is offset by a
// fixed amount. docs/re/lighting.md "Dynamic shadow-map depth bias (T-0108)".

namespace ow::world {

// The amount subtracted from the orthographic shadow matrix's depth term (row 3, col 2), as the
// client does at 0x007BAF4E..0x007BAFC0: distance[cascade] * 0.2 plus a half-texel when hardware
// PCF is enabled. Cascades 0/1/2 use distances 2.0/4.0/8.0; any other index takes the cascade-0
// distance (the client's default arm). orig: FUN_007BAC10 @ 0x007BAC10 (docs/re/lighting.md).
[[nodiscard]] constexpr float shadowDepthBias(unsigned cascade, bool hardwarePcf) noexcept {
    float distance = 2.0F;
    if (cascade == 1) {
        distance = 4.0F;
    } else if (cascade == 2) {
        distance = 8.0F;
    }
    return distance * 0.2F + (hardwarePcf ? 0.5F : 0.0F);
}

} // namespace ow::world
