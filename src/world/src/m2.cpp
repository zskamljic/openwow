#include "ow/world/m2.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/formats/m2.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/pipelines.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/m2_animation.hpp"
#include "ow/world/player.hpp" // anim:: the AnimationData.dbc ids
#include "ow/world/wmo.hpp"

#include "shaders/m2_frag.hpp"
#include "shaders/m2_vert.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <utility>

namespace ow::world {
namespace {

struct Vertex {
    float pos[3];
    float normal[3];
    float uv[2];
    std::uint8_t bones[4];
    std::uint8_t weights[4];
};
static_assert(sizeof(Vertex) == 40);

// 128 bytes, the guaranteed minimum push constant size.
struct PushConstants {
    glm::mat4 model;   // camera-relative
    glm::ivec4 params; // x: texture slot, y: blend mode, z: material flags, w: first bone matrix (-1 = bind pose)
    glm::vec4 color;   // colour track * transparency
    glm::vec4 uvRow0;  // texture transform rows: u' = dot(row0.xyz, (u, v, 1))
    glm::vec4 uvRow1;
};
static_assert(sizeof(PushConstants) == 128);

// Bone matrices per frame in flight (mat4 each): 2 MiB.
constexpr std::uint32_t kMaxBoneMatrices = 32768;

// Batch flag bit we set for a ghost unit (the material's own flags use 0x1..0x4). The shader reads it
// and draws the batch as a spirit: tinted towards the client's ghost blue and half transparent.
constexpr std::int32_t kGhostFlag = 0x1000;
// The tint and the alpha live in the shader (m2.frag); C++ only sets the bit that asks for it.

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

} // namespace

struct M2Renderer::Model {
    struct Batch {
        std::uint32_t firstIndex = 0, indexCount = 0;
        int texture = 0;
        std::uint16_t blendMode = 0, flags = 0;
        int pass = 0;
        int color = -1, transparency = -1, transform = -1; // indices into the model's tracks
        std::uint32_t textureType = 0; // M2Texture::type: != 0 is replaced per instance (ModelAppearance)
        std::uint16_t section = 0;     // skin section id (geoset)
    };
    // Per-frame values of a batch (constant for models without colour/transparency/uv tracks).
    struct BatchState {
        glm::vec4 color{1.0f};
        glm::vec4 uvRow0{1.0f, 0.0f, 0.0f, 0.0f}, uvRow1{0.0f, 1.0f, 0.0f, 0.0f};
    };
    gx::Buffer vertices, indices;
    std::vector<Batch> batches;
    std::vector<BatchState> state; // parallel to batches
    glm::vec3 boundsMin{0.0f}, boundsMax{0.0f};

    std::vector<glm::vec3> collision;         // collision triangles, 3 vertices each (model space)
    formats::M2Model anim;                    // animation data (vertices dropped)
    std::string path;                         // .m2 path (re-read to load .anim files)
    std::vector<std::uint8_t> sequenceLoaded; // per sequence: keys present
    std::size_t sequence = 0;                 // Stand's data sequence
    bool skinned = false;                     // bones move (or billboard): bind pose otherwise
    bool billboards = false;                  // bone matrices depend on the viewer: computed per instance
    bool animatedBatches = false;
    std::vector<std::uint32_t> emitterTextures; // texture slot per particle emitter
    std::vector<TextureRef> textures;           // what the batches and emitters show
    std::vector<glm::mat4> pose;                // CPU copy of the shared pose (particle emitters' bones)
    std::uint64_t poseFrame = ~std::uint64_t{0}, stateFrame = ~std::uint64_t{0};
    std::int32_t boneOffset = -1;

