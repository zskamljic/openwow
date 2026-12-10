#pragma once

// The rendered world: owns the bindless texture table, the per-frame scene uniforms and the
// terrain/WMO renderers, and loads map tiles into them. Descriptor set convention for every
// world pipeline: set 0 = scene uniforms (FrameUniforms), set 1 = bindless textures
// (TextureCache), set 2+ = renderer-specific.

#include "ow/core/random.hpp"
#include "ow/formats/adt.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/appearance.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/collision.hpp"
#include "ow/world/equipment.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/liquid_grid.hpp"
#include "ow/world/model_prep.hpp"
#include "ow/world/scene_collision.hpp"
#include "ow/world/spell_shadow.hpp"
#include "ow/world/textures.hpp"
#include "ow/world/unit_animator.hpp"
#include "ow/world/unit_split.hpp"
#include "ow/world/vehicle_seat.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <expected>
#include <map>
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

class AnimationMap;    // animation_map.hpp
struct WmoMinimapTile; // wmo_minimap.hpp

class TerrainRenderer;
struct TerrainMesh;
struct DetailChunk;
class SkyRenderer;
class WmoRenderer;
class M2Renderer;
class DetailDoodadRenderer;
class LiquidRenderer;
class CharacterLibrary;
struct CharacterLook;

// Matches the `Scene` uniform block in src/world/shaders/scene.glsl (std140).
struct SceneUniformData {
    glm::mat4 viewProj;
    glm::mat4 invViewProj;        // for the sky pass (camera-relative, so no translation)
    glm::vec4 sunDirection;       // towards the sun disc (sky)
    glm::vec4 lightDirection;     // towards the world light (LightState::lightDirection)
    glm::vec4 directColor;        // LightIntBand 0
    glm::vec4 ambientColor;       // LightIntBand 1
    glm::vec4 fogColor;           // LightIntBand 7
    glm::vec4 fogRange;           // x start, y end (yards)
    std::array<glm::vec4, 5> sky; // top, middle, band1, band2, smog (LightIntBand 2..6)
    glm::vec4 sunColor;           // LightIntBand 9
    glm::vec4 sunHaloColor;       // LightIntBand 10
    // Terrain specular: rgb = the specular colour (LightIntBand 9, the same band as sunColor),
    // w = the exponent (kTerrainSpecularExponent). Zero when the specular CVar is off, which is how
    // the client disables the highlight (Terrain_SetLightConstants 0x007CFBE0, docs/re/lighting.md).
    glm::vec4 specular;
    // The lights of the units drawn with a light of their own (World::setUnitLight, slot 0 then 1; the glue
    // character's and its pet's sets): towards it, direct and ambient colours, as
    // lightDirection/directColor/ambientColor.
    std::array<glm::vec4, 2> unitLightDirection;
    std::array<glm::vec4, 2> unitDirectColor;
    std::array<glm::vec4, 2> unitAmbientColor;
    // The scene's nearest four point lights, as the client's CGxLightSet keeps them: camera-relative
    // position (xyz) and diffuse colour times intensity (rgb). M2 fragment shaders add their own term.
    std::array<glm::vec4, 4> pointLightPosition;
    std::array<glm::vec4, 4> pointLightColor;
    glm::ivec4 pointLightCount{0}; // x = how many of the four are live (std140 needs a vec4 slot)
};

class FrameUniforms {
public:
    // One uniform buffer per frame in flight: allocation can fail, so the class has a factory and
    // no public constructor (docs/ARCHITECTURE.md, error policy).
    [[nodiscard]] static std::expected<std::unique_ptr<FrameUniforms>, std::string> create(const gx::Device& device);
    ~FrameUniforms();
    FrameUniforms(const FrameUniforms&) = delete;
    FrameUniforms& operator=(const FrameUniforms&) = delete;
    FrameUniforms(FrameUniforms&&) = delete;
    FrameUniforms& operator=(FrameUniforms&&) = delete;
    void update(std::uint32_t frameSlot, const SceneUniformData& data);
    [[nodiscard]] vk::DescriptorSetLayout layout() const { return *m_layout; }
    [[nodiscard]] vk::DescriptorSet set(std::uint32_t frameSlot) const { return *m_frames[frameSlot].set; }

private:
    struct Frame {
        gx::Buffer buffer;
        vk::raii::DescriptorSet set{nullptr};
    };
    FrameUniforms() = default;
    vk::raii::DescriptorSetLayout m_layout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    std::vector<Frame> m_frames;
};

