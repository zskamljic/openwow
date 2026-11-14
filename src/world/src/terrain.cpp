#include "ow/world/terrain.hpp"

#include "ow/gx/pipelines.hpp"

#include "ow/core/log.hpp"
#include <format>

#include "shaders/terrain_frag.hpp"
#include "shaders/terrain_vert.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <utility>

namespace ow::world {
namespace {

constexpr std::uint32_t kMaxTiles = 81; // radius 4

using Vertex = TerrainVertex;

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
    using ChunkDraw = TerrainChunkDraw;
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
    const vk::DescriptorSetLayoutBinding binding{
        .binding = 0,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
    };
    m_tileLayout = vk::raii::DescriptorSetLayout(dev, {.bindingCount = 1, .pBindings = &binding});
    const vk::DescriptorPoolSize poolSize{
        .type = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = kMaxTiles,
    };
    m_pool = vk::raii::DescriptorPool(dev, {
                                               .flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                               .maxSets = kMaxTiles,
                                               .poolSizeCount = 1,
                                               .pPoolSizes = &poolSize,
                                           });
    createPipeline(colorFormat, depthFormat);
}

// Owned by World, which waits for the GPU (and empties the device's retire queue) before destroying it.
TerrainRenderer::~TerrainRenderer() {
    m_tiles.clear(); // descriptor sets before the pool
}

void TerrainRenderer::createPipeline(vk::Format colorFormat, vk::Format depthFormat) {
    const auto& dev = m_device.device();
    const vk::PushConstantRange push{
        .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
        .offset = 0,
        .size = sizeof(PushConstants),
    };
    const std::array setLayouts = {m_uniforms.layout(), m_textures.layout(), *m_tileLayout};
    m_layout = vk::raii::PipelineLayout(dev, {
                                                 .setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                                 .pSetLayouts = setLayouts.data(),
                                                 .pushConstantRangeCount = 1,
                                                 .pPushConstantRanges = &push,
                                             });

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
            .location = 3,
            .binding = 0,
            .format = vk::Format::eR8G8B8A8Unorm,
            .offset = offsetof(Vertex, color),
        },
    };
    m_pipeline = gx::createMeshPipeline(dev, {
                                                 .vertexShader = kTerrainVert,
                                                 .fragmentShader = kTerrainFrag,
                                                 .bindings = bindings,
                                                 .attributes = attributes,
                                                 .layout = *m_layout,
                                                 .colorFormat = colorFormat,
                                                 .depthFormat = depthFormat,
                                                 .blend = gx::BlendKind::Opaque,
                                             }); // TODO: back-face culling
}

void TerrainRenderer::removeTile(int tx, int ty) {
    // Frames in flight may still draw it: the device destroys it once they have finished.
    gx::retireIf(m_device, m_tiles, [&](const std::unique_ptr<Tile>& t) { return t->tx == tx && t->ty == ty; });
}

namespace {

// Vertex `i` of a chunk's 9x9 + 8x8 grid, relative to the tile's origin.
Vertex chunkVertex(const formats::AdtChunk& c, int i, const glm::dvec3& origin) {
    const auto p = c.vertexPosition(i);
    const int rem = i % 17;
    const bool inner = rem >= 9;
    const int whole = i / 17; // the vertex row, 9 outer and 8 inner vertices each
    const float row = static_cast<float>(whole) + (inner ? 0.5f : 0.0f);
    const float col = static_cast<float>(inner ? rem - 9 : rem) + (inner ? 0.5f : 0.0f);
    const auto& n = c.normals[static_cast<std::size_t>(i)];
    Vertex v{};
    v.pos[0] = static_cast<float>(p[0] - origin.x);
    v.pos[1] = static_cast<float>(p[1] - origin.y);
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
        std::ranges::fill(v.color, 0xFF);
    }
    return v;
}

// Four triangles per cell around its inner vertex, leaving out the 4x4 low-res hole mask's cells.
void appendChunkIndices(const formats::AdtChunk& c, std::uint32_t base, std::vector<std::uint32_t>& indices) {
    for (std::uint32_t r = 0; r < 8; ++r) {
        for (std::uint32_t q = 0; q < 8; ++q) {
            if ((c.holes & (1u << ((r / 2) * 4 + (q / 2)))) != 0) {
                continue;
            }
            const std::uint32_t tl = base + r * 17 + q;
            const std::uint32_t tr = tl + 1;
            const std::uint32_t bl = tl + 17;
            const std::uint32_t br = bl + 1;
            const std::uint32_t mid = tl + 9;
            for (std::uint32_t idx : {tl, mid, tr, tr, mid, br, br, mid, bl, bl, mid, tl}) {
                indices.push_back(idx);
            }
        }
    }
}

// A chunk's alpha array layer: RGB = alpha of layers 1..3, A = shadow.
void writeChunkAlpha(const formats::AdtChunk& c, std::span<std::uint8_t> dst) {
    for (std::size_t t = 0; t < 64UZ * 64; ++t) {
        for (std::size_t l = 1; l < c.alpha.size() && l < 4; ++l) {
            dst[t * 4 + (l - 1)] = c.alpha[l][t];
        }
        dst[t * 4 + 3] = c.shadow ? (*c.shadow)[t] : 0;
    }
}

} // namespace

