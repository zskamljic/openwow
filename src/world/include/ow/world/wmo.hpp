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
#include "ow/world/wmo_minimap.hpp"
#include "ow/world/wmo_portals.hpp"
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
    std::uint32_t uniqueId;                // the WMO placement's
    std::uint32_t group;                   // its group's slot (WmoRenderer::groupVisible)
    std::span<const LiquidCellClip> clips; // its 0x80 cells cut by portal planes (owned by the model)
    std::uint32_t groupFlags;              // MOGP flags
    std::uint32_t materialColor;           // its MLIQ material's MOMT color2 (BGRA)
};

class WmoRenderer {
public:
    struct Placed {
        std::vector<DoodadInstance> doodads; // active doodad sets, in world space
        std::vector<PlacedWmoLiquid> liquids;
        std::size_t skippedLiquids = 0; // a movable WMO's group liquids, not drawn (addMovable)
    };

    WmoRenderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat);
    ~WmoRenderer();
    WmoRenderer(const WmoRenderer&) = delete;
    WmoRenderer& operator=(const WmoRenderer&) = delete;
    WmoRenderer(WmoRenderer&&) = delete;
    WmoRenderer& operator=(WmoRenderer&&) = delete;

    // Places the WMOs and returns, for the newly placed ones, the doodads of their active doodad
    // sets (set 0 plus the placement's set) for the M2 renderer and their group liquids.
    Placed addPlacements(std::span<const formats::AdtWmoPlacement> placements, gx::Uploader& uploader);
    // Places a movable WMO (a transport gameobject's) under `uniqueId` and returns its doodads (set 0, each with
    // its placement in the WMO, DoodadInstance::local). nullopt if the id is taken or the model fails to load.
    std::optional<Placed> addMovable(std::uint32_t uniqueId, const std::string& path, const Placement& placement,
                                     gx::Uploader& uploader);
    // Whether `local` (in the WMO's own frame) is inside the model's MCVP convex volume (true without planes);
    // nullopt for an unknown uniqueId.
    std::optional<bool> insideConvexVolume(std::uint32_t uniqueId, const glm::vec3& local);
    // Moves a placement (a movable WMO's); its doodads move with M2Renderer::setOwnerPlacement.
    void setPlacement(std::uint32_t uniqueId, const Placement& placement);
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

    // Where the camera is: inside a WMO group (not an exterior one), and whether a portal to the outside is in view
    // from there. Outdoor scenery and the other WMOs are hidden when it isn't.
    struct CameraLocation {
        bool interior = false;
        bool outdoorVisible = true;
    };
    // Once per frame, before fogAt and draw: the camera's groups (a ray straight down from the eye, `maxDrop` yards
    // to the terrain) and the groups each placement shows through its portals (wmo_portals.hpp; orig: 0x0079A870).
    CameraLocation cull(const Camera& camera, const glm::mat4& viewProj, float maxDrop);
    // Whether the doodad MODD `modd` of the placement `uniqueId` shows this frame: a group that lists it (MODR) was
    // drawn (cull()). The original draws a WMO's doodads with their groups.
    bool doodadVisible(std::uint32_t uniqueId, std::uint32_t modd) const;
    // Whether group slot `group` of the placement `uniqueId` was drawn this frame (its liquid shows with it).
    bool groupVisible(std::uint32_t uniqueId, std::uint32_t group) const;
    // Whether a game object linked to `link` is in one of that group's portal rectangles this frame
    // (orig: 0x00799B70 walking the group's rect list into FUN_00983FB0). `eye`/`centre` are world space.
    bool mapEntityVisible(const MapEntityLink& link, const glm::mat4& viewProj, const glm::dvec3& eye,
                          const glm::dvec3& centre, double radius) const;
    // The WMO fog for the camera at `point`, from the group cull() put it in (wmoFog, scene_collision.hpp).
    std::optional<WmoFogSample> fogAt(const glm::dvec3& point) const;
    // World height of the highest WMO collision triangle straight below `point`, if any.
    std::optional<double> floorBelow(const glm::dvec3& point) const;
    // What a game object at `start` links to: the highest of the placements' wmoEntityLink (scene_collision.hpp).
    std::optional<WmoEntityLink> entityLink(const glm::dvec3& start) const;
    // The minimap indoors (T-0528; orig: Minimap_PlaceTiles 0x007F5BA0): when the player at `player` links to an
    // interior group (MOGP 0x8 clear, 0x007A1480), that WMO's minimap tiles around it (wmo_minimap.hpp) into `out`;
    // false outdoors. Not done: WMOAreaTable's flags (0x1 and 0x18 count an exterior group as indoors, 0x20 on the
    // WMO's own row keeps it outdoors; MOHD's WMO id and MOGP's group id are not read).
    bool indoorMinimap(const glm::dvec3& player, float radius, std::vector<WmoMinimapTile>& out) const;
    // The WMOAreaTable lookup key under `player` (MOGP's group id, placement's nameSet), nullopt outdoors; the same
    // link indoorMinimap uses (orig: FUN_0077fa00 @ 0x0077fa00 -> 0x00990560, whose row lookup takes those two fields).
    [[nodiscard]] std::optional<std::pair<std::uint32_t, std::uint32_t>> zoneKey(const glm::dvec3& player) const;
    // The WMOAreaTable key of the group `player` links to, indoors or out (MOHD's WMO id, the placement's nameSet,
    // MOGP's group id; orig: 0x0077F160 -> 0x007A18D0, the rows 0x00990560 compares), and whether that group is
    // interior (CMapEntityLink_IsInterior 0x007A1480); nullopt when it links to none.
    [[nodiscard]] std::optional<WmoAreaLink> areaLink(const glm::dvec3& player) const;
    // Changes whenever a placement is added, removed or moved (a game object's link is redone then).
    std::uint64_t revision() const { return m_revision; }
    // Appends the collision triangles inside the box [lo, hi] around `origin` (World::collisionTriangles).
    void collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                            std::vector<CollisionTriangle>& out, CollisionUse use = CollisionUse::Movement) const;

    std::size_t instanceCount() const { return m_instances.size(); }
    bool isPlaced(std::uint32_t uniqueId) const { return m_placedIds.contains(uniqueId); }