    AnimTime timeAt(std::uint64_t globalMs) const {
        const auto duration = sequence < anim.sequences.size() ? anim.sequences[sequence].duration : 0;
        return {sequence, duration > 0 ? static_cast<std::uint32_t>(globalMs % duration) : 0, globalMs};
    }
    void updateState(const AnimTime& t) {
        const std::span<const std::uint32_t> loops = anim.globalLoops;
        for (std::size_t i = 0; i < batches.size(); ++i) {
            const auto& b = batches[i];
            auto& st = state[i];
            st.color = glm::vec4(1.0f);
            if (b.color >= 0) {
                const auto& c = anim.colors[static_cast<std::size_t>(b.color)];
                st.color =
                    glm::vec4(sampleTrack(c.color, t, loops, glm::vec3(1.0f)), sampleTrack(c.alpha, t, loops, 1.0f));
            }
            if (b.transparency >= 0)
                st.color.a *= sampleTrack(anim.transparency[static_cast<std::size_t>(b.transparency)], t, loops, 1.0f);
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
        sequenceLoaded.resize(m2.sequences.size());
        for (std::size_t i = 0; i < m2.sequences.size(); ++i) sequenceLoaded[i] = !m2.isExternal(i);
        if (sequence < sequenceLoaded.size()) sequenceLoaded[sequence] = sequenceKeysLoaded;
        for (auto i : m2.collisionIndices) {
            const auto& p = m2.collisionPositions[i];
            collision.emplace_back(p[0], p[1], p[2]);
        }
        m2.collisionIndices = {};
        m2.collisionPositions = {};
        m2.vertices = {};
        anim = std::move(m2);
        updateState(timeAt(0));
    }
};

// Defined here, not in the header: Model is only forward-declared there, and a constructor needs the
// member's destructor (for unwinding), which needs the complete type.
M2Renderer::M2Renderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                       const FrameUniforms& uniforms)
    : m_device(device), m_fs(fs), m_textures(textures), m_uniforms(uniforms) {}

std::expected<std::unique_ptr<M2Renderer>, std::string>
M2Renderer::create(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                   const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat) {
    auto renderer = std::unique_ptr<M2Renderer>(new M2Renderer(device, fs, textures, uniforms));
    if (auto ok = renderer->init(colorFormat, depthFormat); !ok) return std::unexpected(std::move(ok.error()));
    return renderer;
}

std::expected<void, std::string> M2Renderer::init(vk::Format colorFormat, vk::Format depthFormat) {
    const auto& device = m_device;
    const vk::PushConstantRange push{.stageFlags =
                                         vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                                     .offset = 0,
                                     .size = sizeof(PushConstants)};
    const auto& dev = device.device();
    const vk::DescriptorSetLayoutBinding boneBinding{0, vk::DescriptorType::eStorageBuffer, 1,
                                                     vk::ShaderStageFlagBits::eVertex};
    m_boneLayout = vk::raii::DescriptorSetLayout(dev, {.bindingCount = 1, .pBindings = &boneBinding});
    const vk::DescriptorPoolSize poolSize{vk::DescriptorType::eStorageBuffer, gx::Renderer::kFramesInFlight};
    m_bonePool = vk::raii::DescriptorPool(dev, {.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                .maxSets = gx::Renderer::kFramesInFlight,
                                                .poolSizeCount = 1,
                                                .pPoolSizes = &poolSize});
    for (std::uint32_t i = 0; i < gx::Renderer::kFramesInFlight; ++i) {
        BoneFrame f;
        auto boneBuf = gx::Buffer::create(device, kMaxBoneMatrices * sizeof(glm::mat4),
                                          vk::BufferUsageFlagBits::eStorageBuffer, true);
        if (!boneBuf) return std::unexpected(std::format("bone buffer (frame {}): {}", i, boneBuf.error()));
        f.buffer = std::move(*boneBuf);
        const vk::DescriptorSetLayout layout = *m_boneLayout;
        f.set = std::move(vk::raii::DescriptorSets(
            dev, {.descriptorPool = *m_bonePool, .descriptorSetCount = 1, .pSetLayouts = &layout})[0]);
        const vk::DescriptorBufferInfo info{f.buffer.handle(), 0, f.buffer.size()};
        dev.updateDescriptorSets(vk::WriteDescriptorSet{.dstSet = *f.set,
                                                        .dstBinding = 0,
                                                        .descriptorCount = 1,
                                                        .descriptorType = vk::DescriptorType::eStorageBuffer,
                                                        .pBufferInfo = &info},
                                 {});
        m_boneFrames.push_back(std::move(f));
    }
    const std::array setLayouts = {m_uniforms.layout(), m_textures.layout(), *m_boneLayout};
    m_layout =
        vk::raii::PipelineLayout(device.device(), {.setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                                   .pSetLayouts = setLayouts.data(),
                                                   .pushConstantRangeCount = 1,
                                                   .pPushConstantRanges = &push});
    const std::array bindings = {vk::VertexInputBindingDescription{0, sizeof(Vertex), vk::VertexInputRate::eVertex}};
    const std::array attributes = {
        vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, pos)},
        vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, normal)},
        vk::VertexInputAttributeDescription{2, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, uv)},
        vk::VertexInputAttributeDescription{3, 0, vk::Format::eR8G8B8A8Uint, offsetof(Vertex, bones)},
        vk::VertexInputAttributeDescription{4, 0, vk::Format::eR8G8B8A8Unorm, offsetof(Vertex, weights)},
    };
    const gx::BlendKind kinds[3] = {gx::BlendKind::Opaque, gx::BlendKind::Alpha, gx::BlendKind::Additive};
    for (std::size_t i = 0; i < 3; ++i) {
        m_pipelines[i] = gx::createMeshPipeline(device.device(), {.vertexShader = kM2Vert,
                                                                  .fragmentShader = kM2Frag,
                                                                  .bindings = bindings,
                                                                  .attributes = attributes,
                                                                  .layout = *m_layout,
                                                                  .colorFormat = colorFormat,
                                                                  .depthFormat = depthFormat,
                                                                  .blend = kinds[i]});
    }
    if (auto particles = ParticleSystem::create(device, m_textures, m_uniforms, colorFormat, depthFormat); particles)
        m_particles = std::move(*particles);
    else
        log::warn("m2: particles disabled: {}", particles.error());
    return {};
}

