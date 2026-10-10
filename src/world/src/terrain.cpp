#include "ow/world/terrain.hpp"

#include "ow/core/log.hpp"
#include "ow/vfs/filesystem.hpp"

#include "shaders/terrain_frag.hpp"
#include "shaders/terrain_vert.hpp"

#include <array>
#include <cstring>

namespace ow::world {
namespace {

constexpr std::uint32_t kMaxTileTextures = 64;
constexpr std::uint32_t kMaxTiles = 49; // radius 3

struct Vertex {
    float pos[3];
    float normal[3];
    float uv[2];
};
static_assert(sizeof(Vertex) == 32);

struct PushConstants {
    glm::mat4 viewProj;
    glm::vec4 offsetAndLayer; // xyz: tile origin - camera, w: alpha-array layer (chunk index)
    glm::ivec4 textures;      // texture slots of layers 0..3 (-1 = unused)
};
static_assert(sizeof(PushConstants) <= 128);

struct LightingUbo {
    glm::vec4 sunDirection;
    glm::vec4 sunColor;
    glm::vec4 ambientColor;
    glm::vec4 fogColor;
    glm::vec4 fogRange; // x start, y end
};

} // namespace

struct TerrainRenderer::Tile {
    int tx = 0, ty = 0;
    glm::dvec3 origin{0.0}; // corner with the largest x and y (chunk 0's position), z = 0
    gx::Buffer vertices, indices;
    gx::Image alpha;
    vk::raii::DescriptorSet set{nullptr};
    struct ChunkDraw {
        std::uint32_t firstIndex = 0, indexCount = 0;
        glm::ivec4 textures{-1};
    };
    std::vector<ChunkDraw> chunks;
};

struct TerrainRenderer::FrameData {
    gx::Buffer lighting;
    vk::raii::DescriptorSet set{nullptr};
};

TerrainRenderer::TerrainRenderer(const gx::Device& device, const vfs::FileSystem& fs, vk::Format colorFormat,
                                 vk::Format depthFormat)
    : m_device(device), m_fs(fs), m_textures(device, fs) {
    const auto& dev = device.device();
    const bool aniso = device.physicalDevice().getFeatures().samplerAnisotropy;
    m_textureSampler = vk::raii::Sampler(dev, vk::SamplerCreateInfo{
                                                  .magFilter = vk::Filter::eLinear,
                                                  .minFilter = vk::Filter::eLinear,
                                                  .mipmapMode = vk::SamplerMipmapMode::eLinear,
                                                  .addressModeU = vk::SamplerAddressMode::eRepeat,
                                                  .addressModeV = vk::SamplerAddressMode::eRepeat,
                                                  .addressModeW = vk::SamplerAddressMode::eRepeat,
                                                  .anisotropyEnable = aniso,
                                                  .maxAnisotropy = aniso ? 16.0f : 1.0f,
                                                  .maxLod = vk::LodClampNone,
                                              });
    m_alphaSampler = vk::raii::Sampler(dev, vk::SamplerCreateInfo{
                                                .magFilter = vk::Filter::eLinear,
                                                .minFilter = vk::Filter::eLinear,
                                                .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                                .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                                .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                                            });

    // set 0: per-frame lighting; set 1: per-tile textures + alpha array
    const vk::DescriptorSetLayoutBinding frameBinding{0, vk::DescriptorType::eUniformBuffer, 1,
                                                      vk::ShaderStageFlagBits::eFragment};
    m_frameLayout = vk::raii::DescriptorSetLayout(dev, {.bindingCount = 1, .pBindings = &frameBinding});
    const std::array tileBindings = {
        vk::DescriptorSetLayoutBinding{0, vk::DescriptorType::eCombinedImageSampler, kMaxTileTextures,
                                       vk::ShaderStageFlagBits::eFragment},
        vk::DescriptorSetLayoutBinding{1, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
    };
    m_tileLayout = vk::raii::DescriptorSetLayout(
        dev, {.bindingCount = static_cast<std::uint32_t>(tileBindings.size()), .pBindings = tileBindings.data()});

    const std::array poolSizes = {
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, kMaxTiles * (kMaxTileTextures + 1)},
        vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, gx::Renderer::kFramesInFlight},
    };
    m_pool = vk::raii::DescriptorPool(dev, {.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                            .maxSets = kMaxTiles + gx::Renderer::kFramesInFlight,
                                            .poolSizeCount = static_cast<std::uint32_t>(poolSizes.size()),
                                            .pPoolSizes = poolSizes.data()});

