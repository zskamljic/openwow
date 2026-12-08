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
// 0.99963 long, and the matrix (0x004C1C40, like glm::mat4_cast) takes it as it is. The client runs it on the
// x87 at double precision (control word 0x027F on its main thread) and stores floats only at the end, so this
// computes in double: bit-identical to the client's results (tests/m2_oracle_test.cpp).
glm::quat approxNormalize(const glm::quat& q) {
    constexpr double kBias = std::bit_cast<float>(0x3F82BE62u);   // 1.02143
    constexpr double kSlope = std::bit_cast<float>(0x3F0852F8u);  // 0.53252
    constexpr double kCentre = std::bit_cast<float>(0x3F758559u); // 0.95906
    constexpr double kOnce = std::bit_cast<float>(0x3F6A4B55u);   // 0.91521
    constexpr double kTwice = std::bit_cast<float>(0x3F26F151u);  // 0.65212
    const double x = q.x;
    const double y = q.y;
    const double z = q.z;
    const double w = q.w;
    const double len2 = (x * x) + (y * y) + (z * z) + (w * w);
    double f = kBias - ((len2 - kCentre) * kSlope);
    if (len2 <= kOnce) {
        f = (kBias - (((f * f * len2) - kCentre) * kSlope)) * f;
        if (len2 <= kTwice) {
            f = f * (kBias - (kSlope * ((f * f * len2) - kCentre)));
        }
    }
    return {static_cast<float>(w * f), static_cast<float>(x * f), static_cast<float>(y * f), static_cast<float>(z * f)};
}

// The samplers' linear mix `(b - a) * f + a`, one double-precision x87 expression stored as a float
// (orig: 0x0082B0A0, 0x0082B460, 0x0082B8A0).
float lerp(float a, float b, float f) {
    return static_cast<float>(((static_cast<double>(b) - a) * f) + static_cast<double>(a));
}
glm::vec3 mix(const glm::vec3& a, const glm::vec3& b, float f) {
    return {lerp(a.x, b.x, f), lerp(a.y, b.y, f), lerp(a.z, b.z, f)};
}
// orig: 0x00982630: componentwise lerp, no hemisphere flip, stored as floats, then the approximate normalize.
// Each component is one double-precision expression on the client's x87, rounded once.
glm::quat mix(const glm::quat& a, const glm::quat& b, float f) {
    const auto lerp = [f](float p, float n) {
        return static_cast<float>(static_cast<double>(p) + ((static_cast<double>(n) - p) * f));
    };
    return approxNormalize(glm::quat(lerp(a.w, b.w), lerp(a.x, b.x), lerp(a.y, b.y), lerp(a.z, b.z)));
}
float mix(float a, float b, float f) { return lerp(a, b, f); }
std::uint8_t mix(std::uint8_t a, std::uint8_t /*b*/, float /*f*/) { return a; } // flags: hold the earlier key

