#include "ow/world/camera.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>

namespace ow::world {

glm::vec3 Camera::forward() const {
    return {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
}

glm::vec3 Camera::right() const {
    // Facing +x with +y to the left (west) means right is -y.
    return {std::sin(yaw), -std::cos(yaw), 0.0f};
}

Frustum Frustum::fromViewProjection(const glm::mat4& viewProj) {
    const auto row = [&](int i) { return glm::vec4(viewProj[0][i], viewProj[1][i], viewProj[2][i], viewProj[3][i]); };
    Frustum f;
    f.planes = {row(3) + row(0), row(3) - row(0), row(3) + row(1), row(3) - row(1), row(2), row(3) - row(2)};
    for (auto& p : f.planes) {
        p /= glm::length(glm::vec3(p));
    }
    return f;
}

glm::mat4 Camera::viewProjection(float aspect) const {
    if (ortho) {
        const glm::mat4 view = glm::lookAtRH(glm::vec3(0.0f), forward(), glm::vec3(0.0f, 1.0f, 0.0f));
        glm::mat4 proj = glm::orthoRH_ZO(-ortho->x, ortho->x, -ortho->y, ortho->y, nearPlane, farPlane);
        proj[1][1] *= -1.0f; // Vulkan's clip space has y pointing down
        return proj * view;
    }
    const glm::mat4 view = glm::lookAtRH(glm::vec3(0.0f), forward(), glm::vec3(0.0f, 0.0f, 1.0f));
    glm::mat4 proj = glm::perspectiveRH_ZO(fovY, aspect, nearPlane, farPlane);
    proj[1][1] *= -1.0f; // Vulkan's clip space has y pointing down
    return proj * view;
}

} // namespace ow::world