    for (std::uint32_t i = 0; i < gx::Renderer::kFramesInFlight; ++i) {
        auto& f = m_frames.emplace_back(std::make_unique<FrameData>());
        f->lighting = gx::Buffer(device, sizeof(LightingUbo), vk::BufferUsageFlagBits::eUniformBuffer, true);
        const vk::DescriptorSetLayout layout = *m_frameLayout;
        f->set = std::move(vk::raii::DescriptorSets(dev, {.descriptorPool = *m_pool, .descriptorSetCount = 1,
                                                          .pSetLayouts = &layout})[0]);
        const vk::DescriptorBufferInfo info{f->lighting.handle(), 0, sizeof(LightingUbo)};
        dev.updateDescriptorSets(vk::WriteDescriptorSet{.dstSet = *f->set,
                                                        .dstBinding = 0,
                                                        .descriptorCount = 1,
                                                        .descriptorType = vk::DescriptorType::eUniformBuffer,
                                                        .pBufferInfo = &info},
                                 {});
    }
    createPipeline(colorFormat, depthFormat);
}

TerrainRenderer::~TerrainRenderer() {
    m_device.device().waitIdle();
    m_tiles.clear(); // descriptor sets before the pool
    m_frames.clear();
}

void TerrainRenderer::createPipeline(vk::Format colorFormat, vk::Format depthFormat) {
    const auto& dev = m_device.device();
    vk::raii::ShaderModule vert(dev, {.codeSize = sizeof(kTerrainVert), .pCode = kTerrainVert});
    vk::raii::ShaderModule frag(dev, {.codeSize = sizeof(kTerrainFrag), .pCode = kTerrainFrag});
    const std::array stages = {
        vk::PipelineShaderStageCreateInfo{.stage = vk::ShaderStageFlagBits::eVertex, .module = *vert, .pName = "main"},
        vk::PipelineShaderStageCreateInfo{.stage = vk::ShaderStageFlagBits::eFragment, .module = *frag, .pName = "main"},
    };
    const vk::PushConstantRange push{.stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                                     .offset = 0,
                                     .size = sizeof(PushConstants)};
    const std::array setLayouts = {*m_frameLayout, *m_tileLayout};
    m_layout = vk::raii::PipelineLayout(dev, {.setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                              .pSetLayouts = setLayouts.data(),
                                              .pushConstantRangeCount = 1,
                                              .pPushConstantRanges = &push});

    const vk::VertexInputBindingDescription binding{0, sizeof(Vertex), vk::VertexInputRate::eVertex};
    const std::array attributes = {
        vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, pos)},
        vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, normal)},
        vk::VertexInputAttributeDescription{2, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, uv)},
    };
    const vk::PipelineVertexInputStateCreateInfo vertexInput{
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size()),
        .pVertexAttributeDescriptions = attributes.data()};
    const vk::PipelineInputAssemblyStateCreateInfo inputAssembly{.topology = vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo raster{.polygonMode = vk::PolygonMode::eFill,
                                                          .cullMode = vk::CullModeFlagBits::eNone, // TODO: back-face culling
                                                          .lineWidth = 1.0f};
    const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples = vk::SampleCountFlagBits::e1};
    const vk::PipelineDepthStencilStateCreateInfo depth{.depthTestEnable = vk::True,
                                                         .depthWriteEnable = vk::True,
                                                         .depthCompareOp = vk::CompareOp::eLessOrEqual};
    const vk::PipelineColorBlendAttachmentState blendAttachment{
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
    const vk::PipelineColorBlendStateCreateInfo blend{.attachmentCount = 1, .pAttachments = &blendAttachment};
    const std::array dynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{.dynamicStateCount = dynamicStates.size(),
                                                     .pDynamicStates = dynamicStates.data()};
    const vk::PipelineRenderingCreateInfo rendering{.colorAttachmentCount = 1,
                                                    .pColorAttachmentFormats = &colorFormat,
                                                    .depthAttachmentFormat = depthFormat};
    m_pipeline = vk::raii::Pipeline(dev, nullptr,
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

std::expected<std::size_t, std::string> TerrainRenderer::loadAround(std::string_view mapDirectory, double x, double y,
                                                                    int radius) {
    auto wdtBytes = m_fs.read(formats::wdtPath(mapDirectory));
    if (!wdtBytes) return std::unexpected(std::format("{} not found", formats::wdtPath(mapDirectory)));
    auto wdt = formats::parseWdt(*wdtBytes);
    if (!wdt) return std::unexpected(wdt.error());

    gx::Uploader uploader(m_device);
    const auto [cx, cy] = formats::tileAt(static_cast<float>(x), static_cast<float>(y));
    std::size_t loaded = 0;
    for (int ty = cy - radius; ty <= cy + radius; ++ty) {
        for (int tx = cx - radius; tx <= cx + radius; ++tx) {
            if (tx < 0 || ty < 0 || tx >= 64 || ty >= 64 || !wdt->hasTile(tx, ty)) continue;
            if (m_tiles.size() >= kMaxTiles) break;
            auto bytes = m_fs.read(formats::adtPath(mapDirectory, tx, ty));
            if (!bytes) continue;
            auto adt = formats::parseAdt(*bytes, wdt->bigAlpha());
            if (!adt) {
                log::warn("terrain: {}: {}", formats::adtPath(mapDirectory, tx, ty), adt.error());
                continue;
            }
            if (auto r = loadTile(*adt, tx, ty, uploader); !r) return std::unexpected(r.error());
            ++loaded;
        }
    }
    uploader.flush();
    log::info("terrain: loaded {} tiles of {} around ({:.1f}, {:.1f}); {} textures", loaded, mapDirectory, x, y,
              m_textures.size());
    return loaded;
}

std::expected<void, std::string> TerrainRenderer::loadTile(const formats::AdtFile& adt, int tx, int ty,
                                                           gx::Uploader& uploader) {
    auto tile = std::make_unique<Tile>();
    tile->tx = tx;
    tile->ty = ty;
    tile->origin = {(32.0 - ty) * formats::kTileSize, (32.0 - tx) * formats::kTileSize, 0.0};

    // --- geometry ---
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    vertices.reserve(256 * formats::kChunkVertices);
    std::vector<std::uint8_t> alpha(64 * 64 * 4 * 256, 0);
    for (std::size_t ci = 0; ci < adt.chunks.size(); ++ci) {
        const auto& c = adt.chunks[ci];
        const auto base = static_cast<std::uint32_t>(vertices.size());
        for (int i = 0; i < formats::kChunkVertices; ++i) {
            const auto p = c.vertexPosition(i);
            const int rem = i % 17;
            const bool inner = rem >= 9;
            const float row = static_cast<float>(i / 17) + (inner ? 0.5f : 0.0f);
            const float col = static_cast<float>(inner ? rem - 9 : rem) + (inner ? 0.5f : 0.0f);
            const auto& n = c.normals[static_cast<std::size_t>(i)];
            Vertex v{};
            v.pos[0] = static_cast<float>(p[0] - tile->origin.x);
            v.pos[1] = static_cast<float>(p[1] - tile->origin.y);
            v.pos[2] = p[2];
            const glm::vec3 normal = glm::normalize(glm::vec3(n[0], n[1], n[2]) / 127.0f + glm::vec3(0, 0, 1e-4f));
            v.normal[0] = normal.x;
            v.normal[1] = normal.y;
            v.normal[2] = normal.z;
            v.uv[0] = col / 8.0f;
            v.uv[1] = row / 8.0f;
            vertices.push_back(v);
        }
        Tile::ChunkDraw draw;
        draw.firstIndex = static_cast<std::uint32_t>(indices.size());
        for (std::uint32_t r = 0; r < 8; ++r) {
            for (std::uint32_t q = 0; q < 8; ++q) {
                if (c.holes & (1u << ((r / 2) * 4 + (q / 2)))) continue; // 4x4 low-res hole mask
                const std::uint32_t tl = base + r * 17 + q, tr = tl + 1, bl = tl + 17, br = bl + 1, mid = tl + 9;
                for (std::uint32_t idx : {tl, mid, tr, tr, mid, br, br, mid, bl, bl, mid, tl}) indices.push_back(idx);
            }
        }
        draw.indexCount = static_cast<std::uint32_t>(indices.size()) - draw.firstIndex;
        for (std::size_t l = 0; l < c.layers.size() && l < 4; ++l)
            draw.textures[static_cast<int>(l)] = static_cast<int>(c.layers[l].textureId);
        tile->chunks.push_back(draw);

        // alpha array layer `ci`: RGB = alpha of layers 1..3, A = shadow
        auto* dst = alpha.data() + ci * 64 * 64 * 4;
        for (std::size_t t = 0; t < 64 * 64; ++t) {
            for (std::size_t l = 1; l < c.alpha.size() && l < 4; ++l) dst[t * 4 + (l - 1)] = c.alpha[l][t];
            dst[t * 4 + 3] = c.shadow ? (*c.shadow)[t] : 0;
        }
    }

    const auto vbytes = std::as_bytes(std::span(vertices));
    const auto ibytes = std::as_bytes(std::span(indices));
    tile->vertices = gx::Buffer(m_device, vbytes.size(),
                                vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eTransferDst, false);
    tile->indices = gx::Buffer(m_device, ibytes.size(),
                               vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferDst, false);
    uploader.upload(tile->vertices, {reinterpret_cast<const std::uint8_t*>(vbytes.data()), vbytes.size()});
    uploader.upload(tile->indices, {reinterpret_cast<const std::uint8_t*>(ibytes.data()), ibytes.size()});

    tile->alpha = gx::Image(m_device, gx::ImageDesc{.format = vk::Format::eR8G8B8A8Unorm, .width = 64, .height = 64,
                                                    .layers = 256});
    std::vector<gx::Uploader::Region> regions;
    for (std::uint32_t l = 0; l < 256; ++l) regions.push_back({0, l, std::size_t(l) * 64 * 64 * 4, 64 * 64 * 4});
    uploader.upload(tile->alpha, alpha, regions);

    // --- textures + descriptor set ---
    if (adt.textures.size() > kMaxTileTextures)
        return std::unexpected(std::format("tile {}_{} uses {} textures (max {})", tx, ty, adt.textures.size(), kMaxTileTextures));
    std::vector<vk::DescriptorImageInfo> images;
    for (const auto& name : adt.textures)
        images.push_back({*m_textureSampler, m_textures.get(name, uploader).view(), vk::ImageLayout::eShaderReadOnlyOptimal});
    if (images.empty()) images.push_back({*m_textureSampler, m_textures.get("", uploader).view(), vk::ImageLayout::eShaderReadOnlyOptimal});
    while (images.size() < kMaxTileTextures) images.push_back(images.front()); // fill unused slots

    const auto& dev = m_device.device();
    const vk::DescriptorSetLayout layout = *m_tileLayout;
    tile->set = std::move(vk::raii::DescriptorSets(dev, {.descriptorPool = *m_pool, .descriptorSetCount = 1,
                                                         .pSetLayouts = &layout})[0]);
    const vk::DescriptorImageInfo alphaInfo{*m_alphaSampler, tile->alpha.view(), vk::ImageLayout::eShaderReadOnlyOptimal};
    const std::array writes = {
        vk::WriteDescriptorSet{.dstSet = *tile->set, .dstBinding = 0, .descriptorCount = kMaxTileTextures,
                               .descriptorType = vk::DescriptorType::eCombinedImageSampler, .pImageInfo = images.data()},
        vk::WriteDescriptorSet{.dstSet = *tile->set, .dstBinding = 1, .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eCombinedImageSampler, .pImageInfo = &alphaInfo},
    };
    dev.updateDescriptorSets(writes, {});
    m_tiles.push_back(std::move(tile));
    return {};
}

void TerrainRenderer::draw(const gx::FrameContext& frame, const Camera& camera) {
    auto& f = *m_frames[frame.frameSlot];
    const LightingUbo ubo{glm::vec4(glm::normalize(lighting.sunDirection), 0), glm::vec4(lighting.sunColor, 0),
                          glm::vec4(lighting.ambientColor, 0), glm::vec4(lighting.fogColor, 0),
                          glm::vec4(lighting.fogStart, lighting.fogEnd, 0, 0)};
    std::memcpy(f.lighting.mapped(), &ubo, sizeof ubo);

    const auto& cmd = frame.cmd;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0, {*f.set}, {});
    PushConstants pc{};
    pc.viewProj = camera.viewProjection(static_cast<float>(frame.extent.width) / static_cast<float>(frame.extent.height));
    const double maxDistance = camera.farPlane + formats::kTileSize * 1.5;
    for (const auto& tile : m_tiles) {
        const glm::dvec3 rel = tile->origin - camera.position;
        const glm::dvec2 centre = glm::dvec2(rel) - glm::dvec2(formats::kTileSize / 2.0);
        if (glm::length(centre) > maxDistance) continue;
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 1, {*tile->set}, {});
        cmd.bindVertexBuffers(0, {tile->vertices.handle()}, {0});
        cmd.bindIndexBuffer(tile->indices.handle(), 0, vk::IndexType::eUint32);
        for (std::size_t ci = 0; ci < tile->chunks.size(); ++ci) {
            const auto& c = tile->chunks[ci];
            if (c.indexCount == 0) continue;
            pc.offsetAndLayer = glm::vec4(glm::vec3(rel), static_cast<float>(ci));
            pc.textures = c.textures;
            cmd.pushConstants<PushConstants>(*m_layout,
                                             vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, pc);
            cmd.drawIndexed(c.indexCount, 1, c.firstIndex, 0, 0);
        }
    }
}

} // namespace ow::world
