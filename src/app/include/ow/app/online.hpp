#pragma once

// Glue between the game session (ow::client) and the rendered world (ow::world): which map to
// load, what our character looks like, and keeping a world unit for every unit and player the
// object manager knows about.

#include "ow/app/aura_fades.hpp"
#include "ow/app/look.hpp"
#include "ow/app/mount_rig.hpp"
#include "ow/app/online_helpers.hpp"
#include "ow/app/spell_visuals.hpp"
#include "ow/client/movement_sender.hpp"
#include "ow/client/session.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/net/combat.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/world/character.hpp"
#include "ow/world/player.hpp"
#include "ow/world/transport_motion.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>

#include <glm/gtc/quaternion.hpp>

namespace ow::db {
class Database;
}
namespace ow::world {
class World;
}

namespace ow::app {

class Spellbook;

class Scene;

// Spawns, moves, animates and removes a world unit or movable WMO for every unit, player and gameobject
// in the object manager (everything but `self`, which the player controller draws). Units and players are
// characters or creatures; gameobjects are M2 models (GameObjectDisplayInfo) or moving WMOs (transports)
// placed by their packed rotation or transport motion.
class ObjectPresenter {
public:
    explicit ObjectPresenter(const db::Database& db) : m_db(&db), m_catalog(db), m_looks(db), m_spells(m_catalog) {
        m_spells.setWeaponHands(
            [this](std::uint64_t guid, std::uint32_t behavior) { return kitSheathe(guid, behavior); });
        m_spells.setMounted([this](std::uint64_t guid) { return mounted(guid); });
        m_spells.setTimedFade(
            [this](std::uint64_t guid, float factor, std::int32_t fadeMs, std::int32_t holdMs, std::int32_t backMs,
                   std::uint32_t now) { m_fades.timedFade(guid, factor, fadeMs, holdMs, backMs, now); });
    }
    // `attacks` says what each unit is attacking (client::AttackTargets), so the ones swinging at
    // something animate their swings; the server never sends those animations.
    void sync(const object::ObjectManager& objects, world::World& world, std::uint64_t self, std::uint32_t now,
              const client::AttackTargets& attacks = {}, client::Session* session = nullptr);
    // The world was recreated (map change): every unit id is gone.
    void clear() {
        m_shown.clear();
        m_spells.clear();
        m_kitSheathe.clear();
        m_fades.clear();
        m_selfTint = {};
        m_selfEmote.reset();
        m_self = {};
    }
    // Our own model follows our update fields as another unit's does (T-0474): the client's UNIT_FIELD_DISPLAYID
    // callback (0x00716860) rebuilds the unit's model (0x0073E410), so a shapeshift or a morph draws its creature
    // display, and a change of visible items dresses the character again. `built` is the look the scene's unit was
    // made from (Scene::builtLook). A new look's model loads on the worker; its unit comes back from here once it is
    // in, for Scene::replacePlayerUnit (the old model is drawn until then).
    struct SelfModel {
        std::uint32_t unit = 0;
        float scale = 1.0f;
        world::UnitShape collision;
    };
    std::optional<SelfModel> syncSelf(const object::Object& self, world::World& world, const Look& built);
    // {main hand, off hand} for our own unit, from its visible items (the item cache through `session`,
    // else Item.dbc) and the weapon rules of 0x00755130. Creatures keep the model-only fallback (T-0459).
    [[nodiscard]] std::pair<std::uint16_t, std::uint16_t> playerSwingAnimations(const object::Object& self,
                                                                                const world::World& world,
                                                                                std::uint32_t unit,
                                                                                client::Session& session) const;
    // SMSG_EMOTE (T-0301): each unit the client would let emote (emoteAnimation) plays the emote's animation once,
    // while it stands; moving, a swing or a spell's animation ends it. Ours goes to the controller through
    // selfEmote. Call after sync, so the units are there.
    void startEmotes(std::span<const net::Emote> emotes, const client::Session& session,
                     const world::PlayerController& player, const world::World& world, std::uint32_t playerUnit);
    // Our own emote's animation for the controller this frame; nullopt once it played out or something else
    // replaced it. `finished`: World::unitAnimationFinished for our unit.
    std::optional<std::uint16_t> selfEmote(const world::PlayerController& player, bool finished);
    // The spells' kits and animations on the units shown here (and on our own; publishPlayer).
    SpellVisuals& spells() { return m_spells; }
    DbVisualCatalog& visualCatalog() { return m_catalog; }
    // Each unit's model alpha (AuraFades: the display's opacity and its auras' state kits), ours included. Call after
    // sync, so the units are there.
    // `cameraFade`: the camera's fade of our own unit (world::PlayerController::cameraFade, T-0420).
    void fadeUnits(const client::Session& session, world::World& world, std::uint32_t playerUnit,
                   std::uint8_t cameraFade = 255);
    std::size_t count() const { return m_shown.size(); }
    // A transport gameobject drawn as a movable WMO, as sync last placed it: the frame its passengers live in (the
    // client's GO+0x1A8 matrix, Transport_GetMatrix 0x0074B430) and its own time, which our movement packets carry
    // while we ride it (the type handler's slot +0xA4: FUN_007F7810 for a ship, the time modulo its period;
    // TransportAnimation_LocalTime for an elevator).
    struct TransportFrame {
        glm::dvec3 position{0.0};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        std::uint32_t time = 0;
        std::uint32_t wmo = 0; // World::addMovableWmo's id
    };
    [[nodiscard]] std::optional<TransportFrame> transportFrame(std::uint64_t guid) const;
    // The GUID of the gameobject a movable WMO draws (CollisionTriangle::owner); 0 for none.
    [[nodiscard]] std::uint64_t movableWmoOwner(std::uint32_t wmo) const;
    // The world unit drawing `guid`; 0 when it has none.
    std::uint32_t unitOf(std::uint64_t guid) const {
        const auto it = m_shown.find(guid);
        return it == m_shown.end() ? 0 : it->second.unit;
    }
    // Our own world unit, which the scene draws (not in this presenter): for our name (Hud).
    void setSelfUnit(std::uint32_t unit) { m_selfUnit = unit; }
    [[nodiscard]] std::uint32_t selfUnit() const { return m_selfUnit; }

private:
    std::uint32_t m_selfUnit = 0; // setSelfUnit
    struct TransportNone {};
    // The alpha given to a world unit, so it is set again only when it or the unit changes.
    struct Tint {
        std::uint32_t unit = 0;
        float alpha = 1.0f;
        glm::vec3 color{1.0f};
    };
    // CGUnit_C's stored sheath state (+0x2D7), which the weapon refresh reads instead of the field (0x0072DBC0).
    struct UnitSheath {
        std::uint32_t bytes2 = 0;       // UNIT_FIELD_BYTES_2 last seen: its callback 0x00737AA0 fires on a change
        std::uint8_t state = 1;         // +0x2D7
        std::uint8_t offHand = 1;       // the state slot 1 was last refreshed at (0x0072DBC0 -> 0x00715D00)
        std::uint32_t offHandEntry = 0; // ... and the off-hand item entry it refreshed
        // driveSheath: the swings and animation starts already acted on (primed when the model is first driven).
        bool primed = false;
        std::uint32_t swings = 0;
        std::uint32_t animationStarts = 0;
    };
    struct Shown {
        std::uint32_t unit = 0;   // 0: nothing drawn (no look, the model loading, or failed until the look changes)
        std::uint32_t ticket = 0; // World::requestUnit while the model loads; 0 once it is added (or none)
        std::uint32_t wmo = 0;    // Look::Kind::Wmo: World::addMovableWmo's id (0: not placed yet)
        bool wmoFailed = false;   // ... and it failed to load
        Look look;
        std::uint32_t valuesVersion = 0; // the object's update fields `look` was read from
        float lookScale = 1.0f;
        std::uint16_t animation = 0xFFFF;
        std::uint8_t animationTier = 0;           // UNIT_FIELD_BYTES_1 byte 3 last given to the renderer (T-0529)
        std::uint8_t state = 0xFF;                // gameobjects: the last GAMEOBJECT_BYTES_1 state
        std::uint32_t transitionEnd = 0;          // gameobjects: when the open/close one-shot ends (our clock)
        std::uint32_t nextSwing = 0;              // units: when this unit's next attack animation starts
        std::uint32_t swingEnd = 0;               // ... and when the one that started plays out
        std::uint16_t swing = 0;                  // ... and which one it is
        std::array<std::uint16_t, 2> swingAnim{}; // {main hand, off hand} from the equipment (T-0459)
        std::optional<std::uint16_t> emote;       // units: the emote's one-shot (startEmotes)
        bool seen = false;
        world::StandAnimator stand;   // units: sitting, sleeping, kneeling (T-0166)
        world::UnitModelYaw modelYaw; // units: the yaw the model is drawn at, lagging the facing
        std::uint32_t modelMs = 0;    // ... and when it was last updated (our clock)
        Tint tint;                    // units: the alpha last given to World::setUnitTint
        // A transport's motion (transportPose), built once: monostate until then, TransportNone when it has none.
        std::variant<std::monostate, TransportNone, world::TransportPath, world::TransportAnimation> transport;
        std::optional<std::pair<glm::dvec3, glm::quat>> transportPose; // type 15: its last pose on our map
        std::uint32_t transportOwnTime = 0; // transportPose: the time TransportFrame::time says
        // type 15 with data8 (stoppable): the GO state last seen, and the time its last pose on our map used
        // (handler +0x30) for the state-change slot.
        bool shipStoppable = false;
        std::uint8_t shipState = 0xFF;
        std::uint32_t shipLastTime = 0;
        std::optional<TransportFrame> frame; // a transport's movable WMO, as last placed
        // T-0461: the seat this unit was last attached to; the ids make a look change reattach.
        std::optional<std::pair<std::uint64_t, std::uint8_t>> vehicleSeatKey;
        std::uint32_t vehicleSeatPassenger = 0;
        std::uint32_t vehicleSeatParent = 0;
        std::uint16_t vehicleSeatAnimation = 0xFFFF;
        MountRig mount;    // units: the mount it rides (T-0517), kept over a change of its own look
        UnitSheath sheath; // units: applySheath
    };
    void fadeUnit(const object::Object& o, const object::ObjectManager& objects, std::uint32_t unit, Tint& tint,
                  world::World& world, std::uint32_t now);
    struct Pose {
        glm::dvec3 position{};
        glm::quat rotation{};
        float scale = 1.0f;
        std::uint16_t animation = 0;
        bool loop = true;
        float spineTwist = 0.0f, headTwist = 0.0f; // units: World::setUnitKeyBoneTwist
        float spinePitch = 0.0f;                   // a vehicle's bone 4 pitch (UnitModelYaw::Result::spinePitch)
    };
    Pose unitPose(const object::Object& o, Shown& shown, const world::World& world, std::uint32_t now, bool attacking,
                  std::optional<bool> offhand) const;
    // The attack animation a swinging unit plays this frame; false when it is between swings. `offhand`
    // is hitInfo & 0x4 from its last state update, or nullopt before one (then the hands alternate).
    static bool swing(Pose& pose, const object::Object& o, Shown& shown, std::uint32_t now, bool attacking,
                      std::optional<bool> offhand);
    // The object's look changed (or it is new): drops what was drawn and asks for the new look's model.
    static void relook(const object::Object& o, Shown& shown, Look look, world::World& world);
    // sync()'s parts: one object; its model once the worker loaded it (false: not yet); a transport's WMO; a
    // unit's or game object's model placed and animated; the ones no longer there removed.
    void syncObject(const object::Object& o, world::World& world, std::uint32_t now, bool attacked,
                    std::optional<bool> offhand);
    static bool takeLoadedModel(Shown& shown, world::World& world);
    static void placeWmo(Shown& shown, const Pose& pose, world::World& world);
    static void placeModel(const object::Object& o, Shown& shown, const Pose& pose, world::World& world,
                           std::uint32_t now);
    // T-0461: a unit whose movement named a vehicle hangs on that vehicle's drawn unit.
    void placeVehicleSeat(const object::Object& o, Shown& shown, world::World& world);
    void forgetUnseen(world::World& world);
    Pose gameObjectPose(const object::Object& o, Shown& shown, std::uint32_t now) const;
    // A transport gameobject (types 11 and 15): `pose` (its own position and rotation) moved to where the client
    // puts it at `now`. False for any other gameobject, or a transport whose motion is not known (yet).
    bool transportPose(const object::Object& o, Shown& shown, std::uint32_t now, Pose& pose) const;
    // transportPose's two kinds, at the transport's own time: type 11 (TransportAnimation) and type 15 (TransportPath).
    bool elevatorPose(const object::Object& o, Shown& shown, std::uint32_t time, Pose& pose) const;
    bool shipPose(const object::Object& o, Shown& shown, std::uint32_t time, Pose& pose) const;
    // The stoppable ship's per-frame steps (MoTransport_Update and the state-change slot) before its pose.
    static void stopShip(const object::Object& o, Shown& shown, world::TransportPath& path, std::uint32_t time);
    // A type-15's path from its gameobject record; nullopt (logged) when the record can't make one.
    std::optional<world::TransportPath> shipPath(const object::Object& o, const net::GameObjectStats& stats) const;

