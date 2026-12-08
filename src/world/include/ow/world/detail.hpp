#pragma once

// Detail doodads ("ground clutter"): the grass, flowers and pebbles the client scatters over
// terrain near the camera. They aren't stored in the ADT; the client generates them per chunk
// from the dominant texture layer of each 8x8 cell (MCLY effectId -> GroundEffectTexture ->
// GroundEffectDoodad) with its own seeded random generator, so the placement is deterministic.
// See docs/re/detail-doodads.md. Original counterpart: CMapChunk::CreateDetailDoodads
// (0x7D3390) and DetailDoodad.cpp (CDetailDoodadInst, 0x7B1B50 / 0x7B31E0).

#include "ow/core/random.hpp"
#include "ow/formats/adt.hpp"
#include "ow/formats/m2.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/textures.hpp"
#include "ow/world/world.hpp"

#include <expected>
#include <glm/glm.hpp>

#include <array>
#include <bitset>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::db {
class Database;
}

namespace ow::world {

// GroundEffectTexture + GroundEffectDoodad, indexed by id.
struct GroundEffects {
    struct Effect {
        std::array<std::uint32_t, 4> doodads{}; // GroundEffectDoodad ids, 0 = none
        std::array<std::uint32_t, 4> weights{};
        std::uint32_t density = 8; // doodads per sampled cell
    };
    struct Doodad {
        std::string model; // full path, e.g. World\NoDXT\Detail\ElwGra03.m2
        std::uint32_t flags = 0;
    };
    std::unordered_map<std::uint32_t, Effect> effects;
    std::unordered_map<std::uint32_t, Doodad> doodads;

    static std::expected<GroundEffects, std::string> load(const db::Database& db);
};

// What the generator needs from an ADT chunk (a compact copy, kept for every loaded chunk).
struct DetailChunk {
    glm::dvec3 origin{0.0};    // MCNK position: the corner with the highest x and y; z = height base
    std::uint32_t globalX = 0; // tile x * 16 + chunk x (seeds the generator)
    std::uint32_t globalY = 0;
    std::array<float, formats::kChunkVertices> heights{};
    std::uint16_t holes = 0;
    std::array<std::uint16_t, 8> lowQualityLayer{};
    std::array<std::uint8_t, 8> noEffect{};
    std::array<std::uint32_t, 4> layerEffects{}; // MCLY effectId per layer
    std::uint32_t layerCount = 0;
    std::optional<std::array<std::array<std::uint8_t, 4>, formats::kChunkVertices>> vertexColors; // BGRA
    std::optional<std::bitset<64UZ * 64>> shadow; // bit y*64+x set = in shadow

    static DetailChunk from(const formats::AdtChunk& chunk, int tileX, int tileY);
};

struct DetailPlacement {
    std::uint32_t doodadId = 0;
    glm::vec3 position{0.0f}; // relative to DetailChunk::origin
    float rotation = 0.0f;    // radians about z
    float scale = 1.0f;
    glm::vec3 normal{0.0f, 0.0f, 1.0f};                    // of the terrain triangle; lights the doodad
    std::array<std::uint8_t, 4> color{255, 255, 255, 255}; // RGB from MCCV; A = 0 in shadow, 255 lit
    std::uint16_t triangle = 0; // (cellX + cellY * 8) * 4 + the cell's triangle (0 left, 1 top, 2 bottom, 3 right)
};

// The client's generator, bit for bit given the original random table. `density` is the
// groundEffectDensity CVar (number of cells sampled; the client clamps it to 16..256).
void generateDetailDoodads(const DetailChunk& chunk, const GroundEffects& effects, std::uint32_t density,
                           const core::RandomTable& table, std::vector<DetailPlacement>& out);

// What CDetailDoodad_AddInstance needs of a detail model to batch its instances.
struct DetailBatchModel {
    std::uint32_t texture = 0;     // the model's first texture: instances batch by it (0 = none)
    std::uint32_t vertexCount = 0; // skin vertex count: vertices one instance adds to its batch
    std::uint32_t indexCount = 0;  // skin index count
    bool terrainAligned = false;   // GroundEffectDoodad flags & 1
};

// One placement as the client draws it: its batch (kDropped when all four were taken) and the model-to-chunk
// transform, scale included (a model vertex v lands at `transform * v + position`).
struct DetailInstance {
    static constexpr std::uint8_t kDropped = 0xff;
    std::uint8_t batch = kDropped;
    std::uint32_t source = 0; // the placement whose rotation `transform` took (itself unless a cached matrix)
    glm::mat3 transform{1.0f};
};

// A loaded detail model's batching inputs. `textureKeys` gives each distinct (case-folded) texture path a key from 1;
// the client compares texture handles, one per distinct file.
DetailBatchModel detailBatchModel(const formats::M2Model& m2, const formats::M2Skin& skin, std::uint32_t doodadFlags,
                                  std::unordered_map<std::string, std::uint32_t>& textureKeys);

// The terrain-aligned orientation (GroundEffectDoodad flags & 1) for a triangle normal and rotation, unscaled.
glm::mat3 detailTerrainMatrix(glm::vec3 normal, float rotation);

// Batches one chunk's placements (in generator order) as the client's AddInstance does and builds each one's
// transform as its BuildVertices does, including the terrain-matrix cache. `models` maps doodad ids; placements
// whose id is missing are dropped. `density` is groundEffectDensity (the batch capacity is density * 64, at
// most 4096).
void layoutDetailDoodads(std::span<const DetailPlacement> placements,
                         const std::unordered_map<std::uint32_t, DetailBatchModel>& models, std::uint32_t density,
                         std::vector<DetailInstance>& out);

class DetailDoodadRenderer {
public:
    DetailDoodadRenderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                         const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat,
                         GroundEffects effects, const core::RandomTable& table);
    ~DetailDoodadRenderer();
    DetailDoodadRenderer(const DetailDoodadRenderer&) = delete;
    DetailDoodadRenderer& operator=(const DetailDoodadRenderer&) = delete;
    DetailDoodadRenderer(DetailDoodadRenderer&&) = delete;
    DetailDoodadRenderer& operator=(DetailDoodadRenderer&&) = delete;

