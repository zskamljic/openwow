#include "ow/world/m2.hpp"

#include "ow/world/animation_map.hpp"

#include "model_cache.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/formats/m2.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/pipelines.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/m2_animation.hpp"
#include "ow/world/m2_lighting.hpp"
#include "ow/world/player.hpp" // anim:: the AnimationData.dbc ids
#include "ow/world/wmo.hpp"

#include "shaders/m2_frag.hpp"
#include "shaders/m2_vert.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <format>
#include <limits>
#include <mutex>
#include <ranges>
#include <stop_token>
#include <thread>
#include <utility>

namespace ow::world {
namespace {

using Vertex = M2Vertex;

// 128 bytes, the guaranteed minimum push constant size.
struct PushConstants {
    glm::mat4 model; // camera-relative
    // x: low 16 = texture slot, high 16 = second slot (0xffff = none); y: low 16 = blend mode, high 16 =
    // TwoTextureCombiner; z: material flags; w: first bone matrix (-1 = bind pose).
    glm::ivec4 params;
    glm::vec4 color;  // colour track * transparency
    glm::vec4 uvRow0; // texture transform rows: u' = dot(row0.xyz, (u, v, 1))
    glm::vec4 uvRow1;
};
static_assert(sizeof(PushConstants) == 128);

// Bone matrices per frame in flight (mat4 each): 2 MiB.
constexpr std::uint32_t kMaxBoneMatrices = 32768;

// Batch flag bit we set for a ghost unit (the material's own flags use 0x1..0x4). The shader reads it
// and draws the batch as a spirit: tinted towards the client's ghost blue and half transparent.
constexpr std::int32_t kGhostFlag = 0x1000;
// ... and the bits for a unit lit with unit light 0 or 1 (setUnitOwnLight; m2.frag's unitLight).
constexpr std::array<std::int32_t, 2> kOwnLightFlags{0x2000, 0x4000};
// ... and the bit for a unit drawn translucent by its tint's alpha (setUnitTint; m2.frag).
constexpr std::int32_t kTranslucentFlag = 0x8000;
// The batch flags' bits from 16 up: 1 + the bone buffer matrix that holds the instance's own light (setUnitMapLight,
// writeLight; m2.frag's mapLight), 0 for none.
constexpr int kMapLightShift = 16;
// The tint and the alpha live in the shader (m2.frag); C++ only sets the bit that asks for it.
// The material's render flag for no depth write (M2Material flags 0x10).
constexpr std::uint16_t kNoDepthWrite = 0x10;
// ... no depth test (0x8) and two-sided (0x4, no back-face culling).
constexpr std::uint16_t kNoDepthTest = 0x8;
constexpr std::uint16_t kTwoSided = 0x4;

// A LightSkybox instance is not an ADT/WMO doodad; no remove() call can collide with this owner.
constexpr std::uint64_t kSkyboxOwner = std::numeric_limits<std::uint64_t>::max();

} // namespace

namespace detail {

// Pass of a material blend mode: 0 opaque/alpha-key, 1 alpha, 2 additive.
int passOf(std::uint16_t blendMode) {
    switch (blendMode) {
    case 0:
    case 1: return 0;
    case 3:
    case 4: return 2;
    default: return 1; // 2 alpha, 5 mod, 6 mod2x (approximated as alpha for now)
    }
}

float batchSortDistance(glm::vec3 centre, float radius, std::uint8_t batchFlags, glm::vec3 forward) {
    float distance = glm::dot(centre, centre);
    if ((batchFlags & 3u) == 0) {
        return distance;
    }
    // orig: 0x00821A20: flag 1 is tested first; the sphere's radius along the view ray
    const glm::vec3 dir = distance > 1e-12f ? centre / std::sqrt(distance) : centre;
    centre += dir * ((batchFlags & 1u) != 0 ? -radius : radius);
    distance = glm::dot(centre, centre);
    return glm::dot(centre, forward) < 0.0f ? -distance : distance;
}

// orig: CM2Shared 0x00836980/0x00836600. A model with global flag 0x8 takes both layer modes from the header's
// blend map at 0x130, indexed by the batch's raw shaderId; layer 0 becomes Opaque when the first material is opaque.
// We implement only evidenced mode pairs with no env-mapped layer and no second-layer transform. Other pairs keep
// the one-texture path rather than guessing a combiner. docs/re/m2-combiners.md (T-0299, T-0552, T-0629).
std::optional<TwoTextureSelection> selectTwoTexture(const formats::M2Model& m2, const formats::M2Batch& b) {
    if ((m2.globalFlags & 8u) == 0 || b.textureCount != 2) {
        return std::nullopt;
    }
    const auto lookup = [](const std::vector<std::int16_t>& table, std::size_t i) {
        return i < table.size() && table[i] >= 0 ? static_cast<int>(table[i]) : -1;
    };
    const int first = lookup(m2.textureLookup, b.textureComboIndex);
    const int second = lookup(m2.textureLookup, std::size_t{b.textureComboIndex} + 1);
    const int uvFirst = lookup(m2.texCoordLookup, b.textureCoordComboIndex);
    const int uvSecond = lookup(m2.texCoordLookup, std::size_t{b.textureCoordComboIndex} + 1);
    const int transformSecond = lookup(m2.textureTransformLookup, std::size_t{b.textureTransformComboIndex} + 1);
    // orig: 0x00836980 only marks a mapping above 2 as env (bit 0x8); without env 0x00836600 always picks
    // Diffuse_T1_T2, whose texcoord[0]/[1] are uv0/uv1 whatever the mapping 0..2 (T-0629).
    const auto plainUv = [](int uv) { return uv >= 0 && uv <= 2; };
    if (first < 0 || second < 0 || !plainUv(uvFirst) || !plainUv(uvSecond) || transformSecond >= 0 ||
        std::cmp_greater_equal(first, m2.textures.size()) || std::cmp_greater_equal(second, m2.textures.size()) ||
        m2.textures[static_cast<std::size_t>(first)].type != 0 ||
        m2.textures[static_cast<std::size_t>(second)].type != 0) {
        return std::nullopt;
    }
    const auto& material =
        b.materialIndex < m2.materials.size() ? m2.materials[b.materialIndex] : formats::M2Material{};
    const auto mode = [&](std::size_t layer) {
        const std::size_t index = std::size_t{b.shaderId} + layer;
        const std::uint16_t raw = index < m2.textureCombinerCombos.size() ? m2.textureCombinerCombos[index] : 0;
        return (layer == 0 && material.blendMode == 0) ? 0 : (raw & 7u);
    };
    TwoTextureCombiner combiner = TwoTextureCombiner::None;
    if (mode(0) == 1 && mode(1) == 4) { // Combiners_Mod_Mod2x
        combiner = TwoTextureCombiner::ModMod2x;
    } else if (mode(0) == 1 && mode(1) == 1) { // Combiners_Mod_Mod
        combiner = TwoTextureCombiner::ModMod;
    } else if (mode(0) == 0 && mode(1) == 4) { // Combiners_Opaque_Mod2x
        combiner = TwoTextureCombiner::OpaqueMod2x;
    } else if (mode(0) == 4 && mode(1) == 4) { // Combiners_Mod2x_Mod2x
        combiner = TwoTextureCombiner::Mod2xMod2x;
    } else if (mode(0) == 1 && mode(1) == 0) { // Combiners_Mod_Opaque
        combiner = TwoTextureCombiner::ModOpaque;
    }
    if (combiner == TwoTextureCombiner::None) {
        return std::nullopt;
    }
    return TwoTextureSelection{
        .firstTexture = first,
        .secondTexture = second,
        .combiner = combiner,
    };
}

// orig: CMapEntity_ModelBounds 0x007BDB10: the model's box (header +0xA0) through the placement, its longest side
// against 1, 4, 15, 100 yards (0x00ADF378): under 15 (size class < 3) clears the model's zfill bit unless
// objectFadeZFill (default 0, which we keep) is on. Doodads and game objects are such map entities; units are not.
bool keepsZFill(const glm::mat3& rotationScale, glm::vec3 size) {
    constexpr float kZFillMinSide = 15.0f; // 0x00ADF378[2]
    float longest = 0.0f;
    for (int row = 0; row < 3; ++row) {
        float side = 0.0f;
        for (int col = 0; col < 3; ++col) {
            side += std::abs(rotationScale[col][row]) * size[col];
        }
        longest = std::max(longest, side);
    }
    return longest >= kZFillMinSide;
}

void placePointLights(std::span<const GxPointLight> lights, const glm::dvec3& position, const glm::mat3& rotationScale,
                      std::vector<GxPointLight>& out) {
    for (const auto& light : lights) {
        out.push_back({
            .position = glm::vec3(position + glm::dvec3(rotationScale * light.position)),
            .color = light.color,
        });
    }
}

// orig: 0x0081EF30. The client's other keys (its textures and render state) only group draws; the client's sort
// is not stable, ours ends on the batch index. Non-finite sort keys (NaN/inf from malformed file data) would make
// plain float comparisons inconsistent and std::sort undefined. CM2Scene_Prepare 0x00821A20 computes keys from the
// section's sort centre/radius with no sanitizing observed, and 0x0081EF30 compares them with < / sorts via
// 0x0083DCF0, so a non-finite key leaves the original's order inconsistent too; we order them deterministically
// (finite key order unchanged, T-0429).
bool drawsBefore(const BlendedKey& a, const BlendedKey& b) {
    // Descending by key (larger first), total over NaN/inf: +inf, finite desc, NaN, -inf.
    const auto beforeByKey = [](float x, float y) {
        const auto keyClass = [](float v) {
            if (std::isnan(v)) {
                return 2;
            }
            if (std::isinf(v)) {
                return v > 0.0f ? 0 : 3;
            }
            return 1;
        };
        const int classX = keyClass(x);
        const int classY = keyClass(y);
        if (classX != classY) {
            return classX < classY;
        }
        return classX == 1 && x > y;
    };
    if (beforeByKey(a.key, b.key)) {
        return true;
    }
    if (beforeByKey(b.key, a.key)) {
        return false;
    }
    if (a.depthOnly != b.depthOnly) {
        return a.depthOnly;
    }
    if (a.priorityPlane != b.priorityPlane) {
        return a.priorityPlane < b.priorityPlane;
    }
    if (beforeByKey(a.batchKey, b.batchKey)) {
        return true;
    }
    if (beforeByKey(b.batchKey, a.batchKey)) {
        return false;
    }
    if (a.order != b.order) {
        return a.order < b.order;
    }
    if (a.materialLayer != b.materialLayer) {
        return a.materialLayer < b.materialLayer;
    }
    return a.batch < b.batch;
}

} // namespace detail

struct M2Renderer::Model {
    struct Batch {
        std::uint32_t firstIndex = 0, indexCount = 0;
        int texture = 0;
        int texture2 = -1; // sampled with uv1 when combiner is not None
        detail::TwoTextureCombiner combiner = detail::TwoTextureCombiner::None;
        std::uint16_t blendMode = 0, flags = 0;
        int pass = 0;
        int color = -1, transparency = -1, transform = -1; // indices into the model's tracks
        std::uint32_t textureType = 0; // M2Texture::type: != 0 is replaced per instance (ModelAppearance)
        std::uint16_t section = 0;     // skin section id (geoset)
        // What the client's scene sorts blended batches by (CM2Scene prepare 0x00821A20, docs/re/m2-scene.md).
        std::uint16_t baseBlend = 0;     // blend mode of the material's first layer: > 1 is always blended
        std::uint16_t materialLayer = 0; // M2Batch +0xC
        std::int8_t priorityPlane = 0;   // M2Batch +0x1
        std::uint8_t batchFlags = 0;     // M2Batch +0x0: 1 sort from the near side of the sort sphere, 2 the far
        std::uint16_t centreBone = 0;    // skin section +0x12
        glm::vec3 sortCentre{0.0f};      // skin section +0x20
        float sortRadius = 0.0f;         // skin section +0x2C
    };
    gx::Buffer vertices, indices;
    std::vector<Batch> batches;
    std::vector<BatchState> state; // parallel to batches
    glm::vec3 boundsMin{0.0f}, boundsMax{0.0f};

    M2Collision collision;          // what units run into
    formats::M2Model anim;          // animation data (vertices dropped)
    bool hasPointLights = false;    // any type-1 M2Light record (the others cannot reach the point-light list)
    std::string path;               // .m2 path (re-read to load .anim files)
    std::vector<Keys> sequenceKeys; // per data sequence
    std::size_t sequence = 0;       // Stand's data sequence
    bool skinned = false;           // bones move (or billboard): bind pose otherwise
    bool billboards = false;        // bone matrices depend on the viewer: computed per instance
    bool animatedBatches = false;
    std::vector<std::uint32_t> emitterTextures; // texture slot per particle emitter
    std::vector<std::uint32_t> ribbonTextures;  // texture slot of each ribbon's first texture
    std::vector<TextureRef> textures;           // what the batches and emitters show
    std::vector<glm::mat4> pose;                // CPU copy of the shared pose (particle emitters' bones)
    // Per batch, its sort centre through its bone (xyz, model space) and its sort radius scaled with the
    // bone (w): in the bind pose, and in the shared pose of this frame.
    std::vector<glm::vec4> bindSortPoints, poseSortPoints;
    bool sortByModel = false; // global flag 0x10: blended batches sort at the model's distance
    std::uint64_t poseFrame = ~std::uint64_t{0}, stateFrame = ~std::uint64_t{0};
    std::int32_t boneOffset = -1;

