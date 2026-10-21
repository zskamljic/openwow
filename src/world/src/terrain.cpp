#include "ow/world/terrain.hpp"

#include "ow/gx/pipelines.hpp"

#include "ow/core/log.hpp"
#include <format>

#include "shaders/terrain_frag.hpp"
#include "shaders/terrain_vert.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace ow::world {
namespace {

constexpr std::uint32_t kMaxTiles = 81; // radius 4

struct Vertex {
    float pos[3];
    float normal[3];
    float uv[2];
    // MCCV vertex colour, R,G,B,A. The file stores B,G,R,A (D3DDECLTYPE_D3DCOLOR's memory layout,
    // and the order our own ground-clutter tint already reads, src/world/src/detail.cpp); the build
    // swaps it so the shader sees R,G,B,A like the client's terrain vertex program does.
    // Chunks without MCCV leave it at 255 and the shader ignores it (pc.vertexColors).
    std::uint8_t color[4];
};
static_assert(sizeof(Vertex) == 36);

struct PushConstants {
    glm::vec4 offsetAndLayer;  // xyz: tile origin - camera, w: alpha-array layer (chunk index)
    glm::ivec4 textures;       // bindless slots of layers 0..3 (-1 = unused)
    float vertexColors = 0.0f; // 1: the chunk has MCCV, so the shader applies its vertex colour
};

} // namespace

struct TerrainRenderer::Tile {
    int tx = 0, ty = 0;
    glm::dvec3 origin{0.0}; // corner with the largest x and y (chunk 0's position), z = 0
    gx::Buffer vertices, indices;
    gx::Image alpha;
    vk::raii::DescriptorSet set{nullptr};
    std::vector<TextureRef> textures; // MTEX order; released with the tile, after its last frame
    struct ChunkDraw {
        std::uint32_t firstIndex = 0, indexCount = 0;
        glm::ivec4 textures{-1};
        glm::vec3 centre{0.0f}; // bounding sphere, tile-relative
        float radius = 0.0f;
        bool vertexColors = false; // the chunk has MCCV
    };
    std::vector<ChunkDraw> chunks;
};

TerrainRenderer::TerrainRenderer(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms,
                                 vk::Format colorFormat, vk::Format depthFormat)
    : m_device(device), m_textures(textures), m_uniforms(uniforms) {
    const auto& dev = device.device();
    m_alphaSampler = vk::raii::Sampler(dev, vk::SamplerCreateInfo{
                                                .magFilter = vk::Filter::eLinear,
                                                .minFilter = vk::Filter::eLinear,
                                                .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                                .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                                .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                                            });
    // set 2: per-tile alpha/shadow array
    const vk::DescriptorSetLayoutBinding binding{0, vk::DescriptorType::eCombinedImageSampler, 1,
                                                 vk::ShaderStageFlagBits::eFragment};
    m_tileLayout = vk::raii::DescriptorSetLayout(dev, {.bindingCount = 1, .pBindings = &binding});
    const vk::DescriptorPoolSize poolSize{vk::DescriptorType::eCombinedImageSampler, kMaxTiles};
    m_pool = vk::raii::DescriptorPool(dev, {.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                            .maxSets = kMaxTiles,
                                            .poolSizeCount = 1,
                                            .pPoolSizes = &poolSize});
    createPipeline(colorFormat, depthFormat);
}

// Owned by World, which waits for the GPU (and empties the device's retire queue) before destroying it.
TerrainRenderer::~TerrainRenderer() {
    m_tiles.clear(); // descriptor sets before the pool
}

void TerrainRenderer::createPipeline(vk::Format colorFormat, vk::Format depthFormat) {
    const auto& dev = m_device.device();
    const vk::PushConstantRange push{.stageFlags =
                                         vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                                     .offset = 0,
                                     .size = sizeof(PushConstants)};
    const std::array setLayouts = {m_uniforms.layout(), m_textures.layout(), *m_tileLayout};
    m_layout = vk::raii::PipelineLayout(dev, {.setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                              .pSetLayouts = setLayouts.data(),
                                              .pushConstantRangeCount = 1,
                                              .pPushConstantRanges = &push});

    const std::array bindings = {vk::VertexInputBindingDescription{0, sizeof(Vertex), vk::VertexInputRate::eVertex}};
    const std::array attributes = {
        vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, pos)},
        vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, normal)},
        vk::VertexInputAttributeDescription{2, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, uv)},
        vk::VertexInputAttributeDescription{3, 0, vk::Format::eR8G8B8A8Unorm, offsetof(Vertex, color)},
    };
    m_pipeline = gx::createMeshPipeline(dev, {.vertexShader = kTerrainVert,
                                              .fragmentShader = kTerrainFrag,
                                              .bindings = bindings,
                                              .attributes = attributes,
                                              .layout = *m_layout,
                                              .colorFormat = colorFormat,
                                              .depthFormat = depthFormat,
                                              .blend = gx::BlendKind::Opaque}); // TODO: back-face culling
}

void TerrainRenderer::removeTile(int tx, int ty) {
    // Frames in flight may still draw it: the device destroys it once they have finished.
    gx::retireIf(m_device, m_tiles, [&](const std::unique_ptr<Tile>& t) { return t->tx == tx && t->ty == ty; });
}

