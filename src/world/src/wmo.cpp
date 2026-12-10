#include "ow/world/wmo.hpp"

#include "model_cache.hpp"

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
#include <optional>

#include <algorithm>
#include <span>

namespace ow::world {
namespace {

using Vertex = WmoVertex;

struct PushConstants {
    glm::mat4 model;   // camera-relative model matrix
    glm::ivec4 params; // x: texture slot, y: blend mode, z: material flags, w: derived baked-lighting flag
};
static_assert(sizeof(PushConstants) <= 128);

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
        std::uint32_t modd; // its MODD index (the groups' MODR name it)
    };
    std::vector<std::vector<Doodad>> doodadSets; // MODS order; set 0 is always placed
    struct Liquid {
        formats::WmoLiquid liquid;
        std::uint32_t type;
        std::uint32_t group;               // the slot of the group it belongs to
        std::vector<LiquidCellClip> clips; // its 0x80 cells and the portal planes that cut them
        std::uint32_t groupFlags;          // MOGP flags (interior liquid, wmoLiquidLook)
        std::uint32_t materialColor;       // MOMT[liquid.material].color2, white when out of range
    };
    std::vector<Liquid> liquids;
    std::vector<std::array<float, 4>> convexVolumePlanes; // MCVP
    std::vector<TextureRef> textures;                     // the materials'
    std::string key;                                      // m_models' key
};

WmoRenderer::WmoRenderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                         const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat)
    : m_device(device), m_fs(fs), m_textures(textures), m_uniforms(uniforms) {
    const vk::PushConstantRange push{
        .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
        .offset = 0,
        .size = sizeof(PushConstants),
    };
    const std::array setLayouts = {m_uniforms.layout(), m_textures.layout()};
    m_layout =
        vk::raii::PipelineLayout(device.device(), {
                                                      .setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                                      .pSetLayouts = setLayouts.data(),
                                                      .pushConstantRangeCount = 1,
                                                      .pPushConstantRanges = &push,
                                                  });
    m_opaque = createPipeline(colorFormat, depthFormat, false);
    m_blended = createPipeline(colorFormat, depthFormat, true);
}

// Owned by World, which waits for the GPU (and empties the device's retire queue) before destroying it.
WmoRenderer::~WmoRenderer() = default;

vk::raii::Pipeline WmoRenderer::createPipeline(vk::Format colorFormat, vk::Format depthFormat, bool blended) {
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
            .format = vk::Format::eB8G8R8A8Unorm,
            .offset = offsetof(Vertex, color),
        },
    };
    return gx::createMeshPipeline(m_device.device(),
                                  {
                                      .vertexShader = kWmoVert,
                                      .fragmentShader = kWmoFrag,
                                      .bindings = bindings,
                                      .attributes = attributes,
                                      .layout = *m_layout,
                                      .colorFormat = colorFormat,
                                      .depthFormat = depthFormat,
                                      .blend = blended ? gx::BlendKind::Alpha : gx::BlendKind::Opaque,
                                      .dynamicCullMode = true,
                                  });
}

