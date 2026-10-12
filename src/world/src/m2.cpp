#include "ow/world/m2.hpp"

#include "ow/core/log.hpp"
#include "ow/formats/m2.hpp"
#include "ow/gx/device.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/pipelines.hpp"
#include "ow/world/wmo.hpp"

#include "shaders/m2_frag.hpp"
#include "shaders/m2_vert.hpp"

#include <algorithm>
#include <cctype>

namespace ow::world {
namespace {

struct Vertex {
    float pos[3];
    float normal[3];
    float uv[2];
};
static_assert(sizeof(Vertex) == 32);

struct PushConstants {
    glm::mat4 model;   // camera-relative
    glm::ivec4 params; // x: texture slot, y: blend mode, z: material flags
};

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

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
    };
    gx::Buffer vertices, indices;
    std::vector<Batch> batches;
    glm::vec3 boundsMin{0.0f}, boundsMax{0.0f};
};

M2Renderer::M2Renderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                       const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat)
    : m_device(device), m_fs(fs), m_textures(textures), m_uniforms(uniforms) {
    const vk::PushConstantRange push{.stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                                     .offset = 0,
                                     .size = sizeof(PushConstants)};
    const std::array setLayouts = {m_uniforms.layout(), m_textures.layout()};
    m_layout = vk::raii::PipelineLayout(device.device(), {.setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                                          .pSetLayouts = setLayouts.data(),
                                                          .pushConstantRangeCount = 1,
                                                          .pPushConstantRanges = &push});
    const std::array bindings = {vk::VertexInputBindingDescription{0, sizeof(Vertex), vk::VertexInputRate::eVertex}};
    const std::array attributes = {
        vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, pos)},
        vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, normal)},
        vk::VertexInputAttributeDescription{2, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, uv)},
    };
    const BlendKind kinds[3] = {BlendKind::Opaque, BlendKind::Alpha, BlendKind::Additive};
    for (std::size_t i = 0; i < 3; ++i) {
        m_pipelines[i] = createMeshPipeline(device.device(), {.vertexShader = kM2Vert,
                                                              .fragmentShader = kM2Frag,
                                                              .bindings = bindings,
                                                              .attributes = attributes,
                                                              .layout = *m_layout,
                                                              .colorFormat = colorFormat,
                                                              .depthFormat = depthFormat,
                                                              .blend = kinds[i]});
    }
}

M2Renderer::~M2Renderer() { m_device.device().waitIdle(); }

const M2Renderer::Model* M2Renderer::model(const std::string& path, gx::Uploader& uploader) {
    const auto key = lower(formats::m2Path(path));
    if (auto it = m_models.find(key); it != m_models.end()) return it->second.get();
    auto& slot = m_models[key];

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
    auto skinBytes = m_fs.read(formats::m2SkinPath(key, 0));
    if (!skinBytes) {
        log::warn("m2: {} not found", formats::m2SkinPath(key, 0));
        return nullptr;
    }
    auto skin = formats::parseM2Skin(*skinBytes);
    if (!skin) {
        log::warn("m2: {}: {}", formats::m2SkinPath(key, 0), skin.error());
        return nullptr;
    }

    // Vertices in skin order, so skin indices can be used directly.
    std::vector<Vertex> vertices;
    vertices.reserve(skin->vertices.size());
    auto model = std::make_unique<Model>();
    model->boundsMin = glm::vec3(m2->bounds[0], m2->bounds[1], m2->bounds[2]);
    model->boundsMax = glm::vec3(m2->bounds[3], m2->bounds[4], m2->bounds[5]);
    for (auto vi : skin->vertices) {
        const auto& v = m2->vertices[vi];
        vertices.push_back({{v.position[0], v.position[1], v.position[2]},
                            {v.normal[0], v.normal[1], v.normal[2]},
                            {v.uv0[0], v.uv0[1]}});
    }
    std::vector<std::uint16_t> indices = skin->indices;

    for (const auto& b : skin->batches) {
        if (b.skinSectionIndex >= skin->sections.size()) continue;
        const auto& section = skin->sections[b.skinSectionIndex];
        Model::Batch batch;
        batch.firstIndex = section.indexStart;
        batch.indexCount = section.indexCount;
        const auto& material = b.materialIndex < m2->materials.size() ? m2->materials[b.materialIndex] : formats::M2Material{};
        batch.blendMode = material.blendMode;
        batch.flags = material.flags;
        batch.pass = passOf(material.blendMode);
        batch.texture = static_cast<int>(TextureCache::kFallbackSlot);
        if (b.textureComboIndex < m2->textureLookup.size()) {
            const auto texIndex = m2->textureLookup[b.textureComboIndex];
            if (texIndex >= 0 && static_cast<std::size_t>(texIndex) < m2->textures.size()) {
                const auto& tex = m2->textures[static_cast<std::size_t>(texIndex)];
                if (tex.type == 0) { // replaceable textures (type != 0) need creature/item data: later
                    const auto mode = static_cast<SamplerMode>(((tex.flags & 1) ? 0 : 1) | ((tex.flags & 2) ? 0 : 2));
                    batch.texture = static_cast<int>(m_textures.slot(tex.filename, uploader, mode));
                }
            }
        }
        model->batches.push_back(batch);
    }
    // Opaque first, then alpha, then additive; within a pass keep the file order (priority planes later).
    std::ranges::stable_sort(model->batches, {}, &Model::Batch::pass);

    const auto vbytes = std::as_bytes(std::span(vertices));
    const auto ibytes = std::as_bytes(std::span(indices));
    if (vbytes.empty() || ibytes.empty()) return nullptr;
    model->vertices = gx::Buffer(m_device, vbytes.size(),
                                 vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eTransferDst, false);
    model->indices = gx::Buffer(m_device, ibytes.size(),
                                vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferDst, false);
    uploader.upload(model->vertices, {reinterpret_cast<const std::uint8_t*>(vbytes.data()), vbytes.size()});
    uploader.upload(model->indices, {reinterpret_cast<const std::uint8_t*>(ibytes.data()), ibytes.size()});
    slot = std::move(model);
    return slot.get();
}