    struct SelfEmote {
        std::uint16_t animation = 0;
        bool handed = false; // the controller had it for a frame
    };

    // A kit's weapon effect (orig: 0x0073A6C0): false when the unit's model takes none (CreatureModelData flag 0x10);
    // else it puts the weapons away (CGUnit_C_SetSheathState(0, 1, 0) 0x00736D30) on the next sync, with the override
    // of the animation the unit played when the kit came (`behavior`).
    bool kitSheathe(std::uint64_t guid, std::uint32_t behavior);
    // The unit's stored sheath state onto `look` (a character's weapons read it): `first` copies the field
    // (0x0073F660); a UNIT_FIELD_BYTES_2 change (0x00737AA0) and a kit's sheathe store a new state through
    // setSheathState; a new off-hand item refreshes slot 1. `behavior` is the BehaviorID the unit's model plays.
    // `activePlayer`: our own unit, whose kit sheathe is sent to the server (0x00736D30 fromServer 0).
    void applySheath(const object::Object& o, UnitSheath& sheath, bool first, Look& look, std::uint32_t behavior,
                     bool activePlayer);
    // orig: CGUnit_C_SetSheathState 0x00736D30's stored state: `state` passed through Unit_AdjustSheathForAnim
    // 0x00715D00 while CGUnit_C_SheathAnimOverride 0x00721ED0 holds; a new state refreshes the off hand.
    // The unit's own actions that store a sheath state, once its model is loaded: a melee swing of the unit
    // (NetClient_HandleCombat 0x00756800 on SMSG_ATTACKERSTATEUPDATE, and for us SendAttackSwing 0x006E2610) stores 1
    // when the state is not 1; each animation start runs FUN_00738180 (the last call of CGUnit_C_PlayAnimation
    // 0x007385C0). Our own changes go to the server (0x00736D30 with fromServer 0: CMSG_SETSHEATHED). A changed state
    // swaps the held items on `unit` (World::setUnitAttachments) instead of rebuilding the model.
    void driveSheath(const object::Object& o, UnitSheath& sheath, Look& look, std::uint32_t unit, world::World& world,
                     bool activePlayer);
    // The stored state onto `look` (sheathState and the off hand's when it differs).
    [[nodiscard]] bool mounted(std::uint64_t guid) const; // UNIT_FIELD_MOUNTDISPLAYID set
    [[nodiscard]] std::optional<std::uint8_t> sheathAfterPlay(const object::Object& o,
                                                              const world::World::UnitAnimationStart& start,
                                                              std::uint8_t stored, bool activePlayer) const;
    // Builds our model for m_self.look (dropping one still loading).
    void requestSelfModel(world::World& world);
    // Swaps the unit's held items for the look's (World::setUnitAttachments); nothing for unit 0.
    static void reattach(std::uint32_t unit, const Look& look, world::World& world);
    // Reads the object's look from its fields again (after they changed, or a kit sheathe) and applies it.
    void updateLook(const object::Object& o, Shown& shown, bool inserted, bool isUnit, world::World& world);
    static void lookSheath(const UnitSheath& sheath, Look& look);
    static void setSheathState(UnitSheath& sheath, std::uint8_t state, const world::Equipment& equipment,
                               std::uint32_t behavior);

