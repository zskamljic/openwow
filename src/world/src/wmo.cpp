#include "ow/world/wmo.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/formats/m2.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/pipelines.hpp"
#include "ow/vfs/filesystem.hpp"

#include "shaders/wmo_frag.hpp"
#include "shaders/wmo_vert.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <glm/gtc/quaternion.hpp>
#include <limits>

#include <algorithm>

namespace ow::world {
namespace {

struct Vertex {
    float pos[3];
    float normal[3];
    float uv[2];
    std::uint32_t color; // MOCV BGRA (B8G8R8A8_UNORM attribute); white when absent
};
static_assert(sizeof(Vertex) == 36);

struct PushConstants {
    glm::mat4 model;   // camera-relative model matrix
    glm::ivec4 params; // x: texture slot, y: blend mode, z: material flags, w: group flags
};
static_assert(sizeof(PushConstants) <= 128);

constexpr double kTileSize = formats::kTileSize;

} // namespace

struct WmoRenderer::Model {
    struct Batch {
        std::uint32_t firstIndex = 0, indexCount = 0;
        int texture = 0;
        std::uint32_t blendMode = 0, materialFlags = 0;
    };
    struct Group {
        gx::Buffer vertices, indices;
        std::vector<Batch> batches;
        std::uint32_t flags = 0;
        std::array<float, 6> bounds{}; // MOGP's box, for culling
    };
    std::vector<Group> groups;
    WmoCollision collision; // what units walk on; its groups match `groups`
    struct Doodad {
        std::string path; // M2 path
        glm::vec3 position;
        glm::quat rotation;
        float scale;
    };
    std::vector<std::vector<Doodad>> doodadSets; // MODS order; set 0 is always placed
    struct Liquid {
        formats::WmoLiquid liquid;
        std::uint32_t type;
    };
    std::vector<Liquid> liquids;
    std::vector<TextureRef> textures; // the materials'
    std::string key;                  // m_models' key
};

WmoRenderer::WmoRenderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                         const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat)
    : m_device(device), m_fs(fs), m_textures(textures), m_uniforms(uniforms) {
    const vk::PushConstantRange push{.stageFlags =
                                         vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                                     .offset = 0,
                                     .size = sizeof(PushConstants)};
    const std::array setLayouts = {m_uniforms.layout(), m_textures.layout()};
    m_layout =
        vk::raii::PipelineLayout(device.device(), {.setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                                   .pSetLayouts = setLayouts.data(),
                                                   .pushConstantRangeCount = 1,
                                                   .pPushConstantRanges = &push});
    m_opaque = createPipeline(colorFormat, depthFormat, false);
    m_blended = createPipeline(colorFormat, depthFormat, true);
}

// Owned by World, which waits for the GPU (and empties the device's retire queue) before destroying it.
WmoRenderer::~WmoRenderer() = default;

vk::raii::Pipeline WmoRenderer::createPipeline(vk::Format colorFormat, vk::Format depthFormat, bool blended) {
    const std::array bindings = {vk::VertexInputBindingDescription{0, sizeof(Vertex), vk::VertexInputRate::eVertex}};
    const std::array attributes = {
        vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, pos)},
        vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, normal)},
        vk::VertexInputAttributeDescription{2, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, uv)},
        vk::VertexInputAttributeDescription{3, 0, vk::Format::eB8G8R8A8Unorm, offsetof(Vertex, color)},
    };
    return gx::createMeshPipeline(m_device.device(), {.vertexShader = kWmoVert,
                                                      .fragmentShader = kWmoFrag,
                                                      .bindings = bindings,
                                                      .attributes = attributes,
                                                      .layout = *m_layout,
                                                      .colorFormat = colorFormat,
                                                      .depthFormat = depthFormat,
                                                      .blend = blended ? gx::BlendKind::Alpha : gx::BlendKind::Opaque});
}