    [[nodiscard]] AnimTime timeAt(std::uint64_t globalMs) const {
        const auto duration = sequence < anim.sequences.size() ? anim.sequences[sequence].duration : 0;
        return {
            .sequence = sequence,
            .time = duration > 0 ? static_cast<std::uint32_t>(globalMs % duration) : 0,
            .global = globalMs,
        };
    }
    // Each batch's sort point (see bindSortPoints) with `bones`; a bone missing from them counts as identity.
    void sortPointsOf(std::span<const glm::mat4> bones, std::vector<glm::vec4>& out) const {
        out.resize(batches.size());
        for (std::size_t i = 0; i < batches.size(); ++i) {
            const auto& b = batches[i];
            if (b.centreBone < bones.size()) {
                const glm::mat4& bone = bones[b.centreBone];
                out[i] = glm::vec4(glm::vec3(bone * glm::vec4(b.sortCentre, 1.0f)),
                                   glm::length(glm::vec3(bone[0])) * b.sortRadius);
            } else {
                out[i] = glm::vec4(b.sortCentre, b.sortRadius);
            }
        }
    }
    void updateState(const AnimTime& t) { stateAt(t, state); }
    // Each batch's colour, transparency and texture transform at `t` into `out` (resized to the batches).
    void stateAt(const AnimTime& t, std::vector<BatchState>& out) const {
        out.resize(batches.size());
        const std::span<const std::uint32_t> loops = anim.globalLoops;
        for (std::size_t i = 0; i < batches.size(); ++i) {
            const auto& b = batches[i];
            auto& st = out[i];
            st.color = glm::vec4(1.0f);
            if (b.color >= 0) {
                const auto& c = anim.colors[static_cast<std::size_t>(b.color)];
                st.color =
                    glm::vec4(sampleTrack(c.color, t, loops, glm::vec3(1.0f)), sampleTrack(c.alpha, t, loops, 1.0f));
            }
            if (b.transparency >= 0) {
                st.color.a *= sampleTrack(anim.transparency[static_cast<std::size_t>(b.transparency)], t, loops, 1.0f);
            }
            if (b.transform >= 0) {
                const glm::mat4 m =
                    textureMatrix(anim.textureTransforms[static_cast<std::size_t>(b.transform)], t, loops);
                st.uvRow0 = glm::vec4(m[0][0], m[1][0], m[3][0], 0.0f);
                st.uvRow1 = glm::vec4(m[0][1], m[1][1], m[3][1], 0.0f);
            }
        }
    }

    // Takes over what the renderer keeps of the parsed model: the data sequence it plays (and
    // whether its keys are loaded), the animation tracks, and the collision mesh. The vertex
    // arrays are dropped; they are on the GPU by now.
    void adopt(formats::M2Model&& m2, std::size_t dataSequence, bool sequenceKeysLoaded) {
        sequence = dataSequence;
        skinned = !m2.bones.empty() && hasAnimatedBones(m2, sequence);
        billboards = skinned && hasBillboards(m2);
        const auto animated = [](const auto& track) { return !track.empty(); };
        animatedBatches = std::ranges::any_of(batches, [&](const Batch& b) {
            return (b.color >= 0 && (animated(m2.colors[static_cast<std::size_t>(b.color)].color) ||
                                     animated(m2.colors[static_cast<std::size_t>(b.color)].alpha))) ||
                   b.transparency >= 0 || b.transform >= 0;
        });
        state.resize(batches.size());
        sequenceKeys.resize(m2.sequences.size());
        for (std::size_t i = 0; i < m2.sequences.size(); ++i) {
            sequenceKeys[i] = m2.isExternal(i) ? Keys::Missing : Keys::Loaded;
        }
        if (sequence < sequenceKeys.size()) {
            sequenceKeys[sequence] = sequenceKeysLoaded ? Keys::Loaded : Keys::Failed;
        }
        collision = M2Collision::from(m2);
        m2.collisionIndices = {};
        m2.collisionPositions = {};
        m2.vertices = {};
        sortByModel = (m2.globalFlags & 0x10u) != 0;
        hasPointLights = std::ranges::any_of(m2.lights, [](const auto& light) { return light.type == 1; });
        anim = std::move(m2);
        sortPointsOf({}, bindSortPoints);
        updateState(timeAt(0));
    }
};

// Defined here, not in the header: Model is only forward-declared there, and a constructor needs the
// member's destructor (for unwinding), which needs the complete type.
// Reads .anim files (and the .m2 their track headers live in) on its own thread, so the first time a
// unit plays an animation the main thread does not wait on the archives (T-0202).
struct M2Renderer::AnimReader {
    struct Request {
        std::string model; // Model::path
        std::size_t sequence = 0;
        std::string animPath;
    };
    struct Result {
        Request request;
        std::expected<std::vector<std::uint8_t>, vfs::ReadError> m2 = std::unexpected(vfs::ReadError{}),
                                                                 anim = std::unexpected(vfs::ReadError{});
    };

    explicit AnimReader(const vfs::FileSystem& fs)
        : m_fs(fs), m_thread([this](const std::stop_token& stop) { run(stop); }) {}

    void request(Request r) {
        {
            std::scoped_lock const lock(m_mutex);
            m_requests.push_back(std::move(r));
        }
        m_wake.notify_one();
    }
    std::vector<Result> poll() {
        std::scoped_lock const lock(m_mutex);
        return std::exchange(m_done, {});
    }

private:
    void run(const std::stop_token& stop) {
        while (true) {
            Request next;
            {
                std::unique_lock lock(m_mutex);
                if (!m_wake.wait(lock, stop, [&] { return !m_requests.empty(); })) {
                    return;
                }
                next = std::move(m_requests.front());
                m_requests.pop_front();
            }
            Result r;
            r.request = std::move(next);
            r.m2 = m_fs.read(r.request.model);
            r.anim = m_fs.read(r.request.animPath);
            std::scoped_lock const lock(m_mutex);
            m_done.push_back(std::move(r));
        }
    }

    const vfs::FileSystem& m_fs;
    std::mutex m_mutex;
    std::condition_variable_any m_wake;
    std::deque<Request> m_requests;
    std::vector<Result> m_done;
    std::jthread m_thread; // last: started after everything it uses, stopped and joined first
};

M2Renderer::M2Renderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                       const FrameUniforms& uniforms)
    : m_device(device), m_fs(fs), m_textures(textures), m_uniforms(uniforms),
      m_animReader(std::make_unique<AnimReader>(fs)) {}