// Owned by World, which waits for the GPU (and empties the device's retire queue) before destroying it.
M2Renderer::~M2Renderer() {
    m_boneFrames.clear(); // sets before their pool
}

namespace {

// Doodads play Stand (animation 0), or their first sequence if they have none. Returns its data
// sequence and whether its keys are loaded (an external sequence needs its .anim file).
std::pair<std::size_t, bool> loadStandSequence(formats::M2Model& m2, std::span<const std::uint8_t> bytes,
                                               const std::string& key, const vfs::FileSystem& fs) {
    const std::size_t sequence = m2.dataSequence(m2.findSequence(0).value_or(0));
    if (!m2.isExternal(sequence)) return {sequence, true};
    const auto& seq = m2.sequences[sequence];
    const auto animPath = formats::m2AnimPath(key, seq.id, seq.variation);
    auto anim = fs.read(animPath);
    if (!anim) {
        log::warn("m2: {} not found", animPath);
        return {sequence, false};
    }
    if (auto r = formats::loadM2Anim(m2, bytes, sequence, *anim); !r) {
        log::warn("m2: {}: {}", animPath, r.error());
        return {sequence, false};
    }
    return {sequence, true};
}

// Vertices in skin order, so skin indices can be used directly. Bone references past the
// skeleton are dropped. nullopt when the skin points past the model's vertices.
std::optional<std::vector<Vertex>> skinVertices(const formats::M2Model& m2, const formats::M2Skin& skin) {
    std::vector<Vertex> vertices;
    vertices.reserve(skin.vertices.size());
    const std::size_t boneCount = m2.bones.size();
    for (auto vi : skin.vertices) {
        if (vi >= m2.vertices.size()) return std::nullopt;
        const auto& v = m2.vertices[vi];
        Vertex out{{v.position[0], v.position[1], v.position[2]},
                   {v.normal[0], v.normal[1], v.normal[2]},
                   {v.uv0[0], v.uv0[1]},
                   {},
                   {}};
        for (std::size_t k = 0; k < 4; ++k) {
            const bool valid = v.boneIndices[k] < boneCount;
            out.bones[k] = valid ? v.boneIndices[k] : 0;
            out.weights[k] = valid ? v.boneWeights[k] : 0;
        }
        vertices.push_back(out);
    }
    return vertices;
}

// An index into one of the model's tables through its lookup table, or -1.
int lookupIndex(const std::vector<std::int16_t>& table, std::size_t i, std::size_t count) {
    if (i >= table.size() || table[i] < 0 || static_cast<std::size_t>(table[i]) >= count) return -1;
    return static_cast<int>(table[i]);
}

} // namespace

// One draw batch per skin batch, sorted by pass: opaque first, then alpha, then additive; within a
// pass the file order is kept (priority planes later).
void M2Renderer::addBatches(Model& model, const formats::M2Model& m2, const formats::M2Skin& skin,
                            gx::Uploader& uploader) {
    for (const auto& b : skin.batches) {
        if (b.skinSectionIndex >= skin.sections.size()) continue;
        const auto& section = skin.sections[b.skinSectionIndex];
        Model::Batch batch;
        batch.firstIndex = section.indexStart;
        batch.indexCount = section.indexCount;
        const auto& material =
            b.materialIndex < m2.materials.size() ? m2.materials[b.materialIndex] : formats::M2Material{};
        batch.blendMode = material.blendMode;
        batch.flags = material.flags;
        batch.pass = passOf(material.blendMode);
        batch.texture = static_cast<int>(TextureCache::kFallbackSlot);
        batch.section = section.id;
        if (const int texIndex = lookupIndex(m2.textureLookup, b.textureComboIndex, m2.textures.size());
            texIndex >= 0) {
            const auto& tex = m2.textures[static_cast<std::size_t>(texIndex)];
            batch.textureType = tex.type;
            if (tex.type == 0) { // replaceable textures come from the instance's ModelAppearance
                const auto mode = static_cast<SamplerMode>(((tex.flags & 1) ? 0 : 1) | ((tex.flags & 2) ? 0 : 2));
                model.textures.push_back(m_textures.acquire(tex.filename, uploader, mode));
                batch.texture = static_cast<int>(model.textures.back().slot());
            }
        }
        batch.color =
            b.colorIndex >= 0 && static_cast<std::size_t>(b.colorIndex) < m2.colors.size() ? b.colorIndex : -1;
        batch.transparency = lookupIndex(m2.transparencyLookup, b.transparencyComboIndex, m2.transparency.size());
        batch.transform =
            lookupIndex(m2.textureTransformLookup, b.textureTransformComboIndex, m2.textureTransforms.size());
        model.batches.push_back(batch);
    }
    std::ranges::stable_sort(model.batches, {}, &Model::Batch::pass);
}

bool M2Renderer::hasModel(const std::string& path) const {
    return m_models.contains(core::toLowerAscii(formats::m2Path(path)));
}

