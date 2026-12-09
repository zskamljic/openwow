#pragma once

// M2 doodad rendering (trees, bushes, props), animated with their Stand sequence: bones are skinned
// on the GPU, colours, transparency and texture transforms are evaluated per frame.
// Original counterpart: CM2Model / CM2Shared. Instances come from ADT MDDF entries
// (deduplicated by uniqueId) and from WMO doodad sets.

#include "ow/formats/adt.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/appearance.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/collision.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/model_prep.hpp"
#include "ow/world/particles.hpp"
#include "ow/world/ribbons.hpp"
#include "ow/world/scene_collision.hpp"
#include "ow/world/sphere_grid.hpp"
#include "ow/world/textures.hpp"
#include "ow/world/unit_animator.hpp"
#include "ow/world/unit_split.hpp"
#include "ow/world/vehicle_seat.hpp"
#include "ow/world/world.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ow::vfs {
class FileSystem;
}
namespace ow::formats {
struct M2Batch;
struct M2Model;
struct M2Skin;
} // namespace ow::formats

namespace ow::world {

class AnimationMap; // animation_map.hpp

// A doodad to place: model path plus world transform (world = rotationScale * p + position).
struct DoodadInstance {
    std::string model;
    glm::dvec3 position{0.0};
    glm::mat3 rotationScale{1.0f};
    std::uint64_t owner = 0;                // M2Renderer::remove() key; see wmoDoodadOwner()
    std::uint32_t wmoDoodad = kNoWmoDoodad; // a WMO's doodad: its MODD index (shown with its groups)
    static constexpr std::uint32_t kNoWmoDoodad = 0xFFFFFFFF;
    // A WMO doodad's own light, from the interior group under it (World::linkDoodadLights; the client's doodad
    // entity vtable 0x00A40318 uses 0x007C1150/0x007C1C40). nullopt uses the scene's zone light.
    std::optional<ModelLight> mapLight = std::nullopt;
    // A movable WMO's doodad: its placement in the WMO (rotation with scale), which
    // M2Renderer::setOwnerPlacement turns into world space. nullopt for everything placed once.
    std::optional<Placement> local = std::nullopt;
    // A doodad placed by its MDDF entry: the client's float matrix (doodadPlacementToWorld), so its collision triangles
    // are the client's to the bit. nullopt for the others.
    std::optional<Placement> client = std::nullopt;
};
// Whether a WMO's doodad shows this frame (owner: wmoDoodadOwner(MODF uniqueId), its MODD index); WmoRenderer.
using WmoDoodadFilter = std::function<bool(std::uint64_t owner, std::uint32_t modd)>;

using UnitId = std::uint32_t;

// Owner key of the doodads placed by a WMO (MODF uniqueId); ADT doodads use their MDDF uniqueId.
constexpr std::uint64_t wmoDoodadOwner(std::uint32_t wmoUniqueId) { return (std::uint64_t{1} << 32) | wmoUniqueId; }

// Pure helpers of the renderers, which the tests call without a GPU (T-0175).
namespace detail {

// Pass of a material blend mode: 0 opaque/alpha-key, 1 alpha, 2 additive.
int passOf(std::uint16_t blendMode);

// Subset of the client's two-texture combiners with uv0/uv1 and an untransformed second layer.
// Pixel math and evidenced model rows are in docs/re/m2-combiners.md.
enum class TwoTextureCombiner : std::uint8_t {
    None = 0,
    ModMod2x = 1,
    ModMod = 2,
    OpaqueMod2x = 3,
    Mod2xMod2x = 4,
    ModOpaque = 5,
};

// What `CM2Shared` selects for a two-layer batch: the texture-lookup indices of both layers and the combiner.
// Only evidenced uv0/uv1 filename-texture pairs with no second-layer transform or env mapping are returned;
// unsupported cases continue to use the one-texture path.
struct TwoTextureSelection {
    int firstTexture = -1, secondTexture = -1;
    TwoTextureCombiner combiner = TwoTextureCombiner::None;
};
[[nodiscard]] std::optional<TwoTextureSelection> selectTwoTexture(const formats::M2Model& m2,
                                                                  const formats::M2Batch& batch);

// What the client's scene sorts a blended batch by (orig: CM2Scene prepare 0x00821A20, comparator 0x0081EF30;
// docs/re/m2-scene.md).
struct BlendedKey {
    float key = 0.0f;        // element +0x10: the batch's squared distance (the model's for global flag 0x10 or zfill)
    float batchKey = 0.0f;   // element +0x14: the batch's (FLT_MAX for a depth-only copy)
    bool depthOnly = false;  // element flag 1: the batch drawn into the depth buffer only (the zfill prepass)
    std::uint32_t order = 0; // the model (the client compares CM2Model pointers; we take the visit order)
    std::int8_t priorityPlane = 0;
    std::uint16_t materialLayer = 0;
    std::uint32_t batch = 0;
};
// The squared distance of a batch's sort centre (camera relative): batch flag 1 moves it to the near side of
// its sort sphere, flag 2 to the far side, and then a centre behind the camera counts negative (drawn last).
float batchSortDistance(glm::vec3 centre, float radius, std::uint8_t batchFlags, glm::vec3 forward);
// Back to front, then depth-only copies first, priority plane, the batch's own distance, model, material layer.
bool drawsBefore(const BlendedKey& a, const BlendedKey& b);
// Whether a doodad placed with `rotationScale` keeps its model's zfill bit (orig: CMapEntity_ModelBounds 0x007BDB10).
bool keepsZFill(const glm::mat3& rotationScale, glm::vec3 size);
// Places model-space M2 point lights with an instance's world transform (rotation and scale in one matrix), appending
// them to `out`. orig: CM2Model_RegisterLights @ 0x00828A00 (bone and scene matrix) and
// CM2Model_PrepareLights @ 0x00831AF0 (the light set is positioned at the instance).
void placePointLights(std::span<const GxPointLight> lights, const glm::dvec3& position, const glm::mat3& rotationScale,
                      std::vector<GxPointLight>& out);

} // namespace detail

class M2Renderer {
public:
    // The per-frame bone buffers allocate GPU memory and can fail, so the renderer has a factory and
    // no public constructor (docs/ARCHITECTURE.md, error policy).
    [[nodiscard]] static std::expected<std::unique_ptr<M2Renderer>, std::string>
    create(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures, const FrameUniforms& uniforms,
           vk::Format colorFormat, vk::Format depthFormat);
    ~M2Renderer();
    M2Renderer(const M2Renderer&) = delete;
    M2Renderer& operator=(const M2Renderer&) = delete;
    M2Renderer(M2Renderer&&) = delete;
    M2Renderer& operator=(M2Renderer&&) = delete;