TerrainMesh buildTerrainMesh(const formats::AdtFile& adt, int tx, int ty) {
    TerrainMesh out;
    // TileCoord::origin() carries WoW's tx-from-y transposition and is the tile's high corner
    // (chunk 0); vertices below are relative to it. See ow/formats/adt.hpp.
    const auto [ox, oy] = formats::TileCoord{.tx = tx, .ty = ty}.origin();
    out.origin = {ox, oy, 0.0};

    // --- geometry ---
    auto& vertices = out.vertices;
    auto& indices = out.indices;
    vertices.reserve(256UZ * formats::kChunkVertices);
    auto& alpha = out.alpha;
    alpha.assign(64UZ * 64 * 4 * 256, 0);
    for (std::size_t ci = 0; ci < adt.chunks.size(); ++ci) {
        const auto& c = adt.chunks[ci];
        const auto base = static_cast<std::uint32_t>(vertices.size());
        for (int i = 0; i < formats::kChunkVertices; ++i) {
            vertices.push_back(chunkVertex(c, i, out.origin));
        }
        TerrainChunkDraw draw;
        glm::vec3 lo(1e9f);
        glm::vec3 hi(-1e9f);
        std::ranges::for_each(std::span<const Vertex>{vertices}.subspan(base), [&](const Vertex& vertex) {
            const glm::vec3 p(vertex.pos[0], vertex.pos[1], vertex.pos[2]);
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
        });
        draw.centre = (lo + hi) * 0.5f;
        draw.radius = glm::length(hi - lo) * 0.5f;
        draw.firstIndex = static_cast<std::uint32_t>(indices.size());
        appendChunkIndices(c, base, indices);
        draw.indexCount = static_cast<std::uint32_t>(indices.size()) - draw.firstIndex;
        for (std::size_t l = 0; l < c.layers.size() && l < 4; ++l) {
            draw.textures[static_cast<int>(l)] = static_cast<int>(c.layers[l].textureId);
        }
        draw.vertexColors = c.vertexColors.has_value();
        out.chunks.push_back(draw);
        writeChunkAlpha(c, std::span{alpha}.subspan(ci * 64UZ * 64 * 4, 64UZ * 64 * 4));
    }

    return out;
}

std::expected<void, std::string> TerrainRenderer::addTile(const formats::AdtFile& adt, int tx, int ty,
                                                          gx::Uploader& uploader, TerrainMesh* prepared) {
    if (m_tiles.size() >= kMaxTiles) {
        return std::unexpected(std::format("terrain: more than {} tiles", kMaxTiles));
    }
    // The streaming thread built it (TileAssets); else it is built here.
    TerrainMesh built = (prepared != nullptr) ? std::move(*prepared) : buildTerrainMesh(adt, tx, ty);
    auto tile = std::make_unique<Tile>();
    tile->tx = tx;
    tile->ty = ty;
    tile->origin = built.origin;
    tile->chunks = std::move(built.chunks);
    const auto& vertices = built.vertices;
    const auto& indices = built.indices;
    const auto& alpha = built.alpha;

    auto mesh =
        gx::createMesh(m_device, uploader, std::span(std::as_const(vertices)), std::span(std::as_const(indices)));
    if (!mesh) {
        return std::unexpected("terrain: tile mesh: " + mesh.error());
    }
    tile->vertices = std::move(mesh->vertices);
    tile->indices = std::move(mesh->indices);

    auto alphaImage = gx::Image::create(
        m_device, gx::ImageDesc{.format = vk::Format::eR8G8B8A8Unorm, .width = 64, .height = 64, .layers = 256});
    if (!alphaImage) {
        return std::unexpected("terrain: alpha image allocation failed: " + alphaImage.error());
    }
    tile->alpha = std::move(*alphaImage);
    std::vector<gx::Uploader::Region> regions;
    regions.reserve(256);
    for (std::uint32_t l = 0; l < 256; ++l) {
        regions.push_back(
            {.mip = 0, .layer = l, .offset = static_cast<std::size_t>(l) * 64 * 64 * 4, .size = 64UZ * 64 * 4});
    }
    uploader.upload(tile->alpha, alpha, regions);
    if (!uploader.ok()) {
        return std::unexpected("terrain: upload failed: " + uploader.error());
    }

    // --- textures (bindless slots) + alpha descriptor set ---
    for (const auto& name : adt.textures) {
        tile->textures.push_back(m_specular ? m_textures.acquireSpecular(name, uploader)
                                            : m_textures.acquire(name, uploader));
    }
    for (auto& c : tile->chunks) {
        for (int l = 0; l < 4; ++l) {
            if (c.textures[l] >= 0) {
                c.textures[l] = std::cmp_less(c.textures[l], tile->textures.size())
                                    ? static_cast<int>(tile->textures[static_cast<std::size_t>(c.textures[l])].slot())
                                    : static_cast<int>(TextureCache::kFallbackSlot);
            }
        }
    }
    const auto& dev = m_device.device();
    const vk::DescriptorSetLayout layout = *m_tileLayout;
    tile->set = std::move(
        vk::raii::DescriptorSets(dev, {.descriptorPool = *m_pool, .descriptorSetCount = 1, .pSetLayouts = &layout})[0]);
    const vk::DescriptorImageInfo alphaInfo{
        .sampler = *m_alphaSampler,
        .imageView = tile->alpha.view(),
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    dev.updateDescriptorSets(
        vk::WriteDescriptorSet{
            .dstSet = *tile->set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &alphaInfo,
        },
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
        if (glm::length(centre) > maxDistance) {
            continue;
        }
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 2, {*tile->set}, {});
        cmd.bindVertexBuffers(0, {tile->vertices.handle()}, {0});
        cmd.bindIndexBuffer(tile->indices.handle(), 0, vk::IndexType::eUint32);
        for (std::size_t ci = 0; ci < tile->chunks.size(); ++ci) {
            const auto& c = tile->chunks[ci];
            if (c.indexCount == 0 || !camera.frustum.intersectsSphere(glm::vec3(rel) + c.centre, c.radius)) {
                continue;
            }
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
