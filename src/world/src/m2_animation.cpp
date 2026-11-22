#include "ow/world/m2_animation.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace ow::world {
namespace {

using formats::M2Track;

glm::vec3 toGlm(const formats::M2Vec3& v) { return {v[0], v[1], v[2]}; }
glm::quat toGlm(const formats::M2Quat& q) { return {q[3], q[0], q[1], q[2]}; }
float toGlm(float v) { return v; }
std::uint8_t toGlm(std::uint8_t v) { return v; }

glm::vec3 mix(const glm::vec3& a, const glm::vec3& b, float f) { return glm::mix(a, b, f); }
glm::quat mix(const glm::quat& a, const glm::quat& b, float f) { return glm::slerp(a, b, f); }
float mix(float a, float b, float f) { return a + (b - a) * f; }
std::uint8_t mix(std::uint8_t a, std::uint8_t /*b*/, float /*f*/) { return a; } // flags: hold the earlier key

// Picks the key list and the time within it: global-sequence tracks run on the global clock modulo
// their loop and keep their keys in the first sub-array; others use the model's sequence.
template <typename T, typename R>
R sample(const M2Track<T>& track, const AnimTime& t, std::span<const std::uint32_t> globalLoops, R fallback) {
    const typename M2Track<T>::Keys* keys = nullptr;
    std::uint32_t time = t.time;
    if (track.globalSequence >= 0) {
        if (track.sequences.empty()) {
            return fallback;
        }
        keys = &track.sequences[0];
        const auto gs = static_cast<std::size_t>(track.globalSequence);
        const std::uint32_t loop = gs < globalLoops.size() ? globalLoops[gs] : 0;
        time = loop > 0 ? static_cast<std::uint32_t>(t.global % loop) : 0;
    } else {
        if (t.sequence >= track.sequences.size()) {
            return fallback;
        }
        keys = &track.sequences[t.sequence];
    }
    const auto& times = keys->times;
    const auto& values = keys->values;
    if (values.empty()) {
        return fallback;
    }
    if (values.size() == 1 || time <= times.front()) {
        return toGlm(values.front());
    }
    if (time >= times.back()) {
        return toGlm(values.back());
    }
    const auto next = static_cast<std::size_t>(std::ranges::upper_bound(times, time) - times.begin());
    const std::size_t prev = next - 1;
    if (track.interpolation == 0) {
        return toGlm(values[prev]);
    }
    const auto span = static_cast<float>(times[next] - times[prev]);
    const float f = span > 0.0f ? static_cast<float>(time - times[prev]) / span : 0.0f;
    // Bezier/hermite keys are interpolated linearly (their tangents are not parsed).
    return mix(toGlm(values[prev]), toGlm(values[next]), f);
}

template <typename T> bool keyed(const M2Track<T>& track, std::size_t sequence) {
    if (track.globalSequence >= 0) {
        return !track.empty();
    }
    return sequence < track.sequences.size() && !track.sequences[sequence].values.empty();
}

constexpr std::uint32_t kSphericalBillboard = 0x8;
constexpr std::uint32_t kCylindricalBillboardZ = 0x40;

// Does anything besides this sequence's own tracks move `bone`? A cross-fade's weight 0 has no effect;
// an override is only relevant for the bone it names (T-0387).
bool blendOrExtra(const AnimBlend* blend, std::span<const BoneRotation> extra, std::size_t bone) {
    if (blend != nullptr && blend->weight > 0.0f) {
        return true;
    }
    return std::ranges::any_of(extra, [bone](const BoneRotation& e) { return e.bone == bone; });
}

// T-0387: a bone with no keys in this sequence has an identity local matrix (the pivot translation
// cancels itself), so its world matrix is its parent's. Avoid track sampling and the matrix chain:
// about 46% of the bones visited at Undercity are like this. A blend with weight > 0, a billboard or
// an override still needs the full path even when this sequence's own tracks are empty.
bool unanimatedBone(const formats::M2Bone& b, const AnimTime& t, const AnimBlend* blend,
                    std::span<const BoneRotation> extra, std::size_t i) {
    if (keyed(b.translation, t.sequence) || keyed(b.rotation, t.sequence) || keyed(b.scale, t.sequence)) {
        return false;
    }
    if (blendOrExtra(blend, extra, i)) {
        return false;
    }
    return (b.flags & (kSphericalBillboard | kCylindricalBillboardZ)) == 0;
}

// The billboard's x axis faces the camera (z kept for cylindrical ones). The parent's rotation is
// cancelled, so the orientation is in model space; its scale is kept.
glm::mat4 billboardMatrix(const glm::mat4& parent, const glm::mat4& local, const glm::vec3& pivot,
                          const glm::vec3& scale, const glm::mat3& cameraToModel, std::uint32_t flags) {
    const glm::vec3 pivotModel = glm::vec3(parent * local * glm::vec4(0, 0, 0, 1));
    glm::mat3 basis = cameraToModel;
    if ((flags & kCylindricalBillboardZ) != 0) {
        glm::vec3 x = basis[0];
        x.z = 0.0f;
        x = glm::length(x) > 1e-5f ? glm::normalize(x) : glm::vec3(1, 0, 0);
        basis = glm::mat3(x, glm::vec3(-x.y, x.x, 0.0f), glm::vec3(0, 0, 1));
    }
    const glm::mat3 p(parent);
    const glm::vec3 parentScale(glm::length(p[0]), glm::length(p[1]), glm::length(p[2]));
    glm::mat4 m(basis * glm::mat3(glm::scale(glm::mat4(1.0f), parentScale * scale)));
    m[3] = glm::vec4(pivotModel, 1.0f);
    return glm::translate(m, -pivot);
}

} // namespace