// One parsed group as GPU buffers, batches (texture slots from `materialTextures`) and collision
// data; extends the model's bounds and liquids.
bool WmoRenderer::addGroup(const formats::WmoRoot& root, PreparedWmoGroup& prepared,
                           std::span<const int> materialTextures, Model& model, gx::Uploader& uploader) {
    auto& group = prepared.group;
    const auto& vertices = prepared.vertices;
    if (group.liquid) {
        model.liquids.push_back({
            .liquid = *group.liquid,
            .type = formats::wmoLiquidType(root.flags, group),
            .group = static_cast<std::uint32_t>(model.groups.size()),
            .clips = {},
            .groupFlags = group.flags,
            // orig: 0x7A6D70 (the client warns "has no materialId" when it is out of range, 0x7D43F0)
            .materialColor = group.liquid->material < root.materials.size()
                                 ? root.materials[group.liquid->material].color2
                                 : 0xFFFFFFFF,
        });
    }
    Model::Group g;
    g.flags = group.flags;
    for (const auto& b : group.batches) {
        const auto& mat = b.material < root.materials.size() ? root.materials[b.material] : formats::WmoMaterial{};
        g.batches.push_back({
            .firstIndex = b.startIndex,
            .indexCount = b.indexCount,
            .texture = b.material < materialTextures.size() ? materialTextures[b.material]
                                                            : static_cast<int>(TextureCache::kFallbackSlot),
            .blendMode = mat.blendMode,
            .materialFlags = mat.flags,
        });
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
    model.collision.addGroup(prepared.index, group); // after the mesh: it moves the positions and indices out
    return true;
}

const WmoRenderer::Model* WmoRenderer::model(const std::string& path, gx::Uploader& uploader) {
    const auto key = core::toLowerAscii(path);
    if (auto const it = m_models.find(key); it != m_models.end()) {
        return it->second.get();
    }
    auto& slot = m_models[key]; // nullptr until loaded successfully; a failure is not retried
    const auto failed = [&] { return failModelLoad<Model>(m_resident, key); }; // nor prepared again by streaming

    // The streaming thread prepared the tile's WMOs (TileAssets); anything else is prepared here.
    auto prepared = (m_assets != nullptr) ? TileAssets::take(m_assets->wmos, key) : std::nullopt;
    if (!prepared) {
        log::debug("wmo: {} prepared on the main thread", key);
        prepared = prepareWmo(m_fs, path);
    }
    if (!*prepared) {
        log::warn("wmo: {}", (*prepared).error());
        return failed();
    }
    auto& p = **prepared;
    const auto* root = &p.root;
    auto model = std::make_unique<Model>();
    model->key = key;
    std::vector<int> materialTextures;
    for (const auto& m : root->materials) {
        const auto mode =
            static_cast<SamplerMode>((((m.flags & 0x40) != 0) ? 1 : 0) | (((m.flags & 0x80) != 0) ? 2 : 0));
        model->textures.push_back(m_textures.acquire(m.texture1, uploader, mode));
        materialTextures.push_back(static_cast<int>(model->textures.back().slot()));
    }

    model->collision = WmoCollision(*root);
    model->convexVolumePlanes = root->convexVolumePlanes;
    for (auto& g : p.groups) {
        if (!addGroup(*root, g, materialTextures, *model, uploader)) {
            return failed();
        }
    }
    for (const auto& set : root->doodadSets) {
        auto& out = model->doodadSets.emplace_back();
        for (std::uint32_t i = set.first; i < set.first + set.count && i < root->doodads.size(); ++i) {
            const auto& d = root->doodads[i];
            if (d.nameOffset >= root->doodadNames.size()) {
                continue;
            }
            const std::string name(std::span(root->doodadNames).subspan(d.nameOffset).data());
            out.push_back({
                .path = formats::m2Path(name),
                .position = glm::vec3(d.position[0], d.position[1], d.position[2]),
                .rotation = glm::quat(d.rotation[3], d.rotation[0], d.rotation[1], d.rotation[2]),
                .scale = d.scale,
                .modd = i,
            });
        }
    }
    if (model->groups.empty()) {
        return failed();
    }
    // The 0x80 cells are cut by the portals into groups with liquid of their own (0x007A7F60).
    std::vector<const formats::WmoLiquid*> liquidOf(model->collision.groups.size(), nullptr);
    for (const auto& l : model->liquids) {
        if (l.group < liquidOf.size()) {
            liquidOf[l.group] = &l.liquid;
        }
    }
    for (auto& l : model->liquids) {
        l.clips = liquidCellClips(model->collision, static_cast<int>(l.group), l.liquid, liquidOf);
    }
    slot = std::move(model);
    if (m_resident != nullptr) {
        m_resident->add(key);
    }
    return slot.get();
}

void WmoRenderer::remove(std::uint32_t uniqueId) {
    std::erase_if(m_instances, [&](const Instance& i) {
        if (i.uniqueId != uniqueId) {
            return false;
        }
        m_residency.release(i.model->key, m_device.frame());
        return true;
    });
    m_placedIds.erase(uniqueId);
    m_indexDirty = true;
    ++m_revision;
}

void WmoRenderer::collect() { collectIdleModels(*this, "wmo"); }

void WmoRenderer::place(Instance inst, std::uint32_t doodadSet, bool movable, Placed& placed) {
    const Model* m = inst.model;
    // Doodad set 0 is the WMO's global set and always shown; the placement picks one more.
    for (std::size_t set = 0; set < m->doodadSets.size(); ++set) {
        if (set != 0 && set != doodadSet) {
            continue;
        }
        for (const auto& d : m->doodadSets[set]) {
            const Placement local{.position = glm::dvec3(d.position), .rotation = glm::mat3_cast(d.rotation) * d.scale};
            DoodadInstance di;
            di.model = d.path;
            di.position = inst.placement.position + glm::dvec3(inst.placement.rotation * d.position);
            di.rotationScale = inst.placement.rotation * local.rotation;
            di.owner = wmoDoodadOwner(inst.uniqueId);
            di.wmoDoodad = d.modd;
            if (movable) {
                di.local = local;
            }
            placed.doodads.push_back(std::move(di));
        }
    }
    // A movable WMO's liquids are not drawn: the liquid renderer bakes them in world space (none of the
    // transports seen so far has any; World::addMovableWmo logs one that does).
    if (!movable) {
        for (const auto& l : m->liquids) {
            placed.liquids.push_back({
                .liquid = &l.liquid,
                .type = l.type,
                .placement = inst.placement,
                .uniqueId = inst.uniqueId,
                .group = l.group,
                .clips = l.clips,
                .groupFlags = l.groupFlags,
                .materialColor = l.materialColor,
            });
        }
    }
    placeBounds(inst);
    m_residency.acquire(m->key);
    m_instances.push_back(std::move(inst));
    m_indexDirty = true;
    ++m_revision;
}

void WmoRenderer::placeBounds(Instance& inst) {
    const auto& c = inst.model->collision;
    inst.centre = inst.placement.position + glm::dvec3(inst.placement.rotation * ((c.boundsMin + c.boundsMax) * 0.5f));
    inst.radius = glm::length(c.boundsMax - c.boundsMin) * 0.5;
}

WmoRenderer::Placed WmoRenderer::addPlacements(std::span<const formats::AdtWmoPlacement> placements,
                                               gx::Uploader& uploader) {
    Placed placed;
    for (const auto& p : placements) {
        if (!m_placedIds.insert(p.uniqueId).second) {
            continue; // already placed from a neighbouring tile
        }
        const Model* m = model(p.model, uploader);
        if (m == nullptr) {
            continue;
        }
        Instance inst;
        inst.model = m;
        inst.placement = placementToWorld(p.position, p.rotation);
        inst.uniqueId = p.uniqueId;
        inst.nameSet = p.nameSet;
        place(std::move(inst), p.doodadSet, false, placed);
    }
    return placed;
}

std::optional<WmoRenderer::Placed> WmoRenderer::addMovable(std::uint32_t uniqueId, const std::string& path,
                                                           const Placement& placement, gx::Uploader& uploader) {
    if (m_placedIds.contains(uniqueId)) {
        return std::nullopt;
    }
    const Model* m = model(path, uploader);
    if (m == nullptr) {
        return std::nullopt;
    }
    m_placedIds.insert(uniqueId);
    Placed placed;
    Instance inst;
    inst.model = m;
    inst.placement = placement;
    inst.uniqueId = uniqueId;
    inst.movable = true;
    // Set 0 only: which set the client shows for a gameobject's WMO is not read yet.
    place(std::move(inst), 0, true, placed);
    placed.skippedLiquids = m->liquids.size();
    return placed;
}

std::optional<bool> WmoRenderer::insideConvexVolume(std::uint32_t uniqueId, const glm::vec3& local) {
    if (m_indexDirty) {
        reindex();
    }
    const auto it = m_indexOf.find(uniqueId);
    if (it == m_indexOf.end() || it->second >= m_instances.size()) {
        return std::nullopt;
    }
    // orig: 0x007AEA10 (the type handler's 0x0070B360 through 0x0077FFB0 for a WMO): outside as soon as one plane
    // has the point in front of it; no planes is inside.
    return std::ranges::none_of(m_instances[it->second].model->convexVolumePlanes, [&](const auto& plane) {
        return plane[0] * local.x + plane[1] * local.y + plane[2] * local.z + plane[3] > 0.0f;
    });
}

void WmoRenderer::setPlacement(std::uint32_t uniqueId, const Placement& placement) {
    if (m_indexDirty) {
        reindex();
    }
    const auto it = m_indexOf.find(uniqueId);
    if (it == m_indexOf.end() || it->second >= m_instances.size()) {
        return;
    }
    auto& inst = m_instances[it->second];
    inst.placement = placement;
    placeBounds(inst);
    ++m_revision;
}

namespace {

// The faces the client culls, in our clip space (the winding flips between its D3D convention and ours).
constexpr vk::CullModeFlagBits kBackFace = vk::CullModeFlagBits::eBack;

// Whether a placed group's box (as a sphere) is in the camera's frustum.
bool groupInView(const Camera& camera, const Placement& at, const formats::WmoGroup& g) {
    const glm::vec3 lo(g.bounds[0], g.bounds[1], g.bounds[2]);
    const glm::vec3 hi(g.bounds[3], g.bounds[4], g.bounds[5]);
    return camera.frustum.intersectsSphere(glm::vec3(at.position - camera.position) + at.rotation * ((lo + hi) * 0.5f),
                                           glm::length(hi - lo) * 0.5f);
}

} // namespace

// orig: 0x0079A870's WMO part. The camera's placement and groups come from a ray straight down from the eye
// (0x00795D40: the nearest hit over every placement; an exterior group there means outside). Inside, the walk starts
// at the camera's groups with the whole screen (0x007AD1F0) and the other placements show only when a way out is in
// view; outside (and for those), each exterior group in view starts a walk inwards (0x00799F80 -> 0x007B3A10).
// Groups flagged wmoGroupFlag::kAlwaysDraw (0x10000) show whenever their box is in view. docs/formats/wmo.md#portals.
WmoRenderer::CameraLocation WmoRenderer::cull(const Camera& camera, const glm::mat4& viewProj, float maxDrop) {
    locateCamera(camera.position, maxDrop);
    const PortalCamera eye{.eye = camera.position, .viewProj = viewProj};
    CameraLocation out;
    if (m_cameraIn != kNone) {
        out = {.interior = true, .outdoorVisible = cullInside(m_instances[m_cameraIn], eye, camera)};
        cullExteriorsFromInside(eye, camera, out.outdoorVisible);
    } else {
        for (auto& inst : m_instances) {
            cullOutside(inst, eye, camera);
        }
    }
    for (auto& inst : m_instances) {
        markDoodads(inst);
    }
    if (m_indexDirty) {
        reindex();
    }
    return out;
}

void WmoRenderer::reindex() {
    m_indexOf.clear();
    for (std::size_t i = 0; i < m_instances.size(); ++i) {
        m_indexOf[m_instances[i].uniqueId] = i;
    }
    m_indexDirty = false;
}

void WmoRenderer::locateCamera(const glm::dvec3& eye, float maxDrop) {
    m_cameraIn = kNone;
    float nearest = maxDrop;
    for (std::size_t i = 0; i < m_instances.size(); ++i) {
        const auto& inst = m_instances[i];
        if (const auto groups = cameraGroups(inst.model->collision, inst.placement, eye, nearest)) {
            nearest = groups->drop;
            m_cameraIn = groups->exterior ? kNone : i;
            m_cameraGroups = *groups;
        }
    }
    const auto where =
        m_cameraIn != kNone ? std::pair{m_instances[m_cameraIn].uniqueId, m_cameraGroups.slots[0]} : std::pair{0U, -1};
    if (where != m_lastCameraGroup) {
        log::debug("wmo: camera {}", where.second < 0 ? std::string("outside")
                                                      : std::format("in placement {} group slot {} ({:.1f} yd up)",
                                                                    where.first, where.second, m_cameraGroups.drop));
        m_lastCameraGroup = where;
    }
}

// orig: 0x007AD1F0. True when a way out was seen.
bool WmoRenderer::cullInside(Instance& in, const PortalCamera& eye, const Camera& camera) const {
    const auto& wmo = in.model->collision;
    PortalVisibility seen{.visible = std::move(in.visible), .rects = std::move(in.rects)}; // reused: no allocation
    seen.visible.assign(wmo.groups.size(), false);
    seen.rects.assign(wmo.groups.size(), NdcRect{});
    for (const int slot : m_cameraGroups.slots) {
        walkPortals(wmo, in.placement, eye, slot, NdcRect(), true, seen);
    }
    for (std::size_t s = 0; s < wmo.groups.size(); ++s) {
        if ((wmo.groups[s].flags & formats::wmoGroupFlag::kAlwaysDraw) != 0 &&
            groupInView(camera, in.placement, wmo.groups[s])) {
            seen.visible[s] = true;
        }
    }
    in.visible = std::move(seen.visible);
    in.rects = std::move(seen.rects);
    return seen.exteriorSeen;
}

// orig: 0x00799F80 -> 0x007B3A10, with the camera outside every placement.
void WmoRenderer::cullOutside(Instance& inst, const PortalCamera& eye, const Camera& camera) {
    const auto& wmo = inst.model->collision;
    PortalVisibility seen{.visible = std::move(inst.visible), .rects = std::move(inst.rects)}; // reused
    seen.visible.assign(wmo.groups.size(), false);
    seen.rects.assign(wmo.groups.size(), NdcRect{});
    for (std::size_t s = 0; s < wmo.groups.size(); ++s) {
        const auto& g = wmo.groups[s];
        if ((g.flags & formats::wmoGroupFlag::kNoPortalEntry) == 0 || !groupInView(camera, inst.placement, g)) {
            continue;
        }
        if ((g.flags & formats::wmoGroupFlag::kAlwaysDraw) != 0) {
            seen.visible[s] = true;
        } else {
            walkPortals(wmo, inst.placement, eye, static_cast<int>(s), NdcRect(), false, seen);
        }
    }
    inst.visible = std::move(seen.visible);
    inst.rects = std::move(seen.rects);
}

// orig: CWorldScene_CullMapObjGroups @ 0x00799F80, as CWorldScene_Cull (0x0079A870) runs it after the walk from the
// camera's groups. Its list (0x00CDAF50, filled by FUN_00792AD0) holds every loaded exterior group (0x10008), the
// camera's own placement's too; each whose box is in view is drawn and walked inwards (0x007B3A10) when a way out was
// seen (0x00ADF59C >= 0) or when its box overlaps that of a group already drawn this frame (the list 0x00CDB088 that
// CWorldScene_AddVisibleGroup 0x00799310 fills). So standing in a doorway the building's outside still shows (T-0475:
// the camera over the Mudsprocket lab's door frame, its steps outside). The client's drawn list also grows with the
// groups this pass adds; ours tests against the walk from the camera's groups alone.
void WmoRenderer::cullExteriorsFromInside(const PortalCamera& eye, const Camera& camera, bool wayOut) {
    const Instance& in = m_instances[m_cameraIn];
    // The camera's placement last, so that the others are tested against the walk's groups alone.
    for (std::size_t k = 1; k <= m_instances.size(); ++k) {
        const std::size_t i = (m_cameraIn + k) % m_instances.size();
        auto& inst = m_instances[i];
        const auto& wmo = inst.model->collision;
        PortalVisibility seen{.visible = std::move(m_exteriorVisible), .rects = std::move(m_exteriorRects)};
        seen.visible.assign(wmo.groups.size(), false);
        seen.rects.assign(wmo.groups.size(), NdcRect{});
        for (std::size_t s = 0; s < wmo.groups.size(); ++s) {
            const auto& g = wmo.groups[s];
            if ((g.flags & formats::wmoGroupFlag::kNoPortalEntry) == 0 || !groupInView(camera, inst.placement, g) ||
                !exteriorDrawnFromInside(inst.placement, g, wayOut, in.model->collision, in.placement, in.visible)) {
                continue;
            }
            if ((g.flags & formats::wmoGroupFlag::kAlwaysDraw) != 0) {
                seen.visible[s] = true;
            } else {
                walkPortals(wmo, inst.placement, eye, static_cast<int>(s), NdcRect(), false, seen);
            }
        }
        if (i == m_cameraIn) {
            for (std::size_t s = 0; s < seen.visible.size() && s < inst.visible.size(); ++s) {
                if (seen.visible[s]) {
                    inst.visible[s] = true;
                    inst.rects[s] = seen.rects[s];
                }
            }
            m_exteriorVisible = std::move(seen.visible);
            m_exteriorRects = std::move(seen.rects);
        } else {
            m_exteriorVisible = std::move(inst.visible);
            m_exteriorRects = std::move(inst.rects);
            inst.visible = std::move(seen.visible);
            inst.rects = std::move(seen.rects);
        }
    }
}

// The doodads the drawn groups list (MODR).
void WmoRenderer::markDoodads(Instance& inst) {
    inst.doodads.assign(inst.doodads.size(), false);
    const auto& groups = inst.model->collision.groups;
    for (std::size_t s = 0; s < groups.size() && s < inst.visible.size(); ++s) {
        for (const auto modd : inst.visible[s] ? std::span(groups[s].doodadRefs) : std::span<const std::uint16_t>{}) {
            if (modd >= inst.doodads.size()) {
                inst.doodads.resize(std::size_t{modd} + 1, false);
            }
            inst.doodads[modd] = true;
        }
    }
}

bool WmoRenderer::groupVisible(std::uint32_t uniqueId, std::uint32_t group) const {
    const auto it = m_indexOf.find(uniqueId);
    if (it == m_indexOf.end() || it->second >= m_instances.size()) {
        return true; // not ours to hide
    }
    const auto& visible = m_instances[it->second].visible;
    return group < visible.size() && visible[group];
}

bool WmoRenderer::mapEntityVisible(const MapEntityLink& link, const glm::mat4& viewProj, const glm::dvec3& eye,
                                   const glm::dvec3& centre, double radius) const {
    // cull() reindexes before World::prepare calls this; a stale index means do not hide the object.
    const auto it = m_indexOf.find(link.wmo);
    if (it == m_indexOf.end() || it->second >= m_instances.size()) {
        return true; // not a placement we own: do not hide it
    }
    const auto& inst = m_instances[it->second];
    // The client's group rect list is a union: an entity draws only for a drawn group, when its sphere meets the
    // rect that group was reached through (0x00799B70).
    return portalRectsAllowEntity(inst.visible, inst.rects, link.group, viewProj, eye, centre, radius);
}

bool WmoRenderer::doodadVisible(std::uint32_t uniqueId, std::uint32_t modd) const {
    const auto it = m_indexOf.find(uniqueId);
    if (it == m_indexOf.end() || it->second >= m_instances.size()) {
        return true; // not ours to hide
    }
    const auto& doodads = m_instances[it->second].doodads;
    return modd < doodads.size() && doodads[modd];
}

std::optional<WmoFogSample> WmoRenderer::fogAt(const glm::dvec3& point) const {
    if (m_cameraIn >= m_instances.size()) {
        return std::nullopt;
    }
    const auto& in = m_instances[m_cameraIn];
    return wmoFog(in.model->collision, in.placement, point, m_cameraGroups.slots[0]);
}

std::optional<WmoEntityLink> WmoRenderer::entityLink(const glm::dvec3& start) const {
    std::optional<WmoEntityLink> best;
    for (const auto& inst : m_instances) {
        if (auto link = wmoEntityLink(inst.model->collision, inst.placement, start);
            link && (!best || link->z > best->z)) {
            link->wmo = inst.uniqueId;
            best = link;
        }
    }
    return best;
}

bool WmoRenderer::indoorMinimap(const glm::dvec3& player, float radius, bool wholeWmo,
                                std::vector<WmoMinimapTile>& out) const {
    out.clear();
    const Instance* best = nullptr;
    std::optional<WmoEntityLink> link;
    for (const auto& inst : m_instances) {
        if (const auto l = wmoEntityLink(inst.model->collision, inst.placement, player);
            l && (!link || l->z > link->z)) {
            link = l;
            best = &inst;
        }
    }
    if (best == nullptr || !link) {
        return false;
    }
    wmoMinimapTiles(best->model->collision, wmoMinimapName(best->model->key), best->placement, link->group, player,
                    radius, wholeWmo, out);
    return true;
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> WmoRenderer::zoneKey(const glm::dvec3& player) const {
    const Instance* best = nullptr;
    std::optional<WmoEntityLink> link;
    for (const auto& inst : m_instances) {
        if (const auto l = wmoEntityLink(inst.model->collision, inst.placement, player);
            l && (!link || l->z > link->z)) {
            link = l;
            best = &inst;
        }
    }
    if (best == nullptr || !link || !link->indoors) {
        return std::nullopt;
    }
    // orig: FUN_0077FA00 @ 0x0077FA00 asks FUN_007AEA80 for the group id at link +0x50 before calling
    // WmoAreaTable_FindRow @ 0x00990560; the row's third key is MOGP +0x38, not the group's slot.
    return std::pair{best->model->collision.groups[link->group].wmoGroupId, best->nameSet};
}

std::optional<WmoAreaLink> WmoRenderer::areaLink(const glm::dvec3& player) const {
    const Instance* best = nullptr;
    std::optional<WmoEntityLink> link;
    for (const auto& inst : m_instances) {
        if (const auto l = wmoEntityLink(inst.model->collision, inst.placement, player);
            l && (!link || l->z > link->z)) {
            link = l;
            best = &inst;
        }
    }
    if (best == nullptr || !link) {
        return std::nullopt;
    }
    const auto& wmo = best->model->collision;
    return WmoAreaLink{
        .wmoId = wmo.wmoId,
        .nameSet = best->nameSet,
        .groupId = wmo.groups[link->group].wmoGroupId,
        .interior = link->indoors,
    };
}

std::optional<double> WmoRenderer::floorBelow(const glm::dvec3& point) const {
    std::optional<double> best;
    for (const auto& inst : m_instances) {
        if (const auto z = world::floorBelow(inst.model->collision, inst.placement, point);
            z && (!best || *z > *best)) {
            best = z;
        }
    }
    return best;
}

void WmoRenderer::collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                     std::vector<CollisionTriangle>& out, CollisionUse use) const {
    for (const auto& inst : m_instances) {
        const std::size_t first = out.size();
        world::collisionTriangles(inst.model->collision, inst.placement, origin, lo, hi, out, use);
        if (inst.movable) {
            for (std::size_t i = first; i < out.size(); ++i) {
                out[i].owner = inst.uniqueId;
            }
        }
    }
}

namespace {

// One group's batches of the pass (opaque or blended), its buffers bound before its first. `cull` is the cull mode
// last set this pass, nothing before the first draw.
template <typename Group>
void drawGroupBatches(const vk::raii::CommandBuffer& cmd, vk::PipelineLayout layout, const Group& g, PushConstants& pc,
                      std::optional<vk::CullModeFlags>& cull, bool blended) {
    bool bound = false;
    for (const auto& b : g.batches) {
        if ((b.blendMode >= 2) != blended || b.indexCount == 0) {
            continue;
        }
        if (!bound) {
            cmd.bindVertexBuffers(0, {g.vertices.handle()}, {0});
            cmd.bindIndexBuffer(g.indices.handle(), 0, vk::IndexType::eUint16);
            bound = true;
        }
        const bool bakedLighting = (g.flags & formats::wmoGroupFlag::kHasVertexColors) != 0 &&
                                   (g.flags & formats::wmoGroupFlag::kOutside) == 0;
        pc.params = glm::ivec4(b.texture, static_cast<int>(b.blendMode), static_cast<int>(b.materialFlags),
                               bakedLighting ? 1 : 0);
        cmd.pushConstants<PushConstants>(layout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                                         0, pc);
        // orig: the batch loops 0x007AC6A0, 0x007AC9F0, 0x007A9380 set render state 0x11 (culling) to
        // !(MOMT flags & 0x4): back faces are culled unless the material is two-sided.
        const auto want = (b.materialFlags & formats::wmoMaterialFlag::kTwoSided) != 0
                              ? vk::CullModeFlags(vk::CullModeFlagBits::eNone)
                              : vk::CullModeFlags(kBackFace);
        if (cull != want) {
            cmd.setCullMode(want);
            cull = want;
        }
        cmd.drawIndexed(b.indexCount, 1, b.firstIndex, 0, 0);
    }
}

} // namespace

void WmoRenderer::drawPass(const gx::FrameContext& frame, const Camera& camera, bool blended) const {
    const auto& cmd = frame.cmd;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, blended ? *m_blended : *m_opaque);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    PushConstants pc{};
    std::optional<vk::CullModeFlags> cull; // set before the first draw (dynamic state)
    for (const auto& inst : m_instances) {
        if (glm::length(inst.centre - camera.position) - inst.radius > camera.farPlane) {
            continue;
        }
        if (!camera.frustum.intersectsSphere(glm::vec3(inst.centre - camera.position),
                                             static_cast<float>(inst.radius))) {
            continue;
        }
        const glm::vec3 offset(inst.placement.position - camera.position);
        pc.model = glm::mat4(inst.placement.rotation);
        pc.model[3] = glm::vec4(offset, 1.0f);
        for (std::size_t gi = 0; gi < inst.model->groups.size(); ++gi) {
            if (gi >= inst.visible.size() || !inst.visible[gi]) {
                continue; // not reached through the portals this frame (cull)
            }
            const auto& g = inst.model->groups[gi];
            const auto& gb = g.bounds;
            const glm::vec3 lo(gb[0], gb[1], gb[2]);
            const glm::vec3 hi(gb[3], gb[4], gb[5]);
            if (!camera.frustum.intersectsSphere(offset + inst.placement.rotation * ((lo + hi) * 0.5f),
                                                 glm::length(hi - lo) * 0.5f)) {
                continue;
            }
            drawGroupBatches(cmd, *m_layout, g, pc, cull, blended);
        }
    }
}

void WmoRenderer::draw(const gx::FrameContext& frame, const Camera& camera, bool transparent) const {
    drawPass(frame, camera, transparent);
}

} // namespace ow::world