std::expected<std::unique_ptr<M2Renderer>, std::string>
M2Renderer::create(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                   const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat) {
    auto renderer = std::unique_ptr<M2Renderer>(new M2Renderer(device, fs, textures, uniforms));
    if (auto ok = renderer->init(colorFormat, depthFormat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    return renderer;
}

// The batch pipelines: opaque, alpha, additive and the zfill prepass's depth-only one, with culling and depth state
// set per batch (drawBatch).
void M2Renderer::createPipelines(vk::Format colorFormat, vk::Format depthFormat) {
    const std::array bindings = {
        vk::VertexInputBindingDescription{
            .binding = 0,
            .stride = sizeof(Vertex),
            .inputRate = vk::VertexInputRate::eVertex,
        },
    };
    const std::array attributes = {
        vk::VertexInputAttributeDescription{
            .location = 0,
            .binding = 0,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = offsetof(Vertex, pos),
        },
        vk::VertexInputAttributeDescription{
            .location = 1,
            .binding = 0,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = offsetof(Vertex, normal),
        },
        vk::VertexInputAttributeDescription{
            .location = 2,
            .binding = 0,
            .format = vk::Format::eR32G32Sfloat,
            .offset = offsetof(Vertex, uv),
        },
        vk::VertexInputAttributeDescription{
            .location = 5,
            .binding = 0,
            .format = vk::Format::eR32G32Sfloat,
            .offset = offsetof(Vertex, uv1),
        },
        vk::VertexInputAttributeDescription{
            .location = 3,
            .binding = 0,
            .format = vk::Format::eR8G8B8A8Uint,
            .offset = offsetof(Vertex, bones),
        },
        vk::VertexInputAttributeDescription{
            .location = 4,
            .binding = 0,
            .format = vk::Format::eR8G8B8A8Unorm,
            .offset = offsetof(Vertex, weights),
        },
    };
    const auto pipeline = [&](gx::BlendKind kind) {
        return gx::createMeshPipeline(m_device.device(), {
                                                             .vertexShader = kM2Vert,
                                                             .fragmentShader = kM2Frag,
                                                             .bindings = bindings,
                                                             .attributes = attributes,
                                                             .layout = *m_layout,
                                                             .colorFormat = colorFormat,
                                                             .depthFormat = depthFormat,
                                                             .blend = kind,
                                                             .dynamicCullMode = true,
                                                             .dynamicDepth = true,
                                                         });
    };
    const std::array kinds{gx::BlendKind::Opaque, gx::BlendKind::Alpha, gx::BlendKind::Additive};
    for (std::size_t i = 0; i < 3; ++i) {
        m_pipelines[i] = pipeline(kinds[i]);
    }
    m_depthPipeline = pipeline(gx::BlendKind::DepthOnly);
}

std::expected<void, std::string> M2Renderer::init(vk::Format colorFormat, vk::Format depthFormat) {
    const auto& device = m_device;
    const vk::PushConstantRange push{
        .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
        .offset = 0,
        .size = sizeof(PushConstants),
    };
    const auto& dev = device.device();
    const vk::DescriptorSetLayoutBinding boneBinding{
        .binding = 0,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, // mapLight: m2.frag
    };
    m_boneLayout = vk::raii::DescriptorSetLayout(dev, {.bindingCount = 1, .pBindings = &boneBinding});
    const vk::DescriptorPoolSize poolSize{
        .type = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = gx::Renderer::kFramesInFlight,
    };
    m_bonePool = vk::raii::DescriptorPool(dev, {
                                                   .flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                   .maxSets = gx::Renderer::kFramesInFlight,
                                                   .poolSizeCount = 1,
                                                   .pPoolSizes = &poolSize,
                                               });
    for (std::uint32_t i = 0; i < gx::Renderer::kFramesInFlight; ++i) {
        BoneFrame f;
        auto boneBuf = gx::Buffer::create(device, kMaxBoneMatrices * sizeof(glm::mat4),
                                          vk::BufferUsageFlagBits::eStorageBuffer, true);
        if (!boneBuf) {
            return std::unexpected(std::format("bone buffer (frame {}): {}", i, boneBuf.error()));
        }
        f.buffer = std::move(*boneBuf);
        const vk::DescriptorSetLayout layout = *m_boneLayout;
        f.set = std::move(vk::raii::DescriptorSets(
            dev, {.descriptorPool = *m_bonePool, .descriptorSetCount = 1, .pSetLayouts = &layout})[0]);
        const vk::DescriptorBufferInfo info{.buffer = f.buffer.handle(), .offset = 0, .range = f.buffer.size()};
        dev.updateDescriptorSets(
            vk::WriteDescriptorSet{
                .dstSet = *f.set,
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo = &info,
            },
            {});
        m_boneFrames.push_back(std::move(f));
    }
    const std::array setLayouts = {m_uniforms.layout(), m_textures.layout(), *m_boneLayout};
    m_layout =
        vk::raii::PipelineLayout(device.device(), {
                                                      .setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                                      .pSetLayouts = setLayouts.data(),
                                                      .pushConstantRangeCount = 1,
                                                      .pPushConstantRanges = &push,
                                                  });
    createPipelines(colorFormat, depthFormat);
    if (auto particles = ParticleSystem::create(device, m_textures, m_uniforms, colorFormat, depthFormat); particles) {
        m_particles = std::move(*particles);
    } else {
        log::warn("m2: particles disabled: {}", particles.error());
    }
    if (auto ribbons = RibbonSystem::create(device, m_textures, m_uniforms, colorFormat, depthFormat); ribbons) {
        m_ribbons = std::move(*ribbons);
    } else {
        log::warn("m2: ribbons disabled: {}", ribbons.error());
    }
    return {};
}

// Owned by World, which waits for the GPU (and empties the device's retire queue) before destroying it.
M2Renderer::~M2Renderer() {
    m_boneFrames.clear(); // sets before their pool
}

namespace {

// An index into one of the model's tables through its lookup table, or -1.
int lookupIndex(const std::vector<std::int16_t>& table, std::size_t i, std::size_t count) {
    if (i >= table.size() || table[i] < 0 || std::cmp_greater_equal(table[i], count)) {
        return -1;
    }
    return static_cast<int>(table[i]);
}

// orig: 0x00821A20 takes the blend mode of the batch's first material layer.
std::uint16_t baseBlendOf(const formats::M2Model& m2, const formats::M2Batch& b, const formats::M2Material& material) {
    if (b.materialLayer <= b.materialIndex) {
        const std::size_t base = std::size_t{b.materialIndex} - b.materialLayer;
        if (base < m2.materials.size()) {
            return m2.materials[base].blendMode;
        }
    }
    return material.blendMode;
}

int colorIndexOf(const formats::M2Model& m2, const formats::M2Batch& b) {
    if (b.colorIndex >= 0 && std::cmp_less(b.colorIndex, m2.colors.size())) {
        return b.colorIndex;
    }
    return -1;
}

SamplerMode samplerModeOf(const formats::M2Texture& tex) {
    return static_cast<SamplerMode>((((tex.flags & 1u) != 0u) ? 0 : 1) | (((tex.flags & 2u) != 0u) ? 0 : 2));
}

int acquireTextureSlot(const formats::M2Texture& tex, TextureCache& cache, gx::Uploader& uploader,
                       std::vector<TextureRef>& textures) {
    textures.push_back(cache.acquire(tex.filename, uploader, samplerModeOf(tex)));
    return static_cast<int>(textures.back().slot());
}

} // namespace

// One draw batch per skin batch, sorted by pass: opaque first, then alpha, then additive; within a
// pass the file order is kept. The blended ones are sorted again each frame, as the client's scene does.
void M2Renderer::addBatches(Model& model, const formats::M2Model& m2, const formats::M2Skin& skin,
                            gx::Uploader& uploader) {
    for (const auto& b : skin.batches) {
        if (b.skinSectionIndex >= skin.sections.size()) {
            continue;
        }
        const auto& section = skin.sections[b.skinSectionIndex];
        Model::Batch batch;
        batch.firstIndex = section.indexStart;
        batch.indexCount = section.indexCount;
        const auto& material =
            b.materialIndex < m2.materials.size() ? m2.materials[b.materialIndex] : formats::M2Material{};
        batch.blendMode = material.blendMode;
        batch.flags = material.flags;
        batch.pass = detail::passOf(material.blendMode);
        batch.baseBlend = baseBlendOf(m2, b, material);
        batch.materialLayer = b.materialLayer;
        batch.priorityPlane = b.priorityPlane;
        batch.batchFlags = b.flags;
        batch.centreBone = section.centreBone;
        batch.sortCentre = glm::vec3(section.sortCentre[0], section.sortCentre[1], section.sortCentre[2]);
        batch.sortRadius = section.sortRadius;
        batch.texture = static_cast<int>(TextureCache::kFallbackSlot);
        batch.section = section.id;
        const auto two = detail::selectTwoTexture(m2, b);
        if (const int texIndex = lookupIndex(m2.textureLookup, b.textureComboIndex, m2.textures.size());
            texIndex >= 0) {
            const auto& tex = m2.textures[static_cast<std::size_t>(texIndex)];
            batch.textureType = tex.type;
            if (tex.type == 0) { // replaceable textures come from the instance's ModelAppearance
                batch.texture = acquireTextureSlot(tex, m_textures, uploader, model.textures);
            }
        }
        if (two.has_value()) {
            batch.texture2 = acquireTextureSlot(m2.textures[static_cast<std::size_t>(two->secondTexture)], m_textures,
                                                uploader, model.textures);
            batch.combiner = two->combiner;
        }
        batch.color = colorIndexOf(m2, b);
        batch.transparency = lookupIndex(m2.transparencyLookup, b.transparencyComboIndex, m2.transparency.size());
        batch.transform =
            lookupIndex(m2.textureTransformLookup, b.textureTransformComboIndex, m2.textureTransforms.size());
        model.batches.push_back(batch);
    }
    std::ranges::stable_sort(model.batches, {}, &Model::Batch::pass);
}

bool M2Renderer::hasModel(const std::string& path) const { return m_models.contains(m2Key(path)); }

M2Renderer::Model* M2Renderer::model(const std::string& path, gx::Uploader& uploader) {
    const auto key = m2Key(path);
    if (auto const it = m_models.find(key); it != m_models.end()) {
        return it->second.get();
    }
    auto& slot = m_models[key]; // a model that fails stays null: it is not retried
    const auto failed = [&] { return failModelLoad<Model>(m_resident, key); }; // nor prepared again by streaming

    // The streaming thread prepared the tile's models (TileAssets); anything else is prepared here.
    auto prepared = (m_assets != nullptr) ? TileAssets::take(m_assets->m2s, key) : std::nullopt;
    if (!prepared) {
        log::debug("m2: {} prepared on the main thread", key);
        prepared = prepareM2(m_fs, key);
    }
    if (!*prepared) {
        log::warn("m2: {}", (*prepared).error());
        return failed();
    }
    auto& p = **prepared;
    auto* m2 = &p.m2;
    const auto* skin = &p.skin;
    const auto* vertices = &p.vertices;
    const auto sequence = p.sequence;
    const auto sequenceKeysLoaded = p.standLoaded;

    auto model = std::make_unique<Model>();
    model->boundsMin = glm::vec3(m2->bounds[0], m2->bounds[1], m2->bounds[2]);
    model->boundsMax = glm::vec3(m2->bounds[3], m2->bounds[4], m2->bounds[5]);
    model->path = key;
    addBatches(*model, *m2, *skin, uploader);
    for (const auto& e : m2->particleEmitters) {
        std::uint32_t texture = TextureCache::kFallbackSlot;
        if (e.texture < m2->textures.size() && m2->textures[e.texture].type == 0) {
            model->textures.push_back(
                m_textures.acquire(m2->textures[e.texture].filename, uploader, SamplerMode::Clamp));
            texture = model->textures.back().slot();
        }
        model->emitterTextures.push_back(texture);
    }
    for (const auto& r : m2->ribbons) {
        // CM2Scene_DrawElements_Ribbon (0x00820F40) binds the record's first texture, with its own wrap flags.
        std::uint32_t texture = TextureCache::kFallbackSlot;
        if (!r.textures.empty() && r.textures[0] < m2->textures.size() && m2->textures[r.textures[0]].type == 0) {
            const auto& tex = m2->textures[r.textures[0]];
            model->textures.push_back(m_textures.acquire(tex.filename, uploader, samplerModeOf(tex)));
            texture = model->textures.back().slot();
        }
        model->ribbonTextures.push_back(texture);
    }
    model->adopt(std::move(*m2), sequence, sequenceKeysLoaded);

    const std::span<const std::uint16_t> indices = skin->indices;
    if (vertices->empty() || indices.empty()) {
        // Nothing to draw but its particles: most spell effects (Spells\Fire_Precast_Hand.m2 has an
        // empty skin). Kept without a mesh; drawOpaque and drawBlended bind buffers per batch, and there are none.
        if (model->anim.particleEmitters.empty()) {
            return failed();
        }
        slot = std::move(model);
        if (m_resident != nullptr) {
            m_resident->add(key);
        }
        return slot.get();
    }
    auto mesh = gx::createMesh(m_device, uploader, std::span(*vertices), indices);
    if (!mesh) {
        log::error("m2: {}", mesh.error());
        return failed();
    }
    model->vertices = std::move(mesh->vertices);
    model->indices = std::move(mesh->indices);
    slot = std::move(model);
    if (m_resident != nullptr) {
        m_resident->add(key);
    }
    return slot.get();
}

void M2Renderer::add(const DoodadInstance& d, bool outdoor, gx::Uploader& uploader) {
    Model* m = model(d.model, uploader);
    if (m == nullptr) {
        return;
    }
    Instance inst{
        .model = m,
        .position = d.position,
        .rotationScale = d.rotationScale,
        .centre = {},
        .radius = 0.0,
        .outdoor = outdoor,
        .owner = d.owner,
        .wmoDoodad = d.wmoDoodad,
        .appearance = nullptr,
        .animator = {},
        .id = m_nextInstanceId++,
        .local = d.local,
        .client = d.client,
        .state = {},
    };
    const glm::vec3 centre = (m->boundsMin + m->boundsMax) * 0.5f;
    inst.centre = d.position + glm::dvec3(d.rotationScale * centre);
    const float scale = glm::length(d.rotationScale[0]);
    inst.radius = glm::length(m->boundsMax - m->boundsMin) * 0.5 * scale;
    inst.zfill = detail::keepsZFill(d.rotationScale, m->boundsMax - m->boundsMin);
    inst.mapLight = d.mapLight;
    m_residency.acquire(m->path);
    m_instances.push_back(inst);
    m_collisionStale = true;
}

void M2Renderer::addPlacements(std::span<const formats::AdtDoodadPlacement> placements, gx::Uploader& uploader) {
    for (const auto& p : placements) {
        if (!m_placedIds.insert(p.uniqueId).second) {
            continue;
        }
        const auto placement = doodadPlacementToWorld(p.position, p.rotation, p.scale);
        add(
            {
                .model = p.model,
                .position = placement.position,
                .rotationScale = placement.rotation * p.scale,
                .owner = p.uniqueId,
                .client = placement,
            },
            true, uploader);
    }
}

void M2Renderer::indexCollision() const {
    if (!m_collisionStale) {
        return;
    }
    m_collisionGrid.clear();
    for (std::size_t i = 0; i < m_instances.size(); ++i) {
        const auto& inst = m_instances[i];
        if (inst.model->collision.empty() || inst.local) {
            continue; // both queries skip it (a movable WMO's doodad: setOwnerPlacement)
        }
        const auto [centre, radius] = collisionSphere(inst.model->collision, inst.position, inst.rotationScale);
        // A yard more than the queries' own sphere tests, so rounding can't drop a candidate they keep.
        m_collisionGrid.insert(static_cast<std::uint32_t>(i), centre, radius + 1.0);
    }
    m_collisionStale = false;
}

std::optional<double> M2Renderer::floorBelow(const glm::dvec3& point) const {
    indexCollision();
    std::optional<double> best;
    m_collisionGrid.forEachAt({point.x, point.y}, [&](std::uint32_t i) {
        const auto& inst = m_instances[i];
        if (const auto z = world::floorBelow(inst.model->collision, inst.position, inst.rotationScale, point);
            z && (!best || *z > *best)) {
            best = z;
        }
    });
    return best;
}

void M2Renderer::collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                    std::vector<CollisionTriangle>& out) const {
    indexCollision();
    // world::collisionTriangles keeps an instance whose sphere is within the box's own bounding sphere
    // (centre +- half its diagonal), so that square holds every candidate; ascending keeps the
    // instances' order, and so the triangles', as the walk over all of them had it.
    const glm::dvec3 centre = origin + glm::dvec3((lo + hi) * 0.5f);
    const double reach = glm::length(hi - lo) * 0.5;
    m_collisionGrid.query({centre.x - reach, centre.y - reach}, {centre.x + reach, centre.y + reach},
                          m_collisionCandidates);
    for (const auto i : m_collisionCandidates) {
        const auto& inst = m_instances[i];
        world::collisionTriangles(inst.model->collision, inst.position, inst.rotationScale, origin, lo, hi, out,
                                  inst.client ? &*inst.client : nullptr);
    }
}

void M2Renderer::remove(std::uint64_t owner) {
    std::erase_if(m_instances, [&](const Instance& i) {
        if (i.owner != owner) {
            return false;
        }
        m_residency.release(i.model->path, m_device.frame());
        return true;
    });
    m_collisionStale = true;
    if (owner >> 32 == 0) {
        m_placedIds.erase(static_cast<std::uint32_t>(owner));
    }
}

void M2Renderer::setOwnerPlacement(std::uint64_t owner, const Placement& placement) {
    for (auto& inst : m_instances) {
        if (inst.owner != owner || !inst.local) {
            continue;
        }
        inst.position = placement.position + glm::dvec3(placement.rotation * glm::vec3(inst.local->position));
        inst.rotationScale = placement.rotation * inst.local->rotation;
        const glm::vec3 centre = (inst.model->boundsMin + inst.model->boundsMax) * 0.5f;
        inst.centre = inst.position + glm::dvec3(inst.rotationScale * centre);
    }
}

UnitId M2Renderer::addUnit(const std::string& path, std::shared_ptr<const ModelAppearance> appearance,
                           gx::Uploader& uploader, bool mapEntity) {
    Model* m = model(path, uploader);
    if (m == nullptr) {
        return 0;
    }
    const UnitId id = m_nextUnit++;
    m_residency.acquire(m->path);
    m_units.emplace(id, Instance{
                            .model = m,
                            .position = glm::dvec3(0.0),
                            .rotationScale = glm::mat3(1.0f),
                            .centre = {},
                            .radius = 0.0,
                            .outdoor = false,
                            .owner = 0,
                            .appearance = std::move(appearance),
                            .animator = UnitAnimator(m->anim),
                            .id = m_nextInstanceId++,
                            .mapEntity = mapEntity,
                            .state = {},
                        });
    setUnitTransform(id, glm::dvec3(0.0), 0.0f);
    setUnitAnimation(id, 0);
    return id;
}

void M2Renderer::setUnitTransform(UnitId id, const glm::dvec3& position, float orientation, float scale) {
    setUnitTransform(id, position, glm::angleAxis(orientation, glm::vec3(0.0f, 0.0f, 1.0f)), scale);
}

void M2Renderer::setUnitTransform(UnitId id, const glm::dvec3& position, const glm::quat& rotation, float scale) {
    const auto it = m_units.find(id);
    if (it == m_units.end()) {
        return;
    }
    auto& inst = it->second;
    inst.position = position;
    inst.rotationScale = glm::mat3_cast(rotation) * scale;
    const glm::vec3 centre = (inst.model->boundsMin + inst.model->boundsMax) * 0.5f;
    inst.centre = position + glm::dvec3(inst.rotationScale * centre);
    inst.radius = std::max(1.0, glm::length(inst.model->boundsMax - inst.model->boundsMin) * 0.5 * scale);
    if (inst.mapEntity) { // orig: CMapEntity_ModelBounds 0x007BDB10 runs on each placement
        inst.zfill = detail::keepsZFill(inst.rotationScale, inst.model->boundsMax - inst.model->boundsMin);
    }
}

std::optional<UnitBounds> M2Renderer::unitBounds(UnitId id) const {
    const auto it = m_units.find(id);
    if (it == m_units.end()) {
        return std::nullopt;
    }
    const Instance& inst = it->second;
    // The current sequence's box: the header's covers every animation (a human's is 4 yards tall).
    const auto& sequences = inst.model->anim.sequences;
    if (inst.animator.isPlaying() && inst.animator.sequence() < sequences.size()) {
        const auto& b = sequences[inst.animator.sequence()].bounds;
        if (b[3] > b[0] && b[5] > b[2]) {
            return UnitBounds{
                .position = inst.position,
                .axes = inst.rotationScale,
                .min = glm::vec3(b[0], b[1], b[2]),
                .max = glm::vec3(b[3], b[4], b[5]),
            };
        }
    }
    return UnitBounds{
        .position = inst.position,
        .axes = inst.rotationScale,
        .min = inst.model->boundsMin,
        .max = inst.model->boundsMax,
    };
}

void M2Renderer::removeUnit(UnitId id) {
    std::vector<std::pair<UnitId, bool>> pending{{id, false}};
    while (!pending.empty()) {
        const auto [unit, postOrder] = pending.back();
        pending.pop_back();
        if (!postOrder) {
            std::vector<UnitId> children;
            if (const auto it = m_children.find(unit); it != m_children.end()) {
                children = std::move(it->second);
                m_children.erase(it);
            }
            pending.emplace_back(unit, true);
            for (const auto child : std::views::reverse(children)) {
                pending.emplace_back(child, false);
            }
            continue;
        }

        if (const auto it = m_attached.find(unit); it != m_attached.end()) {
            if (const auto siblings = m_children.find(it->second.parent); siblings != m_children.end()) {
                std::erase(siblings->second, unit);
            }
            m_attached.erase(it);
        }
        if (const auto it = m_units.find(unit); it != m_units.end()) {
            m_residency.release(it->second.model->path, m_device.frame());
            m_units.erase(it);
        }
    }
}

// The particle system forgets an instance 600 frames after its last update (kForgetAfterFrames), well
// inside the grace period, so no particle state points at a model freed here.
// A freed model's textures go idle with it.
void M2Renderer::collect() {
    m_lightSources.clear();
    m_lightBones.clear();
    collectIdleModels(*this, "m2");
}

UnitId M2Renderer::attachUnit(UnitId parent, std::uint32_t attachmentId, const std::string& path,
                              std::shared_ptr<const ModelAppearance> appearance, gx::Uploader& uploader) {
    const auto p = m_units.find(parent);
    if (p == m_units.end() || (p->second.model->anim.findAttachment(attachmentId) == nullptr)) {
        return 0;
    }
    const auto id = addUnit(path, std::move(appearance), uploader);
    if (id == 0) {
        return 0;
    }
    m_attached.emplace(id, Attached{
                               .parent = parent,
                               .attachmentId = attachmentId,
                               .seat = std::nullopt,
                               .hidePassenger = false,
                           });
    m_children[parent].push_back(id);
    return id;
}

void M2Renderer::detachUnit(UnitId child) {
    const auto it = m_attached.find(child);
    if (it == m_attached.end()) {
        return;
    }
    if (m_children.contains(it->second.parent)) {
        std::erase(m_children.at(it->second.parent), child);
    }
    m_attached.erase(it);
}

bool M2Renderer::attachRider(UnitId mount, UnitId rider, float scale) {
    if (mount == rider || !m_units.contains(mount) || !m_units.contains(rider)) {
        return false;
    }
    if (const auto it = m_attached.find(rider);
        it != m_attached.end() && it->second.parent == mount && !it->second.seat && it->second.attachmentId == 0) {
        it->second.scale = scale;
        return true;
    }
    detachUnit(rider);
    m_attached.emplace(rider, Attached{
                                  .parent = mount,
                                  .attachmentId = 0,
                                  .seat = std::nullopt,
                                  .hidePassenger = false,
                                  .scale = scale,
                              });
    m_children[mount].push_back(rider);
    return true;
}

bool M2Renderer::attachExistingUnit(UnitId parent, UnitId child, const VehicleSeatPose& seat) {
    if (parent == child || !m_units.contains(parent) || !m_units.contains(child)) {
        return false;
    }
    detachUnit(child);
    const auto attachment = vehicleSeatAttachmentId(seat.vehicleAttachmentId);
    m_attached.emplace(child, Attached{
                                  .parent = parent,
                                  .attachmentId = attachment.value_or(0xFFFFFFFF),
                                  .seat = seat,
                                  .hidePassenger = (seat.flags & kSeatFlagHidePassenger) != 0,
                              });
    m_children[parent].push_back(child);
    return true;
}

// orig: the client hangs item models on M2 attachment points (CCharacterComponent -> FUN_004EAA70),
// and seats a passenger on the vehicle's attachment bone after mapping VehicleSeat +8 through
// DAT_00A2D3F0 (FUN_007493B0 0x007493B0). The child's model space is that bone's frame, rotated by
// the seat's yaw/pitch/roll (FUN_007490F0 0x007490F0). Uses the parent's bones from m_boneScratch.
void M2Renderer::placeChildren(UnitId parent, const Instance& parentInst) {
    const auto it = m_children.find(parent);
    if (it == m_children.end()) {
        return;
    }
    for (const auto child : it->second) {
        auto& attached = m_attached.at(child);
        auto const c = m_units.find(child);
        if (c == m_units.end()) {
            continue;
        }
        const auto* point = parentInst.model->anim.findAttachment(attached.attachmentId);
        if (!attached.seat && (point == nullptr || point->bone >= m_boneScratch.size())) {
            continue;
        }
        glm::mat4 basis(1.0f);
        if (point != nullptr && point->bone < m_boneScratch.size()) {
            basis = m_boneScratch[point->bone];
        }
        glm::vec3 local(0.0f);
        if (attached.seat) {
            std::optional<glm::vec3> passengerPosition;
            if (attached.seat->passengerAttachmentId) {
                // 0x00748400 reads the passenger model's attachment bind position and stores its
                // negation in the passenger record; it never transforms that position by a bone.
                const auto* passenger = c->second.model->anim.findAttachment(*attached.seat->passengerAttachmentId);
                if (passenger != nullptr) {
                    passengerPosition =
                        glm::vec3(passenger->position[0], passenger->position[1], passenger->position[2]);
                }
            }
            local = vehicleSeatOffset(*attached.seat, passengerPosition);
        } else {
            local = glm::vec3(point->position[0], point->position[1], point->position[2]);
        }
        const glm::vec3 at = glm::vec3(basis * glm::vec4(local, 1.0f));
        auto& inst = c->second;
        inst.position = parentInst.position + glm::dvec3(parentInst.rotationScale * at);
        glm::mat3 rotation = parentInst.rotationScale * glm::mat3(basis);
        if (attached.seat) {
            rotation = rotation * glm::mat3(vehicleSeatRotation(*attached.seat));
        }
        inst.rotationScale = rotation * attached.scale;
        const glm::vec3 centre = (inst.model->boundsMin + inst.model->boundsMax) * 0.5f;
        inst.centre = inst.position + glm::dvec3(inst.rotationScale * centre);
        inst.radius = std::max(0.5, glm::length(inst.model->boundsMax - inst.model->boundsMin) * 0.5);
        attached.placedFrame = m_frameId;
    }
}

// The attachment's place in the world: its bone's transform this frame when `posed` (the bones are in
// m_boneScratch right after the unit's visit), else the bind pose.
std::optional<glm::dvec3> M2Renderer::attachmentPoint(const Instance& inst, std::uint32_t attachmentId,
                                                      bool posed) const {
    const auto* point = inst.model->anim.findAttachment(attachmentId);
    if (point == nullptr) {
        return std::nullopt;
    }
    glm::vec3 at(point->position[0], point->position[1], point->position[2]);
    if (posed && point->bone < m_boneScratch.size()) {
        at = glm::vec3(m_boneScratch[point->bone] * glm::vec4(at, 1.0f));
    }
    return inst.position + glm::dvec3(inst.rotationScale * at);
}

std::optional<glm::dvec3> M2Renderer::unitPoint(UnitId id, const UnitPoint& point) const {
    const auto it = m_units.find(id);
    if (it == m_units.end()) {
        return std::nullopt;
    }
    const Instance& inst = it->second;
    const auto& anim = inst.model->anim;
    std::uint16_t bone = 0;
    glm::vec3 at{0.0f};
    if (point.kind == UnitPoint::Kind::Event) {
        const auto* event = anim.findEvent(point.id);
        if (event == nullptr) {
            return std::nullopt;
        }
        bone = event->bone;
        at = glm::vec3(event->position[0], event->position[1], event->position[2]);
    } else {
        const auto* attachment = anim.findAttachment(point.id);
        if (attachment == nullptr) {
            return std::nullopt;
        }
        bone = attachment->bone;
        at = glm::vec3(attachment->position[0], attachment->position[1], attachment->position[2]);
    }
    const bool posed = id == m_tracked && bone < m_trackedBones.size();
    const glm::mat4 boneMatrix = posed ? m_trackedBones[bone] : glm::mat4(1.0f);
    at = glm::vec3(boneMatrix * glm::vec4(at, 1.0f)) + glm::mat3(boneMatrix) * point.offset;
    return inst.position + glm::dvec3(inst.rotationScale * at);
}

// orig: the frame CM2Model_SetLocalTransform writes to model+0xB4 (0x0082DD80, via FUN_00824A80), which
// 0x006F1D20 reads through model+0x28+0xC4. It starts at Rz(facing), then
// row1 = normalize(cross(up, row0)), row0 = cross(row1, up), row2 = up. The client only opens the gate for a
// loaded model with flag 0x8000, set with that frame; a model with $AIM is the application's equivalent. The solve
// ignores translation, but keeping it makes the matrix a complete instance transform.
std::optional<glm::mat4> M2Renderer::unitAimMatrix(UnitId id, float facing, glm::vec3 up) const {
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr ||
        it->second.model->anim.findEvent(formats::kEventAim) == nullptr) {
        return std::nullopt;
    }
    if (glm::length(up) <= 1e-6f) {
        return std::nullopt;
    }
    up = glm::normalize(up);
    const glm::vec3 forward(std::cos(facing), std::sin(facing), 0.0f);
    const glm::vec3 row1 = glm::normalize(glm::cross(up, forward));
    if (!std::isfinite(row1.x) || !std::isfinite(row1.y) || !std::isfinite(row1.z)) {
        return std::nullopt;
    }
    const glm::vec3 row0 = glm::cross(row1, up);
    const auto& position = it->second.position;
    // GLM stores columns; the client's matrix stores rows, so column i is client row i (the transpose).
    return glm::mat4(glm::vec4(row0.x, row0.y, row0.z, 0.0f), glm::vec4(row1.x, row1.y, row1.z, 0.0f),
                     glm::vec4(up.x, up.y, up.z, 0.0f),
                     glm::vec4(static_cast<float>(position.x), static_cast<float>(position.y),
                               static_cast<float>(position.z), 1.0f));
}