// A unit's model box (its current animation's bounds, else the M2 header's 0xA0 box, which covers
// every animation) where the unit stands now:
// world = position + axes * local, for every local point in [min, max]. Clicks and name plates use it.
struct UnitBounds {
    glm::dvec3 position{0.0};
    glm::mat3 axes{1.0f}; // rotation times scale
    glm::vec3 min{0.0f}, max{0.0f};
};

// A point on a unit's model (M2Renderer::unitPoint): an event by its four-character id ("$CSL"), or an attachment by
// id with `offset` in the attachment's frame.
struct UnitPoint {
    enum class Kind : std::uint8_t { Event, Attachment };
    Kind kind = Kind::Event;
    std::uint32_t id = 0;
    glm::vec3 offset{0.0f};
};

class World {
public:
    // Factory: the bindless texture table, the scene uniforms and the M2 bone buffers allocate GPU
    // memory and can fail, so a World either comes into existence complete or not at all (error
    // policy, docs/ARCHITECTURE.md). `randomTable` drives ground clutter placement
    // (core::loadRandomTable, or the fallback); `db` provides the DBC tables (lighting, liquids,
    // ground effects, characters) and must outlive the World.
    [[nodiscard]] static std::expected<std::unique_ptr<World>, std::string>
    create(const gx::Device& device, const vfs::FileSystem& fs, const db::Database& db, vk::Format colorFormat,
           vk::Format depthFormat, const core::RandomTable& randomTable = core::fallbackRandomTable());
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) = delete;
    World& operator=(World&&) = delete;

    // Opens `mapDirectory` and loads every tile within the stream distance of world (x, y) before
    // returning (so the first frame is complete). Returns the number of tiles loaded.
    std::expected<std::size_t, std::string> loadAround(std::string_view mapDirectory, double x, double y);

    // Streams tiles around `position`: tiles within the stream distance are parsed on a worker
    // thread and added (at most one per call), tiles beyond it plus a margin are dropped. Call once
    // per frame before draw().
    void update(const glm::dvec3& position);

    // Tiles whose nearest point lies within this many yards of the camera are kept loaded.
    void setStreamDistance(double yards) { m_streamDistance = yards; }
    std::size_t tileCount() const { return m_tiles.size(); }

    void draw(const gx::FrameContext& frame, const Camera& camera);

    // Ground clutter: the groundEffectDensity (0 = off, else 16..256) and groundEffectDist CVars.
    void setGroundEffects(std::uint32_t density, float distance);

    // The client's `specular` CVar: terrain is loaded as `<name>_s.blp` (alpha = the specular mask)
    // and the Blinn-Phong highlight term is applied. On by default; off matches `specular 0`.
    // Tiles already loaded keep the textures they were built with, so set this before loadAround().
    void setSpecular(bool enabled);
    // False leaves the sky undrawn, so the frame's clear colour shows behind the scene (the front
    // end's character preview has no map around it).
    void setSkyVisible(bool visible) { m_skyVisible = visible; }
    // The map loadAround opened (Map.dbc's directory, "Azeroth"); empty before.
    [[nodiscard]] const std::string& mapDirectory() const { return m_mapDirectory; }
    // The light the last draw() lit the world with (the zone's, fog overrides and all): what the minimap's tiles are
    // tinted by (orig: g_dayNightLight, docs/re/minimap.md).
    [[nodiscard]] const LightState& drawnLight() const { return m_drawnLight; }
    // A light of the scene's own in place of the map's (the glue screens' model frames light their
    // models with the model's lights and the frame's fog); nullopt goes back to the map's.
    void setSceneLight(std::optional<LightState> light) { m_sceneLight = light; }
    // The scene's point lights (the background M2's on the glue screens); only the nearest four are kept,
    // like CGxLightSet_AddLight @ 0x00834F60. Empty clears them.
    void setScenePointLights(std::span<const GxPointLight> lights);
    // Which of the map's default light's 8 LightParams the zone light takes its colours and fog from (a ScreenEffect
    // row's: the ghost's 4, "death"); nullopt, or a slot over 7, for the usual blend (orig:
    // DayNight_SetLightParamsSlot @ 0x007ECEC0, LightSystem::evaluate).
    void setLightParamsSlot(std::optional<std::size_t> slot) {
        m_lightParamsSlot = slot && *slot < 8 ? slot : std::nullopt;
    }
    // Weather intensity from SMSG_WEATHER (the client's *0x00D38B88): fades the map's default light's storm params
    // into its clear ones (orig: DayNight_UpdateLight 0x007F3230). 0 is clear weather.
    void setWeatherIntensity(float intensity) noexcept { m_weatherIntensity = std::clamp(intensity, 0.0f, 1.0f); }
    // A fog in place of the light's outdoor fog (a ScreenEffect row's, type 2); a WMO's fog still blends over it.
    // nullopt puts the light's back (orig: DayNight_OverrideFog/RestoreFog @ 0x007ED870/0x007ED820).
    void setFogOverride(std::optional<FogOverride> fog) { m_fogOverride = fog; }
    // A second light for the units given it with setUnitOwnLight (with what is attached to them), as the client
    // lights a model through its own light set (the glue character, orig: 0x004E3A20 per model). Without one they
    // take the scene's light.
    // Two slots (kUnitLightSlots): the glue character's and its pet's.
    static constexpr std::size_t kUnitLightSlots = 2;
    void setUnitLight(std::size_t slot, std::optional<ModelLight> light) { m_unitLights.at(slot) = light; }
    // The unit's light slot; nullopt: the scene's light.
    void setUnitOwnLight(std::uint32_t id, std::optional<std::size_t> slot);
    // Links a game object's model to what lies below it, as the client links a map entity each time it is placed
    // (orig: CMapEntity_LinkDynamic 0x007C2E70): a ray from min(z + 4, its box top + 0.1) down 1000 yards; when the
    // first surface it meets is an interior WMO group (above the terrain), the model is lit with that group's colour
    // there (wmoEntityLink, interiorEntityLight; orig: 0x007C1150), else with the scene's. Redone only when the unit
    // moved or the WMO placements changed. docs/re/lighting.md "Game objects indoors".
    void linkMapEntity(std::uint32_t id);
    void setUnitTint(std::uint32_t id, const glm::vec4& tint); // M2Renderer::setUnitTint
    // The light of a LightParams row at a time of day (0..1), as the zone lights read it; nullopt without the light
    // tables or that row.
    [[nodiscard]] std::optional<LightState> lightParams(std::uint32_t paramsId, float dayTime) const;

    // Characters and creatures. characters() is null when the character DBCs are missing.
    const CharacterLibrary* characters() const { return m_characters.get(); }
    // Spawns a unit with `look` (CharacterLibrary::character / creature); 0 if its model fails.
    std::uint32_t addUnit(const CharacterLook& look);
    // Replaces what addUnit hung on the unit's attachment points from its look (helm, shoulders, weapons, quiver) with
    // `items`, keeping the model: a weapon refresh changes the client's own model the same way (0x0072DBC0 detaches
    // and attaches, 0x004EACD0). The item models are read on the spot.
    void setUnitAttachments(std::uint32_t id, std::span<const ItemModel> items);
    void setUnitTransform(std::uint32_t id, const glm::dvec3& position, float orientation, float scale = 1.0f);
    void setUnitTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat& rotation, float scale = 1.0f);
    void removeUnit(std::uint32_t id);
    // Sits an existing unit on a vehicle's posed seat attachment (T-0461); false when either unit is
    // unknown. The passenger is drawn from the parent's bones each frame until clearUnitVehicleSeat.
    bool setUnitVehicleSeat(std::uint32_t vehicle, std::uint32_t passenger, const VehicleSeatPose& seat);
    void clearUnitVehicleSeat(std::uint32_t passenger);
    // Seats a rider on its mount's attachment 0, at `scale` in the mount's frame (M2Renderer::attachRider, T-0517);
    // clearUnitVehicleSeat takes it off.
    bool setUnitRider(std::uint32_t mount, std::uint32_t rider, float scale);
    bool setUnitAnimation(std::uint32_t id, std::uint16_t animationId, bool loop = true, float rate = 1.0f);
    // M2Renderer::setUnitSplit and stopUnitLayer (T-0630).
    void setUnitSplit(std::uint32_t id, const SplitUnit& split, std::optional<std::uint16_t> kitAnimation);
    void stopUnitLayer(std::uint32_t id, std::uint32_t keyBone, std::uint16_t animation);
    void playUnitMountedUpper(std::uint32_t id, std::uint16_t animationId, bool loop);
    bool playUnitAnimation(std::uint32_t id, std::uint16_t animationId, bool loop); // M2Renderer's
    // A unit's behaviour tier for the animation mapping (UNIT_FIELD_BYTES_1 byte 3; M2Renderer::setUnitAnimationTier).
    void setUnitAnimationTier(std::uint32_t id, std::uint8_t tier);
    // M2Renderer::playUnitUpperAnimation.
    std::optional<std::uint32_t> playUnitUpperAnimation(std::uint32_t id, std::uint16_t animationId);
    // M2Renderer::playUnitLayerAnimation and unitKeyBoneAnimation.
    std::optional<std::uint32_t> playUnitLayerAnimation(std::uint32_t id, std::uint32_t keyBone,
                                                        std::uint16_t animationId);
    [[nodiscard]] std::optional<std::uint16_t> unitKeyBoneAnimation(std::uint32_t id, std::uint32_t keyBone) const;
    // The minimap's indoor tiles (WmoRenderer::indoorMinimap, T-0528/T-0650): the tiles of the WMO under `player`;
    // false when it stands in none.
    bool indoorMinimap(const glm::dvec3& player, float radius, bool wholeWmo, std::vector<WmoMinimapTile>& out) const;
    // WMOAreaTable key under `player` (MOGP group id, nameSet), nullopt outdoors (WmoRenderer::zoneKey).
    [[nodiscard]] std::optional<std::pair<std::uint32_t, std::uint32_t>> zoneKey(const glm::dvec3& player) const;
    // The WMOAreaTable key of the WMO group under `player`, indoors or out (WmoRenderer::areaLink).
    [[nodiscard]] std::optional<WmoAreaLink> wmoAreaLink(const glm::dvec3& player) const;
    std::uint32_t unitAnimationDuration(std::uint32_t id) const;
    // The length of the unit model's `animationId` (M2Renderer::unitAnimationDurationOf; 0 without it).
    [[nodiscard]] std::uint32_t unitAnimationDurationOf(std::uint32_t id, std::uint16_t animationId) const;
    bool unitAnimationFinished(std::uint32_t id) const;          // M2Renderer::unitAnimationFinished
    std::uint32_t unitAnimationBehavior(std::uint32_t id) const; // M2Renderer::unitAnimationBehavior
    // What FUN_00738180 reads once a unit's animation has started (M2Renderer::unitAnimationStart).
    struct UnitAnimationStart {
        std::uint32_t starts = 0;                 // UnitAnimator::starts: changes with each start
        std::int32_t animation = -1;              // the key bone's animation (-1: no model or none yet)
        bool upper = false;                       // ... the upper body's (UnitAnimator::playUpper), not the whole
        std::uint32_t behavior = 0x1FA;           // its AnimationData BehaviorID (kNoBehavior without a row)
        std::optional<std::uint32_t> weaponFlags; // its AnimationData WeaponFlags (+8); nullopt without a row
    };
    [[nodiscard]] UnitAnimationStart unitAnimationStart(std::uint32_t id) const;
    void freezeUnitAnimation(std::uint32_t id, bool on, std::optional<double> atMs = std::nullopt); // M2Renderer's
    // A spell kit's CharProc 6 (orig: 0x007FA450 -> 0x007EE300 into 0x00D38B50/51, read by DayNight_UpdateLight
    // 0x007F3230): the fog, ambient, direct and sun colours each faded towards `color` by `weight` (0..255, as
    // CImVector_Fade 0x006ACC50 does) after the light is evaluated. nullopt: none.
    void setLightOverride(const std::optional<std::pair<glm::vec3, std::uint8_t>>& o) { m_lightOverride = o; }
    // Whether the unit's model has this animation (AnimationData.dbc id); see M2Renderer.
    bool unitHasAnimation(std::uint32_t id, std::uint16_t animationId) const;
    // The ready stance between swings (M2Renderer::unitReadyAnimation).
    std::optional<std::uint16_t> unitReadyAnimation(std::uint32_t id, const Equipment* equipment = nullptr) const;
    // The melee swing animations for this unit. With a player's `equipment`, the client's weapon rules
    // ({main hand, off hand}, T-0459); without one, the model-only fallback (M2Renderer::unitSwingAnimations).
    std::pair<std::uint16_t, std::uint16_t> unitSwingAnimations(std::uint32_t id,
                                                                const Equipment* equipment = nullptr) const;
    // Draws the unit as a spirit (M2Renderer::setUnitGhost).
    void setUnitGhost(std::uint32_t id, bool ghost);
    // The unit's spine and head twist and its spine pitch (M2Renderer::setUnitKeyBoneTwist).
    void setUnitKeyBoneTwist(std::uint32_t id, float spine, float head, float spinePitch = 0.0f);
    bool unitHasKeyBone(std::uint32_t id, std::uint32_t keyBone) const; // M2Renderer::unitHasKeyBone
    std::optional<float> unitSequenceTop(std::uint32_t id, std::uint16_t animationId) const; // M2Renderer's
    std::optional<glm::vec3> unitAttachmentBind(std::uint32_t id, std::uint32_t attachmentId) const;
    // nullopt for an unknown id.
    std::optional<UnitBounds> unitBounds(std::uint32_t id) const;
    // Where the client writes the unit's name this frame (M2Renderer::unitNamePoint); nullopt when not drawn.
    std::optional<glm::dvec3> unitNamePoint(std::uint32_t id) const;
    void setUnitNameAttachment(std::uint32_t id, std::uint32_t attachmentId); // M2Renderer's
    // An arbitrary M2 attachment point on a unit (M2Renderer::unitAttachmentPoint).
    std::optional<glm::dvec3> unitAttachmentPoint(std::uint32_t id, std::uint32_t attachmentId) const;
    // A point on a unit's model and the unit whose pose is kept for it (M2Renderer::unitPoint, setTrackedUnit).
    std::optional<glm::dvec3> unitPoint(std::uint32_t id, const UnitPoint& point) const;
    // The model-local frame for the trajectory solve (M2Renderer::unitAimMatrix, 0x0082DD80); nullopt without a
    // loaded model carrying $AIM. GLM columns are the client's rows.
    std::optional<glm::mat4> unitAimMatrix(std::uint32_t id, float facing, glm::vec3 up) const;
    // The $AIM event point in that frame (M2Renderer::unitAimEventPoint, 0x008317E0).
    std::optional<glm::dvec3> unitAimEventPoint(std::uint32_t id, float facing, glm::vec3 up) const;
    void setTrackedUnit(std::uint32_t id);
    [[nodiscard]] std::uint32_t trackedUnit() const { return m_trackedUnit; }
    // The model events the units' animations passed last frame (M2Renderer::firedUnitEvents).
    [[nodiscard]] std::span<const FiredUnitEvent> firedUnitEvents() const;
    // The key-bone one-shots that played out last frame (M2Renderer::endedUnitLayers).
    [[nodiscard]] std::span<const UnitLayerEnd> endedUnitLayers() const;
    // The middle of the unit model's collision box (M2Renderer::unitCollisionCentre).
    std::optional<glm::dvec3> unitCollisionCentre(std::uint32_t id) const;
    // The unit's movement collision size, half-width and height above the feet: the CreatureModelData shape addUnit's
    // look carried (CMovement_SetCollisionSize 0x006E9570 writes them to +0xC8/+0xCC), which bounds the ground-up
    // normal query. nullopt for an unknown unit.
    std::optional<std::pair<float, float>> unitCollisionExtents(std::uint32_t id) const;
    // Spell effects (T-0126): a model on its own (a missile, a world effect), placed with
    // setUnitTransform, or one hung on a unit's M2 attachment point (20 head, 21/22 the spell hands,
    // ...). Both are units for everything else - animation, removal - and an attached one goes when
    // its parent does. 0 when the model fails, or the parent's model has no such point.
    // Both read the model's files on the spot unless modelReady() said true for it before.
    std::uint32_t addModel(const std::string& model);
    // The same with images for some of its replaceable textures.
    std::uint32_t addModel(const std::string& model, std::span<const ReplacedTexture> textures);
    std::uint32_t attachModel(std::uint32_t parent, std::uint32_t attachmentId, const std::string& model);
    // A transport gameobject's WMO (ships, zeppelins, elevators), placed with its doodads and moved each frame by
    // setMovableWmoTransform. The model is read on the spot (a rare load: a handful of transports per map).
    // Returns 0 if it fails to load.
    std::uint32_t addMovableWmo(std::string_view path, const glm::dvec3& position, const glm::quat& rotation);
    void setMovableWmoTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat& rotation);
    void removeMovableWmo(std::uint32_t id);
    // Whether `local` (in the movable WMO's frame) is inside its model's MCVP convex volume: a transport's passenger
    // off its floor stays aboard while it is (docs/re/transports.md). nullopt for an unknown id.
    std::optional<bool> insideMovableWmo(std::uint32_t id, const glm::vec3& local);
    // A unit whose files are read and decoded on a worker thread first (T-0398), as the original loads a
    // unit's model asynchronously and handles the unit's model only once it has loaded
    // (CGUnit_C_OnModelLoaded 0x0073E840, through the CM2Model loaded callback 0x008251B0). requestUnit
    // queues `look` and returns its ticket (never 0); takeUnit adds the unit once the worker is done with
    // it - nullopt until then, then addUnit's result (0: the model failed), once; the main thread only
    // parses what is left and uploads. cancelUnit forgets a request and whatever was prepared for it.
    std::uint32_t requestUnit(CharacterLook look);
    std::optional<std::uint32_t> takeUnit(std::uint32_t ticket);
    void cancelUnit(std::uint32_t ticket);
    // True when `model` can be placed without waiting on the archives: it is loaded (or failed), or
    // a worker thread has read its files. Otherwise starts that read and returns false; ask again
    // on a later frame.
    bool modelReady(const std::string& model);

    // Height of the ground (terrain or WMO floor) under world (x, y): the highest surface at most
    // `stepUp` yards above `position.z`. nullopt where nothing is loaded below.
    std::optional<double> groundHeight(const glm::dvec3& position, double stepUp = 1.0) const;
    // Appends the collision triangles (terrain, WMOs, doodads) inside the box [lo, hi] around `origin`
    // to `out`, positions relative to `origin`. Units collide with these (collision.hpp). Returns
    // false when the terrain tile at `origin` isn't loaded (yet): then nothing below is known.
    // The terrain liquids' surfaces in the same box, for the camera, which stops at water
    // (LiquidGrid::triangles).
    void liquidTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                         std::vector<CollisionTriangle>& out) const {
        m_liquidGrid.triangles(origin, lo, hi, out);
    }
    // Every liquid's surface triangles in the box, terrain and WMO: the world query with flag 0x20000
    // (CMap_QueryCollision: CMapObjGroup_QueryLiquid for map objects, 0x007A3CF0 for each chunk's MH2O instances).
    // A swimmer's move stops at them (PlayerController::setLiquidCollisionFn).
    void liquidCollisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                  std::vector<CollisionTriangle>& out) const {
        m_liquidGrid.triangles(origin, lo, hi, out);
        m_liquidGrid.wmoTriangles(origin, lo, hi, out);
    }
    // Only the liquids the water-walking query keeps: query flag 0x10000 without 0x20000 keeps instances whose
    // LiquidType record has byte +8 & 0x4 (0x007A5A60 for MH2O, 0x007C94B0 for MLIQ; T-0464). A swimmer's or
    // flier's 0x20000 takes every liquid, which is what liquidCollisionTriangles above returns.
    void waterWalkCollisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                     std::vector<CollisionTriangle>& out) const {
        m_liquidGrid.triangles(origin, lo, hi, out, true);
        m_liquidGrid.wmoTriangles(origin, lo, hi, out, true);
    }
    // The flight bounds' triangles in the box (TerrainCollision::flightBoundTriangles): what a flier collides with
    // besides the world (the query flag 0x200 CMovement_CollisionQueryFlags adds for Flying).
    void flightBoundTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                              std::vector<CollisionTriangle>& out) const {
        m_ground.flightBoundTriangles(origin, lo, hi, out);
    }
    // `use`: the camera takes more of a WMO's faces than movement (CollisionUse, collision.hpp).
    bool collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                            std::vector<CollisionTriangle>& out, CollisionUse use = CollisionUse::Movement) const;
    // The first collision surface (terrain, WMO, doodad) along a ray from `origin` in unit
    // `direction`, at most `maxDistance` away: what a click on the world lands on (the targeting
    // cursor, T-0201). Triangles are one-sided, so a ray from above meets the ground's top.
    [[nodiscard]] std::optional<glm::dvec3> rayHit(const glm::dvec3& origin, const glm::vec3& direction,
                                                   float maxDistance) const;
    // The terrain surface alone at (x, y); nullopt in a hole or where no tile is loaded.
    std::optional<double> terrainHeight(double x, double y) const;

    // The clipped cached-polygon average the movement writes into its up vector (0x0075EE60 -> 0x0075EC10), from
    // the world's collision triangles around a mover's feet. `radius`/`height` are the movement's collision size
    // (+0xc8/+0xcc, in yards); nullopt where the terrain tile under `feet` isn't loaded.
    [[nodiscard]] std::optional<glm::vec3> groundUpNormal(const glm::dvec3& feet, float radius, float height) const;
    // The terrain chunk's AreaTable id at (x, y); nullopt where no tile is loaded (TerrainCollision::areaAt).
    [[nodiscard]] std::optional<std::uint32_t> terrainAreaId(double x, double y) const { return m_ground.areaAt(x, y); }
    // The water surface under (x, y) - ADT MH2O and WMO MLIQ - `has == false` when there is none. The
    // player controller asks this every frame (T-0125).
    [[nodiscard]] LiquidSurface liquidSurfaceAt(const glm::dvec2& xz) const { return m_liquidGrid.surfaceAt(xz); }

    // The circle under a ground spell's targeting cursor, drawn from the next frame on; nullopt for none
    // (spell_shadow.hpp).
    void setGroundCircle(const std::optional<GroundCircle>& circle) { m_groundCircle = circle; }

    // Time of day in [0, 1): 0 = midnight, 0.5 = noon. Drives the light keyframes and the sun.
    [[nodiscard]] float timeOfDay() const noexcept { return m_timeOfDay; }
    void setTimeOfDay(float timeOfDay) noexcept { m_timeOfDay = timeOfDay; }

    // The client's day counter (*0x00D38B08) drives the second moon's 1.7-day clock. No server feed is
    // modelled yet, so it stays 0; the setter lets a time source use the decoded clock (T-0109).
    void setDayCount(float dayCount) noexcept { m_dayCount = dayCount; }