    const db::Database* m_db; // never null
    client::Session* m_session =
        nullptr; // during sync(): transports ask it for their gameobject records, players for their items
    // Declaration order matters: m_spells holds a reference to the catalog, so the catalog comes first
    // (and is destroyed last).
    DbVisualCatalog m_catalog;
    LookResolver m_looks;
    SpellVisuals m_spells;
    AuraFades m_fades;
    Tint m_selfTint;
    std::uint8_t m_selfCameraFade = 255;              // the last camera fade of our unit, for the log
    std::unordered_map<std::uint64_t, Shown> m_shown; // by GUID
    std::optional<SelfEmote> m_selfEmote;
    // asked by kitSheathe, applied at the sync (applySheath): guid -> the BehaviorID its model played then
    std::unordered_map<std::uint64_t, std::uint32_t> m_kitSheathe;
    // syncSelf's: the look our unit has (or is loading), from which update fields, and the model being loaded.
    struct SelfLook {
        bool known = false; // `look` is set: the scene's built look until our fields were first read
        Look look;
        std::uint32_t valuesVersion = 0;
        std::uint32_t ticket = 0; // World::requestUnit while the new look's model loads
        float scale = 1.0f;       // ... and the resolved look's scale and collision size
        world::UnitShape collision;
        UnitSheath sheath; // applySheath
    };
    SelfLook m_self;
};

// The session's part of a frame, before the player moves: handles what the server sent since the
// last frame, applies teleports and map changes (reloading the scene, then acknowledging the
// worldport), and the speeds and root imposed on our mover. Fails when the connection is gone or
// a new map cannot be loaded.
std::expected<void, std::string> applyServer(client::Session& session, Scene& scene, ObjectPresenter& objects,
                                             const db::Database& db, const world::Camera& camera);

// ...and after it moved: sends our movement and shows everyone else. `book` (null without one) finds the
// spells of our auras, for the screen effect an aura gives (playerScreenEffect).
// `camera`: this frame's, whose eye weighs the spell kits' camera shakes for the next frame.
void publishPlayer(client::Session& session, Scene& scene, ObjectPresenter& objects, const Spellbook* book,
                   const world::Camera& camera);

// Debug status line (objects, packets, other players' estimated positions).
void logOnlineStatus(const client::Session& session, const ObjectPresenter& objects);

} // namespace ow::app
