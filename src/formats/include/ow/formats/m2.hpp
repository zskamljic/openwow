#pragma once

// M2 models (doodads, creatures, characters) for 3.3.5a (version 264), their .skin LOD files
// and their external .anim sequence files. docs/formats/m2.md.
// Model space: x forward, y left, z up (same handedness as the world).

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::formats {

using M2Vec3 = std::array<float, 3>;
using M2Quat = std::array<float, 4>; // x, y, z, w

// An animated value (M2Track): per sequence, sorted key times (ms) and values. Tracks driven by a
// global sequence (globalSequence >= 0) loop on that global duration instead of the sequence's.
template <typename T> struct M2Track {
    struct Keys {
        std::vector<std::uint32_t> times;
        std::vector<T> values;
        // Spline tangents, one per key, only for camera tracks with interpolation 2/3 (else empty).
        std::vector<T> inTangents{}, outTangents{};
    };
    std::uint16_t interpolation = 0; // 0 step, 1 linear, 2 bezier, 3 hermite
    std::int16_t globalSequence = -1;
    std::vector<Keys> sequences; // indexed like M2Model::sequences

    [[nodiscard]] bool empty() const {
        return std::ranges::all_of(sequences, [](const Keys& k) { return k.values.empty(); });
    }
};

struct M2Sequence {
    std::uint16_t id = 0;        // AnimationData.dbc id (0 = Stand)
    std::uint16_t variation = 0; // sub-animation index
    std::uint32_t duration = 0;  // ms
    float moveSpeed = 0;
    std::uint32_t flags = 0; // 0x20 data in the .m2 (otherwise in an .anim file), 0x40 alias of aliasNext
    // The client's selector (0x00826E60) compares rand() to the whole dword at +0x10: the documented
    // uint16 frequency followed by one pad word. Both are zero except for the weight on real models.
    std::uint32_t frequency = 0;
    std::uint32_t replayMin = 0, replayMax = 0;
    std::uint32_t blendTime = 0;
    std::array<float, 6> bounds{}; // min xyz, max xyz: the model's extent over this sequence
    float boundsRadius = 0;
    std::int16_t variationNext = -1;
    std::uint16_t aliasNext = 0;
};

struct M2Bone {
    std::int32_t keyBoneId = -1;
    std::uint32_t flags = 0; // 0x8 spherical billboard, 0x10/0x20/0x40 cylindrical billboard, 0x200 transformed
    std::int16_t parent = -1;
    std::uint16_t submesh = 0;
    M2Track<M2Vec3> translation;
    M2Track<M2Quat> rotation; // stored compressed (4 x i16) in the file
    M2Track<M2Vec3> scale;
    M2Vec3 pivot{};
};

struct M2Color {
    M2Track<M2Vec3> color;
    M2Track<float> alpha; // fixed16 in the file, 0..1 here
};

struct M2TextureTransform {
    M2Track<M2Vec3> translation;
    M2Track<M2Quat> rotation; // uncompressed floats
    M2Track<M2Vec3> scale;
};

struct M2Vertex {
    std::array<float, 3> position{};
    std::array<std::uint8_t, 4> boneWeights{};
    std::array<std::uint8_t, 4> boneIndices{};
    std::array<float, 3> normal{};
    std::array<float, 2> uv0{}, uv1{};
};

struct M2Texture {
    std::uint32_t type = 0;  // 0 = filename below; others are replaceable (skin, hair, cape, ...)
    std::uint32_t flags = 0; // 0x1 wrap U, 0x2 wrap V
    std::string filename;
};

struct M2Material {
    std::uint16_t flags = 0;     // 0x1 unlit, 0x2 unfogged, 0x4 two-sided, 0x8 billboard, 0x10 no depth write
    std::uint16_t blendMode = 0; // 0 opaque, 1 alpha key, 2 alpha, 3 no-alpha add, 4 add, 5 mod, 6 mod2x
};

// Where another model (helm, shoulder, weapon, ...) attaches: header 0xF0, 40 bytes each - id, bone,
// unknown u16, position (in the bone's bind-pose model space), then an M2Track<u8> we don't use.
struct M2Attachment {
    std::uint32_t id = 0; // 0 shield, 1/2 right/left hand, 5/6 right/left shoulder, 11 helm, 26.. sheaths
    std::uint16_t bone = 0;
    M2Vec3 position{};
};

// A named point the client asks for by its four-character id (header 0x100, 36 bytes each: id, data, bone, pad,
// position, then an M2TrackBase: interpolation, global sequence, per-sequence key times): "$CSL"/"$CSR"/"$CST" where
// a spell leaves the left/right hand or the torso, "$AIM" a vehicle's aim (orig: CM2Model 0x008275F0 finds one,
// 0x008317E0 places it on its bone). The key times are when the event fires while that sequence plays (orig:
// 0x00830FB0; a global-sequence event uses sequence 0's keys).
inline constexpr std::uint32_t kEventAim = 0x4D494124; // "$AIM"
struct M2Event {
    std::uint32_t id = 0; // the four characters as a little-endian u32: "$CSL" is 0x4C534324
    std::uint32_t data = 0;
    std::uint16_t bone = 0;
    M2Vec3 position{};
    std::int16_t globalSequence = -1;
    std::vector<std::vector<std::uint32_t>> times; // per sequence (external ones filled by loadM2Anim), ms
};

// A curve over each particle's own life (the file's "fake track"): key times are fractions of the
// lifespan (fixed16 in the file, 0..1 here). Not tied to sequences.
template <typename T> struct M2LifeCurve {
    std::vector<float> times;
    std::vector<T> values;
};

using M2Vec2 = std::array<float, 2>;

// A light (header 0x108, 0x9C bytes each; orig: CM2Light). Type 0 directional, 1 point.
struct M2Light {
    std::uint16_t type = 0;
    std::int16_t bone = -1;
    M2Vec3 position{}; // in the bone's space
    M2Track<M2Vec3> ambientColor;
    M2Track<float> ambientIntensity;
    M2Track<M2Vec3> diffuseColor;
    M2Track<float> diffuseIntensity;
    M2Track<float> attenuationStart, attenuationEnd;
    M2Track<std::uint8_t> visible;
};

// A camera (header 0x110, 0x64 bytes each; orig: CM2Camera): the glue screens look through it (Model:SetCamera).
// Its position and target are the base plus their track; the tracks' tangents are dropped.
struct M2Camera {
    std::int32_t type = -1; // 0 portrait, 1 character info, -1 other (the glue backgrounds)
    float fov = 0;          // radians, diagonal (Matrix_PerspectiveDiagonal 0x006BFE00)
    float farClip = 0, nearClip = 0;
    M2Track<M2Vec3> position;
    M2Vec3 positionBase{};
    M2Track<M2Vec3> target;
    M2Vec3 targetBase{};
    M2Track<float> roll; // radians
};

// Particle emitter (header 0x128, 476 bytes each; orig: CParticleEmitter2, docs/formats/m2.md).
struct M2ParticleEmitter {
    std::int32_t id = -1;
    std::uint32_t flags = 0;
    M2Vec3 position{}; // in the bone's space
    std::uint16_t bone = 0;
    std::uint16_t texture = 0; // into M2Model::textures
    std::string geometryModel, recursionModel;
    std::uint8_t blendMode = 0;   // like M2Material::blendMode
    std::uint8_t emitterType = 0; // 1 plane, 2 sphere, 3 spline (the client allocates a different emitter each)
    std::uint16_t colorIndex = 0; // ParticleColor.dbc override slot (11..13), 0 = none
    std::uint8_t particleType = 0;
    std::uint8_t headOrTail = 0; // 0 head, 1 tail, 2 both
    std::int16_t tileRotation = 0;
    std::uint16_t tileRows = 1, tileColumns = 1;
    M2Track<float> speed, speedVariation, verticalRange, horizontalRange, gravity, lifespan;
    float lifespanVariation = 0;
    M2Track<float> emissionRate;
    float emissionRateVariation = 0;
    M2Track<float> areaLength, areaWidth, zSource;
    M2LifeCurve<M2Vec3> color; // 0..255
    M2LifeCurve<float> alpha;  // 0..1
    M2LifeCurve<M2Vec2> scale;
    M2Vec2 scaleVariation{};
    M2LifeCurve<std::uint16_t> headCell, tailCell;
    // Neutral defaults as the files use them: always visible, size unchanged.
    float tailLength = 0, twinkleSpeed = 0, twinklePercent = 1;
    M2Vec2 twinkleScale{1.0f, 1.0f}; // min, max size factor
    float burstMultiplier = 1, drag = 0;
    float baseSpin = 0, baseSpinVariation = 0, spin = 0, spinVariation = 0;
    std::array<float, 6> tumble{}; // min xyz, max xyz
    M2Vec3 wind{};
    float windTime = 0;
    std::array<float, 4> follow{}; // speed1, scale1, speed2, scale2
    std::vector<M2Vec3> splinePoints;
    M2Track<std::uint8_t> enabled;
};

// Ribbon emitter (header 0x120, 176 bytes each; orig: CRibbonEmitter).
struct M2Ribbon {
    std::int32_t id = -1;
    std::uint32_t bone = 0;
    M2Vec3 position{};
    std::vector<std::uint16_t> textures;  // into M2Model::textures
    std::vector<std::uint16_t> materials; // into M2Model::materials
    M2Track<M2Vec3> color;
    M2Track<float> alpha; // fixed16 in the file, 0..1 here
    M2Track<float> heightAbove, heightBelow;
    float edgesPerSecond = 0, edgeLifetime = 0, gravity = 0;
    std::uint16_t tileRows = 1, tileColumns = 1;
    M2Track<std::uint16_t> textureSlot;
    M2Track<std::uint8_t> visible;
    std::int16_t priorityPlane = 0;
};

struct M2Model {
    std::uint32_t version = 0;
    std::string name;
    std::uint32_t globalFlags = 0;
    std::vector<M2Vertex> vertices;
    std::vector<M2Texture> textures;
    std::vector<M2Material> materials;
    std::vector<std::int16_t> textureLookup;
    std::uint32_t skinCount = 0;

    std::vector<std::uint32_t> globalLoops; // global sequence durations (ms)
    std::vector<M2Sequence> sequences;
    std::vector<std::int16_t> sequenceLookup; // animation id -> first sequence index, -1 if absent
    std::vector<M2Bone> bones;
    std::vector<std::int16_t> keyBoneLookup; // 0x34: key bone id -> bone index, -1 if absent
    std::vector<M2Color> colors;
    std::vector<M2Track<float>> transparency; // "texture weights", fixed16 -> 0..1
    std::vector<M2TextureTransform> textureTransforms;
    std::vector<std::int16_t> texCoordLookup;         // batch textureCoordComboIndex -> uv set (-1 = env map)
    std::vector<std::int16_t> transparencyLookup;     // batch transparencyComboIndex -> transparency
    std::vector<std::int16_t> textureTransformLookup; // batch textureTransformComboIndex -> transform (-1 none)
    // 0x130: blend map used instead of material[textureIndex+1] when globalFlags & 0x8 (orig: 0x00836980).
    std::vector<std::uint16_t> textureCombinerCombos;

    // Index of the sequence that holds `sequence`'s data, following the 0x40 alias chain.
    [[nodiscard]] std::size_t dataSequence(std::size_t sequence) const;
    // Index of the bone with key bone id `id` (via keyBoneLookup), or nullopt (orig: CM2Model 0x008264B0).
    [[nodiscard]] std::optional<std::size_t> findKeyBone(std::uint32_t id) const;
    // First sequence index of animation `id` (via sequenceLookup), or nullopt.
    [[nodiscard]] std::optional<std::size_t> findSequence(std::uint16_t id) const;
    // True if sequence `index` keeps its keys in an external .anim file (see loadM2Anim()).
    [[nodiscard]] bool isExternal(std::size_t index) const;
    std::array<float, 6> bounds{};       // min xyz, max xyz
    std::array<float, 6> collisionBox{}; // 0xBC: min xyz, max xyz
    float boundsRadius = 0;
    // Collision mesh (0xD8 indices, 0xE0 positions): what units walk on and bump into.
    std::vector<M2Vec3> collisionPositions;
    std::vector<std::uint16_t> collisionIndices;
    // 0xE8: the file's face normal of each triangle kept in collisionIndices (empty when the file has too few); the
    // client's collision planes are these turned by the placement (FUN_0082EC30), not the vertices' cross product.
    std::vector<M2Vec3> collisionNormals;
    std::vector<M2Attachment> attachments;
    std::vector<std::int16_t> attachmentLookup;      // 0xF8: attachment id -> index, -1 if absent
    std::vector<M2Event> events;                     // 0x100
    std::vector<M2Light> lights;                     // 0x108
    std::vector<M2Camera> cameras;                   // 0x110
    std::vector<std::uint16_t> cameraLookup;         // 0x118: camera type -> index, 0xFFFF if absent
    std::vector<M2Ribbon> ribbons;                   // 0x120
    std::vector<M2ParticleEmitter> particleEmitters; // 0x128
    // The attachment with this id, or null.
    [[nodiscard]] const M2Attachment* findAttachment(std::uint32_t id) const;
    // The first event with this id, or null (orig: 0x008275F0).
    [[nodiscard]] const M2Event* findEvent(std::uint32_t id) const;
    // The camera of this type (0 portrait, 1 character info) through cameraLookup, or null (orig: 0x00827960).
    [[nodiscard]] const M2Camera* findCamera(std::uint32_t type) const;
};

struct M2SkinSection {
    std::uint16_t id = 0;
    std::uint32_t vertexStart = 0, vertexCount = 0;
    std::uint32_t indexStart = 0, indexCount = 0; // into M2Skin::indices; includes the "level" high bits
    std::uint16_t centreBone = 0;                 // +0x12: the bone sortCentre moves with
    M2Vec3 sortCentre{};                          // +0x20: where the client sorts the section's blended batches from
    float sortRadius = 0.0f;                      // +0x2C
};

struct M2Batch {
    std::uint8_t flags = 0;
    std::int8_t priorityPlane = 0;
    std::uint16_t shaderId = 0;
    std::uint16_t skinSectionIndex = 0;
    std::uint16_t geosetIndex = 0;
    std::int16_t colorIndex = -1;
    std::uint16_t materialIndex = 0;
    std::uint16_t materialLayer = 0;
    std::uint16_t textureCount = 0;
    std::uint16_t textureComboIndex = 0; // into M2Model::textureLookup
    std::uint16_t textureCoordComboIndex = 0;
    std::uint16_t transparencyComboIndex = 0;
    std::uint16_t textureTransformComboIndex = 0;
};

struct M2Skin {
    std::vector<std::uint16_t> vertices; // skin vertex -> model vertex
    std::vector<std::uint16_t> indices;  // triangles, indexing `vertices`
    std::vector<M2SkinSection> sections;
    std::vector<M2Batch> batches;
};

std::expected<M2Model, std::string> parseM2(std::span<const std::uint8_t> bytes);
std::expected<M2Skin, std::string> parseM2Skin(std::span<const std::uint8_t> bytes);
// Fills the keys of external sequence `sequence` from its .anim file. `m2Bytes` is the model the
// M2Model was parsed from (the track headers live there; their key offsets point into the .anim).
std::expected<void, std::string> loadM2Anim(M2Model& model, std::span<const std::uint8_t> m2Bytes, std::size_t sequence,
                                            std::span<const std::uint8_t> animBytes);

// "Foo\\Bar.mdx" / ".mdl" / ".m2" -> "Foo\\Bar.m2"
std::string m2Path(std::string_view modelPath);
// "Foo\\Bar.m2", 0 -> "Foo\\Bar00.skin"
std::string m2SkinPath(std::string_view modelPath, std::uint32_t index);
// "Foo\\Bar.m2", id 4, variation 1 -> "Foo\\Bar0004-01.anim" (orig: 0x835A20)
std::string m2AnimPath(std::string_view modelPath, std::uint16_t id, std::uint16_t variation);

} // namespace ow::formats