std::optional<glm::dvec3> M2Renderer::unitAimEventPoint(UnitId id, float facing, glm::vec3 up) const {
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr) {
        return std::nullopt;
    }
    const auto* event = it->second.model->anim.findEvent(formats::kEventAim);
    if (event == nullptr) {
        return std::nullopt;
    }
    const auto frame = unitAimMatrix(id, facing, up);
    if (!frame) {
        return std::nullopt;
    }
    glm::vec3 at(event->position[0], event->position[1], event->position[2]);
    // orig: CM2Model_PlaceEvent 0x008317E0 poses the event by its bone ((bone & 0xffff) * 0x40 + model+0x98),
    // then places it through the model's local frame (header+0xC4, the copy of model+0xB4).
    if (id == m_tracked && event->bone < m_trackedBones.size()) {
        at = glm::vec3(m_trackedBones[event->bone] * glm::vec4(at, 1.0f));
    }
    return glm::dvec3(*frame * glm::vec4(at, 1.0f));
}

void M2Renderer::keepTrackedPose(UnitId id, bool posed) {
    if (id == m_tracked) {
        m_trackedBones.assign(m_boneScratch.begin(), posed ? m_boneScratch.end() : m_boneScratch.begin());
    }
}

std::optional<glm::dvec3> M2Renderer::unitCollisionCentre(UnitId id) const {
    const auto it = m_units.find(id);
    if (it == m_units.end()) {
        return std::nullopt;
    }
    const auto& box = it->second.model->anim.collisionBox;
    const glm::vec3 centre((box[0] + box[3]) * 0.5f, (box[1] + box[4]) * 0.5f, (box[2] + box[5]) * 0.5f);
    return it->second.position + glm::dvec3(it->second.rotationScale * centre);
}

std::optional<glm::dvec3> M2Renderer::unitNamePoint(UnitId id) const {
    const auto it = m_units.find(id);
    return it != m_units.end() ? it->second.namePoint : std::nullopt;
}

std::optional<glm::dvec3> M2Renderer::unitAttachmentPoint(UnitId id, std::uint32_t attachmentId) const {
    const auto it = m_units.find(id);
    if (it == m_units.end()) {
        return std::nullopt;
    }
    const auto* point = it->second.model->anim.findAttachment(attachmentId);
    if (point == nullptr) {
        return std::nullopt;
    }
    const bool posed = id == m_tracked && point->bone < m_trackedBones.size();
    const glm::mat4 bone = posed ? m_trackedBones[point->bone] : glm::mat4(1.0f);
    const glm::vec3 at = bone * glm::vec4(point->position[0], point->position[1], point->position[2], 1.0f);
    return it->second.position + glm::dvec3(it->second.rotationScale * at);
}