    // Keeps the chunks' generator inputs and loads every detail model their layers can produce.
    // `prepared`: DetailChunk::from of every chunk in `adt.chunks` order, built by the streaming thread
    // (taken), or null to build them here.
    void addTile(const formats::AdtFile& adt, int tileX, int tileY, gx::Uploader& uploader,
                 std::vector<DetailChunk>* prepared = nullptr);
    void removeTile(int tileX, int tileY);
    void draw(const gx::FrameContext& frame, const Camera& camera);

    // groundEffectDensity (16..256, client default 16) and groundEffectDist (yards, default 70).
    void setDensity(std::uint32_t density);
    void setDistance(float distance) { m_distance = distance; }

    std::size_t chunkCount() const { return m_chunks.size(); }
    std::size_t modelCount() const { return m_models.size(); }

private:
    struct Model;
    struct Chunk {
        int tileX = 0, tileY = 0;
        DetailChunk source;
        glm::dvec3 centre{0.0};
        std::vector<DetailPlacement> placements;
        std::vector<DetailInstance> instances; // per placement
        std::vector<std::uint32_t> buckets;    // model bucket per placement; ~0u = not drawn
        bool generated = false;
    };
    const Model* model(std::uint32_t doodadId, gx::Uploader& uploader);
    // draw()'s part per chunk: generated when it comes near, freed when far, its placements into the model buckets.
    // How many it added.
    std::size_t gatherChunk(Chunk& chunk, const Camera& camera);

    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    TextureCache& m_textures;
    const FrameUniforms& m_uniforms;
    GroundEffects m_effects;
    core::RandomTable m_table;
    std::uint32_t m_density = 16;
    float m_distance = 70.0f;

    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
    std::unordered_map<std::uint32_t, std::unique_ptr<Model>> m_models; // by doodad id; nullptr = failed
    std::unordered_map<std::uint32_t, DetailBatchModel> m_batchModels;  // by doodad id, the loaded ones
    std::unordered_map<std::string, std::uint32_t> m_textureKeys;       // lower-case texture path -> batch key (1..)
    std::vector<Chunk> m_chunks;

    // Per-instance vertex data (binding 1); mirrors the inputs of detail.vert.
    struct InstanceData {
        glm::vec3 position;  // camera-relative
        glm::mat3 transform; // DetailInstance::transform
        glm::vec3 normal;
        std::array<std::uint8_t, 4> color; // RGBA, A = lit (255) or shadowed (0)
    };
    static_assert(sizeof(InstanceData) == 64);
    std::vector<std::vector<InstanceData>> m_buckets; // per model, reused every frame
    std::vector<const Model*> m_bucketModels;
    std::array<gx::Buffer, gx::Renderer::kFramesInFlight> m_instanceBuffers;
};

} // namespace ow::world