M2Renderer::Model* M2Renderer::model(const std::string& path, gx::Uploader& uploader) {
    const auto key = core::toLowerAscii(formats::m2Path(path));
    if (auto it = m_models.find(key); it != m_models.end()) return it->second.get();
    auto& slot = m_models[key]; // a model that fails stays null: it is not retried

    auto bytes = m_fs.read(key);
    if (!bytes) {
        log::warn("m2: {} not found", key);
        return nullptr;
    }
    auto m2 = formats::parseM2(*bytes);
    if (!m2) {
        log::warn("m2: {}: {}", key, m2.error());
        return nullptr;
    }
    const auto skinPath = formats::m2SkinPath(key, 0);
    auto skinBytes = m_fs.read(skinPath);
    if (!skinBytes) {
        log::warn("m2: {} not found", skinPath);
        return nullptr;
    }
    auto skin = formats::parseM2Skin(*skinBytes);
    if (!skin) {
        log::warn("m2: {}: {}", skinPath, skin.error());
        return nullptr;
    }
    const auto [sequence, standLoaded] = loadStandSequence(*m2, *bytes, key, m_fs);
    const auto vertices = skinVertices(*m2, *skin);
    if (!vertices) return nullptr;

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
    model->adopt(std::move(*m2), sequence, standLoaded);

    const std::span<const std::uint16_t> indices = skin->indices;
    if (vertices->empty() || indices.empty()) {
        // Nothing to draw but its particles: most spell effects (Spells\Fire_Precast_Hand.m2 has an
        // empty skin). Kept without a mesh; drawPass binds buffers per batch, and there are none.
        if (model->anim.particleEmitters.empty()) return nullptr;
        slot = std::move(model);
        return slot.get();
    }
    auto mesh = gx::createMesh(m_device, uploader, std::span(*vertices), indices);
    if (!mesh) {
        log::error("m2: {}", mesh.error());
        return nullptr;
    }
    model->vertices = std::move(mesh->vertices);
    model->indices = std::move(mesh->indices);
    slot = std::move(model);
    return slot.get();
}

void M2Renderer::add(const DoodadInstance& d, bool outdoor, gx::Uploader& uploader) {
    Model* m = model(d.model, uploader);
    if (!m) return;
    Instance inst{m, d.position, d.rotationScale, {}, 0.0, outdoor, d.owner, nullptr, {}, m_nextInstanceId++};
    const glm::vec3 centre = (m->boundsMin + m->boundsMax) * 0.5f;
    inst.centre = d.position + glm::dvec3(d.rotationScale * centre);
    const float scale = glm::length(d.rotationScale[0]);
    inst.radius = glm::length(m->boundsMax - m->boundsMin) * 0.5 * scale;
    m_residency.acquire(m->path);
    m_instances.push_back(inst);
}

void M2Renderer::addPlacements(std::span<const formats::AdtDoodadPlacement> placements, gx::Uploader& uploader) {
    for (const auto& p : placements) {
        if (!m_placedIds.insert(p.uniqueId).second) continue;
        const auto placement = placementToWorld(p.position, p.rotation);
        add({p.model, placement.position, placement.rotation * p.scale, p.uniqueId}, true, uploader);
    }
}

std::optional<double> M2Renderer::floorBelow(const glm::dvec3& point) const {
    std::optional<double> best;
    for (const auto& inst : m_instances) {
        if (inst.model->collision.empty()) continue;
        const glm::dvec2 d(point.x - inst.centre.x, point.y - inst.centre.y);
        if (glm::dot(d, d) > inst.radius * inst.radius || point.z < inst.centre.z - inst.radius) continue;
        // Cast the downward ray in model space (placements may tilt and scale): Moller-Trumbore.
        const glm::mat3 inv = glm::inverse(inst.rotationScale);
        const glm::vec3 origin = inv * glm::vec3(point - inst.position);
        const glm::vec3 dir = inv * glm::vec3(0.0f, 0.0f, -1.0f); // world displacement (0, 0, -t)
        const auto& tri = inst.model->collision;
        for (std::size_t i = 0; i + 2 < tri.size(); i += 3) {
            const glm::vec3 e1 = tri[i + 1] - tri[i], e2 = tri[i + 2] - tri[i];
            const glm::vec3 p = glm::cross(dir, e2);
            const float det = glm::dot(e1, p);
            if (std::abs(det) < 1e-8f) continue;
            const glm::vec3 s = origin - tri[i];
            const float u = glm::dot(s, p) / det;
            if (u < 0.0f || u > 1.0f) continue;
            const glm::vec3 q = glm::cross(s, e1);
            const float v = glm::dot(dir, q) / det;
            if (v < 0.0f || u + v > 1.0f) continue;
            const float t = glm::dot(e2, q) / det;
            if (t < 0.0f) continue;
            const double z = point.z - t;
            if (!best || z > *best) best = z;
        }
    }
    return best;
}