M2Renderer::Keys M2Renderer::ensureSequence(Model& model, std::size_t sequence) {
    if (sequence >= model.sequenceKeys.size()) {
        return Keys::Failed;
    }
    auto& keys = model.sequenceKeys[sequence];
    if (keys != Keys::Missing) {
        return keys;
    }
    keys = Keys::Loading; // asked once
    const auto& seq = model.anim.sequences[sequence];
    m_animReader->request({
        .model = model.path,
        .sequence = sequence,
        .animPath = formats::m2AnimPath(model.path, seq.id, seq.variation),
    });
    return keys;
}

void M2Renderer::applyAnimFiles() {
    for (auto& r : m_animReader->poll()) {
        const auto it = m_models.find(r.request.model);
        if (it == m_models.end() || !it->second) {
            continue; // freed meanwhile: asked again if it comes back
        }
        auto& model = *it->second;
        if (r.request.sequence >= model.sequenceKeys.size()) { // as ensureSequence bounds it
            continue;
        }
        auto& keys = model.sequenceKeys[r.request.sequence];
        if (keys == Keys::Loaded) {
            continue;
        }
        keys = Keys::Failed;
        if (!r.m2 || !r.anim) {
            log::warn("m2: {} not found", r.request.animPath);
        } else if (auto loaded = formats::loadM2Anim(model.anim, *r.m2, r.request.sequence, *r.anim); !loaded) {
            log::warn("m2: {}: {}", r.request.animPath, loaded.error());
        } else {
            keys = Keys::Loaded;
        }
        log::debug("m2: {} read off the main thread", r.request.animPath);
    }
    startUnitsWithKeys();
}

// The units' animations (and upper-body ones) waiting for keys that are now in start; ones whose keys failed are
// dropped.
void M2Renderer::startUnitsWithKeys() {
    for (auto& [id, inst] : m_units) {
        for (std::uint32_t keyBone = 0; keyBone <= UnitAnimator::kMaxKeyBone; ++keyBone) {
            if (const auto layer = inst.animator.layerPendingSequence(keyBone)) {
                if (const auto state = ensureSequence(*inst.model, *layer); state == Keys::Loaded) {
                    inst.animator.startLayerPending(keyBone);
                } else if (state != Keys::Loading) {
                    inst.animator.clearLayerPending(keyBone);
                }
            }
        }
        const auto& pending = inst.animator.pending();
        if (!pending) {
            continue;
        }
        const auto p = *pending;
        const auto state = ensureSequence(*inst.model, inst.model->anim.dataSequence(p.index));
        if (state == Keys::Loading) {
            continue;
        }
        if (state == Keys::Loaded) {
            inst.animator.startPending();
            log::debug("m2: unit {} starts animation {} (its keys came in)", id, p.animation);
        } else {
            inst.animator.clearPending();
        }
    }
}

void M2Renderer::setUnitAnimationTier(UnitId id, std::uint8_t tier) {
    if (const auto it = m_units.find(id); it != m_units.end()) {
        it->second.animationTier = tier;
    }
}

std::optional<std::uint16_t> M2Renderer::unitMappedAnimation(UnitId id, std::uint16_t animationId) const {
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr) {
        return std::nullopt;
    }
    const UnitAnimator& animator = it->second.animator;
    const auto has = [&](std::uint16_t a) { return animator.hasAnimation(a); };
    if (m_animationMap == nullptr) {
        return has(animationId) ? std::optional(animationId) : std::nullopt;
    }
    return m_animationMap->map(animationId, it->second.animationTier, has);
}

UnitAnimator::KeyStatus M2Renderer::keyStatus(Keys keys) {
    switch (keys) {
    case Keys::Loaded: return UnitAnimator::KeyStatus::Ready;
    case Keys::Loading: return UnitAnimator::KeyStatus::Pending;
    default: return UnitAnimator::KeyStatus::Failed;
    }
}

bool M2Renderer::setUnitAnimation(UnitId id, std::uint16_t animationId, bool loop, float rate) {
    const auto it = m_units.find(id);
    if (it == m_units.end()) {
        return false;
    }
    auto& inst = it->second;
    Model& m = *inst.model;
    // orig: every animation a unit plays goes through CGUnit_C_MapAnimation (0x007176F0) first.
    const auto mapped = m_animationMap != nullptr ? unitMappedAnimation(id, animationId) : std::optional(animationId);
    if (!mapped) {
        return false;
    }
    if (inst.split && m.anim.findKeyBone(kKeyBoneSpineLow).has_value()) {
        playSplit(id, inst, *inst.split, *mapped, loop, rate);
        return *mapped == animationId;
    }
    if (*mapped != animationId) {
        (void)inst.animator.setAnimation(*mapped, loop, rate,
                                         [&](std::size_t dataSeq) { return keyStatus(ensureSequence(m, dataSeq)); });
        return false;
    }
    return inst.animator.setAnimation(animationId, loop, rate,
                                      [&](std::size_t dataSeq) { return keyStatus(ensureSequence(m, dataSeq)); });
}

void M2Renderer::setUnitSplit(UnitId id, const SplitUnit& split, std::optional<std::uint16_t> kitAnimation) {
    if (const auto it = m_units.find(id); it != m_units.end()) {
        it->second.split = split;
        it->second.kitAnimation = kitAnimation;
    }
}

bool M2Renderer::playUnitAnimation(UnitId id, std::uint16_t animationId, bool loop) {
    if (const auto it = m_units.find(id); it != m_units.end()) {
        it->second.asked.reset();
    }
    return setUnitAnimation(id, animationId, loop);
}

void M2Renderer::stopUnitLayer(UnitId id, std::uint32_t keyBone, std::uint16_t animation) {
    if (const auto it = m_units.find(id);
        it != m_units.end() && it->second.animator.layerStarted(keyBone) == animation) {
        it->second.animator.stopLayer(keyBone);
    }
}

void M2Renderer::playUnitMountedUpper(UnitId id, std::uint16_t animationId, bool loop) {
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr || !it->second.split ||
        !it->second.model->anim.findKeyBone(kKeyBoneSpineLow).has_value()) {
        return;
    }
    auto& inst = it->second;
    const auto mapped = m_animationMap != nullptr ? unitMappedAnimation(id, animationId) : std::optional(animationId);
    if (!mapped) {
        return;
    }
    const auto behavior = [this](std::uint32_t a) {
        return m_animationMap != nullptr ? m_animationMap->behaviorId(a) : a;
    };
    auto split = inst.split.value_or(SplitUnit{});
    split.mounted = true;
    const auto upper = inst.animator.layerAnimation(kKeyBoneSpineLow);
    const auto play = splitAnimation(*mapped, -1, upper ? std::int32_t{*upper} : -1, split, behavior);
    if (play.upper == SplitPlay::Upper::Play && upper != *mapped) {
        Model& m = *inst.model;
        (void)inst.animator.playLayer(
            kKeyBoneSpineLow, *mapped, true, [&](std::size_t dataSeq) { return keyStatus(ensureSequence(m, dataSeq)); },
            loop);
    }
}

// orig: CGUnit_C_PlayAnimation 0x007385C0 once the animation asked for changes (the caller's choice each frame is
// CGUnit_C_RefreshAnimation's; the client plays it when it changes), then CGUnit_C_StartAnimation 0x00737EF0 on each
// part: a start of what the part already plays only sets its loop and rate.
// NOLINTBEGIN(readability-function-cognitive-complexity) the two parts' starts, each by its SplitPlay, in client order
void M2Renderer::playSplit(UnitId id, Instance& inst, const SplitUnit& split, std::uint16_t next, bool loop,
                           float rate) {
    if (inst.asked == next) {
        inst.askedLoop = loop;
        if (inst.animator.animation() == next) {
            (void)inst.animator.setAnimation(next, loop, rate);
        }
        return;
    }
    inst.asked = next;
    inst.askedLoop = loop;
    Model& m = *inst.model;
    const auto check = [&](std::size_t dataSeq) { return keyStatus(ensureSequence(m, dataSeq)); };
    const auto behavior = [this](std::uint32_t a) {
        return m_animationMap != nullptr ? m_animationMap->behaviorId(a) : a;
    };
    auto& animator = inst.animator;
    const std::int32_t whole = animator.animation() ? std::int32_t{*animator.animation()} : -1;
    const auto upperNow = animator.layerStarted(kKeyBoneSpineLow);
    const std::int32_t upper = upperNow ? std::int32_t{*upperNow} : -1;
    std::optional<std::uint32_t> kit;
    if (inst.kitAnimation) {
        kit = *inst.kitAnimation;
    }
    const auto play = splitAnimation(next, whole, upper, split, behavior, kit);
    // The same as the hook's `anim start` trace of the original (docs/re/hook.md): -v.
    log::debug(
        "m2: split unit={} next={} whole={} upper={} -> upper {} whole {} (moveFlags {:#x}, turning {}, stand {}, "
        "mount display {})",
        id, next, whole, upper, static_cast<int>(play.upper), static_cast<int>(play.whole), split.moveFlags,
        split.turning, split.standState, split.mountDisplay);
    // The parts in the client's order: the key bone set's start, then the whole model's.
    const bool wholeLoops = animator.isLooping();
    const double wholeTime = animator.time();
    const double upperTime = animator.layerTime(kKeyBoneSpineLow);
    const bool upperLoops = animator.layerLoops(kKeyBoneSpineLow);
    switch (play.upper) {
    case SplitPlay::Upper::Keep: break;
    case SplitPlay::Upper::Play:
        if (std::cmp_not_equal(upper, next)) {
            (void)animator.playLayer(kKeyBoneSpineLow, next, true, check, loop);
        }
        break;
    case SplitPlay::Upper::FromWhole:
        if (whole != -1 && upper != whole) {
            (void)animator.playLayer(kKeyBoneSpineLow, static_cast<std::uint16_t>(whole), false, check, wholeLoops,
                                     wholeTime);
        }
        break;
    case SplitPlay::Upper::Stop: animator.stopLayer(kKeyBoneSpineLow); break;
    case SplitPlay::Upper::Kit:
        if (kit && std::cmp_not_equal(upper, *kit)) {
            (void)animator.playLayer(kKeyBoneSpineLow, static_cast<std::uint16_t>(*kit), false, check, true);
        }
        break;
    }
    switch (play.whole) {
    case SplitPlay::Whole::Keep: break;
    case SplitPlay::Whole::Play: (void)animator.setAnimation(next, loop, rate, check); break;
    case SplitPlay::Whole::FromUpper:
        if (upper != -1) {
            (void)animator.setAnimation(static_cast<std::uint16_t>(upper), upperLoops, rate, check);
            animator.seek(upperTime);
        }
        break;
    case SplitPlay::Whole::Kit:
        if (kit) {
            (void)animator.setAnimation(static_cast<std::uint16_t>(*kit), true, rate, check);
        }
        break;
    case SplitPlay::Whole::SwimIdle: {
        const auto has = [&](std::uint16_t a) { return animator.hasAnimation(a); };
        const auto swimIdle = m_animationMap != nullptr ? m_animationMap->map(0x29, inst.animationTier, has)
                                                        : std::optional<std::uint16_t>(0x29);
        if (swimIdle) {
            (void)animator.setAnimation(*swimIdle, true, rate, check);
        }
        break;
    }
    }
}
// NOLINTEND(readability-function-cognitive-complexity)

std::optional<std::uint32_t> M2Renderer::playUnitUpperAnimation(UnitId id, std::uint16_t animationId) {
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr ||
        !it->second.model->anim.findKeyBone(kKeyBoneSpineLow).has_value()) {
        return std::nullopt;
    }
    auto& inst = it->second;
    Model& m = *inst.model;
    const auto mapped = m_animationMap != nullptr ? unitMappedAnimation(id, animationId) : std::optional(animationId);
    if (!mapped ||
        !inst.animator.playUpper(*mapped, [&](std::size_t dataSeq) { return keyStatus(ensureSequence(m, dataSeq)); })) {
        return std::nullopt;
    }
    return inst.animator.upperDuration();
}

std::optional<std::uint32_t> M2Renderer::playUnitLayerAnimation(UnitId id, std::uint32_t keyBone,
                                                                std::uint16_t animationId) {
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr || !it->second.model->anim.findKeyBone(keyBone)) {
        return std::nullopt;
    }
    auto& inst = it->second;
    Model& m = *inst.model;
    if (!inst.animator.playLayer(keyBone, animationId, false,
                                 [&](std::size_t dataSeq) { return keyStatus(ensureSequence(m, dataSeq)); })) {
        return std::nullopt;
    }
    return inst.animator.layerDuration(keyBone);
}

std::optional<std::uint16_t> M2Renderer::unitKeyBoneAnimation(UnitId id, std::uint32_t keyBone) const {
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr) {
        return std::nullopt;
    }
    const auto layer = it->second.animator.layerAnimation(keyBone);
    return layer ? layer : it->second.animator.animation();
}

void M2Renderer::setUnitTint(UnitId id, const glm::vec4& tint) {
    std::vector<UnitId> pending{id};
    while (!pending.empty()) {
        const UnitId unit = pending.back();
        pending.pop_back();
        if (const auto it = m_units.find(unit); it != m_units.end()) {
            it->second.tint = tint;
        }
        if (const auto children = m_children.find(unit); children != m_children.end()) {
            pending.insert(pending.end(), children->second.begin(), children->second.end());
        }
    }
}