// One parsed group as GPU buffers, batches (texture slots from `materialTextures`) and collision
// data; extends the model's bounds and liquids.
bool WmoRenderer::addGroup(const formats::WmoRoot& root, formats::WmoGroup& group, std::uint32_t index,
                           std::span<const int> materialTextures, Model& model, gx::Uploader& uploader) {
    std::vector<Vertex> vertices(group.positions.size());
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        auto& v = vertices[i];
        std::copy_n(group.positions[i].data(), 3, v.pos);
        std::copy_n(group.normals[i].data(), 3, v.normal);
        std::copy_n(group.uvs[i].data(), 2, v.uv);
        v.color = i < group.colors.size() ? group.colors[i] : 0xFFFFFFFFu;
    }
    if (group.liquid) model.liquids.push_back({*group.liquid, formats::wmoLiquidType(root.flags, group)});
    Model::Group g;
    g.flags = group.flags;
    for (const auto& b : group.batches) {
        const auto& mat = b.material < root.materials.size() ? root.materials[b.material] : formats::WmoMaterial{};
        g.batches.push_back({b.startIndex, b.indexCount,
                             b.material < materialTextures.size() ? materialTextures[b.material]
                                                                  : static_cast<int>(TextureCache::kFallbackSlot),
                             mat.blendMode, mat.flags});
    }
    // A group may have no triangles (collision only); createMesh then makes a minimal index buffer.
    auto mesh =
        gx::createMesh(m_device, uploader, std::span(std::as_const(vertices)), std::span(std::as_const(group.indices)));
    if (!mesh) {
        log::error("wmo: group mesh: {}", mesh.error());
        return false;
    }
    g.vertices = std::move(mesh->vertices);
    g.indices = std::move(mesh->indices);
    g.bounds = group.bounds;
    model.groups.push_back(std::move(g));
    model.collision.addGroup(index, group); // after the mesh: it moves the positions and indices out
    return true;
}

const WmoRenderer::Model* WmoRenderer::model(const std::string& path, gx::Uploader& uploader) {
    const auto key = core::toLowerAscii(path);
    if (auto it = m_models.find(key); it != m_models.end()) return it->second.get();
    auto& slot = m_models[key]; // nullptr until loaded successfully

    auto rootBytes = m_fs.read(path);
    if (!rootBytes) {
        log::warn("wmo: {} not found", path);
        return nullptr;
    }
    auto root = formats::parseWmoRoot(*rootBytes);
    if (!root) {
        log::warn("wmo: {}: {}", path, root.error());
        return nullptr;
    }
    auto model = std::make_unique<Model>();
    model->key = key;
    std::vector<int> materialTextures;
    for (const auto& m : root->materials) {
        const auto mode = static_cast<SamplerMode>(((m.flags & 0x40) ? 1 : 0) | ((m.flags & 0x80) ? 2 : 0));
        model->textures.push_back(m_textures.acquire(m.texture1, uploader, mode));
        materialTextures.push_back(static_cast<int>(model->textures.back().slot()));
    }

    model->collision = WmoCollision(*root);
    for (std::uint32_t gi = 0; gi < root->groupCount; ++gi) {
        const auto groupPath = formats::wmoGroupPath(path, gi);
        auto bytes = m_fs.read(groupPath);
        if (!bytes) {
            log::warn("wmo: {} not found", groupPath);
            continue;
        }
        auto group = formats::parseWmoGroup(*bytes);
        if (!group) {
            log::warn("wmo: {}: {}", groupPath, group.error());
            continue;
        }
        if (!addGroup(*root, *group, gi, materialTextures, *model, uploader)) return nullptr;
    }
    for (const auto& set : root->doodadSets) {
        auto& out = model->doodadSets.emplace_back();
        for (std::uint32_t i = set.first; i < set.first + set.count && i < root->doodads.size(); ++i) {
            const auto& d = root->doodads[i];
            if (d.nameOffset >= root->doodadNames.size()) continue;
            const std::string name(root->doodadNames.data() + d.nameOffset);
            out.push_back({formats::m2Path(name), glm::vec3(d.position[0], d.position[1], d.position[2]),
                           glm::quat(d.rotation[3], d.rotation[0], d.rotation[1], d.rotation[2]), d.scale});
        }
    }
    if (model->groups.empty()) return nullptr;
    slot = std::move(model);
    return slot.get();
}

void WmoRenderer::remove(std::uint32_t uniqueId) {
    std::erase_if(m_instances, [&](const Instance& i) {
        if (i.uniqueId != uniqueId) return false;
        m_residency.release(i.model->key, m_device.frame());
        return true;
    });
    m_placedIds.erase(uniqueId);
}

void WmoRenderer::collect() {
    const auto keys = m_residency.collect(m_device.frame(), gx::Renderer::kFramesInFlight, kIdleGraceFrames);
    for (const auto& key : keys) m_models.erase(key); // no frame in flight draws it any more
    if (!keys.empty()) log::debug("wmo: freed {} models, {} cached", keys.size(), m_models.size());
}

