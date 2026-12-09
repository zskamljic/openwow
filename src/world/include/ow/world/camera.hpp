#pragma once

// Free camera in WoW world coordinates (x = north, y = west, z = up).
// Rendering is camera-relative: geometry is offset by (origin - camera position) on the
// CPU in double precision, so the GPU only ever sees small coordinates.

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <optional>

namespace ow::world {

// View frustum in camera-relative space. A default-constructed frustum accepts everything.
struct Frustum {
    std::array<glm::vec4, 6> planes{}; // xyz = inward normal, w = distance; left, right, bottom, top, near, far

    static Frustum fromViewProjection(const glm::mat4& viewProj); // Vulkan clip space (depth 0..1)
    [[nodiscard]] bool intersectsSphere(const glm::vec3& centre, float radius) const {
        return std::ranges::all_of(planes,
                                   [&](const glm::vec4& p) { return glm::dot(glm::vec3(p), centre) + p.w >= -radius; });
    }
};

struct Camera {
    glm::dvec3 position{0.0};
    float yaw = 0.0f;   // radians; 0 = facing +x (north), increasing toward +y (west), like WoW orientation
    float pitch = 0.0f; // radians; positive looks up
    float fovY = glm::radians(60.0f);
    float nearPlane = 0.5f;
    float farPlane = 1500.0f;
    // An orthographic view instead of the perspective one: the half width and half height it sees around the
    // camera, looking along forward() with +y up on the screen (the UI's camera-less Model frames look down -z,
    // pitch -pi/2), over view depths nearPlane..farPlane (which may be negative). nullopt: perspective.
    std::optional<glm::vec2> ortho;
    Frustum frustum; // set by World::draw each frame for the current aspect ratio

    [[nodiscard]] glm::vec3 forward() const;
    [[nodiscard]] glm::vec3 right() const;
    // Projection * view with the camera at the origin (Vulkan clip space, depth 0..1, y down).
    [[nodiscard]] glm::mat4 viewProjection(float aspect) const;
};

} // namespace ow::world