void M2Renderer::collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                    std::vector<CollisionTriangle>& out) const {
    const glm::dvec3 centre = origin + glm::dvec3((lo + hi) * 0.5f);
    const double radius = glm::length(hi - lo) * 0.5;
    for (const auto& inst : m_instances) {
        if (inst.model->collision.empty() || glm::length(centre - inst.centre) > inst.radius + radius) continue;
        const glm::vec3 shift(inst.position - origin);
        const auto& tri = inst.model->collision;
        for (std::size_t i = 0; i + 2 < tri.size(); i += 3) {
            const glm::vec3 a = inst.rotationScale * tri[i] + shift, b = inst.rotationScale * tri[i + 1] + shift,
                            c = inst.rotationScale * tri[i + 2] + shift;
            const glm::vec3 tLo = glm::min(glm::min(a, b), c), tHi = glm::max(glm::max(a, b), c);
            if (glm::any(glm::lessThan(tHi, lo)) || glm::any(glm::greaterThan(tLo, hi))) continue;
            if (auto t = CollisionTriangle::make(a, b, c)) out.push_back(*t);
        }
    }
}

void M2Renderer::remove(std::uint64_t owner) {
    std::erase_if(m_instances, [&](const Instance& i) {
        if (i.owner != owner) return false;
        m_residency.release(i.model->path, m_device.frame());
        return true;
    });
    if (owner >> 32 == 0) m_placedIds.erase(static_cast<std::uint32_t>(owner));
}

UnitId M2Renderer::addUnit(const std::string& path, std::shared_ptr<const ModelAppearance> appearance,
                           gx::Uploader& uploader) {
    Model* m = model(path, uploader);
    if (!m) return 0;
    const UnitId id = m_nextUnit++;
    m_residency.acquire(m->path);
    m_units.emplace(
        id, Instance{
                m, glm::dvec3(0.0), glm::mat3(1.0f), {}, 0.0, false, 0, std::move(appearance), {}, m_nextInstanceId++});
    setUnitTransform(id, glm::dvec3(0.0), 0.0f);
    setUnitAnimation(id, 0);
    return id;
}

void M2Renderer::setUnitTransform(UnitId id, const glm::dvec3& position, float orientation, float scale) {
    setUnitTransform(id, position, glm::angleAxis(orientation, glm::vec3(0.0f, 0.0f, 1.0f)), scale);
}

void M2Renderer::setUnitTransform(UnitId id, const glm::dvec3& position, const glm::quat& rotation, float scale) {
    const auto it = m_units.find(id);
    if (it == m_units.end()) return;
    auto& inst = it->second;
    inst.position = position;
    inst.rotationScale = glm::mat3_cast(rotation) * scale;
    const glm::vec3 centre = (inst.model->boundsMin + inst.model->boundsMax) * 0.5f;
    inst.centre = position + glm::dvec3(inst.rotationScale * centre);
    inst.radius = std::max(1.0, glm::length(inst.model->boundsMax - inst.model->boundsMin) * 0.5 * scale);
}

std::optional<UnitBounds> M2Renderer::unitBounds(UnitId id) const {
    const auto it = m_units.find(id);
    if (it == m_units.end()) return std::nullopt;
    const Instance& inst = it->second;
    // The current sequence's box: the header's covers every animation (a human's is 4 yards tall).
    const auto& sequences = inst.model->anim.sequences;
    if (inst.anim && inst.anim->sequence < sequences.size()) {
        const auto& b = sequences[inst.anim->sequence].bounds;
        if (b[3] > b[0] && b[5] > b[2])
            return UnitBounds{inst.position, inst.rotationScale, glm::vec3(b[0], b[1], b[2]),
                              glm::vec3(b[3], b[4], b[5])};
    }
    return UnitBounds{inst.position, inst.rotationScale, inst.model->boundsMin, inst.model->boundsMax};
}

void M2Renderer::removeUnit(UnitId id) {
    if (const auto it = m_children.find(id); it != m_children.end()) {
        const auto children = std::move(it->second);
        m_children.erase(it);
        for (const auto child : children) removeUnit(child);
    }
    if (const auto it = m_attached.find(id); it != m_attached.end()) {
        if (const auto siblings = m_children.find(it->second.parent); siblings != m_children.end())
            std::erase(siblings->second, id);
        m_attached.erase(it);
    }
    if (const auto it = m_units.find(id); it != m_units.end()) {
        m_residency.release(it->second.model->path, m_device.frame());
        m_units.erase(it);
    }
}

// The particle system forgets an instance 600 frames after its last update (kForgetAfterFrames), well
// inside the grace period, so no particle state points at a model freed here.
void M2Renderer::collect() {
    const auto keys = m_residency.collect(m_device.frame(), gx::Renderer::kFramesInFlight, kIdleGraceFrames);
    for (const auto& key : keys) m_models.erase(key); // no frame in flight draws it any more; its textures go idle
    if (!keys.empty()) log::debug("m2: freed {} models, {} cached", keys.size(), m_models.size());
}

