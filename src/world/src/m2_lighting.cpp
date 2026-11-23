#include "ow/world/m2_lighting.hpp"

namespace ow::world {

void sampleM2PointLights(const formats::M2Model& model, const AnimTime& t, std::span<const glm::mat4> bones,
                         float scale, std::vector<GxPointLight>& out) {
    out.clear();
    for (const auto& light : model.lights) {
        if (light.type != 1) { // 0 directional, 1 point (M2Light type, docs/formats/m2.md)
            continue;
        }
        if (!light.visible.empty() && sampleTrack(light.visible, t, model.globalLoops, std::uint8_t{1}) == 0) {
            continue;
        }

        glm::vec3 position(light.position[0], light.position[1], light.position[2]);
        if (light.bone >= 0 && static_cast<std::size_t>(light.bone) < bones.size()) {
            position = glm::vec3(bones[static_cast<std::size_t>(light.bone)] * glm::vec4(position, 1.0f));
        }
        const glm::vec3 color = sampleTrack(light.diffuseColor, t, model.globalLoops, glm::vec3(0.0f)) *
                                sampleTrack(light.diffuseIntensity, t, model.globalLoops, 0.0f);
        out.push_back(GxPointLight{.position = position * scale, .color = color});
    }
}

NearestPointLights nearestPointLights(std::span<const GxPointLight> lights, const glm::vec3& reference) {
    NearestPointLights result;
    std::array<float, 4> distanceSq{};
    for (const auto& light : lights) {
        const glm::vec3 delta = light.position - reference;
        const float d2 = glm::dot(delta, delta);
        std::size_t slot = result.count < result.lights.size() ? result.count++ : result.lights.size();
        if (slot == result.lights.size()) {
            std::size_t worst = 0;
            for (std::size_t i = 1; i < result.lights.size(); ++i) {
                if (distanceSq[i] > distanceSq[worst]) {
                    worst = i;
                }
            }
            if (d2 >= distanceSq[worst]) {
                continue;
            }
            slot = worst;
        }
        std::size_t insert = slot;
        // AddLight shifts while the previous distance is <= the new one: a later equally close light goes first.
        for (std::size_t i = slot; i > 0 && distanceSq[i - 1] >= d2; --i) {
            result.lights[i] = result.lights[i - 1];
            distanceSq[i] = distanceSq[i - 1];
            insert = i - 1;
        }
        result.lights[insert] = light;
        distanceSq[insert] = d2;
    }
    return result;
}

} // namespace ow::world