WmoRenderer::Placed WmoRenderer::addPlacements(std::span<const formats::AdtWmoPlacement> placements,
                                               gx::Uploader& uploader) {
    Placed placed;
    auto& doodads = placed.doodads;
    for (const auto& p : placements) {
        if (!m_placedIds.insert(p.uniqueId).second) continue; // already placed from a neighbouring tile
        const Model* m = model(p.model, uploader);
        if (!m) continue;
        Instance inst{m, placementToWorld(p.position, p.rotation), {}, 0.0, p.uniqueId};
        // Doodad set 0 is the WMO's global set and always shown; the MODF picks one more.
        for (std::size_t set = 0; set < m->doodadSets.size(); ++set) {
            if (set != 0 && set != p.doodadSet) continue;
            for (const auto& d : m->doodadSets[set]) {
                DoodadInstance di;
                di.model = d.path;
                di.position = inst.placement.position + glm::dvec3(inst.placement.rotation * d.position);
                di.rotationScale = inst.placement.rotation * glm::mat3_cast(d.rotation) * d.scale;
                di.owner = wmoDoodadOwner(p.uniqueId);
                doodads.push_back(std::move(di));
            }
        }
        for (const auto& l : m->liquids) placed.liquids.push_back({&l.liquid, l.type, inst.placement, p.uniqueId});
        const auto& c = m->collision;
        inst.centre =
            inst.placement.position + glm::dvec3(inst.placement.rotation * ((c.boundsMin + c.boundsMax) * 0.5f));
        inst.radius = glm::length(c.boundsMax - c.boundsMin) * 0.5;
        m_residency.acquire(m->key);
        m_instances.push_back(inst);
    }
    return placed;
}

// The group of whichever placement has the nearest floor below the point (wmo.md#indoor-culling).
WmoRenderer::CameraLocation WmoRenderer::locate(const glm::dvec3& point) const {
    std::optional<WmoSpot> best;
    for (const auto& inst : m_instances)
        if (const auto spot = world::locate(inst.model->collision, inst.placement, point);
            spot && (!best || spot->drop < best->drop))
            best = spot;
    if (!best) return {};
    return {best->interior, best->outdoorVisible};
}

std::optional<double> WmoRenderer::floorBelow(const glm::dvec3& point) const {
    std::optional<double> best;
    for (const auto& inst : m_instances)
        if (const auto z = world::floorBelow(inst.model->collision, inst.placement, point); z && (!best || *z > *best))
            best = z;
    return best;
}

void WmoRenderer::collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                     std::vector<CollisionTriangle>& out) const {
    for (const auto& inst : m_instances)
        world::collisionTriangles(inst.model->collision, inst.placement, origin, lo, hi, out);
}

void WmoRenderer::drawPass(const gx::FrameContext& frame, const Camera& camera, bool blended) const {
    const auto& cmd = frame.cmd;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, blended ? *m_blended : *m_opaque);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    PushConstants pc{};
    for (const auto& inst : m_instances) {
        if (glm::length(inst.centre - camera.position) - inst.radius > camera.farPlane) continue;
        if (!camera.frustum.intersectsSphere(glm::vec3(inst.centre - camera.position), static_cast<float>(inst.radius)))
            continue;
        const glm::vec3 offset(inst.placement.position - camera.position);
        pc.model = glm::mat4(inst.placement.rotation);
        pc.model[3] = glm::vec4(offset, 1.0f);
        for (const auto& g : inst.model->groups) {
            const auto& gb = g.bounds;
            const glm::vec3 lo(gb[0], gb[1], gb[2]), hi(gb[3], gb[4], gb[5]);
            if (!camera.frustum.intersectsSphere(offset + inst.placement.rotation * ((lo + hi) * 0.5f),
                                                 glm::length(hi - lo) * 0.5f))
                continue;
            bool bound = false;
            for (const auto& b : g.batches) {
                if ((b.blendMode >= 2) != blended || b.indexCount == 0) continue;
                if (!bound) {
                    cmd.bindVertexBuffers(0, {g.vertices.handle()}, {0});
                    cmd.bindIndexBuffer(g.indices.handle(), 0, vk::IndexType::eUint16);
                    bound = true;
                }
                pc.params = glm::ivec4(b.texture, static_cast<int>(b.blendMode), static_cast<int>(b.materialFlags),
                                       static_cast<int>(g.flags));
                cmd.pushConstants<PushConstants>(
                    *m_layout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, pc);
                cmd.drawIndexed(b.indexCount, 1, b.firstIndex, 0, 0);
            }
        }
    }
}

void WmoRenderer::draw(const gx::FrameContext& frame, const Camera& camera, bool transparent) const {
    drawPass(frame, camera, transparent);
}

} // namespace ow::world