UnitId M2Renderer::attachUnit(UnitId parent, std::uint32_t attachmentId, const std::string& path,
                              std::shared_ptr<const ModelAppearance> appearance, gx::Uploader& uploader) {
    const auto p = m_units.find(parent);
    if (p == m_units.end() || !p->second.model->anim.findAttachment(attachmentId)) return 0;
    const auto id = addUnit(path, std::move(appearance), uploader);
    if (id == 0) return 0;
    m_attached.emplace(id, Attached{parent, attachmentId});
    m_children[parent].push_back(id);
    return id;
}

// orig: the client hangs item models on M2 attachment points (CCharacterComponent -> FUN_004EAA70).
// The child's model space is the attachment's frame: the parent's bone transform at the attachment
// position, in the parent's world transform. Uses the parent's bones from m_boneScratch.
void M2Renderer::placeChildren(UnitId parent, const Instance& parentInst) {
    const auto it = m_children.find(parent);
    if (it == m_children.end()) return;
    for (const auto child : it->second) {
        auto& attached = m_attached.at(child);
        const auto* point = parentInst.model->anim.findAttachment(attached.attachmentId);
        auto c = m_units.find(child);
        if (!point || c == m_units.end() || point->bone >= m_boneScratch.size()) continue;
        const glm::mat4& bone = m_boneScratch[point->bone];
        const glm::vec3 at =
            glm::vec3(bone * glm::vec4(point->position[0], point->position[1], point->position[2], 1.0f));
        auto& inst = c->second;
        inst.position = parentInst.position + glm::dvec3(parentInst.rotationScale * at);
        inst.rotationScale = parentInst.rotationScale * glm::mat3(bone);
        const glm::vec3 centre = (inst.model->boundsMin + inst.model->boundsMax) * 0.5f;
        inst.centre = inst.position + glm::dvec3(inst.rotationScale * centre);
        inst.radius = std::max(0.5, glm::length(inst.model->boundsMax - inst.model->boundsMin) * 0.5);
        attached.placedFrame = m_frameId;
    }
}

bool M2Renderer::ensureSequence(Model& model, std::size_t sequence) {
    if (sequence >= model.sequenceLoaded.size()) return false;
    if (model.sequenceLoaded[sequence]) return true;
    model.sequenceLoaded[sequence] = 1; // try once
    // TODO(T-0053): load .anim files on the loader thread; this read happens on the main thread.
    const auto& seq = model.anim.sequences[sequence];
    const auto animPath = formats::m2AnimPath(model.path, seq.id, seq.variation);
    const auto m2Bytes = m_fs.read(model.path);
    const auto animBytes = m_fs.read(animPath);
    if (!m2Bytes || !animBytes) {
        log::warn("m2: {} not found", animPath);
        return false;
    }
    if (auto r = formats::loadM2Anim(model.anim, *m2Bytes, sequence, *animBytes); !r) {
        log::warn("m2: {}: {}", animPath, r.error());
        return false;
    }
    return true;
}

bool M2Renderer::setUnitAnimation(UnitId id, std::uint16_t animationId, bool loop, float rate) {
    const auto it = m_units.find(id);
    if (it == m_units.end()) return false;
    auto& inst = it->second;
    Model& m = *inst.model;
    if (inst.anim && inst.anim->animation == animationId) {
        inst.anim->loop = loop;
        inst.anim->rate = rate;
        return true;
    }
    auto index = m.anim.findSequence(animationId);
    const bool found = index.has_value();
    if (!index) index = m.anim.findSequence(0);
    if (!index) return false;
    const std::size_t sequence = m.anim.dataSequence(*index);
    if (!ensureSequence(m, sequence)) return false;

    Instance::Anim next;
    next.animation = animationId;
    next.sequence = sequence;
    next.loop = loop;
    next.rate = rate;
    if (inst.anim) { // cross-fade from the current pose
        next.fromSequence = inst.anim->sequence;
        next.fromTime = inst.anim->time;
        next.blendTotal = next.blendLeft = static_cast<float>(m.anim.sequences[*index].blendTime);
    }
    inst.anim = next;
    return found;
}

void M2Renderer::setUnitGhost(UnitId id, bool ghost) {
    const auto it = m_units.find(id);
    if (it != m_units.end()) it->second.ghost = ghost;
}

bool M2Renderer::unitHasAnimation(UnitId id, std::uint16_t animationId) const {
    const auto it = m_units.find(id);
    if (it == m_units.end() || !it->second.model) return false;
    return it->second.model->anim.findSequence(animationId).has_value();
}