void M2Renderer::setUnitMapLight(UnitId id, std::optional<ModelLight> light) {
    std::vector<UnitId> pending{id};
    while (!pending.empty()) {
        const UnitId unit = pending.back();
        pending.pop_back();
        if (const auto it = m_units.find(unit); it != m_units.end()) {
            it->second.mapLight = light;
        }
        if (const auto children = m_children.find(unit); children != m_children.end()) {
            pending.insert(pending.end(), children->second.begin(), children->second.end());
        }
    }
}

void M2Renderer::setUnitMapEntityLink(UnitId id, std::optional<MapEntityLink> link) {
    const auto it = m_units.find(id);
    if (it != m_units.end()) {
        it->second.mapEntityLink = link;
    }
}

void M2Renderer::setUnitOwnLight(UnitId id, std::optional<std::size_t> slot) {
    std::vector<UnitId> pending{id};
    while (!pending.empty()) {
        const UnitId unit = pending.back();
        pending.pop_back();
        if (const auto it = m_units.find(unit); it != m_units.end()) {
            it->second.lightSlot = slot;
        }
        if (const auto children = m_children.find(unit); children != m_children.end()) {
            pending.insert(pending.end(), children->second.begin(), children->second.end());
        }
    }
}

void M2Renderer::setUnitGhost(UnitId id, bool ghost) {
    const auto it = m_units.find(id);
    if (it != m_units.end()) {
        it->second.ghost = ghost;
    }
}

void M2Renderer::setUnitKeyBoneTwist(UnitId id, float spine, float head, float spinePitch) {
    const auto it = m_units.find(id);
    if (it != m_units.end()) {
        it->second.spineTwist = spine;
        it->second.headTwist = head;
        it->second.spinePitch = spinePitch;
    }
}

bool M2Renderer::unitHasKeyBone(UnitId id, std::uint32_t keyBone) const {
    const auto it = m_units.find(id);
    return it != m_units.end() && it->second.model->anim.findKeyBone(keyBone).has_value();
}

// orig: 0x0071FEF0: a rider's 0x1D when its model has one, else (and for every other unit) 0x12. Uses the unit's
// bones in m_boneScratch right after its visit.
void M2Renderer::setNamePoint(Instance& inst, bool posed) const {
    inst.namePoint = attachmentPoint(inst, inst.nameAttachment, posed);
    if (!inst.namePoint && inst.nameAttachment != kNameAttachment) {
        inst.namePoint = attachmentPoint(inst, kNameAttachment, posed);
    }
}

void M2Renderer::setUnitNameAttachment(UnitId id, std::uint32_t attachmentId) {
    if (const auto it = m_units.find(id); it != m_units.end()) {
        it->second.nameAttachment = attachmentId;
    }
}

std::optional<float> M2Renderer::unitSequenceTop(UnitId id, std::uint16_t animationId) const {
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr) {
        return std::nullopt;
    }
    const auto& anim = it->second.model->anim;
    if (animationId >= anim.sequenceLookup.size()) {
        return std::nullopt;
    }
    const auto index = anim.sequenceLookup[animationId];
    if (index < 0 || static_cast<std::size_t>(index) >= anim.sequences.size()) {
        return std::nullopt;
    }
    return anim.sequences[static_cast<std::size_t>(index)].bounds[5];
}

std::optional<glm::vec3> M2Renderer::unitAttachmentBind(UnitId id, std::uint32_t attachmentId) const {
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr) {
        return std::nullopt;
    }
    const auto* point = it->second.model->anim.findAttachment(attachmentId);
    if (point == nullptr) {
        return std::nullopt;
    }
    return glm::vec3(point->position[0], point->position[1], point->position[2]);
}

bool M2Renderer::unitHasAnimation(UnitId id, std::uint16_t animationId) const {
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr) {
        return false;
    }
    return it->second.animator.hasAnimation(animationId);
}

std::pair<std::uint16_t, std::uint16_t> M2Renderer::unitSwingAnimations(UnitId id, const Equipment* equipment) const {
    const auto it = m_units.find(id);
    if (it == m_units.end()) {
        return {0, 0};
    }
    if (equipment != nullptr) {
        const auto play = [this, id](std::uint16_t animation) {
            return unitMappedAnimation(id, animation).value_or(0);
        };
        return meleeSwingAnimations(*equipment, play);
    }
    return it->second.animator.swingAnimations();
}

std::optional<std::uint16_t> M2Renderer::unitReadyAnimation(UnitId id, const Equipment* equipment) const {
    const auto it = m_units.find(id);
    if (it == m_units.end()) {
        return std::nullopt;
    }
    static constexpr std::uint16_t kUnmapped = 0xFFFF;
    const auto play = [this, id](std::uint16_t animation) {
        return unitMappedAnimation(id, animation).value_or(kUnmapped);
    };
    std::uint16_t ready = kUnmapped;
    if (equipment != nullptr) {
        ready = readyAnimation(*equipment, play);
    } else {
        // A creature's weapon is not read (as for its swings): the stance that goes with the swing its model has.
        switch (it->second.animator.swingAnimations().first) {
        case anim::kAttack2: ready = play(anim::kReady2H); break;
        case anim::kAttack1: ready = play(anim::kReady1H); break;
        default: ready = play(anim::kReadyUnarmed); break;
        }
    }
    return ready == kUnmapped ? std::nullopt : std::optional(ready);
}

std::uint32_t M2Renderer::unitAnimationDuration(UnitId id) const {
    const auto it = m_units.find(id);
    if (it == m_units.end()) {
        return 0;
    }
    return it->second.animator.duration();
}

std::uint32_t M2Renderer::unitAnimationDurationOf(UnitId id, std::uint16_t animationId) const {
    const auto it = m_units.find(id);
    return it == m_units.end() ? 0 : it->second.animator.durationOf(animationId);
}

void M2Renderer::freezeUnitAnimation(UnitId id, bool on, std::optional<double> atMs) {
    if (const auto it = m_units.find(id); it != m_units.end()) {
        it->second.animator.freeze(on, atMs);
    }
}

std::uint32_t M2Renderer::unitAnimationBehavior(UnitId id) const {
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr) {
        return kNoBehavior;
    }
    // The key bone's: the upper body's one-shot while it plays (UnitAnimator::currentAnimation).
    const auto playing = it->second.animator.currentAnimation();
    // A one-shot that has played out is no longer current: the client's animation-ended callback (0x0073B510) has
    // chosen the next one by then, and clears the +0xA38 bits its start set (JumpEnd, Birth, Submerge).
    if (!playing || (!it->second.animator.upperAnimation() && it->second.animator.finished())) {
        return kNoBehavior;
    }
    return m_animationMap != nullptr ? m_animationMap->behaviorId(*playing) : *playing;
}

World::UnitAnimationStart M2Renderer::unitAnimationStart(UnitId id) const {
    World::UnitAnimationStart out;
    const auto it = m_units.find(id);
    if (it == m_units.end() || it->second.model == nullptr) {
        return out;
    }
    out.starts = it->second.animator.starts();
    const auto playing = it->second.animator.currentAnimation(); // the key bone's (0x00717260)
    if (!playing) {
        return out;
    }
    out.animation = *playing;
    out.upper = it->second.animator.upperAnimation().has_value();
    if (m_animationMap != nullptr) {
        out.behavior = m_animationMap->behaviorId(*playing);
        out.weaponFlags = m_animationMap->weaponFlags(*playing);
    } else {
        out.behavior = *playing;
    }
    return out;
}

bool M2Renderer::unitAnimationFinished(UnitId id) const {
    const auto it = m_units.find(id);
    if (it == m_units.end()) {
        return false;
    }
    const auto& inst = it->second;
    // An animation the split sent to the key bone set (CGUnit_C_PlayAnimation 0x007385C0) finishes there: the whole
    // model plays on meanwhile.
    const auto& pending = inst.animator.pending(); // a whole-model start still waiting for its keys counts as there
    const auto whole = pending ? std::optional<std::uint16_t>(pending->animation) : inst.animator.animation();
    if (inst.asked && whole != inst.asked) {
        return inst.animator.layerStarted(kKeyBoneSpineLow) != inst.asked;
    }
    return inst.animator.finished();
}

void M2Renderer::addInstances(std::span<const DoodadInstance> instances, gx::Uploader& uploader) {
    for (const auto& d : instances) {
        add(d, false, uploader);
    }
}

std::int32_t M2Renderer::writeLight(const gx::FrameContext& frame, const ModelLight& light) {
    if (m_boneCursor + 1 > kMaxBoneMatrices) {
        return -1;
    }
    const auto bones = m_boneFrames[frame.frameSlot].buffer.mappedAs<glm::mat4>();
    bones[m_boneCursor] = glm::mat4(glm::vec4(light.towards, 0.0f), glm::vec4(light.direct, 0.0f),
                                    glm::vec4(light.ambient, 0.0f), glm::vec4(0.0f));
    return static_cast<std::int32_t>(m_boneCursor++);
}

std::int32_t M2Renderer::writeBones(const gx::FrameContext& frame, const Model& model, const glm::mat3* cameraToModel,
                                    const UnitAnimator* animator, std::span<const BoneRotation> extra) {
    const auto count = static_cast<std::uint32_t>(model.anim.bones.size());
    if (m_boneCursor + count > kMaxBoneMatrices) {
        if (!m_boneOverflowLogged) {
            log::warn("m2: bone buffer full ({} matrices); drawing the rest in bind pose", kMaxBoneMatrices);
        }
        m_boneOverflowLogged = true;
        return -1;
    }
    m_boneScratch.resize(count);
    const auto globalMs = static_cast<std::uint64_t>(frame.time * 1000.0);
    if (animator != nullptr && animator->isPlaying()) {
        const AnimTime t = animator->animTime(globalMs);
        const auto blend = animator->animBlend(globalMs);
        std::array<BoneLayer, UnitAnimator::kMaxKeyBone + 1> layers{};
        std::size_t layerCount = 0;
        for (std::uint32_t keyBone = 0; keyBone <= UnitAnimator::kMaxKeyBone; ++keyBone) {
            if (const auto lt = animator->layerAnimTime(keyBone, globalMs)) {
                if (const auto root = model.anim.findKeyBone(keyBone)) {
                    layers.at(layerCount++) = BoneLayer{.time = *lt, .root = *root};
                }
            }
        }
        computeBoneMatrices(model.anim, t, m_boneScratch, cameraToModel, blend ? &*blend : nullptr, extra,
                            std::span<const BoneLayer>(layers).first(layerCount));
    } else {
        computeBoneMatrices(model.anim, model.timeAt(globalMs), m_boneScratch, cameraToModel, nullptr, extra);
    }
    const auto bones = m_boneFrames[frame.frameSlot].buffer.mappedAs<glm::mat4>();
    std::ranges::copy(std::span(m_boneScratch).first(count), bones.subspan(m_boneCursor, count).begin());
    const auto offset = static_cast<std::int32_t>(m_boneCursor);
    m_boneCursor += count;
    return offset;
}

namespace {

// Camera-facing axes (towards the camera, its left, its up) in the model space of an instance with
// this world transform: what billboard bones turn towards.
glm::mat3 billboardBasis(const glm::mat3& rotationScale, const glm::mat3& cameraBasis) {
    const glm::mat3 cameraToModel = glm::inverse(rotationScale) * cameraBasis;
    return {glm::normalize(cameraToModel[0]), glm::normalize(cameraToModel[1]), glm::normalize(cameraToModel[2])};
}

} // namespace

// Units animate also off screen, so they stay in step.
void M2Renderer::advanceUnitAnimations(double dtMs) {
    m_firedEvents.clear();
    m_endedLayers.clear();
    for (auto& [id, inst] : m_units) {
        inst.animator.advance(dtMs);
        for (const auto& end : inst.animator.layerEnds()) {
            m_endedLayers.push_back({.unit = id, .keyBone = end.keyBone, .animation = end.animation});
            // orig: 0x00737BD0 for the unit's key bone: the key bone set plays the unit's choice when it still splits.
            if (end.keyBone == kKeyBoneSpineLow && inst.split && inst.asked && inst.model != nullptr) {
                const auto behavior = [this](std::uint32_t a) {
                    return m_animationMap != nullptr ? m_animationMap->behaviorId(a) : a;
                };
                const auto whole = inst.animator.animation();
                if (const auto chosen =
                        upperAfterEnd(*inst.asked, whole ? std::int32_t{*whole} : -1, *inst.split, behavior)) {
                    Model& m = *inst.model;
                    (void)inst.animator.playLayer(
                        kKeyBoneSpineLow, static_cast<std::uint16_t>(*chosen), false,
                        [&](std::size_t dataSeq) { return keyStatus(ensureSequence(m, dataSeq)); }, inst.askedLoop);
                }
            }
        }
        if (inst.animator.cycleEnded() && inst.model != nullptr) {
            Model& m = *inst.model;
            (void)inst.animator.replay([&](std::size_t dataSeq) { return keyStatus(ensureSequence(m, dataSeq)); });
            log::debug("m2: unit {} cycle ended: animation {} replays as sequence {} variation {}", id,
                       inst.animator.animation().value_or(0), inst.animator.sequence(), inst.animator.variation());
        }
        for (const auto event : inst.animator.firedEvents()) {
            m_firedEvents.push_back({.unit = id, .id = event});
        }
    }
}