private:
    float m_timeOfDay = 0.5f;
    float m_dayCount = 0.0f;
    // Builds everything downstream of the three fallible GPU resources, which create() has already
    // made: from here on the renderers only create pipelines (Vulkan errors are caught in the app).
    World(const gx::Device& device, const vfs::FileSystem& fs, const db::Database& db, vk::Format colorFormat,
          vk::Format depthFormat, const core::RandomTable& randomTable, std::unique_ptr<TextureCache> textures,
          std::unique_ptr<FrameUniforms> uniforms, std::unique_ptr<M2Renderer> m2s);
    struct Streamer;
    struct ModelLoader;
    struct UnitLoader;
    struct TileState {
        std::vector<std::uint32_t> wmoIds, m2Ids; // placements this tile lists (MODF / MDDF uniqueIds)
    };
    static int tileKey(int tx, int ty) { return formats::TileCoord{.tx = tx, .ty = ty}.key(); }
    bool wanted(formats::TileCoord tile, const glm::dvec3& position, double distance) const;
    // `assets`, `terrain` and `details` are what the streaming thread prepared (taken as they are used).
    void addTile(int tx, int ty, formats::AdtFile& adt, TileAssets& assets, TerrainMesh* terrain,
                 std::vector<DetailChunk>* details);
    void removeTile(int key);
    // addUnit's and setUnitAttachments' look items on the unit's points; their ids go to m_lookAttachments.
    void attachLookItems(std::uint32_t id, std::span<const ItemModel> items, gx::Uploader& uploader);
    // What a map entity at `start` is lit by: an interior WMO group's colour above the terrain, else nullopt
    // (the scene's light). Shared by linkMapEntity (game objects) and the WMO doodad placement pass.
    [[nodiscard]] std::optional<ModelLight> entityLightAt(const glm::dvec3& start, double depth) const;
    // This frame's light, from the scene override, the map's light system or the neutral fallback.
    [[nodiscard]] LightState frameLight(const Camera& camera) const;
    // This frame's ground circle triangles, handed to m_spellShadow.
    void drawScene(const gx::FrameContext& frame, const Camera& camera, const LightState& light, bool outdoor);
    void updateSkybox(const Camera& camera, const LightState& light, bool outdoor); // LightSkybox main slot, T-0110
    void prepareGroundCircle(const gx::FrameContext& frame, const glm::dvec3& cameraPosition);

    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    ResidentKeys m_resident; // what the renderers have loaded, for the streaming thread; outlives them all
    std::unique_ptr<TextureCache> m_textures;
    std::unique_ptr<FrameUniforms> m_uniforms;
    std::unique_ptr<LightSystem> m_lights;
    std::uint32_t m_mapId = 0;
    std::unique_ptr<SkyRenderer> m_sky;
    std::unique_ptr<TerrainRenderer> m_terrain;
    std::unique_ptr<WmoRenderer> m_wmos;
    std::unique_ptr<AnimationMap> m_animationMap; // before m_m2s: the renderer points at it
    std::unique_ptr<M2Renderer> m_m2s;
    std::uint32_t m_trackedUnit = 0;                              // setTrackedUnit
    std::unique_ptr<DetailDoodadRenderer> m_details;              // null when the ground effect DBCs are missing
    std::unique_ptr<LiquidRenderer> m_liquids;                    // null when LiquidType.dbc is missing
    std::unique_ptr<SpellShadowRenderer> m_spellShadow;           // null when its pipeline could not be made
    std::optional<GroundCircle> m_groundCircle;                   // setGroundCircle
    std::vector<CollisionTriangle> m_circleSolid, m_circleLiquid; // the circle's triangles; kept to avoid reallocating
    LiquidGrid m_liquidGrid;                                      // the same water, kept for queries (swimming)
    TerrainCollision m_ground;                                    // the loaded tiles' heights, for walking
    std::unique_ptr<CharacterLibrary> m_characters;
    float m_lastWmoFogWeight = -1.0f; // for the debug line when the WMO fog changes
    bool m_outdoor = true;            // last frame's indoor culling state (for logging)
    bool m_specular = true;           // the client's `specular` CVar (setSpecular)
    bool m_skyVisible = true;
    std::optional<LightState> m_sceneLight;                              // setSceneLight
    std::vector<GxPointLight> m_scenePointLights;                        // setScenePointLights (the glue path)
    std::vector<GxPointLight> m_worldPointLights;                        // this frame's in-world M2 lights
    std::vector<GxPointLight> m_lightCandidates;                         // both sets, for nearestPointLights
    LightState m_drawnLight;                                             // drawnLight
    std::optional<std::size_t> m_lightParamsSlot;                        // setLightParamsSlot
    std::optional<std::pair<glm::vec3, std::uint8_t>> m_lightOverride;   // setLightOverride
    float m_weatherIntensity = 0.0f;                                     // setWeatherIntensity
    std::optional<FogOverride> m_fogOverride;                            // setFogOverride
    std::array<std::optional<ModelLight>, kUnitLightSlots> m_unitLights; // setUnitLight
    struct EntityLink {
        glm::dvec3 start{0.0};             // where the ray started
        std::uint64_t revision = 0;        // WmoRenderer::revision() then
        std::optional<MapEntityLink> link; // the placement/group the ray hit, for the portal-rect cull
    };
    std::unordered_map<std::uint32_t, EntityLink> m_entityLinks; // linkMapEntity, by unit id
    std::unordered_map<std::uint32_t, UnitShape> m_unitShapes;   // addUnit's look.collision, by unit id
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> m_lookAttachments; // attachLookItems' ids, by unit

    // Streaming state.
    std::string m_mapDirectory;
    static constexpr std::uint32_t kFirstMovableWmoId = 0x80000000;
    std::uint32_t m_nextMovableWmoId = kFirstMovableWmoId; // addMovableWmo
    std::unique_ptr<formats::WdtFile> m_wdt;
    double m_streamDistance = formats::kTileSize;
    std::map<int, TileState> m_tiles;                           // loaded, by tileKey
    std::unordered_map<std::uint32_t, int> m_wmoRefs, m_m2Refs; // tiles listing each placement
    std::unique_ptr<ModelLoader> m_modelLoader;                 // modelReady's reads; never null
    std::unique_ptr<UnitLoader> m_unitLoader;                   // requestUnit's work; never null
    std::unique_ptr<Streamer> m_streamer;                       // declared last: its thread stops first
};

} // namespace ow::world