void M2Renderer::add(const DoodadInstance& d, bool outdoor, gx::Uploader& uploader) {
    const Model* m = model(d.model, uploader);
    if (!m) return;
    Instance inst{m, d.position, d.rotationScale, {}, 0.0, outdoor, d.owner};
    const glm::vec3 centre = (m->boundsMin + m->boundsMax) * 0.5f;
    inst.centre = d.position + glm::dvec3(d.rotationScale * centre);
    const float scale = glm::length(d.rotationScale[0]);
    inst.radius = glm::length(m->boundsMax - m->boundsMin) * 0.5 * scale;
    m_instances.push_back(inst);
}

void M2Renderer::addPlacements(std::span<const formats::AdtDoodadPlacement> placements, gx::Uploader& uploader) {
    for (const auto& p : placements) {
        if (!m_placedIds.insert(p.uniqueId).second) continue;
        const auto placement = placementToWorld(p.position, p.rotation);
        add({p.model, placement.position, placement.rotation * p.scale, p.uniqueId}, true, uploader);
    }
}

void M2Renderer::remove(std::uint64_t owner) {
    std::erase_if(m_instances, [&](const Instance& i) { return i.owner == owner; });
    if (owner >> 32 == 0) m_placedIds.erase(static_cast<std::uint32_t>(owner));
}

void M2Renderer::addInstances(std::span<const DoodadInstance> instances, gx::Uploader& uploader) {
    for (const auto& d : instances) add(d, false, uploader);
}

void M2Renderer::drawPass(const gx::FrameContext& frame, const Camera& camera, int pass, bool outdoor) const {
    const auto& cmd = frame.cmd;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipelines[static_cast<std::size_t>(pass)]);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    PushConstants pc{};
    // Small doodads fade out long before the far plane in the original (doodad distance setting).
    const double doodadDistance = camera.farPlane * 0.6;
    for (const auto& inst : m_instances) {
        if (inst.outdoor && !outdoor) continue;
        if (glm::length(inst.centre - camera.position) - inst.radius > doodadDistance) continue;
        if (!camera.frustum.intersectsSphere(glm::vec3(inst.centre - camera.position), static_cast<float>(inst.radius)))
            continue;
        pc.model = glm::mat4(inst.rotationScale);
        pc.model[3] = glm::vec4(glm::vec3(inst.position - camera.position), 1.0f);
        bool bound = false;
        for (const auto& b : inst.model->batches) {
            if (b.pass != pass || b.indexCount == 0) continue;
            if (!bound) {
                cmd.bindVertexBuffers(0, {inst.model->vertices.handle()}, {0});
                cmd.bindIndexBuffer(inst.model->indices.handle(), 0, vk::IndexType::eUint16);
                bound = true;
            }
            pc.params = glm::ivec4(b.texture, b.blendMode, b.flags, 0);
            cmd.pushConstants<PushConstants>(*m_layout,
                                             vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, pc);
            cmd.drawIndexed(b.indexCount, 1, b.firstIndex, 0, 0);
        }
    }
}

void M2Renderer::draw(const gx::FrameContext& frame, const Camera& camera, bool transparent, bool outdoor) const {
    if (!transparent) {
        drawPass(frame, camera, 0, outdoor);
    } else {
        drawPass(frame, camera, 1, outdoor);
        drawPass(frame, camera, 2, outdoor);
    }
}

} // namespace ow::world