std::expected<void, std::string> TerrainRenderer::addTile(const formats::AdtFile& adt, int tx, int ty,
                                                          gx::Uploader& uploader) {
    if (m_tiles.size() >= kMaxTiles) return std::unexpected(std::format("terrain: more than {} tiles", kMaxTiles));
    const formats::TileCoord coord{tx, ty};
    auto tile = std::make_unique<Tile>();
    tile->tx = tx;
    tile->ty = ty;
    // TileCoord::origin() carries WoW's tx-from-y transposition and is the tile's high corner
    // (chunk 0); vertices below are relative to it. See ow/formats/adt.hpp.
    const auto [ox, oy] = coord.origin();
    tile->origin = {ox, oy, 0.0};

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
            if (c.vertexColors) { // file order B,G,R,A -> the shader's R,G,B,A
                const auto& mcvv = (*c.vertexColors)[static_cast<std::size_t>(i)];
                v.color[0] = mcvv[2];
                v.color[1] = mcvv[1];
                v.color[2] = mcvv[0];
                v.color[3] = mcvv[3];
            } else {
                std::fill(std::begin(v.color), std::end(v.color), 0xFF);
            }
            vertices.push_back(v);
        }
        Tile::ChunkDraw draw;
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (auto i = base; i < vertices.size(); ++i) {
            const glm::vec3 p(vertices[i].pos[0], vertices[i].pos[1], vertices[i].pos[2]);
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
        }
        draw.centre = (lo + hi) * 0.5f;
        draw.radius = glm::length(hi - lo) * 0.5f;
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
        draw.vertexColors = c.vertexColors.has_value();
        tile->chunks.push_back(draw);

        // alpha array layer `ci`: RGB = alpha of layers 1..3, A = shadow
        auto* dst = alpha.data() + ci * 64 * 64 * 4;
        for (std::size_t t = 0; t < 64 * 64; ++t) {
            for (std::size_t l = 1; l < c.alpha.size() && l < 4; ++l) dst[t * 4 + (l - 1)] = c.alpha[l][t];
            dst[t * 4 + 3] = c.shadow ? (*c.shadow)[t] : 0;
        }
    }

    auto mesh =
        gx::createMesh(m_device, uploader, std::span(std::as_const(vertices)), std::span(std::as_const(indices)));
    if (!mesh) return std::unexpected("terrain: tile mesh: " + mesh.error());
    tile->vertices = std::move(mesh->vertices);
    tile->indices = std::move(mesh->indices);

    auto alphaImage = gx::Image::create(
        m_device, gx::ImageDesc{.format = vk::Format::eR8G8B8A8Unorm, .width = 64, .height = 64, .layers = 256});
    if (!alphaImage) return std::unexpected("terrain: alpha image allocation failed: " + alphaImage.error());
    tile->alpha = std::move(*alphaImage);
    std::vector<gx::Uploader::Region> regions;
    for (std::uint32_t l = 0; l < 256; ++l) regions.push_back({0, l, std::size_t(l) * 64 * 64 * 4, 64 * 64 * 4});
    uploader.upload(tile->alpha, alpha, regions);
    if (!uploader.ok()) return std::unexpected("terrain: upload failed: " + uploader.error());

    // --- textures (bindless slots) + alpha descriptor set ---
    for (const auto& name : adt.textures)
        tile->textures.push_back(m_specular ? m_textures.acquireSpecular(name, uploader)
                                            : m_textures.acquire(name, uploader));
    for (auto& c : tile->chunks) {
        for (int l = 0; l < 4; ++l) {
            if (c.textures[l] >= 0)
                c.textures[l] = c.textures[l] < static_cast<int>(tile->textures.size())
                                    ? static_cast<int>(tile->textures[static_cast<std::size_t>(c.textures[l])].slot())
                                    : static_cast<int>(TextureCache::kFallbackSlot);
        }
    }
    const auto& dev = m_device.device();
    const vk::DescriptorSetLayout layout = *m_tileLayout;
    tile->set = std::move(
        vk::raii::DescriptorSets(dev, {.descriptorPool = *m_pool, .descriptorSetCount = 1, .pSetLayouts = &layout})[0]);
    const vk::DescriptorImageInfo alphaInfo{*m_alphaSampler, tile->alpha.view(),
                                            vk::ImageLayout::eShaderReadOnlyOptimal};
    dev.updateDescriptorSets(vk::WriteDescriptorSet{.dstSet = *tile->set,
                                                    .dstBinding = 0,
                                                    .descriptorCount = 1,
                                                    .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                                    .pImageInfo = &alphaInfo},
                             {});
    m_tiles.push_back(std::move(tile));
    return {};
}

void TerrainRenderer::draw(const gx::FrameContext& frame, const Camera& camera) const {
    const auto& cmd = frame.cmd;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    PushConstants pc{};
    const double maxDistance = camera.farPlane + formats::kTileSize * 1.5;
    for (const auto& tile : m_tiles) {
        const glm::dvec3 rel = tile->origin - camera.position;
        const glm::dvec2 centre = glm::dvec2(rel) - glm::dvec2(formats::kTileSize / 2.0);
        if (glm::length(centre) > maxDistance) continue;
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 2, {*tile->set}, {});
        cmd.bindVertexBuffers(0, {tile->vertices.handle()}, {0});
        cmd.bindIndexBuffer(tile->indices.handle(), 0, vk::IndexType::eUint32);
        for (std::size_t ci = 0; ci < tile->chunks.size(); ++ci) {
            const auto& c = tile->chunks[ci];
            if (c.indexCount == 0 || !camera.frustum.intersectsSphere(glm::vec3(rel) + c.centre, c.radius)) continue;
            pc.offsetAndLayer = glm::vec4(glm::vec3(rel), static_cast<float>(ci));
            pc.textures = c.textures;
            pc.vertexColors = c.vertexColors ? 1.0f : 0.0f;
            cmd.pushConstants<PushConstants>(
                *m_layout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, pc);
            cmd.drawIndexed(c.indexCount, 1, c.firstIndex, 0, 0);
        }
    }
}

} // namespace ow::world