// Advances a visible instance's particle emitters. Per-instance poses (units, billboards) are still
// in m_boneScratch; shared doodad poses were copied to the model; bind pose: identity bones.
void M2Renderer::updateParticles(const Instance& inst, std::int32_t boneOffset, const Camera& camera,
                                 std::uint64_t globalMs, float dtSeconds) {
    const Model& m = *inst.model;
    std::span<const glm::mat4> bones;
    if (boneOffset >= 0) {
        bones = (inst.animator.isPlaying() || m.billboards) ? std::span<const glm::mat4>(m_boneScratch) : m.pose;
    }
    const AnimTime t = inst.animator.isPlaying() ? inst.animator.animTime(globalMs) : m.timeAt(globalMs);
    m_particles->update(inst.id, m.anim, m.emitterTextures, t, bones, inst.rotationScale, inst.position, camera,
                        dtSeconds);
}

// Advances a visible instance's ribbons, with the same pose and time as its particles. The client updates
// them in CM2Model_RegisterLights (0x00828A00) only for a model with a world frame (+0x10 bit 0x8000), which
// every placed instance has.
void M2Renderer::updateRibbons(const Instance& inst, std::int32_t boneOffset, std::uint64_t globalMs, float dtSeconds) {
    const Model& m = *inst.model;
    std::span<const glm::mat4> bones;
    if (boneOffset >= 0) {
        bones = (inst.animator.isPlaying() || m.billboards) ? std::span<const glm::mat4>(m_boneScratch) : m.pose;
    }
    const AnimTime t = inst.animator.isPlaying() ? inst.animator.animTime(globalMs) : m.timeAt(globalMs);
    m_ribbons->update(inst.id, m.anim, m.ribbonTextures, t, bones, inst.rotationScale, inst.position, inst.tint.a,
                      dtSeconds);
}

// The bone palette an instance draws with this frame (-1: none): its own when it animates or faces the camera,
// else the model's shared pose, written once per frame.
std::int32_t M2Renderer::bonesFor(const gx::FrameContext& frame, const Instance& inst, const glm::mat3& cameraBasis) {
    Model& m = *inst.model;
    if (inst.animator.isPlaying()) {
        const glm::mat3 basis = billboardBasis(inst.rotationScale, cameraBasis);
        // orig: key bones 4 and 6 of CGUnit_C's model (0x0073DAB0 -> 0x008272F0)
        std::array<BoneRotation, 2> twist{};
        std::size_t twisted = 0;
        const auto addTwist = [&](std::uint32_t keyBone, float angle, float pitch) {
            if (angle == 0.0f && pitch == 0.0f) {
                return;
            }
            if (const auto bone = m.anim.findKeyBone(keyBone)) {
                twist[twisted++] = {
                    .bone = *bone,
                    .rotation = glm::angleAxis(angle, glm::vec3(0.0f, 0.0f, 1.0f)) *
                                glm::angleAxis(pitch, glm::vec3(0.0f, 1.0f, 0.0f)),
                };
            }
        };
        // A vehicle's pitch on bone 4 comes with no twist (its yaw is the facing): only one of the two is not zero.
        addTwist(kKeyBoneSpineLow, inst.spineTwist, inst.spinePitch);
        addTwist(kKeyBoneHead, inst.headTwist, 0.0f);
        return writeBones(frame, m, m.billboards ? &basis : nullptr, &inst.animator, std::span(twist).first(twisted));
    }
    if (m.billboards) {
        const glm::mat3 basis = billboardBasis(inst.rotationScale, cameraBasis);
        return writeBones(frame, m, &basis);
    }
    if (!m.skinned) {
        return -1;
    }
    if (m.poseFrame != m_frameId) {
        m.boneOffset = writeBones(frame, m, nullptr);
        m.poseFrame = m_frameId;
        // A shared pose stays in m.pose: m_boneScratch is overwritten by the next model with bones. Particles
        // sample it for emitters bound to bones, and lights sample it for lights bound to bones.
        if ((!m.anim.particleEmitters.empty() || m.hasPointLights) && m.boneOffset >= 0) {
            m.pose.assign(m_boneScratch.begin(), m_boneScratch.end());
        }
        m.sortPointsOf(m.boneOffset >= 0 ? std::span<const glm::mat4>(m_boneScratch) : std::span<const glm::mat4>{},
                       m.poseSortPoints);
    }
    return m.boneOffset;
}

void M2Renderer::capturePointLightSource(const Instance& inst, std::int32_t boneOffset, std::uint64_t globalMs) {
    const Model& m = *inst.model;
    if (!m.hasPointLights) {
        return;
    }
    // A playing unit or a billboard just wrote its pose into m_boneScratch; a doodad's shared pose is kept in
    // m.pose because later instances overwrite the scratch (bonesFor keeps it there for particles too).
    const bool perInstance = inst.animator.isPlaying() || m.billboards;
    const auto& bones = perInstance ? m_boneScratch : m.pose;
    const bool posed = boneOffset >= 0 && bones.size() >= m.anim.bones.size() && !m.anim.bones.empty();
    const std::size_t firstBone = m_lightBones.size();
    if (posed) {
        m_lightBones.insert(m_lightBones.end(), bones.begin(),
                            bones.begin() + static_cast<std::ptrdiff_t>(m.anim.bones.size()));
    }
    m_lightSources.push_back({
        .model = &m,
        .position = inst.position,
        .rotationScale = inst.rotationScale,
        .time = inst.animator.isPlaying() ? inst.animator.animTime(globalMs) : m.timeAt(globalMs),
        .boneOffset = firstBone,
        .boneCount = posed ? m.anim.bones.size() : 0,
    });
}

void M2Renderer::updateVisibleState(const Instance& inst, std::int32_t boneOffset, const Camera& camera,
                                    std::uint64_t globalMs, double dtMs) {
    Model& m = *inst.model;
    if (m_particles && !m.anim.particleEmitters.empty()) {
        updateParticles(inst, boneOffset, camera, globalMs, static_cast<float>(dtMs / 1000.0));
    }
    if (m_ribbons && !m.anim.ribbons.empty()) {
        updateRibbons(inst, boneOffset, globalMs, static_cast<float>(dtMs / 1000.0));
    }
    // A playing unit's batches follow its own sequence time, as each CM2Model animates its own colours and
    // transparencies (FrameXML's bag-push icon fades with ForcedBackpackItem.m2's sequence, T-0648); the rest share the
    // model's, on the global clock.
    if (m.animatedBatches && inst.animator.isPlaying()) {
        m.stateAt(inst.animator.animTime(globalMs), inst.state);
        return;
    }
    inst.state.clear();
    if (m.animatedBatches && m.stateFrame != m_frameId) {
        m.updateState(m.timeAt(globalMs));
        m.stateFrame = m_frameId;
    }
}

const M2Renderer::BatchState& M2Renderer::stateOf(const Instance& inst, std::size_t batch) {
    return batch < inst.state.size() ? inst.state[batch] : inst.model->state[batch];
}

// Whether an instance is drawn this frame: outdoors when it is an ADT doodad, its WMO group when it is a WMO's, near
// enough and in view.
bool M2Renderer::shown(const Instance& inst, const Camera& camera, double doodadDistance, bool outdoor,
                       const WmoDoodadFilter* wmoDoodads, const MapEntityFilter* mapEntities) {
    if (inst.outdoor && !outdoor) {
        return false;
    }
    if (wmoDoodads != nullptr && inst.wmoDoodad != DoodadInstance::kNoWmoDoodad &&
        !(*wmoDoodads)(inst.owner, inst.wmoDoodad)) {
        return false; // its WMO group was not drawn
    }
    if (!mapEntityVisible(inst.mapEntityLink, mapEntities, inst.centre, inst.radius)) {
        return false; // its linked WMO group's portal rectangle does not show it (0x00799B70)
    }
    if (glm::length(inst.centre - camera.position) - inst.radius > doodadDistance) {
        return false;
    }
    return camera.frustum.intersectsSphere(glm::vec3(inst.centre - camera.position), static_cast<float>(inst.radius));
}

void M2Renderer::prepare(const gx::FrameContext& frame, const Camera& camera, bool outdoor,
                         const WmoDoodadFilter* wmoDoodads, const MapEntityFilter* mapEntities) {
    ++m_frameId;
    m_boneCursor = 0;
    m_visible.clear();
    m_blended.clear();
    m_lightSources.clear();
    m_lightBones.clear();
    const auto globalMs = static_cast<std::uint64_t>(frame.time * 1000.0);
    // Billboards face the camera: towards the camera, its left and its up, in world space.
    const glm::vec3 forward = camera.forward();
    const glm::vec3 right = camera.right();
    const glm::mat3 cameraBasis(-forward, -right, glm::cross(right, forward));
    // Small doodads fade out long before the far plane in the original (doodad distance setting).
    const double doodadDistance = camera.farPlane * 0.6;
    const double dtMs = m_lastTime < 0.0 ? 0.0 : std::clamp(frame.time - m_lastTime, 0.0, 0.25) * 1000.0;
    applyAnimFiles();
    m_lastTime = frame.time;
    // orig: an attached model sorts at its parent's distance (0x0082E140 copies the parent's +0x88)
    const auto visit = [&](const Instance& inst, const glm::dvec3& origin) {
        if (!shown(inst, camera, doodadDistance, outdoor, wmoDoodads, mapEntities)) {
            return;
        }
        const std::int32_t offset = bonesFor(frame, inst, cameraBasis);
        updateVisibleState(inst, offset, camera, globalMs, dtMs);
        const std::int32_t light = inst.mapLight ? writeLight(frame, *inst.mapLight) : -1;
        collectBlended(inst, offset, light, camera, origin);
        m_visible.push_back({.instance = &inst, .boneOffset = offset, .lightOffset = light});
        capturePointLightSource(inst, offset, globalMs);
    };
    advanceUnitAnimations(dtMs);
    for (const auto& inst : m_instances) {
        visit(inst, inst.position);
    }
    // Units, then what is attached to them: a parent's bones are in m_boneScratch right after its
    // visit, which is when its children are placed.
    for (auto& [id, inst] : m_units) {
        inst.namePoint.reset();
        // A hidden passenger keeps its attachment and pose (the client just stops drawing it).
        if (m_attached.contains(id)) {
            continue;
        }
        const auto before = m_visible.size();
        visit(inst, inst.position);
        if (m_visible.size() == before) {
            continue;
        }
        const bool posed = m_visible.back().boneOffset >= 0 && inst.animator.isPlaying();
        if (posed) {
            placeChildren(id, inst);
        }
        keepTrackedPose(id, posed);
        setNamePoint(inst, posed);
    }
    for (const auto& [id, attached] : m_attached) {
        if (attached.hidePassenger) {
            continue;
        }
        if (attached.placedFrame == m_frameId) {
            auto& inst = m_units.at(id);
            const auto before = m_visible.size();
            visit(inst, m_units.at(attached.parent).position);
            if (m_visible.size() != before) {
                setNamePoint(inst, m_visible.back().boneOffset >= 0 && inst.animator.isPlaying()); // a rider's name
            }
        }
    }
    // The skybox is camera-centred and in view by construction; drawSkybox picks its entries back out of
    // these lists so no extra bone/blend bookkeeping is needed (T-0110).
    if (m_skybox) {
        visit(*m_skybox, m_skybox->position);
    }
    sortBlended();
    prepareEffects(frame, camera);
}

void M2Renderer::prepareEffects(const gx::FrameContext& frame, const Camera& camera) {
    if (m_particles) {
        m_particles->prepare(frame, camera);
    }
    if (m_ribbons) {
        m_ribbons->prepare(frame, camera);
    }
}

void M2Renderer::collectPointLights(std::vector<GxPointLight>& out) const {
    for (const auto& source : m_lightSources) {
        // sampleM2PointLights clears its output, so a separate scratch keeps what earlier instances added.
        sampleM2PointLights(source.model->anim, source.time,
                            std::span<const glm::mat4>(m_lightBones).subspan(source.boneOffset, source.boneCount), 1.0f,
                            m_lightScratch);
        // The instance's rotationScale already includes its scale, so the helper's own scale stays 1.
        detail::placePointLights(m_lightScratch, source.position, source.rotationScale, out);
    }
}

namespace {

// orig: 0x00821A20 counts a batch as blended below this alpha (0x00A45528)
constexpr float kOpaqueAlpha = 0.99999f;

} // namespace

// Whether a batch is drawn at all this frame: its geoset shown, not faded out.
bool M2Renderer::batchShown(const Instance& inst, std::size_t i) {
    const auto& b = inst.model->batches[i];
    if (b.indexCount == 0) {
        return false;
    }
    const auto* look = inst.appearance.get();
    if ((look != nullptr) && look->geosets && !look->geosets->visible(b.section)) {
        return false;
    }
    return stateOf(inst, i).color.a > 0.0f; // faded out (animated transparency)
}

// orig: 0x00821A20: a batch is blended when its first material layer blends (mode > 1) or its alpha (the
// model's, its colour's and its transparency track's) is under kOpaqueAlpha. A ghost is translucent.
bool M2Renderer::batchBlended(const Instance& inst, std::size_t i) {
    const auto& b = inst.model->batches[i];
    return b.baseBlend > 1 || inst.ghost || inst.tint.a * stateOf(inst, i).color.a < kOpaqueAlpha;
}

