#include "ow/world/wmo.hpp"

#include "ow/core/log.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/gx/device.hpp"
#include "ow/vfs/filesystem.hpp"

#include "shaders/wmo_frag.hpp"
#include "shaders/wmo_vert.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cctype>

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

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

Placement placementToWorld(const std::array<float, 3>& p, const std::array<float, 3>& rotDeg) {
    // Placement space: (x, y = up, z), origin at the map corner, axes flipped relative to the
    // world. Rotation: R = Rz(rot.y + 180°) * Ry(rot.x) * Rx(rot.z) (the 180° accounts for the
    // x/y flip). Reference: AzerothCore's vmap extractor (read, not copied); docs/formats/wmo.md.
    Placement out;
    out.position = {32.0 * kTileSize - p[2], 32.0 * kTileSize - p[0], p[1]};
    glm::mat4 r(1.0f);
    r = glm::rotate(r, glm::radians(rotDeg[1] + 180.0f), glm::vec3(0, 0, 1));
    r = glm::rotate(r, glm::radians(rotDeg[0]), glm::vec3(0, 1, 0));
    r = glm::rotate(r, glm::radians(rotDeg[2]), glm::vec3(1, 0, 0));
    out.rotation = glm::mat3(r);
    return out;
}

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
    };
    std::vector<Group> groups;
    glm::vec3 boundsMin{1e9f}, boundsMax{-1e9f};
};

WmoRenderer::WmoRenderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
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
    m_opaque = createPipeline(colorFormat, depthFormat, false);
    m_blended = createPipeline(colorFormat, depthFormat, true);
}

WmoRenderer::~WmoRenderer() { m_device.device().waitIdle(); }

vk::raii::Pipeline WmoRenderer::createPipeline(vk::Format colorFormat, vk::Format depthFormat, bool blended) {
    const auto& dev = m_device.device();
    vk::raii::ShaderModule vert(dev, {.codeSize = sizeof(kWmoVert), .pCode = kWmoVert});
    vk::raii::ShaderModule frag(dev, {.codeSize = sizeof(kWmoFrag), .pCode = kWmoFrag});
    const std::array stages = {
        vk::PipelineShaderStageCreateInfo{.stage = vk::ShaderStageFlagBits::eVertex, .module = *vert, .pName = "main"},
        vk::PipelineShaderStageCreateInfo{.stage = vk::ShaderStageFlagBits::eFragment, .module = *frag, .pName = "main"},
    };
    const vk::VertexInputBindingDescription binding{0, sizeof(Vertex), vk::VertexInputRate::eVertex};
    const std::array attributes = {
        vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, pos)},
        vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, normal)},
        vk::VertexInputAttributeDescription{2, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, uv)},
        vk::VertexInputAttributeDescription{3, 0, vk::Format::eB8G8R8A8Unorm, offsetof(Vertex, color)},
    };
    const vk::PipelineVertexInputStateCreateInfo vertexInput{
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size()),
        .pVertexAttributeDescriptions = attributes.data()};
    const vk::PipelineInputAssemblyStateCreateInfo inputAssembly{.topology = vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo raster{.polygonMode = vk::PolygonMode::eFill,
                                                          .cullMode = vk::CullModeFlagBits::eNone, // TODO: per material
                                                          .lineWidth = 1.0f};
    const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples = vk::SampleCountFlagBits::e1};
    const vk::PipelineDepthStencilStateCreateInfo depth{.depthTestEnable = vk::True,
                                                         .depthWriteEnable = blended ? vk::False : vk::True,
                                                         .depthCompareOp = vk::CompareOp::eLessOrEqual};
    vk::PipelineColorBlendAttachmentState blendAttachment{
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
    if (blended) {
        blendAttachment.blendEnable = vk::True;
        blendAttachment.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
        blendAttachment.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
        blendAttachment.colorBlendOp = vk::BlendOp::eAdd;
        blendAttachment.srcAlphaBlendFactor = vk::BlendFactor::eOne;
        blendAttachment.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
        blendAttachment.alphaBlendOp = vk::BlendOp::eAdd;
    }
    const vk::PipelineColorBlendStateCreateInfo blend{.attachmentCount = 1, .pAttachments = &blendAttachment};
    const std::array dynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{.dynamicStateCount = dynamicStates.size(),
                                                     .pDynamicStates = dynamicStates.data()};
    const vk::PipelineRenderingCreateInfo rendering{.colorAttachmentCount = 1,
                                                    .pColorAttachmentFormats = &colorFormat,
                                                    .depthAttachmentFormat = depthFormat};
    return vk::raii::Pipeline(dev, nullptr,
                              vk::GraphicsPipelineCreateInfo{.pNext = &rendering,
                                                             .stageCount = stages.size(),
                                                             .pStages = stages.data(),
                                                             .pVertexInputState = &vertexInput,
                                                             .pInputAssemblyState = &inputAssembly,
                                                             .pViewportState = &viewport,
                                                             .pRasterizationState = &raster,
                                                             .pMultisampleState = &multisample,
                                                             .pDepthStencilState = &depth,
                                                             .pColorBlendState = &blend,
                                                             .pDynamicState = &dynamic,
                                                             .layout = *m_layout});
}

