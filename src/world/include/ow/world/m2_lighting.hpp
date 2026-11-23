#pragma once

// An M2 model's own lights as the client's CGxLightSet keeps them: animated M2Light records become point lights,
// and only the nearest four reach the shader. docs/re/lighting.md "M2 scene lights (T-0485)".

#include "ow/formats/m2.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/m2_animation.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace ow::world {

// Samples a model's type-1 M2Light records at `t` into point lights, in file order. Bone -1 (or an out-of-range
// bone) leaves the record's position in model space; a valid bone transforms it by that bone's animated matrix.
// The caller supplies the instance scale, matching the client's model transform. `out` is cleared and its capacity
// retained across frames. orig: CM2Model_AnimateBones @ 0x0082F0F0 and FUN_00828A00 @ 0x00828A00.
void sampleM2PointLights(const formats::M2Model& model, const AnimTime& t, std::span<const glm::mat4> bones,
                         float scale, std::vector<GxPointLight>& out);

// The four closest lights by squared distance, in the client's order (CGxLightSet_AddLight @ 0x00834F60): a full
// list only replaces its farthest on a strict improvement (d2 < worst), but insertion shifts while the previous
// distance is >= d2, so a later equally close light moves ahead of earlier ties. Unused slots are black at origin.
struct NearestPointLights {
    std::array<GxPointLight, 4> lights{};
    std::size_t count = 0;
};

[[nodiscard]] NearestPointLights nearestPointLights(std::span<const GxPointLight> lights, const glm::vec3& reference);

} // namespace ow::world
