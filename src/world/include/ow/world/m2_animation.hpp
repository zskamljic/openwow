#pragma once

// CPU side of M2 animation: track sampling, bone matrices, colour/transparency/texture transforms.
// Original counterpart: CM2Model's per-frame animate step (bone matrices are uploaded per model).
// docs/formats/m2.md "Animation".

#include "ow/formats/m2.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <span>

namespace ow::world {

// Where in its animation a model is: sequence index (data sequence, aliases resolved), time within
// it, and the global clock that drives global-sequence tracks. All times in ms.
struct AnimTime {
    std::size_t sequence = 0;
    std::uint32_t time = 0;
    std::uint64_t global = 0;
};

glm::vec3 sampleTrack(const formats::M2Track<formats::M2Vec3>& track, const AnimTime& t,
                      std::span<const std::uint32_t> globalLoops, glm::vec3 fallback);
glm::quat sampleTrack(const formats::M2Track<formats::M2Quat>& track, const AnimTime& t,
                      std::span<const std::uint32_t> globalLoops, glm::quat fallback);
float sampleTrack(const formats::M2Track<float>& track, const AnimTime& t, std::span<const std::uint32_t> globalLoops,
                  float fallback);

// True if any bone has keys for `sequence` (or a global sequence) or is a billboard.
bool hasAnimatedBones(const formats::M2Model& model, std::size_t sequence);
bool hasBillboards(const formats::M2Model& model);

// Model-space bone matrices; `out` must hold model.bones.size() entries. `cameraToModel`
// (columns: towards the camera, camera left, camera up, in model space) orients billboard bones;
// without it they keep their animated orientation.
void computeBoneMatrices(const formats::M2Model& model, const AnimTime& t, std::span<glm::mat4> out,
                         const glm::mat3* cameraToModel = nullptr);

// Texture coordinate transform (applied to (u, v, 0, 1)).
glm::mat4 textureMatrix(const formats::M2TextureTransform& transform, const AnimTime& t,
                        std::span<const std::uint32_t> globalLoops);

} // namespace ow::world