glm::vec3 sampleTrack(const M2Track<formats::M2Vec3>& track, const AnimTime& t, std::span<const std::uint32_t> loops,
                      glm::vec3 fallback) {
    return sample(track, t, loops, fallback);
}

glm::quat sampleTrack(const M2Track<formats::M2Quat>& track, const AnimTime& t, std::span<const std::uint32_t> loops,
                      glm::quat fallback) {
    return glm::normalize(sample(track, t, loops, fallback));
}

float sampleTrack(const M2Track<float>& track, const AnimTime& t, std::span<const std::uint32_t> loops,
                  float fallback) {
    return sample(track, t, loops, fallback);
}

std::uint8_t sampleTrack(const M2Track<std::uint8_t>& track, const AnimTime& t, std::span<const std::uint32_t> loops,
                         std::uint8_t fallback) {
    return sample(track, t, loops, fallback);
}

bool hasAnimatedBones(const formats::M2Model& model, std::size_t sequence) {
    return std::ranges::any_of(model.bones, [&](const formats::M2Bone& b) {
        return keyed(b.translation, sequence) || keyed(b.rotation, sequence) || keyed(b.scale, sequence) ||
               (b.flags & (kSphericalBillboard | kCylindricalBillboardZ)) != 0;
    });
}

bool hasBillboards(const formats::M2Model& model) {
    return std::ranges::any_of(model.bones, [](const formats::M2Bone& b) {
        return (b.flags & (kSphericalBillboard | kCylindricalBillboardZ)) != 0;
    });
}

void computeBoneMatrices(const formats::M2Model& model, const AnimTime& t, std::span<glm::mat4> out,
                         const glm::mat3* cameraToModel, const AnimBlend* blend, std::span<const BoneRotation> extra) {
    const std::span<const std::uint32_t> loops = model.globalLoops;
    for (std::size_t i = 0; i < model.bones.size() && i < out.size(); ++i) {
        const auto& b = model.bones[i];
        const bool parented = b.parent >= 0 && std::cmp_less(b.parent, i);
        if (unanimatedBone(b, t, blend, extra, i)) {
            out[i] = parented ? out[static_cast<std::size_t>(b.parent)] : glm::mat4(1.0f);
            continue;
        }
        const glm::vec3 pivot = toGlm(b.pivot);
        glm::vec3 translation = sampleTrack(b.translation, t, loops, glm::vec3(0.0f));
        glm::quat rotation = sampleTrack(b.rotation, t, loops, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
        glm::vec3 scale = sampleTrack(b.scale, t, loops, glm::vec3(1.0f));
        if ((blend != nullptr) && blend->weight > 0.0f) {
            const float w = blend->weight;
            translation = glm::mix(translation, sampleTrack(b.translation, blend->from, loops, glm::vec3(0.0f)), w);
            rotation =
                glm::slerp(rotation, sampleTrack(b.rotation, blend->from, loops, glm::quat(1.0f, 0.0f, 0.0f, 0.0f)), w);
            scale = glm::mix(scale, sampleTrack(b.scale, blend->from, loops, glm::vec3(1.0f)), w);
        }

        glm::mat4 local = glm::translate(glm::mat4(1.0f), pivot + translation);
        const glm::mat4 parent = parented ? out[static_cast<std::size_t>(b.parent)] : glm::mat4(1.0f);
        if ((cameraToModel != nullptr) && (b.flags & (kSphericalBillboard | kCylindricalBillboardZ)) != 0) {
            out[i] = billboardMatrix(parent, local, pivot, scale, *cameraToModel, b.flags);
            continue;
        }
        for (const auto& e : extra) {
            if (e.bone == i) {
                local = local * glm::mat4_cast(e.rotation);
            }
        }
        local = local * glm::mat4_cast(rotation);
        local = glm::scale(local, scale);
        local = glm::translate(local, -pivot);
        out[i] = parent * local;
    }
}

glm::mat4 textureMatrix(const formats::M2TextureTransform& transform, const AnimTime& t,
                        std::span<const std::uint32_t> loops) {
    const glm::vec3 translation = sampleTrack(transform.translation, t, loops, glm::vec3(0.0f));
    const glm::quat rotation = sampleTrack(transform.rotation, t, loops, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
    const glm::vec3 scale = sampleTrack(transform.scale, t, loops, glm::vec3(1.0f));
    // Rotation and scale about the texture centre, then the translation.
    glm::mat4 m = glm::translate(glm::mat4(1.0f), translation + glm::vec3(0.5f, 0.5f, 0.0f));
    m = m * glm::mat4_cast(rotation);
    m = glm::scale(m, scale);
    return glm::translate(m, glm::vec3(-0.5f, -0.5f, 0.0f));
}

Camera m2CameraView(const formats::M2Camera& camera, const AnimTime& t, std::span<const std::uint32_t> globalLoops,
                    float aspect) {
    const auto vec = [](const formats::M2Vec3& v) { return glm::vec3(v[0], v[1], v[2]); };
    const glm::vec3 eye = vec(camera.positionBase) + sampleTrack(camera.position, t, globalLoops, glm::vec3(0.0f));
    const glm::vec3 target = vec(camera.targetBase) + sampleTrack(camera.target, t, globalLoops, glm::vec3(0.0f));
    Camera view;
    view.position = glm::dvec3(eye);
    const glm::vec3 to = target - eye;
    if (glm::length(to) > 1e-6f) {
        const glm::vec3 dir = glm::normalize(to);
        view.yaw = std::atan2(dir.y, dir.x);
        view.pitch = std::asin(std::clamp(dir.z, -1.0f, 1.0f));
    }
    view.fovY = camera.fov / std::sqrt(1.0f + (aspect * aspect));
    view.nearPlane = camera.nearClip;
    view.farPlane = camera.farClip;
    return view;
}

} // namespace ow::world