std::pair<std::uint16_t, std::uint16_t> M2Renderer::unitSwingAnimations(UnitId id) const {
    // Preferred order: two-handed, one-handed, unarmed. When only one of them is there, both
    // halves are that one, so the unit keeps swinging instead of standing still.
    for (const auto first : {anim::kAttack2, anim::kAttack1, anim::kAttackUnarmed}) {
        if (!unitHasAnimation(id, first)) continue;
        const auto second = first == anim::kAttack2   ? anim::kAttack1
                            : first == anim::kAttack1 ? anim::kAttackUnarmed
                                                      : anim::kAttackUnarmed;
        return {first, unitHasAnimation(id, second) ? second : first};
    }
    return {0, 0};
}

std::uint32_t M2Renderer::unitAnimationDuration(UnitId id) const {
    const auto it = m_units.find(id);
    if (it == m_units.end() || !it->second.anim) return 0;
    const auto& seqs = it->second.model->anim.sequences;
    return it->second.anim->sequence < seqs.size() ? seqs[it->second.anim->sequence].duration : 0;
}

bool M2Renderer::unitAnimationFinished(UnitId id) const {
    const auto it = m_units.find(id);
    if (it == m_units.end() || !it->second.anim || it->second.anim->loop) return false;
    return it->second.anim->time >= static_cast<double>(unitAnimationDuration(id));
}

void M2Renderer::addInstances(std::span<const DoodadInstance> instances, gx::Uploader& uploader) {
    for (const auto& d : instances) add(d, false, uploader);
}