private:
    template <class Renderer>
    friend void collectIdleModels(Renderer& r, std::string_view what); // collect(); src/world/src/model_cache.hpp
    struct Model;
    struct Instance {
        const Model* model = nullptr;
        Placement placement;
        glm::dvec3 centre{0.0}; // world-space bounding-sphere centre for distance culling
        double radius = 0.0;
        std::uint32_t uniqueId = 0;
        std::uint32_t nameSet = 0;  // MODF's nameSet, the second key of a WMOAreaTable row
        bool movable = false;       // addMovable: its collision triangles carry uniqueId as their owner
        std::vector<bool> visible;  // per group, set by cull(); empty draws nothing
        std::vector<NdcRect> rects; // the portal rectangle that reached each group (0x00799B70's rect list)
        std::vector<bool> doodads;  // per MODD index: listed by a visible group (cull())
    };
    std::unordered_map<std::uint32_t, std::size_t> m_indexOf; // uniqueId -> m_instances index (cull())
    bool m_indexDirty = true;
    std::uint64_t m_revision = 0; // revision()
    // The placement the camera is in (an index into m_instances, set by cull(); npos: none) and its groups there.
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    std::size_t m_cameraIn = kNone;
    WmoCameraGroups m_cameraGroups;
    std::pair<std::uint32_t, int> m_lastCameraGroup{0, -1}; // for the debug line when it changes
    std::vector<bool> m_exteriorVisible; // cullExteriorsFromInside's buffer, kept: no allocation per frame
    std::vector<NdcRect> m_exteriorRects;
    const Model* model(const std::string& path, gx::Uploader& uploader);
    // Adds a placed instance: its doodads (set 0 and `doodadSet`) and liquids into `placed`, its bounds.
    void place(Instance inst, std::uint32_t doodadSet, bool movable, Placed& placed);
    static void placeBounds(Instance& inst);
    void reindex(); // m_indexOf from m_instances
    // cull()'s steps: the camera's placement and groups, the walk from them, the walks into the others, and the
    // doodads of what is drawn.
    void locateCamera(const glm::dvec3& eye, float maxDrop);
    bool cullInside(Instance& in, const PortalCamera& eye, const Camera& camera) const;
    static void cullOutside(Instance& inst, const PortalCamera& eye, const Camera& camera);
    void cullExteriorsFromInside(const PortalCamera& eye, const Camera& camera, bool wayOut);
    static void markDoodads(Instance& inst);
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