    void addPlacements(std::span<const formats::AdtDoodadPlacement> placements, gx::Uploader& uploader);
    void addInstances(std::span<const DoodadInstance> instances, gx::Uploader& uploader);
    // World height of the highest doodad collision triangle straight below `point` (units excluded).
    std::optional<double> floorBelow(const glm::dvec3& point) const;
    // Appends the collision triangles inside the box [lo, hi] around `origin` (World::collisionTriangles).
    void collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                            std::vector<CollisionTriangle>& out) const;
    // Removes the instances with this owner: an MDDF uniqueId or wmoDoodadOwner(). The model stays
    // cached for a while (Residency).
    void remove(std::uint64_t owner);
    // Moves the instances with this owner that have a local placement (a movable WMO's doodads) to
    // `placement` * local. Those stay out of the collision queries: standing on a moving transport is T-0358.
    void setOwnerPlacement(std::uint64_t owner, const Placement& placement);
    // Once per frame: frees the models no instance or unit has used for the grace period, and their textures.
    void collect();
    // While a tile is added: the models its streaming thread prepared, taken instead of preparing them again.
    void setAssets(TileAssets* assets) { m_assets = assets; }
    // Told which models are loaded, so the streaming thread skips them.
    void setResidentKeys(ResidentKeys* keys) { m_resident = keys; }

