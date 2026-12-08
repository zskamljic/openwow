#pragma once

// CPU side of M2 animation: track sampling, bone matrices, colour/transparency/texture transforms.
// Original counterpart: CM2Model's per-frame animate step (bone matrices are uploaded per model).
// docs/formats/m2.md "Animation".

#include "ow/formats/m2.hpp"
#include "ow/world/camera.hpp"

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
// Byte tracks (emitter on/off): the earlier key holds until the next.
std::uint8_t sampleTrack(const formats::M2Track<std::uint8_t>& track, const AnimTime& t,
                         std::span<const std::uint32_t> globalLoops, std::uint8_t fallback);

// An emitter or ribbon track keyed for fewer sequences than the one playing reads its first sequence's: many models
// key their emitters for sequence 0 only (the imp's flames, Creature\Imp\Imp.m2, keyed for its Walk only, burn in
// its Stand in the original's character screen). orig: the emitter update 0x008309C0 and the ribbon loop of
// CM2Model_RegisterLights 0x00828A00 copy a parameter from the animated values only for a track with more than one
// sequence (or one, under a condition on the model's +0x90 not read yet); otherwise the emitter keeps the value it
// has. openwow takes the first sequence's value instead of keeping one: the same while that is the only keyed
// sequence, which is the case seen.
template <typename T, typename R>
R sampleTrackOrFirstSequence(const formats::M2Track<T>& track, AnimTime t, std::span<const std::uint32_t> loops,
                             R fallback) {
    if (track.globalSequence < 0 && t.sequence >= track.sequences.size() && !track.sequences.empty()) {
        t.sequence = 0;
    }
    return sampleTrack(track, t, loops, fallback);
}

// The client's quaternion slerp (Quaternion_Slerp 0x00982460): shortest arc, `a` when the two are within
// 2^-21 of parallel. Used for the cross-fade of bone rotations.
glm::quat slerp(const glm::quat& a, const glm::quat& b, float t);

// True if any bone has keys for `sequence` (or a global sequence) or is a billboard.
bool hasAnimatedBones(const formats::M2Model& model, std::size_t sequence);
bool hasBillboards(const formats::M2Model& model);

// A second pose mixed into the first while sequences cross-fade: `weight` of `from` (1 = only `from`).
struct AnimBlend {
    AnimTime from;
    float weight = 0.0f;
};

// A rotation the game puts on one bone on top of its animation (a unit's spine and head twist):
// applied at the pivot after the animated rotation and scale, in the parent's space. orig: the
// override matrix CM2Model keeps per bone (+0x88, on while flag 0x80 at +0x8C), set by 0x008272F0
// and applied by the bone update 0x0082F0F0 (0x004C2370: local = local * override, row vectors).
struct BoneRotation {
    std::size_t bone = 0;
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
};

// A second animation on one bone and everything under it (a unit's upper body under its SpineLow key bone, an arm
// under its shoulder; UnitAnimator::playLayer): those bones take `time` instead of the model's animation, without its
// cross-fade. With layers inside layers a bone takes its nearest root's.
struct BoneLayer {
    AnimTime time;
    std::size_t root = 0;
};

// Model-space bone matrices; `out` must hold model.bones.size() entries. `cameraToModel`
// (columns: towards the camera, camera left, camera up, in model space) orients billboard bones;
// without it they keep their animated orientation. With `blend`, each bone's local translation,
// rotation and scale are interpolated between the two poses before the hierarchy is applied.
void computeBoneMatrices(const formats::M2Model& model, const AnimTime& time, std::span<glm::mat4> out,
                         const glm::mat3* cameraToModel = nullptr, const AnimBlend* fade = nullptr,
                         std::span<const BoneRotation> extra = {}, std::span<const BoneLayer> layers = {});

// Texture coordinate transform (applied to (u, v, 0, 1)).
glm::mat4 textureMatrix(const formats::M2TextureTransform& transform, const AnimTime& t,
                        std::span<const std::uint32_t> globalLoops);

// The view through an M2 camera at time `t` (Model:SetCamera on the glue screens; orig: 0x004BECF0): the eye
// at its position base plus track, looking at its target base plus track, in model space. `fov` is diagonal,
// so the vertical one is fov / sqrt(1 + aspect^2) for the frame's `aspect` (Matrix_PerspectiveDiagonal
// 0x006BFE00). The roll track is not applied: our camera has none, and the glue backgrounds roll 0 or 2 pi.
Camera m2CameraView(const formats::M2Camera& camera, const AnimTime& t, std::span<const std::uint32_t> globalLoops,
                    float aspect);

} // namespace ow::world
