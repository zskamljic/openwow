#include "ow/world/m2_animation.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <type_traits>
#include <utility>

namespace ow::world {
namespace {

using formats::M2Track;

glm::vec3 toGlm(const formats::M2Vec3& v) { return {v[0], v[1], v[2]}; }
glm::quat toGlm(const formats::M2Quat& q) { return {q[3], q[0], q[1], q[2]}; }
float toGlm(float v) { return v; }
std::uint8_t toGlm(std::uint8_t v) { return v; }

// The client's quaternion normalize (orig: 0x00982570): a linear fit of 1/sqrt(len2) near 1, refined by one
// Newton step when len2 <= 0.91521 and another when len2 <= 0.65212. Not exact: a unit quaternion comes out
// 0.99963 long, and the matrix (0x004C1C40, like glm::mat4_cast) takes it as it is.
glm::quat approxNormalize(const glm::quat& q) {
    constexpr auto kBias = std::bit_cast<float>(0x3F82BE62u);   // 1.02143
    constexpr auto kSlope = std::bit_cast<float>(0x3F0852F8u);  // 0.53252
    constexpr auto kCentre = std::bit_cast<float>(0x3F758559u); // 0.95906
    constexpr auto kOnce = std::bit_cast<float>(0x3F6A4B55u);   // 0.91521
    constexpr auto kTwice = std::bit_cast<float>(0x3F26F151u);  // 0.65212
    const float len2 = (q.x * q.x) + (q.y * q.y) + (q.z * q.z) + (q.w * q.w);
    float f = kBias - ((len2 - kCentre) * kSlope);
    if (len2 <= kOnce) {
        f = (kBias - (((f * f * len2) - kCentre) * kSlope)) * f;
        if (len2 <= kTwice) {
            f = f * (kBias - (kSlope * ((f * f * len2) - kCentre)));
        }
    }
    return {q.w * f, q.x * f, q.y * f, q.z * f};
}

glm::vec3 mix(const glm::vec3& a, const glm::vec3& b, float f) { return a + ((b - a) * f); }
// orig: 0x00982630: componentwise lerp, no hemisphere flip, then the approximate normalize.
glm::quat mix(const glm::quat& a, const glm::quat& b, float f) {
    return approxNormalize(
        glm::quat(a.w + ((b.w - a.w) * f), a.x + ((b.x - a.x) * f), a.y + ((b.y - a.y) * f), a.z + ((b.z - a.z) * f)));
}
float mix(float a, float b, float f) { return a + (b - a) * f; }
std::uint8_t mix(std::uint8_t a, std::uint8_t /*b*/, float /*f*/) { return a; } // flags: hold the earlier key

// The client's spline segment between keys p (value, out-tangent) and n (value, in-tangent) (orig: 0x0082B460
// vec3, 0x0082B8A0 float): 2 = cubic Bezier with the tangents as control points, 3 = Hermite with the
// tangents unscaled by the key span.
template <typename V> V spline(std::uint16_t interpolation, V p, V pOut, V nIn, V n, float f) {
    const float f2 = f * f;
    const float f3 = f2 * f;
    if (interpolation == 2) {
        return (p * ((3.0f * f2) - f3 - (3.0f * f) + 1.0f)) + (pOut * ((3.0f * f3) - (6.0f * f2) + (3.0f * f))) +
               (nIn * ((3.0f * f2) - (3.0f * f3))) + (n * f3);
    }
    return (p * ((2.0f * f3) - (3.0f * f2) + 1.0f)) + (pOut * (f3 - (2.0f * f2) + f)) + (nIn * (f3 - f2)) +
           (n * ((3.0f * f2) - (2.0f * f3)));
}

// The key list a track uses for `sequence` (orig: 0x008284D0 and its callers): global-sequence tracks keep
// theirs in the first sub-array, and a sequence past the track's count falls back to sequence 0's keys.
template <typename T> const M2Track<T>::Keys* keysFor(const M2Track<T>& track, std::size_t sequence) {
    if (track.sequences.empty()) {
        return nullptr;
    }
    return track.globalSequence < 0 && sequence < track.sequences.size() ? &track.sequences[sequence]
                                                                         : &track.sequences[0];
}

// Picks the key list and the time within it: global-sequence tracks run on the global clock modulo their loop;
// others use the model's sequence. orig: the samplers called by CM2Model_AnimateBones 0x0082F0F0 (docs/re/
// m2-animation.md): step tracks take the earlier key; otherwise the pair around the time is mixed with
// f = (t - t0) / (t1 - t0), and outside the keys both are the end key with f = 0, so a quaternion is still
// normalized there. Before the first key the client's factor wraps (unsigned); keys start at 0 in the data,
// so this clamps to the first key instead.
template <typename T, typename R>
R sample(const M2Track<T>& track, const AnimTime& t, std::span<const std::uint32_t> globalLoops, R fallback) {
    const auto* keys = keysFor(track, t.sequence);
    if (keys == nullptr || keys->values.empty()) {
        return fallback;
    }
    std::uint32_t time = t.time;
    if (track.globalSequence >= 0) {
        const auto gs = static_cast<std::size_t>(track.globalSequence);
        const std::uint32_t loop = gs < globalLoops.size() ? globalLoops[gs] : 0;
        time = loop > 0 ? static_cast<std::uint32_t>(t.global % loop) : 0;
    }
    const auto& times = keys->times;
    const auto& values = keys->values;
    std::size_t prev = 0;
    std::size_t next = 0;
    float f = 0.0f;
    if (values.size() >= 2 && time > times.front()) {
        if (time >= times.back()) {
            prev = next = values.size() - 1;
        } else {
            next = static_cast<std::size_t>(std::ranges::upper_bound(times, time) - times.begin());
            prev = next - 1;
            const auto span = static_cast<float>(times[next] - times[prev]);
            f = span > 0.0f ? static_cast<float>(time - times[prev]) / span : 0.0f;
        }
    }
    if (track.interpolation == 0) {
        return toGlm(values[prev]);
    }
    if constexpr (std::is_same_v<T, formats::M2Vec3> || std::is_same_v<T, float>) {
        if (track.interpolation >= 2 && keys->outTangents.size() == values.size()) {
            return spline(track.interpolation, toGlm(values[prev]), toGlm(keys->outTangents[prev]),
                          toGlm(keys->inTangents[next]), toGlm(values[next]), f);
        }
    }
    return mix(toGlm(values[prev]), toGlm(values[next]), f);
}

template <typename T> bool keyed(const M2Track<T>& track, std::size_t sequence) {
    const auto* keys = keysFor(track, sequence);
    return keys != nullptr && !keys->values.empty();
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
    return sample(track, t, loops, fallback); // normalized only as the client does (approxNormalize)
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