    // Units (characters, creatures): movable instances with their own appearance. Returns 0 if the
    // model fails to load.
    // `mapEntity`: a game object, whose zfill follows its placed size (CharacterLook::mapEntity).
    UnitId addUnit(const std::string& path, std::shared_ptr<const ModelAppearance> appearance, gx::Uploader& uploader,
                   bool mapEntity = false);
    // `orientation` in radians (WoW: 0 = facing +x, counter-clockwise from above).
    void setUnitTransform(UnitId id, const glm::dvec3& position, float orientation, float scale = 1.0f);
    // Full rotation (gameobjects: their packed rotation can tilt as well as turn).
    void setUnitTransform(UnitId id, const glm::dvec3& position, const glm::quat& rotation, float scale = 1.0f);
    // Removes the unit and everything attached to it.
    void removeUnit(UnitId id);
    // Attaches a model to a unit's attachment point (M2 attachment `attachmentId`: 1/2 hands, 5/6
    // shoulders, 11 helm, ...): it follows that bone every frame. Returns 0 if the parent's model has
    // no such point or the model fails to load. Remove it with removeUnit (or with its parent).
    UnitId attachUnit(UnitId parent, std::uint32_t attachmentId, const std::string& path,
                      std::shared_ptr<const ModelAppearance> appearance, gx::Uploader& uploader);
    // Hangs an existing unit on its parent's vehicle seat (T-0461). The child keeps its own look,
    // animation and identity: only its placement comes from the parent's posed attachment bone. A
    // false return means either unit is unknown; replacing a seat detaches from the old parent first.
    // The client's seat flag 0x200 stops drawing the passenger, but keeps the attachment.
    bool attachExistingUnit(UnitId parent, UnitId child, const VehicleSeatPose& seat);
    // Seats an existing unit on its mount (T-0517; orig: 0x0073D5D0 CM2Model_AttachToParent(rider, mount, 0)): the
    // rider's model hangs at the mount's attachment 0, scaled by `scale` in the mount's frame (the client's
    // 1 / CreatureModelScale, 0x004E26F0, so the rider keeps its own size). False when either unit is unknown.
    bool attachRider(UnitId mount, UnitId rider, float scale);
    // Leaves a unit where it stands but removes the parent attachment (an empty seat, or dismount).
    void detachUnit(UnitId child);
    // Plays animation `animationId` (AnimationData.dbc: 0 Stand, 4 Walk, 5 Run, ...) on a unit,
    // cross-fading from the current one over the new sequence's blend time. Loads its .anim file on
    // first use. One the model lacks is mapped through the AnimationMap (setAnimationMap; orig:
    // CGUnit_C_MapAnimation 0x007176F0) for the unit's tier (setUnitAnimationTier); false when that
    // plays another animation or none. Repeating the current animation only updates `loop` and `rate`.
    bool setUnitAnimation(UnitId id, std::uint16_t animationId, bool loop = true, float rate = 1.0f);
    // What CGUnit_C_PlayAnimation reads of the unit this frame (T-0630). Once set, a change of the animation
    // setUnitAnimation is asked for is a PlayAnimation: splitAnimation decides what the whole model and the key bone
    // set (key bone 4) start, and an end of the key bone set's one-shot runs upperAfterEnd with the asked animation.
    // `kitAnimation`: an aura state kit's animation (FUN_0071E400).
    void setUnitSplit(UnitId id, const SplitUnit& split, std::optional<std::uint16_t> kitAnimation);
    // An explicit CGUnit_C_PlayAnimation (a text emote, a kit's start): as setUnitAnimation, but a repeat of the
    // animation asked for last plays again (the client plays every call; setUnitAnimation's repeats are the per-frame
    // chooser's, which the client only plays on a change).
    bool playUnitAnimation(UnitId id, std::uint16_t animationId, bool loop);
    // The key bone set follows the whole model again (UnitAnimator::stopLayer), when it plays `animation`.
    void stopUnitLayer(UnitId id, std::uint32_t keyBone, std::uint16_t animation);
    // A mounted unit asked for `animationId` (CGUnit_C_PlayAnimation's mounted path, 0x00738AC0): its key bone set
    // plays it when splitAnimation says so (the rest is MountRig's).
    void playUnitMountedUpper(UnitId id, std::uint16_t animationId, bool loop);
    // The AnimationData mapping every unit animation goes through (non-owning; null: Stand as the fallback).
    void setAnimationMap(const AnimationMap* map) { m_animationMap = map; }
    // A unit's behaviour tier, UNIT_FIELD_BYTES_1 byte 3 (0 ground, 3 flying; orig: +0xB80).
    void setUnitAnimationTier(UnitId id, std::uint8_t tier);
    // A one-shot on the unit's upper body (UnitAnimator::playUpper, under key bone 4 SpineLow), mapped as any
    // other; its length in ms, nullopt when the model has no SpineLow or no such animation (nothing changes).
    std::optional<std::uint32_t> playUnitUpperAnimation(UnitId id, std::uint16_t animationId);
    // A one-shot on key bone `keyBone` and the bones under it (UnitAnimator::playLayer), the animation as it is (no
    // mapping: orig 0x00735820 -> CM2Model_SetAnimation); not a PlayAnimation start. Its length in ms, nullopt when the
    // model lacks the key bone or the animation (nothing changes).
    std::optional<std::uint32_t> playUnitLayerAnimation(UnitId id, std::uint32_t keyBone, std::uint16_t animationId);
    // What key bone `keyBone` plays: its one-shot, else the whole body's animation (orig: 0x008267E0); nullopt when
    // the unit plays nothing.
    [[nodiscard]] std::optional<std::uint16_t> unitKeyBoneAnimation(UnitId id, std::uint32_t keyBone) const;
    // `animationId` as the unit would play it (the mapping above); nullopt when it plays nothing.
    [[nodiscard]] std::optional<std::uint16_t> unitMappedAnimation(UnitId id, std::uint16_t animationId) const;
    // Duration in ms of the unit's current sequence (0 if unknown).
    std::uint32_t unitAnimationDuration(UnitId id) const;
    // The length of the unit model's first sequence of `animationId` (orig: 0x0082CED0 on the unit's model; 0 without
    // one).
    [[nodiscard]] std::uint32_t unitAnimationDurationOf(UnitId id, std::uint16_t animationId) const;
    // Whether the unit's current animation is a one-shot that has reached its end (it holds the last
    // frame then). False for a loop and for a unit without an animation. One the split played on the key bone set
    // only (setUnitSplit) has finished once that set no longer plays it.
    bool unitAnimationFinished(UnitId id) const;
    // The BehaviorID of the animation the unit's model plays now (its key bone's: an upper-body one-shot while it
    // plays), kNoBehavior without a model or animation, or once a
    // one-shot has played out (orig: AnimationData_BehaviorId over CGUnit_C_CurrentAnimation 0x00717260, which answers
    // -1 without a model; the client's ended callback 0x0073B510 has moved on from a finished one by then).
    [[nodiscard]] std::uint32_t unitAnimationBehavior(UnitId id) const;
    // The unit's started-animation count and the animation it plays with its AnimationData BehaviorID and
    // WeaponFlags, a finished one-shot included (FUN_00738180 runs as it starts).
    [[nodiscard]] World::UnitAnimationStart unitAnimationStart(UnitId id) const;
    // Whether the unit's model has this animation (AnimationData.dbc id) at all. Not every model
    // carries every one: Kobold.m2 has Attack1H but no Attack2H.
    bool unitHasAnimation(UnitId id, std::uint16_t animationId) const;
    // Draws a unit as a ghost: a bluish, translucent copy with no shadow. The client draws the
    // ghost with the character's own model in a translucent state (there is no ghost model in the
    // client data and no GhostModel.dbc in 3.3.5a), and the shader does the same with one flag bit.
    void setUnitGhost(UnitId id, bool ghost);
    // Lights the unit and what hangs on it with World::setUnitLight's light in `slot` (0 or 1) instead of the
    // scene's; nullopt: the scene's again.
    void setUnitOwnLight(UnitId id, std::optional<std::size_t> slot);
    // Lights the unit (a game object) with `light` instead of the scene's, as the client lights a map entity linked
    // to an interior WMO group (World::linkMapEntity; orig: 0x007C1150); nullopt: the scene's again.
    void setUnitMapLight(UnitId id, std::optional<ModelLight> light);
    // Links a game object to the WMO group its placement ray hit (World::linkMapEntity); the group's portal
    // rectangles decide whether prepare() draws it (orig: 0x00799B70). Null clears the link.
    void setUnitMapEntityLink(UnitId id, std::optional<MapEntityLink> link);
    // Multiplies the unit's colour (and what hangs on it) by `tint`; an alpha under 1 draws it translucent, every
    // batch blended (the model colour and alpha a spell visual kit's CharProc 1 and 14 set, orig: 0x004E2CE0 into
    // CM2Model +0x180 and +0x178).
    void setUnitTint(UnitId id, const glm::vec4& tint);
    // UnitAnimator::freeze for a unit (CharProc 11).
    void freezeUnitAnimation(UnitId id, bool on, std::optional<double> atMs = std::nullopt);
    // Turns the unit's key bones 4 (SpineLow) and 6 (Head) about z by these angles (radians, counter-clockwise)
    // on top of the animation: the upper body keeping to the facing while the legs lag (UnitModelYaw), and key bone
    // 4 about y by `spinePitch` (a vehicle's pitch, UnitModelYaw::Result::spinePitch).
    void setUnitKeyBoneTwist(UnitId id, float spine, float head, float spinePitch = 0.0f);
    // The top (max z) of the unit's model over animation `animationId`'s first sequence, in model units (the
    // sequence's bounds, orig: 0x0082CED0); nullopt without that animation.
    std::optional<float> unitSequenceTop(UnitId id, std::uint16_t animationId) const;
    // An attachment's bind-pose position in the unit's model space (orig: 0x00827460); nullopt without it.
    std::optional<glm::vec3> unitAttachmentBind(UnitId id, std::uint32_t attachmentId) const;
    // Whether the unit's model has this key bone (M2 key bone lookup; orig: 0x008264B0).
    bool unitHasKeyBone(UnitId id, std::uint32_t keyBone) const;
    // The melee swings for a unit: {main hand, off hand}. With a player's `equipment`, they follow the
    // client's weapon rules (0x00755130, T-0459); without it (creatures), the model-only fallback:
    // the two-handed swing if its model has one, else the one-handed, else unarmed; {0, 0} when it
    // has none of them (Kobold.m2 has Attack1H, not Attack2H).
    std::pair<std::uint16_t, std::uint16_t> unitSwingAnimations(UnitId id, const Equipment* equipment = nullptr) const;
    // The ready stance with `equipment` (readyAnimation()); without one, the stance of the model's own swing. Mapped
    // as every animation is, so a model without one stands in Stand (Ready2H 27 -> ReadyUnarmed 25 -> Stand 0);
    // nullopt when nothing maps.
    std::optional<std::uint16_t> unitReadyAnimation(UnitId id, const Equipment* equipment = nullptr) const;
    std::optional<UnitBounds> unitBounds(UnitId id) const;
    // Where the client writes the unit's name (orig: CGUnit_C vtable +0x20, 0x0071FEF0: the model's attachment 0x12,
    // posed): set by prepare() for a unit it drew whose model has the point; nullopt otherwise.
    std::optional<glm::dvec3> unitNamePoint(UnitId id) const;
    // The attachment unitNamePoint reads (orig: 0x0071FEF0: 0x12, or 0x1D on a mounted unit's own model, the rider,
    // falling back to 0x12 when the model has no 0x1D).
    void setUnitNameAttachment(UnitId id, std::uint32_t attachmentId);
    // A model attachment point beside unitNamePoint: posed from the tracked unit's last frame, else in
    // the bind pose (the same rule as unitPoint). Nullopt when the model has no such attachment.
    std::optional<glm::dvec3> unitAttachmentPoint(UnitId id, std::uint32_t attachmentId) const;
    // A point on a unit's model, posed as it was drawn last frame when it is the tracked unit (setTrackedUnit), else
    // in the bind pose; nullopt when the model has no such point (orig: 0x008317E0 for an event, 0x00746BD0 for an
    // attachment with an offset).
    std::optional<glm::dvec3> unitPoint(UnitId id, const UnitPoint& point) const;
    // The model-local frame read by 0x006F1D20 (model+0xB4, written by CM2Model_SetLocalTransform 0x0082DD80):
    // Rz(facing) tilted to `up` as the client does in FUN_00824A80, with this instance's position. GLM columns are
    // the client's rows. Nullopt for an unknown unit or a model without $AIM. The solve uses the rotation only
    // (orig: Spell_C_SolveTrajectory, T-0463/T-0564).
    [[nodiscard]] std::optional<glm::mat4> unitAimMatrix(UnitId id, float facing, glm::vec3 up) const;
    // The $AIM event placed through that frame and the tracked unit's bone pose. This is the source the client
    // reads in 0x006FCD60 when the model has the frame's flag 0x8000 (CM2Model_PlaceEvent 0x008317E0).
    [[nodiscard]] std::optional<glm::dvec3> unitAimEventPoint(UnitId id, float facing, glm::vec3 up) const;
    // The unit whose pose prepare() keeps for unitPoint (our mover, whose spells leave its hands); 0 for none.
    void setTrackedUnit(UnitId id) { m_tracked = id; }
    // The model events units' animations passed in the last prepare() (orig: 0x00830FB0 queues them for the unit's
    // AnimEventCallback 0x00734A40); kept until the next prepare().
    [[nodiscard]] std::span<const FiredUnitEvent> firedUnitEvents() const { return m_firedEvents; }
    // The key-bone one-shots that played out in the last prepare() (UnitAnimator::layerEnds); kept until the next.
    [[nodiscard]] std::span<const UnitLayerEnd> endedUnitLayers() const { return m_endedLayers; }
    // The middle of the model's collision box (header 0xBC) in the world (orig: 0x004F5DE0 in the trajectory solve).
    std::optional<glm::dvec3> unitCollisionCentre(UnitId id) const;
    // Once per frame before draw(): culls, advances animations and writes the frame's bone matrices.
    // `outdoor` = false skips the ADT doodads (camera inside a WMO with no view outside).
    // `wmoDoodads`: which WMO doodads show (their groups were drawn); null shows them all.
    // `mapEntities`: which linked game objects show (their linked groups were drawn); null shows them all.
    void prepare(const gx::FrameContext& frame, const Camera& camera, bool outdoor = true,
                 const WmoDoodadFilter* wmoDoodads = nullptr, const MapEntityFilter* mapEntities = nullptr);
    // Appends the point lights of this frame's visible, loaded M2 instances to `out`: each model's type-1
    // M2Light records sampled at that instance's current animation time and posed bones, then placed with its
    // world transform. `out` is not cleared (the glue path's lights may already be there). orig: the scene light
    // manager's nearest-four gather (FUN_0081E400 @ 0x0081E400, CGxLightSet_AddLight @ 0x00834F60), but all
    // visible instances contribute here rather than one light set per model (docs/re/lighting.md "M2 scene lights").
    void collectPointLights(std::vector<GxPointLight>& out) const;
    // Opaque pass (opaque + alpha-keyed batches) or transparent pass (alpha, then additive) of the
    // instances prepare() selected.
    void draw(const gx::FrameContext& frame, const Camera& camera, bool transparent) const;
    // A camera-centred LightSkybox M2. setSkybox loads/replaces it (only on a path change); setSkyboxFrame
    // updates its position and opacity every frame. drawSkybox draws it in the sky pass, before the world.
    // An empty path removes it. orig: DayNight_UpdateLight 0x007F3230 / Sky_DrawSkyboxes 0x007F09B0 (T-0110).
    void setSkybox(const std::string& path, gx::Uploader& uploader);
    void setSkyboxFrame(float opacity, const glm::dvec3& position);
    void drawSkybox(const gx::FrameContext& frame, const Camera& camera) const;

