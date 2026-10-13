#include "ow/world/camera.hpp"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

using ow::world::Camera;
using ow::world::Frustum;

TEST_CASE("camera: frustum culling of spheres") {
    Camera camera; // facing +x (north), 60 degree vertical field of view
    const auto f = Frustum::fromViewProjection(camera.viewProjection(16.0f / 9.0f));
    CHECK(f.intersectsSphere({100.0f, 0.0f, 0.0f}, 1.0f));         // straight ahead
    CHECK_FALSE(f.intersectsSphere({-100.0f, 0.0f, 0.0f}, 1.0f));  // behind
    CHECK(f.intersectsSphere({-100.0f, 0.0f, 0.0f}, 150.0f));      // behind, but big enough to reach in
    CHECK_FALSE(f.intersectsSphere({100.0f, 300.0f, 0.0f}, 1.0f)); // far to the left (+y)
    CHECK_FALSE(f.intersectsSphere({2000.0f, 0.0f, 0.0f}, 1.0f));  // past the far plane
    CHECK_FALSE(f.intersectsSphere({0.1f, 0.0f, 0.0f}, 0.05f));    // before the near plane
    CHECK(Frustum{}.intersectsSphere({-1e6f, 0.0f, 0.0f}, 0.0f));  // default accepts everything
}
