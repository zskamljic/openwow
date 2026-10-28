#pragma once

// WMO rendering (buildings, caves). Original counterpart: CMapObj / CMapObjGroup.
// Models are loaded once per path; instances come from ADT MODF entries (deduplicated by
// uniqueId, since one WMO crossing tile borders is listed in every tile it touches).
// Draw order: opaque + alpha-keyed batches, then alpha-blended batches.

#include "ow/formats/adt.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/collision.hpp"
#include "ow/world/m2.hpp"
#include "ow/world/model_prep.hpp"
#include "ow/world/scene_collision.hpp"
#include "ow/world/textures.hpp"
#include "ow/world/world.hpp"

#include <glm/glm.hpp>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::world {

// A WMO group's liquid at one placement, for the LiquidRenderer.
struct PlacedWmoLiquid {
    const formats::WmoLiquid* liquid; // owned by the WmoRenderer's model
    std::uint32_t type;               // LiquidType id
    Placement placement;
    std::uint32_t uniqueId; // the WMO placement's
};

class WmoRenderer {
public:
    struct Placed {
        std::vector<DoodadInstance> doodads; // active doodad sets, in world space
        std::vector<PlacedWmoLiquid> liquids;
    };

    WmoRenderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat);
    ~WmoRenderer();

    // Places the WMOs and returns, for the newly placed ones, the doodads of their active doodad
    // sets (set 0 plus the placement's set) for the M2 renderer and their group liquids.
    Placed addPlacements(std::span<const formats::AdtWmoPlacement> placements, gx::Uploader& uploader);
    // Removes the placement with this MODF uniqueId (its doodads and liquids live in the M2 and
    // liquid renderers). The model stays cached for a while (Residency).
    void remove(std::uint32_t uniqueId);
    // Once per frame: frees the models no placement has used for the grace period, and their textures.
    void collect();
    // While a tile is added: the models its streaming thread prepared, taken instead of preparing them again.
    void setAssets(TileAssets* assets) { m_assets = assets; }
    // Told which models are loaded, so the streaming thread skips them.
    void setResidentKeys(ResidentKeys* keys) { m_resident = keys; }
    void draw(const gx::FrameContext& frame, const Camera& camera, bool transparent) const;

    // Where a world-space point (the camera) is: inside an interior WMO group, and whether that
    // group has a portal straight to the outside. Outdoor scenery is hidden when it hasn't.
    struct CameraLocation {
        bool interior = false;
        bool outdoorVisible = true;
    };
    CameraLocation locate(const glm::dvec3& point) const;
    // The WMO fog for a camera at `point`, from the instance it is in (wmoFog, scene_collision.hpp).
    std::optional<WmoFogSample> fogAt(const glm::dvec3& point) const;
    // World height of the highest WMO collision triangle straight below `point`, if any.
    std::optional<double> floorBelow(const glm::dvec3& point) const;
    // Appends the collision triangles inside the box [lo, hi] around `origin` (World::collisionTriangles).
    void collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                            std::vector<CollisionTriangle>& out) const;

    std::size_t instanceCount() const { return m_instances.size(); }

private:
    template <class Renderer>
    friend void collectIdleModels(Renderer& r, std::string_view what); // collect(); src/world/src/model_cache.hpp
    struct Model;
    struct Instance {
        const Model* model;
        Placement placement;
        glm::dvec3 centre; // world-space bounding-sphere centre for distance culling
        double radius;
        std::uint32_t uniqueId;
    };
    const Model* model(const std::string& path, gx::Uploader& uploader);
    // Appends group `index` as GPU buffers, batches and collision data; false if the upload fails.
    bool addGroup(const formats::WmoRoot& root, PreparedWmoGroup& prepared, std::span<const int> materialTextures,
                  Model& model, gx::Uploader& uploader);
    vk::raii::Pipeline createPipeline(vk::Format colorFormat, vk::Format depthFormat, bool blended);
    void drawPass(const gx::FrameContext& frame, const Camera& camera, bool blended) const;

    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    TextureCache& m_textures;
    const FrameUniforms& m_uniforms;
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_opaque{nullptr};
    vk::raii::Pipeline m_blended{nullptr};
    std::unordered_map<std::string, std::unique_ptr<Model>> m_models; // nullptr = failed to load
    std::unordered_set<std::uint32_t> m_placedIds;
    std::vector<Instance> m_instances;
    Residency<std::string> m_residency; // models' keys, held by their instances
    TileAssets* m_assets = nullptr;
    ResidentKeys* m_resident = nullptr;
};

} // namespace ow::world