    std::size_t instanceCount() const { return m_instances.size(); }
    std::size_t particleCount() const { return m_particles ? m_particles->particleCount() : 0; }
    std::size_t ribbonEdgeCount() const { return m_ribbons ? m_ribbons->edgeCount() : 0; }
    std::size_t modelCount() const { return m_models.size(); }
    // Whether `path` was loaded already (or failed, which is not retried): placing it reads nothing.
    bool hasModel(const std::string& path) const;

private:
    template <class Renderer>
    friend void collectIdleModels(Renderer& r, std::string_view what); // collect(); src/world/src/model_cache.hpp
    struct Model;
    // Per-frame values of a batch (constant for models without colour/transparency/uv tracks).
    struct BatchState {
        glm::vec4 color{1.0f};
        glm::vec4 uvRow0{1.0f, 0.0f, 0.0f, 0.0f}, uvRow1{0.0f, 1.0f, 0.0f, 0.0f};
    };
    struct Instance {
        Model* model;
        glm::dvec3 position;
        glm::mat3 rotationScale;
        glm::dvec3 centre;
        double radius;
        bool outdoor; // placed from an ADT (MDDF), not a WMO doodad set
        std::uint64_t owner;
        std::uint32_t wmoDoodad = DoodadInstance::kNoWmoDoodad;
        std::uint32_t nameAttachment = kNameAttachment;    // units: setUnitNameAttachment
        std::shared_ptr<const ModelAppearance> appearance; // replaceable textures + geosets (units)
        UnitAnimator animator;
        std::uint8_t animationTier = 0;                // setUnitAnimationTier
        std::optional<SplitUnit> split = std::nullopt; // setUnitSplit
        std::optional<std::uint16_t> kitAnimation = std::nullopt;
        std::optional<std::uint16_t> asked = std::nullopt; // the last animation setUnitAnimation was asked for (mapped)
        bool askedLoop = true;
        std::uint64_t id = 0; // stable identity (keys per-instance state such as particles)
        bool ghost = false;   // a spirit at the graveyard: drawn translucent (units only)
        std::optional<std::size_t> lightSlot = std::nullopt;       // lit with a unit light (setUnitOwnLight)
        std::optional<ModelLight> mapLight = std::nullopt;         // setUnitMapLight
        std::optional<MapEntityLink> mapEntityLink = std::nullopt; // setUnitMapEntityLink (game objects)
        glm::vec4 tint{1.0f};                                      // setUnitTint / the skybox's opacity
        bool skybox = false;                                       // the dedicated LightSkybox instance
        // orig: CM2Model +0x10 bit 0x40 (set by the constructor 0x0082BE60): its blended batches that write depth
        // fill the depth buffer first (docs/re/m2-scene.md "The depth prepass"). A doodad under 15 yards loses it.
        bool zfill = true;
        bool mapEntity = false; // a game object: zfill set again from its size on each placement (setUnitTransform)
        float spineTwist = 0.0f, headTwist = 0.0f;          // setUnitKeyBoneTwist
        float spinePitch = 0.0f;                            // setUnitKeyBoneTwist
        std::optional<glm::dvec3> namePoint = std::nullopt; // a unit's name attachment this frame (unitNamePoint)
        std::optional<Placement> local = std::nullopt;      // DoodadInstance::local
        std::optional<Placement> client = std::nullopt;     // DoodadInstance::client
        // Its own batch state while its animator plays (updateVisibleState); empty: the model's shared one.
        mutable std::vector<BatchState> state;
    };
    // The batch's state for this instance: its own, else its model's.
    static const BatchState& stateOf(const Instance& inst, std::size_t batch);
    void playSplit(UnitId id, Instance& inst, const SplitUnit& split, std::uint16_t next, bool loop, float rate);
    std::int32_t bonesFor(const gx::FrameContext& frame, const Instance& inst, const glm::mat3& cameraBasis);
    // Keeps a visible M2's current light pose while bonesFor's matrices are still current (M2 light sources).
    void capturePointLightSource(const Instance& inst, std::int32_t boneOffset, std::uint64_t globalMs);
    // A visible instance's per-frame particles and animated colour/transparency/texture state.
    void updateVisibleState(const Instance& inst, std::int32_t boneOffset, const Camera& camera, std::uint64_t globalMs,
                            double dtMs);
    static bool shown(const Instance& inst, const Camera& camera, double doodadDistance, bool outdoor,
                      const WmoDoodadFilter* wmoDoodads, const MapEntityFilter* mapEntities);
    struct Visible {
        const Instance* instance;
        std::int32_t boneOffset;  // first matrix in the frame's bone buffer, -1 = bind pose
        std::int32_t lightOffset; // the instance's mapLight in the bone buffer (writeLight), -1 = none
    };
    struct BoneFrame {
        gx::Buffer buffer;
        vk::raii::DescriptorSet set{nullptr};
    };
    M2Renderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
               const FrameUniforms& uniforms);
    // Creates the bone buffers and the pipelines; called once by create().
    std::expected<void, std::string> init(vk::Format colorFormat, vk::Format depthFormat);
    void createPipelines(vk::Format colorFormat, vk::Format depthFormat);
    Model* model(const std::string& path, gx::Uploader& uploader);
    void addBatches(Model& model, const formats::M2Model& m2, const formats::M2Skin& skin, gx::Uploader& uploader);
    void add(const DoodadInstance& d, bool outdoor, gx::Uploader& uploader);
    // Writes bone matrices into the frame's buffer; returns the offset or -1 if it is full.
    std::int32_t writeBones(const gx::FrameContext& frame, const Model& model, const glm::mat3* cameraToModel,
                            const UnitAnimator* animator = nullptr, std::span<const BoneRotation> extra = {});
    // Whether the keys of data sequence `sequence` are there; an .anim file not read yet is asked of
    // the reader thread (Loading until it arrives, see applyAnimFiles).
    enum class Keys : std::uint8_t { Missing, Loaded, Loading, Failed };
    Keys ensureSequence(Model& model, std::size_t sequence);
    void startUnitsWithKeys();
    // A sequence's key state as a unit animator's request sees it.
    static UnitAnimator::KeyStatus keyStatus(Keys keys);
    // Puts the .anim files the reader has finished into their models, then starts the units' pending
    // animations whose keys are now there.
    void applyAnimFiles();
    // The client's scene order (CM2Scene, 0x00821A20): opaque batches, then every blended batch back to front.
    // `skyboxPass` picks which half of this frame's visible list to draw: false = the world, true = the
    // dedicated LightSkybox instance (drawn in its own pass before the terrain).
    void drawOpaque(const gx::FrameContext& frame, const Camera& camera, bool skyboxPass = false) const;
    void drawBlended(const gx::FrameContext& frame, const Camera& camera, bool skyboxPass = false) const;
    // `stateFlags`: the material flags (0x4 two-sided, 0x8 no depth test, 0x10 no depth write) the command buffer's
    // cull and depth state were last set for (-1: not yet in this pass).
    void drawBatch(const vk::raii::CommandBuffer& cmd, const Instance& inst, std::size_t i, std::int32_t boneOffset,
                   std::int32_t lightOffset, const glm::mat4& model, int& stateFlags) const;
    // Writes an instance's own light into the frame's bone buffer as one matrix (columns: towards, direct, ambient;
    // m2.frag's mapLight); returns its index or -1 if the buffer is full.
    std::int32_t writeLight(const gx::FrameContext& frame, const ModelLight& light);
    static bool batchShown(const Instance& inst, std::size_t i);
    static bool batchBlended(const Instance& inst, std::size_t i);
    void collectBlended(const Instance& inst, std::int32_t boneOffset, std::int32_t lightOffset, const Camera& camera,
                        const glm::dvec3& origin);
    void sortBlended();
    void advanceUnitAnimations(double dtMs);
    void updateParticles(const Instance& inst, std::int32_t boneOffset, const Camera& camera, std::uint64_t globalMs,
                         float dtSeconds);
    void updateRibbons(const Instance& inst, std::int32_t boneOffset, std::uint64_t globalMs, float dtSeconds);
    // Builds the particle and ribbon vertices of the visible instances, after their bones.
    void prepareEffects(const gx::FrameContext& frame, const Camera& camera);

    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    TextureCache& m_textures;
    const FrameUniforms& m_uniforms;
    vk::raii::PipelineLayout m_layout{nullptr};
    std::array<vk::raii::Pipeline, 3> m_pipelines{nullptr, nullptr, nullptr}; // opaque, alpha, additive
    vk::raii::Pipeline m_depthPipeline{nullptr}; // the zfill prepass: depth only (BlendedKey::depthOnly)
    std::unordered_map<std::string, std::unique_ptr<Model>> m_models; // nullptr = failed to load
    std::unordered_set<std::uint32_t> m_placedIds;
    // The camera-centred LightSkybox M2 (T-0110). Kept apart from m_instances: tile loads and remove() must
    // never touch it, and it is drawn in its own pass before the world. m_skyboxPath is the normalised key
    // that was loaded, so setSkybox only reloads when the LightSkybox.dbc row changes.
    std::optional<Instance> m_skybox;
    std::string m_skyboxPath;
    std::vector<Instance> m_instances;
    // The instances with a collision mesh, by its world sphere, for floorBelow and collisionTriangles.
    // Indices into m_instances, which add and remove shift, so they only mark it stale and the next
    // query rebuilds it (once per tile change, not per frame). Queries run on the main thread only.
    mutable SphereGrid m_collisionGrid;
    mutable bool m_collisionStale = true;
    mutable std::vector<std::uint32_t> m_collisionCandidates; // collisionTriangles' scratch
    void indexCollision() const;
    Residency<std::string> m_residency; // models' keys (Model::path), held by instances and units
    TileAssets* m_assets = nullptr;
    ResidentKeys* m_resident = nullptr;
    std::unordered_map<UnitId, Instance> m_units; // node-based: Visible keeps pointers into it
    struct Attached {
        UnitId parent{};
        std::uint32_t attachmentId{};
        std::optional<VehicleSeatPose> seat; // set for a passenger, unset for an item model
        bool hidePassenger = false;          // VehicleSeat.dbc flag 0x200
        float scale = 1.0f;                  // a rider's scale in its mount's frame (attachRider)
        std::uint64_t placedFrame = 0;       // the frame its transform was last set from the parent's bones
    };
    std::unordered_map<UnitId, Attached> m_attached;            // child -> where it hangs
    std::unordered_map<UnitId, std::vector<UnitId>> m_children; // parent -> children
    void placeChildren(UnitId parent, const Instance& parentInst);
    static constexpr std::uint32_t kNameAttachment = 0x12; // the client's name point (0x0071FEF0)
    std::optional<glm::dvec3> attachmentPoint(const Instance& inst, std::uint32_t attachmentId, bool posed) const;
    void setNamePoint(Instance& inst, bool posed) const;
    UnitId m_nextUnit = 1;
    std::uint64_t m_nextInstanceId = 1; // Instance::id: instances move inside m_instances

    vk::raii::DescriptorSetLayout m_boneLayout{nullptr};
    vk::raii::DescriptorPool m_bonePool{nullptr};
    std::vector<BoneFrame> m_boneFrames; // per frame in flight
    std::vector<Visible> m_visible;
    struct Blended {
        const Instance* instance = nullptr;
        std::int32_t boneOffset = -1;
        std::int32_t lightOffset = -1;
        detail::BlendedKey sort;
    };
    std::vector<Blended> m_blended;       // this frame's blended batches, back to front
    std::vector<glm::vec4> m_sortScratch; // an animated instance's sort points
    std::vector<glm::mat4> m_boneScratch;
    // This frame's M2 light sources, captured while their posed bones are still current in prepare(). The
    // matrices are kept flat so repeating a model costs one copy, not a new vector, and the scratch below is reused.
    struct LightSource {
        const Model* model;
        glm::dvec3 position;
        glm::mat3 rotationScale;
        AnimTime time;
        std::size_t boneOffset;
        std::size_t boneCount;
    };
    std::vector<LightSource> m_lightSources;
    std::vector<glm::mat4> m_lightBones;
    mutable std::vector<GxPointLight> m_lightScratch;
    // After a unit's visit: its bones from m_boneScratch when it is the tracked one (posed), else nothing kept.
    void keepTrackedPose(UnitId id, bool posed);
    UnitId m_tracked = 0;                      // setTrackedUnit
    std::vector<FiredUnitEvent> m_firedEvents; // advanceUnitAnimations
    std::vector<UnitLayerEnd> m_endedLayers;   // advanceUnitAnimations
    std::vector<glm::mat4> m_trackedBones;     // its bones as last drawn posed (empty: bind pose)
    std::uint32_t m_boneCursor = 0;
    std::uint64_t m_frameId = 0;
    double m_lastTime = -1.0; // frame.time of the previous prepare(), seconds
    bool m_boneOverflowLogged = false;
    std::unique_ptr<ParticleSystem> m_particles; // particle emitters of the visible instances
    std::unique_ptr<RibbonSystem> m_ribbons;     // ribbon emitters of the visible instances
    struct AnimReader;
    std::unique_ptr<AnimReader> m_animReader;     // last: its thread stops before what it uses goes
    const AnimationMap* m_animationMap = nullptr; // setAnimationMap
};

} // namespace ow::world