// The client's spline segment between keys p (value, out-tangent) and n (value, in-tangent) (orig: 0x0082B460
// vec3, 0x0082B8A0 float): 2 = cubic Bezier with the tangents as control points, 3 = Hermite with the
// tangents unscaled by the key span. Weights and sums in double as on the client's x87, one rounding per value.
template <typename V> V spline(std::uint16_t interpolation, V p, V pOut, V nIn, V n, float f) {
    const double t = f;
    const double t2 = t * t;
    const double t3 = t2 * t;
    double wp = 0.0;
    double wOut = 0.0;
    double wIn = 0.0;
    double wn = 0.0;
    if (interpolation == 2) {
        wp = ((t2 * 3.0) - t3 - (t * 3.0)) + 1.0;
        wOut = ((t3 * 3.0) - (t2 * 6.0)) + (t * 3.0);
        wIn = (t2 * 3.0) - (t3 * 3.0);
        wn = t3;
    } else {
        wp = ((t3 * 2.0) - (t2 * 3.0)) + 1.0;
        wOut = (t3 - (t2 * 2.0)) + t;
        wIn = t3 - t2;
        wn = (t2 * 3.0) - (t3 * 2.0);
    }
    const auto one = [&](float a, float aOut, float bIn, float b) {
        return static_cast<float>((a * wp) + (aOut * wOut) + (bIn * wIn) + (b * wn));
    };
    if constexpr (std::is_same_v<V, float>) {
        return one(p, pOut, nIn, n);
    } else {
        return V(one(p.x, pOut.x, nIn.x, n.x), one(p.y, pOut.y, nIn.y, n.y), one(p.z, pOut.z, nIn.z, n.z));
    }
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

// The layer of bone i: the one whose root is i or its nearest ancestor (parents come before their children, so the
// walk ends); null for none.
const BoneLayer* boneLayer(const formats::M2Model& model, std::size_t i, std::span<const BoneLayer> layers) {
    if (layers.empty()) {
        return nullptr;
    }
    for (std::size_t at = i;;) {
        for (const auto& layer : layers) {
            if (layer.root == at) {
                return &layer;
            }
        }
        const auto parent = model.bones[at].parent;
        if (parent < 0 || std::cmp_greater_equal(parent, at)) {
            return nullptr;
        }
        at = static_cast<std::size_t>(parent);
    }
}

struct BonePose {
    glm::vec3 translation;
    glm::quat rotation;
    glm::vec3 scale;
};

// A bone's local translation, rotation and scale at `t`, faded towards `blend`'s pose.
BonePose bonePose(const formats::M2Bone& b, const AnimTime& t, const AnimBlend* blend,
                  std::span<const std::uint32_t> loops) {
    BonePose p{
        .translation = sampleTrack(b.translation, t, loops, glm::vec3(0.0f)),
        .rotation = sampleTrack(b.rotation, t, loops, glm::quat(1.0f, 0.0f, 0.0f, 0.0f)),
        .scale = sampleTrack(b.scale, t, loops, glm::vec3(1.0f)),
    };
    if ((blend != nullptr) && blend->weight > 0.0f) {
        const float w = blend->weight;
        // orig: 0x0082B0A0 fades `(source - current) * w + current` (with the source still unrounded:
        // within 1 ulp of this), 0x00828680 slerps.
        p.translation = mix(p.translation, sampleTrack(b.translation, blend->from, loops, glm::vec3(0.0f)), w);
        p.rotation =
            slerp(p.rotation, sampleTrack(b.rotation, blend->from, loops, glm::quat(1.0f, 0.0f, 0.0f, 0.0f)), w);
        p.scale = mix(p.scale, sampleTrack(b.scale, blend->from, loops, glm::vec3(1.0f)), w);
    }
    return p;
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

// orig: Quaternion_Slerp 0x00982460 (docs/re/m2-animation.md "Cross-fade"): the shortest arc, `a` itself when
// sin(theta) is under 2^-21 (0x35000000; glm::slerp lerps there instead), in x87 double precision with the
// result stored as floats.
glm::quat slerp(const glm::quat& a, const glm::quat& b, float t) {
    constexpr double kTiny = std::bit_cast<float>(0x35000000u);
    double cosine = (static_cast<double>(b.w) * a.w) + (static_cast<double>(a.x) * b.x) +
                    (static_cast<double>(a.y) * b.y) + (static_cast<double>(a.z) * b.z);
    double sign = 1.0;
    if (cosine < 0.0) {
        sign = -1.0;
        cosine = -cosine;
    }
    const double sine = std::sqrt(std::abs(1.0 - (cosine * cosine)));
    if (std::abs(sine) < kTiny) {
        return a;
    }
    const double angle = std::atan2(sine, cosine);
    const double ka = std::sin((1.0 - t) * angle) * (1.0 / sine);
    const double kb = sign * std::sin(angle * t) * (1.0 / sine);
    const auto blend = [&](float p, float n) { return static_cast<float>((p * ka) + (n * kb)); };
    return {blend(a.w, b.w), blend(a.x, b.x), blend(a.y, b.y), blend(a.z, b.z)};
}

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

void computeBoneMatrices(const formats::M2Model& model, const AnimTime& time, std::span<glm::mat4> out,
                         const glm::mat3* cameraToModel, const AnimBlend* fade, std::span<const BoneRotation> extra,
                         std::span<const BoneLayer> layers) {
    const std::span<const std::uint32_t> loops = model.globalLoops;
    for (std::size_t i = 0; i < model.bones.size() && i < out.size(); ++i) {
        const auto& b = model.bones[i];
        const bool parented = b.parent >= 0 && std::cmp_less(b.parent, i);
        const BoneLayer* layer = boneLayer(model, i, layers);
        const AnimTime& t = layer != nullptr ? layer->time : time;
        const AnimBlend* blend = layer != nullptr ? nullptr : fade;
        if (unanimatedBone(b, t, blend, extra, i)) {
            out[i] = parented ? out[static_cast<std::size_t>(b.parent)] : glm::mat4(1.0f);
            continue;
        }
        const glm::vec3 pivot = toGlm(b.pivot);
        const auto [translation, rotation, scale] = bonePose(b, t, blend, loops);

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