// Adds a visible instance's blended batches to m_blended with the keys the client's scene sorts them by
// (orig: CM2Scene prepare 0x00821A20, element +0x10/+0x14; docs/re/m2-scene.md). `origin` is where the
// model's distance is measured from: its own position, or its parent's when it hangs on one.
void M2Renderer::collectBlended(const Instance& inst, std::int32_t boneOffset, std::int32_t lightOffset,
                                const Camera& camera, const glm::dvec3& origin) {
    const Model& m = *inst.model;
    const glm::vec3 eye = glm::vec3(inst.position - camera.position);
    const glm::vec3 forward = camera.forward();
    const float scale = glm::length(inst.rotationScale[0]);
    const glm::vec3 toOrigin = glm::vec3(origin - camera.position);
    const float modelDistance = glm::dot(toOrigin, toOrigin); // orig: CM2Model +0x88 (0x0082E140)
    const auto order = static_cast<std::uint32_t>(m_visible.size());
    std::span<const glm::vec4> points;
    for (std::size_t i = 0; i < m.batches.size(); ++i) {
        if (!batchShown(inst, i) || !batchBlended(inst, i)) {
            continue;
        }
        if (points.empty()) {
            if (boneOffset < 0) {
                points = m.bindSortPoints;
            } else if (inst.animator.isPlaying() || m.billboards) {
                m.sortPointsOf(m_boneScratch, m_sortScratch); // the instance's own bones, still in the scratch
                points = m_sortScratch;
            } else {
                points = m.poseSortPoints;
            }
        }
        const auto& b = m.batches[i];
        const glm::vec4 point = i < points.size() ? points[i] : glm::vec4(b.sortCentre, b.sortRadius);
        const glm::vec3 centre = inst.rotationScale * glm::vec3(point) + eye;
        detail::BlendedKey key{
            .order = order,
            .priorityPlane = b.priorityPlane,
            .materialLayer = b.materialLayer,
            .batch = static_cast<std::uint32_t>(i),
        };
        // orig: with M2UseZFill (default 1; scene options 0x00D3FCF0 +4 bit 0) and the model's zfill bit, a batch
        // whose own material writes depth (render flag 0x10 clear) sorts at the model's distance and is drawn into
        // the depth buffer first by a copy (element flag 1, B = FLT_MAX): a translucent model shows its front
        // surface only, as one layer. Checked live on the glue ghost (model +0x10 = 0x004283C3, alpha 0.5).
        const bool zfill = inst.zfill && (b.flags & kNoDepthWrite) == 0;
        if (m.sortByModel) { // orig: global flag 0x10: the plain distance, after the model's
            key.key = modelDistance;
            key.batchKey = glm::dot(centre, centre);
        } else {
            key.batchKey = detail::batchSortDistance(centre, point.w * scale, b.batchFlags, forward);
            key.key = zfill ? modelDistance : key.batchKey;
        }
        m_blended.push_back({.instance = &inst, .boneOffset = boneOffset, .lightOffset = lightOffset, .sort = key});
        if (zfill) {
            key.depthOnly = true;
            key.batchKey = std::numeric_limits<float>::max(); // orig: 0x009EA8FC
            m_blended.push_back({.instance = &inst, .boneOffset = boneOffset, .lightOffset = lightOffset, .sort = key});
        }
    }
}

// orig: the client's comparator 0x0081EF30 (detail::drawsBefore)
void M2Renderer::sortBlended() { std::ranges::sort(m_blended, detail::drawsBefore, &Blended::sort); }

void M2Renderer::drawBatch(const vk::raii::CommandBuffer& cmd, const Instance& inst, std::size_t i,
                           std::int32_t boneOffset, std::int32_t lightOffset, const glm::mat4& model,
                           int& stateFlags) const {
    const auto& b = inst.model->batches[i];
    // orig: CM2Scene_SetBatchState 0x0081FE90 sets render states 0x11 (culling) = !(flags & 0x4), 0xD (depth test) =
    // !(flags & 0x8) and 0xF (depth write) = !(flags & 0x10) for every element, opaque or blended.
    const int want = (b.flags | (inst.skybox ? (kTwoSided | kNoDepthTest | kNoDepthWrite) : 0)) &
                     (kTwoSided | kNoDepthTest | kNoDepthWrite);
    if (want != stateFlags) {
        cmd.setCullMode((want & kTwoSided) != 0 ? vk::CullModeFlags(vk::CullModeFlagBits::eNone)
                                                : vk::CullModeFlags(vk::CullModeFlagBits::eBack));
        cmd.setDepthTestEnable((want & kNoDepthTest) == 0 ? vk::True : vk::False);
        cmd.setDepthWriteEnable((want & kNoDepthWrite) == 0 ? vk::True : vk::False);
        stateFlags = want;
    }
    const auto* look = inst.appearance.get();
    int texture = b.texture;
    if (b.textureType != 0 && (look != nullptr) && b.textureType < look->textures.size() &&
        look->textures[b.textureType] != 0) {
        texture = static_cast<int>(look->textures[b.textureType]);
    }
    const bool translucent = inst.tint.a < 1.0f;
    // 0x1000 of our own: draw this batch as a spirit (the shader tints and fades it).
    const std::uint32_t mapLight = lightOffset >= 0 ? static_cast<std::uint32_t>(lightOffset + 1) << kMapLightShift : 0;
    // orig: Sky_DrawSkyboxes' FUN_007F08C0 @ 0x007F08C0 sets the model's render flags to 8|0x10000 (or
    // 0x80|0x20000 with model +0x48) before drawing and clears them after: the skybox is a background
    // sphere seen from inside, with no depth test or write. In our flag space that is two-sided + no
    // depth test + no depth write, so terrain drawn later covers it by order, not by depth.
    const int skyFlags = inst.skybox ? (kTwoSided | kNoDepthTest | kNoDepthWrite) : 0;
    const auto flags = std::bit_cast<std::int32_t>(
        static_cast<std::uint32_t>(b.flags | skyFlags | (inst.ghost ? kGhostFlag : 0) |
                                   (inst.lightSlot ? kOwnLightFlags.at(*inst.lightSlot) : 0) |
                                   (translucent ? kTranslucentFlag : 0)) |
        mapLight);
    const auto& st = stateOf(inst, i);
    PushConstants pc{};
    pc.model = model;
    // The push constants are the 128-byte minimum: pack the second texture and the combiner into the unused
    // high halves of the first two ivecs instead of growing them (docs/re/m2-combiners.md, T-0299).
    const auto texture2 = b.combiner == detail::TwoTextureCombiner::None || b.texture2 < 0
                              ? 0xffffu
                              : static_cast<std::uint32_t>(b.texture2);
    const std::uint32_t packedTextures = (static_cast<std::uint32_t>(texture) & 0xffffu) | (texture2 << 16);
    const std::uint32_t packedModes =
        (static_cast<std::uint32_t>(b.blendMode) & 0xffffu) | (static_cast<std::uint32_t>(b.combiner) << 16);
    pc.params = glm::ivec4(std::bit_cast<int>(packedTextures), std::bit_cast<int>(packedModes), flags, boneOffset);
    pc.color = st.color * inst.tint;
    pc.uvRow0 = st.uvRow0;
    pc.uvRow1 = st.uvRow1;
    cmd.pushConstants<PushConstants>(*m_layout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                                     0, pc);
    cmd.drawIndexed(b.indexCount, 1, b.firstIndex, 0, 0);
}

namespace {

glm::mat4 instanceMatrix(const glm::mat3& rotationScale, const glm::dvec3& position, const glm::dvec3& camera) {
    glm::mat4 model(rotationScale);
    model[3] = glm::vec4(glm::vec3(position - camera), 1.0f);
    return model;
}

} // namespace

// The opaque list is chosen by the material's first layer, but each batch draws with its own layer's blend mode:
// a blended layer over an opaque base (ui_human.m2's batch 22) stays here and keeps its blend.
// orig: 0x008203B0 takes the batch's own material (materialIndex, M2Batch +0xA); 0x0081FE90 sets its blend.
void M2Renderer::drawOpaque(const gx::FrameContext& frame, const Camera& camera, bool skyboxPass) const {
    const auto& cmd = frame.cmd;
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set(), *m_boneFrames[frame.frameSlot].set}, {});
    int boundPass = -1;
    int stateFlags = -1;
    for (const auto& [instPtr, boneOffset, lightOffset] : m_visible) {
        const auto& inst = *instPtr;
        if (inst.skybox != skyboxPass) {
            continue;
        }
        const glm::mat4 model = instanceMatrix(inst.rotationScale, inst.position, camera.position);
        bool bound = false;
        for (std::size_t i = 0; i < inst.model->batches.size(); ++i) {
            if (!batchShown(inst, i) || batchBlended(inst, i)) {
                continue;
            }
            if (const int pass = inst.model->batches[i].pass; pass != boundPass) {
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipelines[static_cast<std::size_t>(pass)]);
                boundPass = pass;
            }
            if (!bound) {
                cmd.bindVertexBuffers(0, {inst.model->vertices.handle()}, {0});
                cmd.bindIndexBuffer(inst.model->indices.handle(), 0, vk::IndexType::eUint16);
                bound = true;
            }
            drawBatch(cmd, inst, i, boneOffset, lightOffset, model, stateFlags);
        }
    }
}

// The blended batches of every visible model in one list, back to front (sortBlended); an opaque material
// drawn blended (a ghost, a faded model) takes the alpha pipeline.
void M2Renderer::drawBlended(const gx::FrameContext& frame, const Camera& camera, bool skyboxPass) const {
    const auto& cmd = frame.cmd;
    glm::mat4 model{1.0f};
    int boundPass = -1;
    int stateFlags = -1;
    const Instance* boundInst = nullptr;
    for (const auto& e : m_blended) {
        const auto& inst = *e.instance;
        if (inst.skybox != skyboxPass) {
            continue;
        }
        const auto& b = inst.model->batches[e.sort.batch];
        // orig: CM2Scene_SetBatchState 0x0081FE90: a depth-only element writes no colour and is not blended (alpha
        // keyed for blend mode 1, as the shader does). Pass 3 is ours for that pipeline.
        const int pass = e.sort.depthOnly ? 3 : std::max(b.pass, 1);
        if (pass != boundPass) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                             pass == 3 ? *m_depthPipeline : *m_pipelines[static_cast<std::size_t>(pass)]);
            if (boundPass < 0) {
                cmd.bindDescriptorSets(
                    vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                    {m_uniforms.set(frame.frameSlot), m_textures.set(), *m_boneFrames[frame.frameSlot].set}, {});
            }
            boundPass = pass;
        }
        if (&inst != boundInst) {
            cmd.bindVertexBuffers(0, {inst.model->vertices.handle()}, {0});
            cmd.bindIndexBuffer(inst.model->indices.handle(), 0, vk::IndexType::eUint16);
            model = instanceMatrix(inst.rotationScale, inst.position, camera.position);
            boundInst = &inst;
        }
        drawBatch(cmd, inst, e.sort.batch, e.boneOffset, e.lightOffset, model, stateFlags);
    }
}

void M2Renderer::draw(const gx::FrameContext& frame, const Camera& camera, bool transparent) const {
    if (!transparent) {
        drawOpaque(frame, camera);
    } else {
        drawBlended(frame, camera);
        if (m_ribbons) {
            m_ribbons->draw(frame);
        }
        if (m_particles) {
            m_particles->draw(frame);
        }
    }
}

// orig: DayNight_UpdateLight 0x007F3230's params-slot override calls FUN_007F30C0 @ 0x007F30C0 to hash and
// load the LightSkybox.dbc model path; the same table lookup feeds the four slots at 0x00D38C50. We keep one
// instance and only reload it when the row's path changes.
void M2Renderer::setSkybox(const std::string& path, gx::Uploader& uploader) {
    const std::string key = path.empty() ? std::string{} : core::toLowerAscii(formats::m2Path(path));
    if (key == m_skyboxPath) {
        return;
    }
    if (m_skybox) {
        m_residency.release(m_skybox->model->path, m_device.frame());
        m_skybox.reset();
    }
    m_skyboxPath.clear();
    if (key.empty()) {
        return;
    }
    Model* m = model(key, uploader);
    if (m == nullptr) {
        return; // a failed model is cached; the path stays empty so it is not retried every frame
    }
    m_skyboxPath = key;
    m_residency.acquire(m->path);
    m_skybox = Instance{
        .model = m,
        .position = glm::dvec3(0.0),
        .rotationScale = glm::mat3(1.0f),
        .centre = glm::dvec3(0.0),
        .radius = glm::length(m->boundsMax - m->boundsMin) * 0.5,
        .outdoor = false,
        .owner = kSkyboxOwner,
        .appearance = nullptr,
        .animator = {}, // slot 0's implemented case (flags 0) is not animated by the client
        .id = m_nextInstanceId++,
        .skybox = true,
        .zfill = false, // background: never a depth prepass
        .state = {},
    };
}

void M2Renderer::setSkyboxFrame(float opacity, const glm::dvec3& position) {
    if (!m_skybox) {
        return;
    }
    m_skybox->position = position;
    m_skybox->centre = position; // cameracentric: instanceMatrix uses position - camera
    m_skybox->tint = glm::vec4(1.0f, 1.0f, 1.0f, std::clamp(opacity, 0.0f, 1.0f));
}

// orig: Sky_DrawSkyboxes 0x007F09B0 draws the secondary slots, then the main one; the implemented case is
// slot 0 only. Drawn after the gradient sky and before the terrain so everything else covers it by order.
void M2Renderer::drawSkybox(const gx::FrameContext& frame, const Camera& camera) const {
    if (!m_skybox) {
        return;
    }
    drawOpaque(frame, camera, true);
    drawBlended(frame, camera, true);
}

} // namespace ow::world