std::int32_t M2Renderer::writeBones(const gx::FrameContext& frame, const Model& model, const glm::mat3* cameraToModel,
                                    const Instance::Anim* anim) {
    const auto count = static_cast<std::uint32_t>(model.anim.bones.size());
    if (m_boneCursor + count > kMaxBoneMatrices) {
        if (!m_boneOverflowLogged)
            log::warn("m2: bone buffer full ({} matrices); drawing the rest in bind pose", kMaxBoneMatrices);
        m_boneOverflowLogged = true;
        return -1;
    }
    m_boneScratch.resize(count);
    const auto globalMs = static_cast<std::uint64_t>(frame.time * 1000.0);
    if (anim) {
        const AnimTime t{anim->sequence, static_cast<std::uint32_t>(anim->time), globalMs};
        const AnimBlend blend{{anim->fromSequence, static_cast<std::uint32_t>(anim->fromTime), globalMs},
                              anim->blendTotal > 0.0f ? anim->blendLeft / anim->blendTotal : 0.0f};
        computeBoneMatrices(model.anim, t, m_boneScratch, cameraToModel, blend.weight > 0.0f ? &blend : nullptr);
    } else {
        computeBoneMatrices(model.anim, model.timeAt(globalMs), m_boneScratch, cameraToModel);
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
    for (auto& [id, inst] : m_units) {
        if (!inst.anim) continue;
        auto& a = *inst.anim;
        const auto& seqs = inst.model->anim.sequences;
        const auto duration = [&](std::size_t s) { return s < seqs.size() ? double(seqs[s].duration) : 0.0; };
        const auto advance = [&](double& time, std::size_t s, bool loop) {
            time += dtMs * a.rate;
            const double d = duration(s);
            if (d <= 0.0)
                time = 0.0;
            else if (loop)
                time = std::fmod(time, d);
            else
                time = std::min(time, d);
        };
        advance(a.time, a.sequence, a.loop);
        if (a.blendLeft > 0.0f) {
            advance(a.fromTime, a.fromSequence, true);
            a.blendLeft = std::max(0.0f, a.blendLeft - static_cast<float>(dtMs));
        }
    }
}

// Advances a visible instance's particle emitters. Per-instance poses (units, billboards) are still
// in m_boneScratch; shared doodad poses were copied to the model; bind pose: identity bones.
void M2Renderer::updateParticles(const Instance& inst, std::int32_t boneOffset, const Camera& camera,
                                 std::uint64_t globalMs, float dtSeconds) {
    const Model& m = *inst.model;
    std::span<const glm::mat4> bones;
    if (boneOffset >= 0) bones = (inst.anim || m.billboards) ? std::span<const glm::mat4>(m_boneScratch) : m.pose;
    const AnimTime t = inst.anim ? AnimTime{inst.anim->sequence, static_cast<std::uint32_t>(inst.anim->time), globalMs}
                                 : m.timeAt(globalMs);
    m_particles->update(inst.id, m.anim, m.emitterTextures, t, bones, inst.rotationScale, inst.position, camera,
                        dtSeconds);
}

void M2Renderer::prepare(const gx::FrameContext& frame, const Camera& camera, bool outdoor) {
    ++m_frameId;
    m_boneCursor = 0;
    m_visible.clear();
    const auto globalMs = static_cast<std::uint64_t>(frame.time * 1000.0);
    // Billboards face the camera: towards the camera, its left and its up, in world space.
    const glm::vec3 forward = camera.forward();
    const glm::vec3 right = camera.right();
    const glm::mat3 cameraBasis(-forward, -right, glm::cross(right, forward));
    // Small doodads fade out long before the far plane in the original (doodad distance setting).
    const double doodadDistance = camera.farPlane * 0.6;
    const double dtMs = m_lastTime < 0.0 ? 0.0 : std::clamp(frame.time - m_lastTime, 0.0, 0.25) * 1000.0;
    m_lastTime = frame.time;
    const auto visit = [&](const Instance& inst) {
        if (inst.outdoor && !outdoor) return;
        if (glm::length(inst.centre - camera.position) - inst.radius > doodadDistance) return;
        if (!camera.frustum.intersectsSphere(glm::vec3(inst.centre - camera.position), static_cast<float>(inst.radius)))
            return;
        Model& m = *inst.model;
        std::int32_t offset = -1;
        if (inst.anim) {
            const glm::mat3 basis = billboardBasis(inst.rotationScale, cameraBasis);
            offset = writeBones(frame, m, m.billboards ? &basis : nullptr, &*inst.anim);
        } else if (m.billboards) {
            const glm::mat3 basis = billboardBasis(inst.rotationScale, cameraBasis);
            offset = writeBones(frame, m, &basis);
        } else if (m.skinned) {
            if (m.poseFrame != m_frameId) {
                m.boneOffset = writeBones(frame, m, nullptr);
                m.poseFrame = m_frameId;
                if (!m.anim.particleEmitters.empty() && m.boneOffset >= 0)
                    m.pose.assign(m_boneScratch.begin(), m_boneScratch.end());
            }
            offset = m.boneOffset;
        }
        if (m_particles && !m.anim.particleEmitters.empty())
            updateParticles(inst, offset, camera, globalMs, static_cast<float>(dtMs / 1000.0));
        if (m.animatedBatches && m.stateFrame != m_frameId) {
            m.updateState(m.timeAt(globalMs));
            m.stateFrame = m_frameId;
        }
        m_visible.push_back({&inst, offset});
    };
    advanceUnitAnimations(dtMs);
    for (const auto& inst : m_instances) visit(inst);
    // Units, then what is attached to them: a parent's bones are in m_boneScratch right after its
    // visit, which is when its children are placed.
    for (const auto& [id, inst] : m_units) {
        if (m_attached.contains(id)) continue;
        const auto before = m_visible.size();
        visit(inst);
        if (m_visible.size() > before && m_visible.back().boneOffset >= 0 && inst.anim) placeChildren(id, inst);
    }
    for (const auto& [id, attached] : m_attached)
        if (attached.placedFrame == m_frameId) visit(m_units.at(id));
    if (m_particles) m_particles->prepare(frame, camera);
}

void M2Renderer::drawPass(const gx::FrameContext& frame, const Camera& camera, int pass) const {
    const auto& cmd = frame.cmd;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipelines[static_cast<std::size_t>(pass)]);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set(), *m_boneFrames[frame.frameSlot].set}, {});
    PushConstants pc{};
    for (const auto& [instPtr, boneOffset] : m_visible) {
        const auto& inst = *instPtr;
        pc.model = glm::mat4(inst.rotationScale);
        pc.model[3] = glm::vec4(glm::vec3(inst.position - camera.position), 1.0f);
        bool bound = false;
        for (std::size_t i = 0; i < inst.model->batches.size(); ++i) {
            const auto& b = inst.model->batches[i];
            // A ghost is translucent, so even its opaque batches belong in the alpha-blend pass.
            const auto batchPass = inst.ghost ? std::max(b.pass, 1) : b.pass;
            if (batchPass != pass || b.indexCount == 0) continue;
            const auto* look = inst.appearance.get();
            if (look && look->geosets && !look->geosets->visible(b.section)) continue;
            const auto& st = inst.model->state[i];
            if (st.color.a <= 0.0f) continue; // faded out (animated transparency)
            if (!bound) {
                cmd.bindVertexBuffers(0, {inst.model->vertices.handle()}, {0});
                cmd.bindIndexBuffer(inst.model->indices.handle(), 0, vk::IndexType::eUint16);
                bound = true;
            }
            int texture = b.texture;
            if (b.textureType != 0 && look && b.textureType < look->textures.size() &&
                look->textures[b.textureType] != 0)
                texture = static_cast<int>(look->textures[b.textureType]);
            // 0x1000 of our own: draw this batch as a spirit (the shader tints and fades it).
            pc.params = glm::ivec4(texture, b.blendMode, inst.ghost ? (b.flags | kGhostFlag) : b.flags, boneOffset);
            pc.color = st.color;
            pc.uvRow0 = st.uvRow0;
            pc.uvRow1 = st.uvRow1;
            cmd.pushConstants<PushConstants>(
                *m_layout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, pc);
            cmd.drawIndexed(b.indexCount, 1, b.firstIndex, 0, 0);
        }
    }
}

void M2Renderer::draw(const gx::FrameContext& frame, const Camera& camera, bool transparent) const {
    if (!transparent) {
        drawPass(frame, camera, 0);
    } else {
        drawPass(frame, camera, 1);
        drawPass(frame, camera, 2);
        if (m_particles) m_particles->draw(frame);
    }
}

} // namespace ow::world