const WmoRenderer::Model* WmoRenderer::model(const std::string& path, gx::Uploader& uploader) {
    const auto key = lower(path);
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
    std::vector<int> materialTextures;
    for (const auto& m : root->materials) {
        const auto mode = static_cast<SamplerMode>(((m.flags & 0x40) ? 1 : 0) | ((m.flags & 0x80) ? 2 : 0));
        materialTextures.push_back(static_cast<int>(m_textures.slot(m.texture1, uploader, mode)));
    }

    auto model = std::make_unique<Model>();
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
        std::vector<Vertex> vertices(group->positions.size());
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            auto& v = vertices[i];
            std::copy_n(group->positions[i].data(), 3, v.pos);
            std::copy_n(group->normals[i].data(), 3, v.normal);
            std::copy_n(group->uvs[i].data(), 2, v.uv);
            v.color = i < group->colors.size() ? group->colors[i] : 0xFFFFFFFFu;
            model->boundsMin = glm::min(model->boundsMin, glm::vec3(v.pos[0], v.pos[1], v.pos[2]));
            model->boundsMax = glm::max(model->boundsMax, glm::vec3(v.pos[0], v.pos[1], v.pos[2]));
        }
        Model::Group g;
        g.flags = group->flags;
        for (const auto& b : group->batches) {
            const auto& mat = b.material < root->materials.size() ? root->materials[b.material] : formats::WmoMaterial{};
            g.batches.push_back({b.startIndex, b.indexCount,
                                 b.material < materialTextures.size() ? materialTextures[b.material]
                                                                      : static_cast<int>(TextureCache::kFallbackSlot),
                                 mat.blendMode, mat.flags});
        }
        const auto vbytes = std::as_bytes(std::span(vertices));
        const auto ibytes = std::as_bytes(std::span(group->indices));
        g.vertices = gx::Buffer(m_device, vbytes.size(),
                                vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eTransferDst, false);
        g.indices = gx::Buffer(m_device, std::max<std::size_t>(ibytes.size(), 4),
                               vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferDst, false);
        uploader.upload(g.vertices, {reinterpret_cast<const std::uint8_t*>(vbytes.data()), vbytes.size()});
        if (!ibytes.empty())
            uploader.upload(g.indices, {reinterpret_cast<const std::uint8_t*>(ibytes.data()), ibytes.size()});
        model->groups.push_back(std::move(g));
    }
    if (model->groups.empty()) return nullptr;
    slot = std::move(model);
    return slot.get();
}

void WmoRenderer::addPlacements(std::span<const formats::AdtWmoPlacement> placements, gx::Uploader& uploader) {
    for (const auto& p : placements) {
        if (!m_placedIds.insert(p.uniqueId).second) continue; // already placed from a neighbouring tile
        const Model* m = model(p.model, uploader);
        if (!m) continue;
        Instance inst{m, placementToWorld(p.position, p.rotation), {}, 0.0};
        const glm::vec3 centre = (m->boundsMin + m->boundsMax) * 0.5f;
        inst.centre = inst.placement.position + glm::dvec3(inst.placement.rotation * centre);
        inst.radius = glm::length(m->boundsMax - m->boundsMin) * 0.5;
        m_instances.push_back(inst);
    }
}

void WmoRenderer::drawPass(const gx::FrameContext& frame, const Camera& camera, bool blended) const {
    const auto& cmd = frame.cmd;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, blended ? *m_blended : *m_opaque);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    PushConstants pc{};
    for (const auto& inst : m_instances) {
        if (glm::length(inst.centre - camera.position) - inst.radius > camera.farPlane) continue;
        const glm::vec3 offset(inst.placement.position - camera.position);
        pc.model = glm::mat4(inst.placement.rotation);
        pc.model[3] = glm::vec4(offset, 1.0f);
        for (const auto& g : inst.model->groups) {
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
                cmd.pushConstants<PushConstants>(*m_layout,
                                                 vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, pc);
                cmd.drawIndexed(b.indexCount, 1, b.firstIndex, 0, 0);
            }
        }
    }
}

void WmoRenderer::draw(const gx::FrameContext& frame, const Camera& camera) const {
    drawPass(frame, camera, false);
    drawPass(frame, camera, true);
}

} // namespace ow::world
