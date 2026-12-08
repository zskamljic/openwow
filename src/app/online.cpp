#include "ow/app/online.hpp"
#include "ow/app/online_helpers.hpp"
#include "ow/app/scene.hpp"
#include "ow/app/screen_effect.hpp"
#include "ow/app/spellbook.hpp"
#include "ow/app/vehicle_seats.hpp"
#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"
#include "ow/world/player.hpp"
#include "ow/world/world.hpp"

#include <cmath>
#include <numbers>
#include <vector>

namespace ow::app {

namespace {

// What emoteAnimation looks at on a unit. `swimming` is ours from the controller; nullopt reads the unit's movement.
EmoteUnit emoteUnit(const object::Object& o, std::optional<bool> swimming, bool attacking, std::uint16_t current) {
    namespace uf = net::uf;
    const auto& movement = o.movement();
    return EmoteUnit{
        .standState = o.byte(uf::UNIT_FIELD_BYTES_1, 0),
        .swimming = swimming.value_or(movement && (movement->flags & net::movement_flag::Swimming) != 0),
        .channelSpell = o.u32(uf::UNIT_CHANNEL_SPELL),
        .unitFlags = o.u32(uf::UNIT_FIELD_FLAGS),
        .attacking = attacking,
        .current = current,
    };
}

} // namespace

namespace {

// GAMEOBJECT_DYNAMIC's low u16: a stoppable transport halts at once (MoTransport_Update @ 0x007100D0).
constexpr std::uint32_t kGoDynamicStopped = 0x10;

// On a spline: no flags to go by, so the speed of the path says walk or run.
template <typename Estimate> auto splineAnimation(const Estimate& e) {
    if (e.backward) {
        return world::anim::kWalkBackwards;
    }
    return e.walking ? world::anim::kWalk : world::anim::kRun;
}

// A unit already sitting when it appears is not a change (T-0180).
template <typename Shown> void logStandState(std::uint64_t guid, const Shown& shown, std::uint8_t standState) {
    if (!shown.stand.known() && standState != 0) {
        log::debug("unit {:#x}: stand state {} (first seen)", guid, standState);
    } else if (shown.stand.known() && standState != shown.stand.state()) {
        log::debug("unit {:#x}: stand state {} -> {}", guid, shown.stand.state(), standState);
    }
}

// The unit's pitch, CMovement +0x24 (vtable +0x14C), from its last MovementInfo; 0 when that carried none.
float unitPitch(const object::Object& o) { return o.movement() ? o.movement()->pitch.value_or(0.0f) : 0.0f; }

// SMSG_WEATHER's intensity is what the original feeds to DayNight_UpdateLight: 0x007F3920 multiplies it by
// _kSkyShapeB (4.0) into *0x00D38B88 and clamps it to 1. Clear weather has no packet. The rain packet here
// carries 0.333..., which the original turns into a full fade.
float weatherIntensity(const client::Session& session) {
    const auto& weather = session.worldStateInfo().weather;
    return weather ? weather->intensity * 4.0f : 0.0f;
}

// orig: the chooser's fallback 0x0071E340: SwimIdle, StealthStand, Hover or Stand. A passenger seated with a ride
// animation keeps it (`seatAnimation`, placeVehicleSeat's); a JumpEnd or a Settle keeps playing: the animation last
// set (`shown`) stays, so the model is not asked again.
std::uint16_t idleAnimation(std::uint16_t seatAnimation, std::uint16_t shown, std::uint32_t flags,
                            const world::MotionState& motion, std::uint32_t behavior) {
    constexpr std::uint16_t kNone = 0xFFFF;
    if (seatAnimation != kNone) {
        return seatAnimation;
    }
    if (const auto chosen = world::idleAnimation(flags, motion, behavior)) {
        return *chosen;
    }
    return shown != kNone ? shown : world::anim::kStand;
}

} // namespace

ObjectPresenter::Pose ObjectPresenter::unitPose(const object::Object& o, Shown& shown, const world::World& world,
                                                std::uint32_t now, bool attacking, std::optional<bool> offhand) const {
    namespace uf = net::uf;
    const auto e = o.estimate(now);
    Pose pose;
    pose.position = glm::dvec3(e.position.x, e.position.y, e.position.z);
    // Keep walking units on the ground we draw: server heights come from its own collision and dead
    // reckoning doesn't follow slopes. Flying units are far from any surface.
    if (const auto ground = world.groundHeight(pose.position, 2.0);
        ground && std::abs(*ground - pose.position.z) < 2.0) {
        pose.position.z = *ground;
    }
    // The model's yaw lags the facing and turns towards a strafe; the spine and head keep to the facing.
    const auto standState = o.byte(uf::UNIT_FIELD_BYTES_1, 0);
    // Its vehicle kit's Vehicle.dbc row (SMSG_PLAYER_VEHICLE_DATA, or the create block's vehicle id).
    const auto vehicle = m_session != nullptr ? vehicleFlags(*m_db, m_session->vehicleIdOf(o.guid())) : std::nullopt;
    const float dt = shown.modelMs == 0 ? 0.0f : static_cast<float>(now - shown.modelMs) / 1000.0f;
    shown.modelMs = std::max(now, 1u);
    const auto model = shown.modelYaw.update({
        .facing = e.orientation,
        .flags = e.flags,
        .dt = dt,
        .nowMs = now,
        .turnRate = o.speeds().turnRate,
        .alive = !object::isDead(o),
        .hasSpine = world.unitHasKeyBone(shown.unit, world::kKeyBoneSpineLow),
        .hasHead = world.unitHasKeyBone(shown.unit, world::kKeyBoneHead),
        .mounted = shown.mount.display() != 0,
        .standing = standState == world::stand::kStand,
        .vehicleFlags = vehicle.value_or(0),
        // openwow places a passenger on its seat at once: no boarding states (+0xF60 +0x14 2 and 5).
        .boarding = false,
        .pitch = unitPitch(o),
    });
    pose.rotation = glm::angleAxis(model.yaw, glm::vec3(0.0f, 0.0f, 1.0f));
    pose.spineTwist = model.spineTwist;
    pose.headTwist = model.headTwist;
    pose.spinePitch = model.spinePitch;
    const auto speed = (e.flags & world::moveFlag::kWalking) != 0 ? o.speeds().walk : o.speeds().run;
    // Stealth's creep flag (UNIT_FIELD_BYTES_1 byte 2 & 0x02) and the animation the model plays (T-0396). A unit on
    // a server spline has no movement flags here, so the spline's own flags are not read for it.
    const auto spell = m_spells.animationOf(o.guid(), now);
    world::MotionState motion;
    motion.creeping = object::isCreeping(o);
    if (vehicle) {
        motion.vehicle = world::VehicleKitState{.flags = *vehicle, .seatAnimation = false};
    }
    motion.spellKit = spell.has_value(); // a precast kit's or a cast kit's animation (+0xA38 0x400, +0xFA4)
    const auto behavior = world.unitAnimationBehavior(shown.unit);
    const auto turning = world::turnAnimation(e.flags, model.turn, motion, behavior);
    const auto chooseAnimation = [&] {
        if (object::isDead(o)) { // Feign Death too: the client shows it as death
            pose.animation = world::anim::kDeath;
            pose.loop = false;
        } else if (spell && !e.moving && !attacking) {
            // A spell's animation (the precast loop, the cast one-shot); moving and swinging win.
            pose.animation = spell->first;
            pose.loop = spell->second;
        } else if (swing(pose, o, shown, now, attacking, offhand)) {
            // the swing animation is one-shot and keeps the last frame until the next one
        } else if (const auto moving = world::moveAnimation(e.flags, speed, o.speeds().walk, motion);
                   e.moving && moving) {
            pose.animation = *moving; // by its flags (the client's choice, as for our player)
        } else if (e.moving) {
            pose.animation = splineAnimation(e);
        } else if (shown.emote && (shown.animation != *shown.emote || !world.unitAnimationFinished(shown.unit))) {
            // SMSG_EMOTE's one-shot (startEmotes) until it plays out
            pose.animation = *shown.emote;
            pose.loop = false;
        } else if (turning && standState == world::stand::kStand) {
            pose.animation = *turning; // turning in place: the shuffle
        }
    };
    chooseAnimation();
    if (shown.emote && pose.animation != *shown.emote) {
        shown.emote.reset(); // played out, or something else won
    }
    // Nothing else chose an animation: the stand state's (sitting, sleeping, kneeling, a chair). The
    // animator sees every frame, so it notices a change even while the unit is busy.
    const bool idle = pose.animation == world::anim::kStand;
    logStandState(o.guid(), shown, standState);
    if (const auto seated = shown.stand.update(standState, idle, world.unitAnimationFinished(shown.unit))) {
        pose.animation = seated->animation;
        pose.loop = seated->loop;
    } else if (idle && !object::isDead(o)) {
        pose.animation = idleAnimation(shown.vehicleSeatAnimation, shown.animation, e.flags, motion, behavior);
    }
    return pose;
}

// A unit that is swinging at something plays its attack animations on its own clock, one per attack
// time (UNIT_FIELD_BASEATTACKTIME, ms), as the client does: the packets never carry them. Which of
// the pair it plays is hitInfo & 0x4 of its last state update; before the first one, the hands
// alternate. A swing plays for at most half the interval and at least kMinSwingMs, so the unit
// stands in between instead of jittering.
bool ObjectPresenter::swing(Pose& pose, const object::Object& o, Shown& shown, std::uint32_t now, bool attacking,
                            std::optional<bool> offhand) {
    namespace uf = net::uf;
    constexpr std::uint32_t kMinAttackMs = 500;
    constexpr std::uint32_t kMaxAttackMs = 10000;
    constexpr std::uint32_t kMinSwingMs = 300;
    if (!attacking) {
        shown.nextSwing = shown.swingEnd = 0;
        return false;
    }
    if (shown.nextSwing == 0) {
        shown.nextSwing = std::max(now, 1u); // the first swing comes at once
    }
    if (now >= shown.nextSwing) {
        const auto attackMs = std::clamp(o.u32(uf::UNIT_FIELD_BASEATTACKTIME), kMinAttackMs, kMaxAttackMs);
        const bool swingOffhand = offhand.value_or(shown.swing == shown.swingAnim[0]);
        shown.swing = shown.swingAnim[swingOffhand ? 1 : 0]; // {0, 0} when the model has no swing
        shown.nextSwing = now + attackMs;
        shown.swingEnd = now + std::max(attackMs / 2, kMinSwingMs);
    }
    if (now >= shown.swingEnd || shown.swing == 0) {
        return false; // between swings, or no swing at all
    }
    pose.animation = shown.swing;
    pose.loop = false; // a one-shot: it holds its last frame until the next swing
    return true;
}

std::optional<ObjectPresenter::TransportFrame> ObjectPresenter::transportFrame(std::uint64_t guid) const {
    const auto it = m_shown.find(guid);
    return it == m_shown.end() ? std::nullopt : it->second.frame;
}

std::uint64_t ObjectPresenter::movableWmoOwner(std::uint32_t wmo) const {
    if (wmo == 0) {
        return 0;
    }
    const auto it = std::ranges::find_if(m_shown, [&](const auto& entry) { return entry.second.wmo == wmo; });
    return it == m_shown.end() ? 0 : it->first;
}

bool ObjectPresenter::transportPose(const object::Object& o, Shown& shown, std::uint32_t now, Pose& pose) const {
    namespace uf = net::uf;
    const auto type = o.byte(uf::GAMEOBJECT_BYTES_1, 1);
    // Both handlers place the gameobject at GO+0x200 + now: the create block's transport time, run on by our clock.
    if (type == uf::kGoTypeTransport) {
        return elevatorPose(o, shown, o.transportTime(now), pose);
    }
    if (type == uf::kGoTypeMoTransport) {
        return shipPose(o, shown, o.transportTime(now), pose);
    }
    return false;
}

bool ObjectPresenter::elevatorPose(const object::Object& o, Shown& shown, std::uint32_t time, Pose& pose) const {
    namespace uf = net::uf;
    // orig: Transport_Place @ 0x007139E0 (docs/re/transports.md): the position plus the animation's offset; the
    // rotation keys' rotation, or the gameobject's own (`pose` as it comes in) with fewer than two keys.
    // Not done: the 250 ms step back for passengers.
    const auto state = o.byte(uf::GAMEOBJECT_BYTES_1, 0);
    const auto level = o.u32(uf::GAMEOBJECT_LEVEL);
    // GAMEOBJECT_DYNAMIC is one TWO_SHORT field; the high one is the server's progress through the leg.
    const auto progress = static_cast<std::uint16_t>(o.u32(uf::GAMEOBJECT_DYNAMIC) >> 16);
    if (std::holds_alternative<std::monostate>(shown.transport)) {
        const auto entry = o.u32(uf::OBJECT_FIELD_ENTRY);
        const auto tables = m_db->tables<db::schema::TransportAnimation, db::schema::TransportRotation>();
        if (!tables) {
            log::warn("transport {:#x}: {}", o.guid(), tables.error());
            shown.transport = TransportNone{};
            return false;
        }
        shown.transport = world::transportAnimation(std::get<0>(*tables), std::get<1>(*tables), entry);
        // orig: Transport_Init @ 0x00711F20 starts the stop's clock at creation, from the create block's
        // state, level and progress.
        std::get<world::TransportAnimation>(shown.transport).initStop(time, state, level, progress);
        log::debug("transport {:#x} (entry {}): animation, period {} ms, level {}", o.guid(), entry,
                   std::get<world::TransportAnimation>(shown.transport).period(), level);
    }
    auto* anim = std::get_if<world::TransportAnimation>(&shown.transport);
    if (anim == nullptr || anim->period() == 0) {
        return false; // no keys: an ordinary gameobject
    }
    const glm::quat parent(o.f32(uf::GAMEOBJECT_PARENTROTATION + 3), o.f32(uf::GAMEOBJECT_PARENTROTATION),
                           o.f32(uf::GAMEOBJECT_PARENTROTATION + 1), o.f32(uf::GAMEOBJECT_PARENTROTATION + 2));
    // Both read the current GO state: the pose (TransportAnimation_Pose @ 0x007106D0) and the frame's
    // time (Transport_LocalTime @ 0x00713990, slot +0xA4). poseTime applies state changes first.
    const auto local = anim->poseTime(time, state, level);
    shown.transportOwnTime = anim->loopTime(time, state, level);
    const auto at = anim->at(local, parent);
    pose.position += glm::dvec3(at.offset);
    if (at.rotation) {
        pose.rotation = *at.rotation;
    }
    pose.animation = static_cast<std::uint16_t>(at.sequence);
    return true;
}

std::optional<world::TransportPath> ObjectPresenter::shipPath(const object::Object& o,
                                                              const net::GameObjectStats& stats) const {
    namespace uf = net::uf;
    const auto entry = o.u32(uf::OBJECT_FIELD_ENTRY);
    const auto taxiNodes = m_db->table<db::schema::TaxiPathNode>();
    if (!taxiNodes) {
        log::warn("transport {:#x}: {}", o.guid(), taxiNodes.error());
        return std::nullopt;
    }
    const auto nodes = world::transportPathNodes(taxiNodes->get(), stats.data[0]);
    if (nodes.empty()) {
        log::warn("transport {:#x} (entry {}): no TaxiPath {}", o.guid(), entry, stats.data[0]);
        return std::nullopt;
    }
    const auto speed = static_cast<float>(static_cast<std::int32_t>(stats.data[1]));
    const auto acceleration = static_cast<float>(static_cast<std::int32_t>(stats.data[2]));
    // The client divides by both; a zero gives it infinite leg times, which converted to ms are undefined here, so
    // such a transport stays where it was created.
    if (!(speed > 0.0f) || !(acceleration > 0.0f)) {
        log::warn("transport {:#x} (entry {}): speed {} acceleration {}", o.guid(), entry, speed, acceleration);
        return std::nullopt;
    }
    world::TransportPath path(nodes, speed, acceleration);
    path.setPeriod(o.u32(uf::GAMEOBJECT_LEVEL));
    // data5: the TransportPhysics row the ship rocks by (0 or a missing id: none).
    if (stats.data[5] != 0) {
        if (const auto physics = m_db->table<db::schema::TransportPhysics>()) {
            path.setPhysics(world::transportPhysics(physics->get(), stats.data[5]));
        } else {
            log::warn("transport {:#x}: {}", o.guid(), physics.error());
        }
    }
    log::debug("transport {:#x} (entry {}): TaxiPath {}, {} segments, period {} ms", o.guid(), entry, stats.data[0],
               path.segments().size(), path.period());
    return path;
}

bool ObjectPresenter::shipPose(const object::Object& o, Shown& shown, std::uint32_t time, Pose& pose) const {
    // orig: MoTransport_Setup @ 0x00711B50: the path from the gameobject's record (data0 the TaxiPath, data1 the
    // speed, data2 the acceleration, read as integers and converted), its period GAMEOBJECT_LEVEL. The record is the
    // GameObjectStats the client caches (GO+0x1A4); Session asks for it when the transport is created.
    if (std::holds_alternative<std::monostate>(shown.transport)) {
        if (m_session == nullptr) {
            return false;
        }
        const auto* stats = m_session->gameObjectStats(o.u32(net::uf::OBJECT_FIELD_ENTRY), o.guid());
        if (stats == nullptr) {
            return false; // not answered yet
        }
        auto path = stats->found ? shipPath(o, *stats) : std::nullopt;
        if (path) {
            shown.transport = std::move(*path);
            shown.shipStoppable = stats->data[8] != 0;
            shown.shipState = o.byte(net::uf::GAMEOBJECT_BYTES_1, 0);
        } else {
            shown.transport = TransportNone{};
        }
    }
    auto* path = std::get_if<world::TransportPath>(&shown.transport);
    if (path == nullptr) {
        return false;
    }
    if (shown.shipStoppable) {
        stopShip(o, shown, *path, time);
    }
    // orig: TransportPath_Evaluate @ 0x007F82B0 halts a transport asked to stop when it reaches the stop
    // (MoTransport_Place passes a window of 0).
    path->latchStop(time, 0);
    const auto at = path->at(time);
    if (!at) {
        return false;
    }
    // orig: TransportPath_LocalTime @ 0x007F7810 (slot +0xA4 through 0x00714240).
    shown.transportOwnTime = path->localTime(time);
    // orig: MoTransport_Place @ 0x007134A0: translate to the path's point, turn about x by the roll, y by the
    // pitch, z by the facing (Rx, Ry, Rz multiplied in that order onto the translation, row vectors). On another
    // map than ours nothing moves: the last pose stays.
    if (m_session != nullptr && at->map != m_session->mapId()) {
        if (!shown.transportPose) {
            return false;
        }
        pose.position = shown.transportPose->first;
        pose.rotation = shown.transportPose->second;
        return true;
    }
    pose.position = glm::dvec3(at->position);
    pose.rotation = glm::angleAxis(at->facing, glm::vec3(0.0f, 0.0f, 1.0f)) *
                    glm::angleAxis(at->pitch, glm::vec3(0.0f, 1.0f, 0.0f)) *
                    glm::angleAxis(at->roll, glm::vec3(1.0f, 0.0f, 0.0f));
    pose.animation = static_cast<std::uint16_t>(at->animation);
    shown.transportPose = {pose.position, pose.rotation};
    shown.shipLastTime = time;
    return true;
}

void ObjectPresenter::stopShip(const object::Object& o, Shown& shown, world::TransportPath& path, std::uint32_t time) {
    namespace uf = net::uf;
    const auto state = o.byte(uf::GAMEOBJECT_BYTES_1, 0);
    // orig: 0x007101C0, the type's state-change slot (+0x30, old and new state): a stop asked for in state 1
    // (ready), at the time the last pose used. Seen here at the next frame instead of in the values update.
    if (state != shown.shipState) {
        path.requestStop(shown.shipLastTime, state == 1);
        shown.shipState = state;
    }
    // orig: MoTransport_Update @ 0x007100D0: the server's progress (GAMEOBJECT_DYNAMIC's high u16 / 65535,
    // 0x00A339E0) sets where on the path the transport is; then the dynamic flag 0x10 halts it at once, else the
    // state asks it to halt at the next stop or to go on.
    const auto dynamic = o.u32(uf::GAMEOBJECT_DYNAMIC);
    path.followProgress(time, static_cast<float>(dynamic >> 16) * (1.0f / 65535.0f));
    if ((dynamic & kGoDynamicStopped) != 0) {
        path.stopNow(time);
    } else {
        path.requestStop(time, state == 1);
    }
}

ObjectPresenter::Pose ObjectPresenter::gameObjectPose(const object::Object& o, Shown& shown, std::uint32_t now) const {
    namespace uf = net::uf;
    Pose pose;
    const auto& p = o.position();
    pose.position = glm::dvec3(p.x, p.y, p.z);
    // The packed rotation (it can tilt); without one, the orientation float. The parent rotation
    // field is identity for ordinary gameobjects and repeats the rotation for elevators, so it is
    // not applied (unverified for objects on transports).
    if (const auto& q = o.rotation(); q && (q->x != 0 || q->y != 0 || q->z != 0)) {
        pose.rotation = glm::quat(q->w, q->x, q->y, q->z);
    } else {
        pose.rotation = glm::angleAxis(o.orientation(), glm::vec3(0.0f, 0.0f, 1.0f));
    }
    if (transportPose(o, shown, now, pose)) {
        return pose;
    }

    // State animations: the type handler's one-shot (Open/Close/Destroy) on a change, then the held
    // sequence. Models without them fall back to Stand (World::setUnitAnimation). The handler-state
    // mapping and ids are in goAnim; the client's choice is decompiled at 0x0070D690/0x0070D1E0.
    const auto state = o.byte(uf::GAMEOBJECT_BYTES_1, 0);
    if (shown.state != 0xFF && state != shown.state) {
        pose.animation = goAnim::animationId(goAnim::oneShot(state));
        pose.loop = false;
    } else if (now < shown.transitionEnd) {
        pose.animation = shown.animation;
        pose.loop = false;
    } else {
        pose.animation = goAnim::animationId(goAnim::held(state));
    }
    shown.state = state;
    return pose;
}

void ObjectPresenter::relook(const object::Object& o, Shown& shown, Look look, world::World& world) {
    if (shown.unit != 0) {
        world.removeUnit(shown.unit);
    }
    if (shown.ticket != 0) {
        world.cancelUnit(shown.ticket);
    }
    if (shown.wmo != 0) {
        world.removeMovableWmo(shown.wmo);
    }
    // The mount stays: only the rider's model is new (orig: the display callback 0x0073E410 rebuilds the unit's own
    // model, 0x00740450 is not called).
    const MountRig mount = shown.mount;
    const UnitSheath sheath = shown.sheath; // the unit's stored state (+0x2D7), not its model's
    shown = Shown{
        .look = std::move(look),
        .valuesVersion = o.valuesVersion(),
        .emote = {},
        .seen = true,
        .stand = {},
        .modelYaw = {},
        .modelMs = 0,
        .tint = Tint{.unit = 0, .alpha = 1.0f},
        .transport = {},
        .transportPose = std::nullopt,
        .transportOwnTime = 0,
        .frame = std::nullopt,
        .vehicleSeatKey = std::nullopt,
        .vehicleSeatPassenger = 0,
        .vehicleSeatParent = 0,
        .vehicleSeatAnimation = 0xFFFF,
        .mount = mount,
        .sheath = sheath,
    };
    shown.mount.riderChanged();
    // A WMO (a transport's) is placed by sync() once its first pose is known.
    if (shown.look.kind != Look::Kind::None && shown.look.kind != Look::Kind::Wmo) {
        if (auto resolved = LookResolver::resolve(shown.look, *world.characters())) {
            if (o.type() == net::ObjectTypeId::Corpse) {
                log::debug("corpse {:#x}: {}", o.guid(), resolved->model);
            }
            shown.lookScale = resolved->scale;
            resolved->mapEntity = o.type() == net::ObjectTypeId::GameObject; // orig: 0x00783500
            shown.ticket = world.requestUnit(std::move(*resolved));
        } else {
            log::debug("object {:#x}: {}", o.guid(), resolved.error());
        }
    }
}

bool ObjectPresenter::kitSheathe(std::uint64_t guid, std::uint32_t behavior) {
    // The model's CreatureModelData flag 0x10 (0x00717A20's row): only creature displays have it (3.3.5a: 39 models,
    // none a character's; DemonForm the one with flag 4 too, and it is drawn as a creature look).
    const auto shown = m_shown.find(guid);
    const Look* look = m_self.known ? &m_self.look : nullptr;
    if (shown != m_shown.end()) {
        look = &shown->second.look;
    }
    if (look != nullptr && look->kind == Look::Kind::Creature && (m_looks.modelFlags(look->displayId) & 0x10) != 0) {
        return false;
    }
    m_kitSheathe[guid] = behavior;
    return true;
}

void ObjectPresenter::setSheathState(UnitSheath& sheath, std::uint8_t state, const world::Equipment& equipment,
                                     std::uint32_t behavior) {
    // orig: 0x00736D30: the main hand is the visible-item record of slot 0 (vtable +0x12C).
    const bool mainHand = equipment.inventoryType(world::EquipmentSlot::MainHand) != 0;
    if (world::sheathAnimOverride(behavior, mainHand)) {
        const auto asked = state;
        state = world::adjustSheathForAnimation(state, equipment);
        log::debug("sheath: {} stored as {} during animation {}", asked, state, behavior);
    }
    // Stored only when it differs (and, not modelled, unless state 2 is refused by the unit's +8 bit 4 or its
    // shapeshift form's flag 8, or the vehicle's flag 0x10000000 refuses a local change). The refresh it starts
    // (0x00736B60 or the animated 0x00731F40) refreshes slot 1 through the same override, which gives the same state
    // (0x00715D00 is idempotent).
    if (state == sheath.state) {
        return;
    }
    sheath.state = state;
    sheath.offHand = state;
}

void ObjectPresenter::applySheath(const object::Object& o, UnitSheath& sheath, bool first, Look& look,
                                  std::uint32_t behavior, bool activePlayer) {
    const auto bytes2 = o.u32(net::uf::UNIT_FIELD_BYTES_2);
    const auto field = static_cast<std::uint8_t>(bytes2 & 0xFF);
    const auto offHandEntry = look.itemEntries[std::to_underlying(world::EquipmentSlot::OffHand)];
    const auto kit = m_kitSheathe.find(o.guid());
    if (first) {
        // orig: CGUnit_C_Ctor 0x0073F660 copies the field's byte 0 into +0x2D6/+0x2D7, with no override.
        sheath = {.bytes2 = bytes2, .state = field, .offHand = field, .offHandEntry = offHandEntry};
    } else if (bytes2 != sheath.bytes2) {
        // orig: CGUnit_C_OnSheathStateChanged 0x00737AA0 -> 0x00736D30(byte 0, animate, fromServer).
        sheath.bytes2 = bytes2;
        setSheathState(sheath, field, look.equipment, behavior);
    }
    if (kit != m_kitSheathe.end()) {
        const auto old = sheath.state;
        setSheathState(sheath, 0, look.equipment, kit->second); // orig: 0x0073A6C0 -> 0x00736D30(0, 1, 0)
        if (activePlayer && sheath.state != old && m_session != nullptr) {
            m_session->setSheathed(sheath.state); // fromServer 0: the active player tells the server
        }
        m_kitSheathe.erase(kit);
    }
    if (offHandEntry != sheath.offHandEntry) {
        // orig: Player_ApplyVisibleItem 0x006E08C0 -> Player_RefreshWeaponSlot 0x0072DBC0(1): the off hand alone,
        // through the override while it holds (the main hand and the ranged slot read +0x2D7 as it is).
        sheath.offHandEntry = offHandEntry;
        const bool mainHand = look.equipment.inventoryType(world::EquipmentSlot::MainHand) != 0;
        sheath.offHand = world::sheathAnimOverride(behavior, mainHand)
                             ? world::adjustSheathForAnimation(sheath.state, look.equipment)
                             : sheath.state;
    }
    lookSheath(sheath, look);
}

bool ObjectPresenter::mounted(std::uint64_t guid) const {
    const auto* o = m_session != nullptr ? m_session->objects().find(guid) : nullptr;
    return o != nullptr && o->u32(net::uf::UNIT_FIELD_MOUNTDISPLAYID) != 0;
}

void ObjectPresenter::lookSheath(const UnitSheath& sheath, Look& look) {
    look.sheathState = sheath.state;
    look.offHandSheathState = sheath.offHand != sheath.state ? std::optional(sheath.offHand) : std::nullopt;
}

// orig: FUN_00738180, run at the end of CGUnit_C_PlayAnimation 0x007385C0 over the key bone's animation.
std::optional<std::uint8_t> ObjectPresenter::sheathAfterPlay(const object::Object& o,
                                                             const world::World::UnitAnimationStart& start,
                                                             std::uint8_t stored, bool activePlayer) const {
    const auto* cast = m_session->spells().castOf(o.guid());
    std::optional<std::uint32_t> attributes;
    if (cast != nullptr) {
        if (const auto spells = m_db->table<db::schema::Spell>()) {
            if (const auto row = spells->get().find(cast->spellId)) {
                attributes = row->getUInt32(db::schema::Spell::kAttributes);
            }
        }
    }
    return world::animationSheathState({
        .animation = start.animation,
        .behavior = start.behavior,
        .weaponFlags = start.weaponFlags,
        // PlayAnimation's flag 0x20 for a kit's animation (0x0073B140: kit +0x94 & 0x100 or the spell's attribute
        // 0x40000) while it plays; a start of anything else under it reads as a plain PlayAnimation.
        .keepWeapons =
            m_spells.animationKeepsWeapons(o.guid(), static_cast<std::uint16_t>(start.animation), m_session->now()),
        .stored = stored,
        .activePlayer = activePlayer,
        .casting = cast != nullptr,
        .castAttributes = attributes,
        .meleeTarget = m_session->attackTargetOf(o.guid()) != 0,
        .field = static_cast<std::uint8_t>(o.u32(net::uf::UNIT_FIELD_BYTES_2) & 0xFF),
    });
}

void ObjectPresenter::driveSheath(const object::Object& o, UnitSheath& sheath, Look& look, std::uint32_t unit,
                                  world::World& world, bool activePlayer) {
    if (m_session == nullptr || unit == 0 || look.kind == Look::Kind::None || world.characters() == nullptr) {
        return;
    }
    const auto start = world.unitAnimationStart(unit);
    const auto swings = m_session->swingsOf(o.guid()) + (activePlayer ? m_session->attackSwingsSent() : 0);
    if (!sheath.primed) { // what happened before the model was driven is already in the stored state
        sheath = {
            .bytes2 = sheath.bytes2,
            .state = sheath.state,
            .offHand = sheath.offHand,
            .offHandEntry = sheath.offHandEntry,
            .primed = true,
            .swings = swings,
            .animationStarts = start.starts,
        };
        return;
    }
    const auto before = std::pair{sheath.state, sheath.offHand};
    const auto set = [&](std::uint8_t state) {
        const auto old = sheath.state;
        setSheathState(sheath, state, look.equipment, start.behavior);
        if (activePlayer && sheath.state != old) {
            m_session->setSheathed(sheath.state); // orig: 0x00736D30, fromServer 0 on the active player
        }
    };
    const auto afterPlay = [&] { return sheathAfterPlay(o, start, sheath.state, activePlayer); };
    if (swings != sheath.swings) {
        sheath.swings = swings;
        if (sheath.state != 1) {
            log::debug("sheath {:x}: a swing stores 1", o.guid());
            set(1);
        }
        // orig: NetClient_HandleCombat 0x00756800 then plays the swing (CGUnit_C_PlayMeleeSwingAnimation 0x00755130 ->
        // PlayAnimation), whose end reads the key bone: under the upper body's emote, the emote's flags. openwow plays
        // its swings on its own clock (ObjectPresenter::swing), so that start is read here only while the upper body
        // holds the key bone; otherwise the swing animation itself (a combat one, on a melee target) keeps the 1.
        if (start.upper) {
            if (const auto state = afterPlay()) {
                log::debug("sheath {:x}: the swing under animation {} stores {}", o.guid(), start.animation, *state);
                set(*state);
            }
        }
    }
    if (start.starts != sheath.animationStarts) {
        sheath.animationStarts = start.starts;
        if (const auto state = afterPlay()) {
            log::debug("sheath {:x}: animation {} (behavior {}) stores {}", o.guid(), start.animation, start.behavior,
                       *state);
            set(*state);
        }
    }
    if (std::pair{sheath.state, sheath.offHand} == before) {
        return;
    }
    lookSheath(sheath, look);
    reattach(unit, look, world);
}

void ObjectPresenter::sync(const object::ObjectManager& objects, world::World& world, std::uint64_t self,
                           std::uint32_t now, const client::AttackTargets& attacks, client::Session* session) {
    m_session = session;
    if (world.characters() == nullptr) {
        return;
    }
    for (auto& [guid, shown] : m_shown) {
        shown.seen = false;
    }

    objects.forEach([&](const object::Object& o) {
        if (o.guid() != self) {
            const auto offhand = (session != nullptr) ? session->attackOffhand(o.guid()) : std::nullopt;
            syncObject(o, world, now, attacks.contains(o.guid()), offhand);
        }
    });
    forgetUnseen(world);
}

void ObjectPresenter::updateLook(const object::Object& o, Shown& shown, bool inserted, bool isUnit,
                                 world::World& world) {
    shown.valuesVersion = o.valuesVersion();
    const auto item = [this](std::uint32_t entry) { return m_session->itemStats(entry); };
    auto look = m_session != nullptr ? m_looks.of(o, item) : m_looks.of(o);
    if (!inserted) {
        LookResolver::keepAppliedItems(look, shown.look);
    }
    if (isUnit) {
        const auto behavior = shown.unit != 0 ? world.unitAnimationBehavior(shown.unit) : world::kNoBehavior;
        applySheath(o, shown.sheath, inserted, look, behavior, false);
    }
    if (inserted || !LookResolver::sameButSheath(look, shown.look)) {
        relook(o, shown, std::move(look), world);
    } else if (look != shown.look) { // only the stored sheath state: swap the held items (0x0072DBC0)
        shown.look = std::move(look);
        reattach(shown.unit, shown.look, world);
    }
}

void ObjectPresenter::reattach(std::uint32_t unit, const Look& look, world::World& world) {
    if (unit == 0) {
        return;
    }
    if (auto resolved = LookResolver::resolve(look, *world.characters())) {
        world.setUnitAttachments(unit, resolved->attachments);
    }
}

void ObjectPresenter::syncObject(const object::Object& o, world::World& world, std::uint32_t now, bool attacked,
                                 std::optional<bool> offhand) {
    const bool isUnit = object::isUnit(o);
    const bool isGameObject = o.type() == net::ObjectTypeId::GameObject;
    const bool isCorpse = o.type() == net::ObjectTypeId::Corpse;
    if (!isUnit && !isGameObject && !isCorpse) {
        return;
    }
    auto [it, inserted] = m_shown.try_emplace(o.guid());
    Shown& shown = it->second;
    shown.seen = true;
    // The look is read from the update fields, so only after they changed (or a kit put the weapons away).
    if (inserted || shown.valuesVersion != o.valuesVersion() || m_kitSheathe.contains(o.guid())) {
        updateLook(o, shown, inserted, isUnit, world);
    }
    if (!takeLoadedModel(shown, world)) {
        return;
    }
    if (isUnit && shown.ticket == 0) {
        driveSheath(o, shown.sheath, shown.look, shown.unit, world, false);
    }
    if (isUnit) {
        shown.mount.setDisplay(
            world, m_session != nullptr ? m_session->mountDisplay(o) : o.u32(net::uf::UNIT_FIELD_MOUNTDISPLAYID),
            shown.unit);
        shown.mount.update(world);
    }

    // A corpse never moves: it is its owner's model in the death pose, where they fell.
    Pose pose;
    if (isCorpse) {
        pose.position = glm::dvec3(o.position().x, o.position().y, o.position().z);
        pose.rotation = glm::angleAxis(o.orientation(), glm::vec3(0.0f, 0.0f, 1.0f));
        pose.animation = world::anim::kDeath;
        pose.loop = false;
    } else {
        pose = isUnit ? unitPose(o, shown, world, now, attacked, offhand) : gameObjectPose(o, shown, now);
    }

    if (shown.look.kind == Look::Kind::Wmo) {
        placeWmo(shown, pose, world);
        return;
    }
    if (shown.unit != 0) {
        placeModel(o, shown, pose, world, now);
    }
    if (isUnit) {
        placeVehicleSeat(o, shown, world);
    }
}

void ObjectPresenter::placeVehicleSeat(const object::Object& o, Shown& shown, world::World& world) {
    // The parent may not be shown yet (created after the passenger), so keep the seat and try again on
    // the next sync.
    const auto& seat = o.vehicleSeat();
    std::uint32_t parent = 0;
    std::optional<VehicleSeatVisual> visual;
    std::optional<std::pair<std::uint64_t, std::uint8_t>> key;
    if (seat && seat->vehicle != 0 && seat->vehicle != o.guid()) {
        parent = unitOf(seat->vehicle);
        if (parent != 0 && m_session != nullptr) {
            visual = vehicleSeatVisual(*m_db, m_session->vehicleIdOf(seat->vehicle), seat->seat);
            if (visual) {
                key = std::pair{seat->vehicle, seat->seat};
            }
        }
    }
    if (!visual) {
        if (shown.vehicleSeatPassenger != 0 || shown.vehicleSeatKey) {
            world.clearUnitVehicleSeat(shown.vehicleSeatPassenger != 0 ? shown.vehicleSeatPassenger : shown.unit);
        }
        shown.vehicleSeatKey.reset();
        shown.vehicleSeatPassenger = 0;
        shown.vehicleSeatParent = 0;
        shown.vehicleSeatAnimation = 0xFFFF;
        return;
    }
    const bool changed =
        shown.vehicleSeatPassenger != shown.unit || shown.vehicleSeatParent != parent || shown.vehicleSeatKey != key;
    if (changed) {
        world.setUnitVehicleSeat(parent, shown.unit, visual->pose);
        shown.vehicleSeatPassenger = shown.unit;
        shown.vehicleSeatParent = parent;
        if (key) {
            shown.vehicleSeatKey.emplace(*key);
        } else {
            shown.vehicleSeatKey.reset();
        }
        shown.vehicleSeatAnimation = 0xFFFF;
    }
    if (visual->rideAnimation && *visual->rideAnimation != shown.vehicleSeatAnimation) {
        world.setUnitAnimation(shown.unit, *visual->rideAnimation, true);
        shown.vehicleSeatAnimation = *visual->rideAnimation;
    }
}

void ObjectPresenter::requestSelfModel(world::World& world) {
    if (m_self.ticket != 0) {
        world.cancelUnit(m_self.ticket);
        m_self.ticket = 0;
    }
    if (auto resolved = LookResolver::resolve(m_self.look, *world.characters())) {
        m_self.scale = resolved->scale;
        m_self.collision = resolved->collision;
        m_self.ticket = world.requestUnit(std::move(*resolved));
    } else {
        log::debug("our unit: {}", resolved.error());
    }
}

std::optional<ObjectPresenter::SelfModel> ObjectPresenter::syncSelf(const object::Object& self, world::World& world,
                                                                    const Look& built) {
    if (world.characters() == nullptr) {
        return std::nullopt;
    }
    const bool first = !m_self.known;
    if (first) {
        m_self.known = true;
        m_self.look = built;
    }
    // orig: 0x00716860 (UNIT_FIELD_DISPLAYID's callback) -> CGUnit_C vtable +0x1C (0x0073E410), which rebuilds the
    // model when 0x0072A480 says the display's record, model or sound differ. Read, as syncObject, only after the
    // fields changed.
    if (first || m_self.valuesVersion != self.valuesVersion() || m_kitSheathe.contains(self.guid())) {
        m_self.valuesVersion = self.valuesVersion();
        const auto item = [this](std::uint32_t entry) { return m_session->itemStats(entry); };
        auto look = m_session != nullptr ? m_looks.of(self, item) : m_looks.of(self);
        if (!first) {
            LookResolver::keepAppliedItems(look, m_self.look);
        }
        const auto behavior = m_selfUnit != 0 ? world.unitAnimationBehavior(m_selfUnit) : world::kNoBehavior;
        applySheath(self, m_self.sheath, first, look, behavior, true);
        const bool same = first ? LookResolver::drawsAsBuilt(look, built) : look == m_self.look;
        const bool held =
            !first && !same && m_selfUnit != 0 && m_self.ticket == 0 && LookResolver::sameButSheath(look, m_self.look);
        if (held) { // only the stored sheath state: swap the held items on our unit (0x0072DBC0)
            reattach(m_selfUnit, look, world);
        }
        const bool load = !same && !held && look.kind != Look::Kind::None;
        m_self.look = std::move(look);
        if (load) {
            requestSelfModel(world);
        }
    }
    if (m_self.ticket == 0) {
        driveSheath(self, m_self.sheath, m_self.look, m_selfUnit, world, true);
        return std::nullopt;
    }
    const auto unit = world.takeUnit(m_self.ticket);
    if (!unit) {
        return std::nullopt;
    }
    m_self.ticket = 0;
    if (*unit == 0) {
        return std::nullopt; // failed: the old model stays until the look changes again
    }
    return SelfModel{.unit = *unit, .scale = m_self.scale, .collision = m_self.collision};
}

std::pair<std::uint16_t, std::uint16_t> ObjectPresenter::playerSwingAnimations(const object::Object& self,
                                                                               const world::World& world,
                                                                               std::uint32_t unit,
                                                                               client::Session& session) const {
    if (self.type() != net::ObjectTypeId::Player) {
        return world.unitSwingAnimations(unit);
    }
    const auto item = [&session](std::uint32_t entry) { return session.itemStats(entry); };
    const auto look = m_looks.of(self, item);
    return world.unitSwingAnimations(unit, &look.equipment);
}

// The model loads on a worker; the object shows from the frame it is there (CGUnit_C_OnModelLoaded).
bool ObjectPresenter::takeLoadedModel(Shown& shown, world::World& world) {
    if (shown.ticket == 0) {
        return true;
    }
    const auto unit = world.takeUnit(shown.ticket);
    if (!unit) {
        return false;
    }
    shown.ticket = 0;
    shown.unit = *unit;
    if (shown.unit != 0) {
        // A player's weapon chooses the swings (0x00755130); a creature only has its model's.
        const auto* equipment = shown.look.kind == Look::Kind::Character ? &shown.look.equipment : nullptr;
        const auto [a, b] = world.unitSwingAnimations(shown.unit, equipment);
        shown.swingAnim = {a, b};
    }
    return true;
}

void ObjectPresenter::placeWmo(Shown& shown, const Pose& pose, world::World& world) {
    if (shown.wmo == 0 && !shown.wmoFailed) {
        shown.wmo = world.addMovableWmo(shown.look.model, pose.position, pose.rotation);
        shown.wmoFailed = shown.wmo == 0; // tried again when the look changes
    } else if (shown.wmo != 0) {
        world.setMovableWmoTransform(shown.wmo, pose.position, pose.rotation);
    }
    if (shown.wmo != 0) {
        shown.frame = TransportFrame{
            .position = pose.position,
            .rotation = pose.rotation,
            .time = shown.transportOwnTime,
            .wmo = shown.wmo,
        };
    }
}

void ObjectPresenter::placeModel(const object::Object& o, Shown& shown, const Pose& pose, world::World& world,
                                 std::uint32_t now) {
    float scale = o.f32(net::uf::OBJECT_FIELD_SCALE_X);
    if (!(scale > 0.0f)) {
        scale = 1.0f;
    }
    // A mounted unit's pose is its mount's (MountRig): the rider hangs on it.
    if (object::isUnit(o) && shown.mount.place(world, shown.unit, shown.lookScale, pose.position, pose.rotation, scale,
                                               pose.animation, pose.loop)) {
        shown.animation = 0xFFFF; // the rider's own animation is set again once it is off
        return;
    }
    world.setUnitTransform(shown.unit, pose.position, pose.rotation, scale * shown.lookScale);
    if (object::isUnit(o)) {
        world.setUnitKeyBoneTwist(shown.unit, pose.spineTwist, pose.headTwist, pose.spinePitch);
    }
    // orig: a gameobject's M2 is a map entity (0x00783500), linked to what is below it whenever it is placed;
    // the original's player and other units get the same interior colour through their own model's lighting.
    world.linkMapEntity(shown.unit);
    // orig: the unit's behaviour tier (UNIT_FIELD_BYTES_1 byte 3 into +0xB80, 0x0073FCC0) picks the animation set every
    // animation is mapped through (0x007176F0); a new tier plays the current animation again in the new set. Not done:
    // the ToFly (458) and ToGround (460) one-shots 0x0073AF00 plays on the change, and the mount's own tier.
    if (object::isUnit(o)) {
        const std::uint8_t tier = o.byte(net::uf::UNIT_FIELD_BYTES_1, 3);
        if (tier != shown.animationTier) {
            shown.animationTier = tier;
            shown.animation = 0xFFFF;
        }
    }
    if (pose.animation != shown.animation) {
        if (object::isUnit(o)) {
            world.setUnitAnimationTier(shown.unit, shown.animationTier); // a model loaded again starts at tier 0
        }
        world.setUnitAnimation(shown.unit, pose.animation, pose.loop);
        shown.animation = pose.animation;
        // A gameobject's one-shot (Open/Close/Destroy) plays to its end before the held animation.
        if (o.type() == net::ObjectTypeId::GameObject && !pose.loop) {
            shown.transitionEnd = now + world.unitAnimationDuration(shown.unit);
        }
    }
}

void ObjectPresenter::forgetUnseen(world::World& world) {
    std::erase_if(m_shown, [&](auto& entry) {
        if (entry.second.seen) {
            return false;
        }
        entry.second.mount.clear(world, entry.second.unit);
        if (entry.second.unit) {
            world.removeUnit(entry.second.unit);
        }
        if (entry.second.ticket) {
            world.cancelUnit(entry.second.ticket);
        }
        if (entry.second.wmo) {
            world.removeMovableWmo(entry.second.wmo);
        }
        m_fades.forget(entry.first);
        return true;
    });
}

namespace {

// CGUnit_C's vtable +0xE4 (0x00716650), which CGObject_C_PostInit (0x00744A50) asks whether a new unit fades in:
// not with UNIT_FLAG2 0x20 (instantly appear), UNIT_FLAG 0x2 or UNIT_FIELD_BYTES_1 byte 2 bit 0x2; one carried by a
// vehicle or a player (0x0074B8B0's guid test) only when that carrier is a unit we have. The client then also reads
// the seat's VehicleSeat.dbc field +8 and the vehicle's own running fade (+0xC4); openwow fades such a passenger in.
bool fadesIn(const object::Object& o, const object::ObjectManager& objects) {
    namespace uf = net::uf;
    if ((o.u32(uf::UNIT_FIELD_FLAGS_2) & 0x20) != 0 ||
        (o.u32(uf::UNIT_FIELD_FLAGS) & net::unit_flag::NonAttackable) != 0 || object::isCreeping(o)) {
        return false;
    }
    const auto& seat = o.vehicleSeat();
    const std::uint64_t carrier = seat ? seat->vehicle : 0;
    const auto high = static_cast<std::uint32_t>(carrier >> 32);
    const bool vehicleOrPlayer =
        (high & 0xF0F00000U) == 0xF0500000U || ((high & 0xF0000000U) == 0 && (carrier & 0xF07FFFFFFFFFFFFFULL) != 0);
    if (!vehicleOrPlayer) {
        return true;
    }
    const auto* by = objects.find(carrier);
    return by != nullptr && object::isUnit(*by);
}

} // namespace

void ObjectPresenter::fadeUnit(const object::Object& o, const object::ObjectManager& objects, std::uint32_t unit,
                               Tint& tint, world::World& world, std::uint32_t now) {
    namespace uf = net::uf;
    if (const auto displayId = o.u32(uf::UNIT_FIELD_DISPLAYID); m_fades.newDisplay(o.guid(), displayId)) {
        float opacity = 1.0f; // orig: 0x00715B50: CreatureDisplayInfo's alpha / 255, 1 without a record
        if (const auto displays = m_db->table<db::schema::CreatureDisplayInfo>()) {
            if (const auto row = displays->get().find(displayId)) {
                // times the client's float 1/255 (0x00A45564), not a division
                opacity = static_cast<float>(row->getUInt32(db::schema::CreatureDisplayInfo::kCreatureModelAlpha)) *
                          (1.0f / 255.0f);
            }
        }
        m_fades.display(o.guid(), displayId, opacity, now, fadesIn(o, objects));
    }
    const float alpha = m_fades.alpha(o.guid(), now);
    // The model's colour: a kit's CharProc 13 flash or CharProc 1 colour (0x00720DB0 into CM2Model +0x180).
    const glm::vec3 color = m_spells.unitColor(o.guid(), now);
    if (unit == 0 || (unit == tint.unit && alpha == tint.alpha && color == tint.color)) {
        return;
    }
    world.setUnitTint(unit, glm::vec4(color, alpha));
    tint = Tint{.unit = unit, .alpha = alpha, .color = color};
}

void ObjectPresenter::fadeUnits(const client::Session& session, world::World& world, std::uint32_t playerUnit,
                                std::uint8_t cameraFade) {
    namespace uf = net::uf;
    const auto now = session.now();
    const auto* self = session.objects().find(session.playerGuid());
    const auto vision = self != nullptr ? self->byte(uf::PLAYER_FIELD_BYTES2, 3) : std::uint8_t{0};
    for (const auto guid : session.auraUpdates()) {
        m_fades.auraUpdate(guid, session.spells().aurasOf(guid), m_catalog, vision, now);
    }
    // The state kits the auras started and stopped, and each unit's channel kit (UNIT_CHANNEL_SPELL's callback,
    // 0x0072BC70), drawn by the spell visuals.
    WorldModelHost host{world};
    const auto unitOfGuid = [&](std::uint64_t guid) {
        return guid == session.playerGuid() ? playerUnit : unitOf(guid);
    };
    for (const auto& e : m_fades.takeKitEvents()) {
        m_spells.auraKit(e.unit, e.spellId, e.applied, host, unitOfGuid, now);
    }
    const auto channel = [&](const object::Object& o) {
        m_spells.channelKit(o.guid(), o.u32(uf::UNIT_CHANNEL_SPELL), host, unitOfGuid, now);
    };
    if (self != nullptr) {
        channel(*self);
    }
    for (const auto& [guid, shown] : m_shown) {
        if (const auto* o = session.objects().find(guid); o != nullptr && object::isUnit(*o)) {
            channel(*o);
        }
    }
    if (self != nullptr) {
        // 0x004F8660: the camera's fade goes to the unit it looks at, which is us; in a vehicle (a unit carrying us,
        // not a ship) the client asks the vehicle first (0x0074C650 / 0x00748040), which openwow leaves out: no fade.
        const auto& seat = self->vehicleSeat();
        const auto* carrier = seat ? session.objects().find(seat->vehicle) : nullptr;
        const std::uint8_t fade = carrier != nullptr && object::isUnit(*carrier) ? std::uint8_t{255} : cameraFade;
        if (fade != m_selfCameraFade) {
            log::debug("objects: the camera fades us to {}", fade);
            m_selfCameraFade = fade;
        }
        m_fades.setCameraFade(self->guid(), fade);
        fadeUnit(*self, session.objects(), playerUnit, m_selfTint, world, now);
    }
    for (auto& [guid, shown] : m_shown) {
        if (shown.unit == 0) {
            continue;
        }
        if (const auto* o = session.objects().find(guid); o != nullptr && object::isUnit(*o)) {
            fadeUnit(*o, session.objects(), shown.unit, shown.tint, world, now);
        }
    }
}

void ObjectPresenter::startEmotes(std::span<const net::Emote> emotes, const client::Session& session,
                                  const world::PlayerController& player, const world::World& world,
                                  std::uint32_t playerUnit) {
    for (const auto& emote : emotes) {
        const auto* o = session.objects().find(emote.unit);
        if (o == nullptr) {
            continue;
        }
        const bool self = emote.unit == session.playerGuid();
        Shown* shown = nullptr;
        if (!self) {
            const auto it = m_shown.find(emote.unit);
            if (it == m_shown.end() || it->second.unit == 0) {
                continue;
            }
            shown = &it->second;
        }
        const auto animationId = emoteAnimationId(*m_db, emote.id);
        if (!animationId) {
            log::debug("unit {:#x}: emote {} is not in Emotes.dbc", emote.unit, emote.id);
            continue;
        }
        const auto state = self ? emoteUnit(*o, player.swimming(), session.attacking(), player.animation())
                                : emoteUnit(*o, std::nullopt, session.attacks().contains(emote.unit), shown->animation);
        const auto animation = emoteAnimation(*animationId, state);
        if (!animation) {
            log::debug("unit {:#x}: emote {} not played (stand state {}, swimming {}, channel {}, flags {:#x}, "
                       "attacking {}, playing {})",
                       emote.unit, emote.id, state.standState, state.swimming, state.channelSpell, state.unitFlags,
                       state.attacking, state.current);
            continue;
        }
        // A model without the animation would stand in its place (World::setUnitAnimation) and never finish it.
        if (!world.unitHasAnimation(self ? playerUnit : shown->unit, *animation)) {
            log::debug("unit {:#x}: emote {} wants animation {}, which its model lacks", emote.unit, emote.id,
                       *animation);
            continue;
        }
        log::debug("unit {:#x}: emote {} plays animation {}", emote.unit, emote.id, *animation);
        if (self) {
            m_selfEmote = SelfEmote{.animation = *animation};
        } else {
            shown->emote = animation;
        }
    }
}

// The controller plays what it is handed from the next frame on (when it stands; moving, landing and swings win), so
// the second frame on tells whether it took it.
std::optional<std::uint16_t> ObjectPresenter::selfEmote(const world::PlayerController& player, bool finished) {
    if (!m_selfEmote) {
        return std::nullopt;
    }
    if (m_selfEmote->handed && (player.animation() != m_selfEmote->animation || finished)) {
        m_selfEmote.reset();
        return std::nullopt;
    }
    m_selfEmote->handed = true;
    return m_selfEmote->animation;
}

namespace {

// The unit our controls move changed (docs/re/vehicles.md): the controller takes its place - a vehicle we now drive,
// or our player again (the spline off the seat then moves it, below). Our player first in the world is where the
// controller already is.
// The server's Hover for our mover and its hover height (orig: the UNIT_FIELD_HOVERHEIGHT callback 0x0071CA10 copies
// the field into the mover's CMovement +0xB4).
void applyHover(const client::Session& session, world::PlayerController& player) {
    player.hover = session.moverHover();
    if (const auto* unit = session.objects().find(session.activeMover()); unit != nullptr && object::isUnit(*unit)) {
        player.hoverHeight = unit->f32(net::uf::UNIT_FIELD_HOVERHEIGHT);
    }
}

void followActiveMover(client::Session& session, Scene& scene) {
    auto* player = scene.player();
    const auto mover = session.activeMover();
    if (player == nullptr || mover == 0 || mover == scene.controlledUnit()) {
        return;
    }
    const auto first = scene.controlledUnit() == 0 && mover == session.playerGuid();
    scene.setControlledUnit(mover);
    const auto* unit = session.objects().find(mover);
    if (first || unit == nullptr) {
        return;
    }
    const auto at = unit->estimate(session.now());
    log::info("controlling {:#x} at ({:.2f}, {:.2f}, {:.2f})", mover, at.position.x, at.position.y, at.position.z);
    player->teleport({at.position.x, at.position.y, at.position.z}, at.orientation);
    session.resetMover(moverState(*player));
}

} // namespace

std::expected<void, std::string> applyServer(client::Session& session, Scene& scene, ObjectPresenter& objects,
                                             const db::Database& db, const world::Camera& camera) {
    if (!session.update()) {
        return std::unexpected(std::format("disconnected: {}", session.disconnectReason()));
    }
    if (auto tp = session.takeTeleport()) {
        const glm::dvec3 to(tp->position.x, tp->position.y, tp->position.z);
        if (tp->newMap) {
            const auto directory = mapDirectory(db, tp->mapId);
            if (!directory) {
                return std::unexpected(std::format("map {} is not in Map.dbc", tp->mapId));
            }
            log::info("moving to map {} ({})", tp->mapId, *directory);
            objects.clear(); // their world units die with the old world
            if (auto loaded = scene.load(*directory, to, tp->orientation, camera); !loaded) {
                return std::unexpected(std::format("cannot load map {}: {}", *directory, loaded.error()));
            }
            session.finishWorldPort();
        } else if (auto* player = scene.player()) {
            player->teleport(to, tp->orientation);
        }
        if (const auto* player = scene.player()) {
            session.resetMover(moverState(*player));
        }
    }
    followActiveMover(session, scene);
    // A server spline moving us (Charge, a flight path): our object follows it (Object::estimate), and so do we.
    if (auto* player = scene.player(); (player != nullptr) && session.onServerSpline()) {
        if (const auto* self = session.objects().find(session.playerGuid())) {
            const auto at = self->estimate(session.now());
            player->followServerPath({at.position.x, at.position.y, at.position.z}, at.orientation);
            if (!at.moving) {
                player->endServerPath();
                session.finishServerSpline(moverState(*player, &scene.passenger()));
            }
        }
    }
    // A knockback throws us, and the ack carries the jump it started.
    if (auto kb = session.takeKnockBack()) {
        if (auto* player = scene.player()) {
            player->knockBack({kb->cosAngle, kb->sinAngle}, kb->horizontalSpeed, kb->verticalSpeed);
            session.finishKnockBack(moverState(*player, &scene.passenger()));
        }
    }
    if (auto* player = scene.player()) {
        // The server's speeds for us; PlayerController's own defaults are the client's.
        const auto& speeds = session.moverSpeeds();
        player->setSpeeds(speeds.run, speeds.walk, speeds.runBack, speeds.turnRate);
        player->swimSpeed = speeds.swim;
        player->swimBackSpeed = speeds.swimBack;
        player->flightSpeed = speeds.flight;
        player->flightBackSpeed = speeds.flightBack;
        // No active mover (between losing a vehicle and getting our player back): nothing moves.
        player->rooted = session.moverRooted() || session.activeMover() == 0;
        player->canFly = session.moverCanFly();
        player->canTransitionSwimFly = session.moverCanTransitionSwimFly();
        player->waterWalking = session.moverWaterWalk(); // SMSG_MOVE_WATER_WALK / LAND_WALK, T-0464
        player->moverFlags2 = session.moverFlags2();     // its bit 0x200 is the water-walking pitch gate's alternative
        player->noJumping = session.moverNoJumping();    // CMovement_Jump 0x009883F0 (T-0462)
        applyHover(session, *player);
    }
    return {};
}

namespace {

// Passenger's view of the transports the presenter shows.
class PresentedTransports final : public Passenger::Transports {
public:
    PresentedTransports(const ObjectPresenter& objects, world::World& world) : m_objects(&objects), m_world(&world) {}
    [[nodiscard]] std::uint64_t guidOf(std::uint32_t owner) const override { return m_objects->movableWmoOwner(owner); }
    [[nodiscard]] std::optional<Passenger::Frame> frameOf(std::uint64_t guid) const override {
        const auto frame = m_objects->transportFrame(guid);
        if (!frame) {
            return std::nullopt;
        }
        return Passenger::Frame{.position = frame->position, .rotation = frame->rotation, .time = frame->time};
    }
    [[nodiscard]] std::optional<bool> inside(std::uint64_t guid, const glm::vec3& local) const override {
        const auto frame = m_objects->transportFrame(guid);
        return frame ? m_world->insideMovableWmo(frame->wmo, local) : std::nullopt;
    }

private:
    const ObjectPresenter* m_objects;
    world::World* m_world;
};

} // namespace

namespace {

std::optional<Scene::PlayerVehicleSeat> ownVehicleSeat(const client::Session& session, const ObjectPresenter& objects,
                                                       const Scene& scene) {
    const auto& seat = session.vehicleSeat();
    if (!seat || seat->vehicle == 0) {
        return std::nullopt;
    }
    const auto vehicleUnit = objects.unitOf(seat->vehicle);
    if (vehicleUnit == 0) {
        return std::nullopt;
    }
    const auto visual = scene.vehicleSeatVisual(session.vehicleIdOf(seat->vehicle), seat->seat);
    if (!visual) {
        return std::nullopt;
    }
    return Scene::PlayerVehicleSeat{
        .vehicleUnit = vehicleUnit,
        .pose = visual->pose,
        .animation = visual->rideAnimation,
    };
}

// What the animation choice reads besides the keys (T-0396): stealth's creep flag (UNIT_FIELD_BYTES_1 byte 2,
// UNIT_VIS_FLAGS_CREEP; orig: unit fields +0x112), the server spline's flags, the playing animation's BehaviorID and
// the loot window's guid (player +0x18E0).
void publishAnimationState(const client::Session& session, const world::World& world, std::uint32_t unit,
                           const object::Object* self, world::PlayerController& player) {
    player.creeping = self != nullptr && object::isCreeping(*self);
    player.serverSplineFlags = session.onServerSpline() ? std::optional(session.serverSplineFlags()) : std::nullopt;
    player.currentAnimationBehavior = world.unitAnimationBehavior(unit);
    player.looting = session.lootGuid() != 0;
}

} // namespace

void publishPlayer(client::Session& session, Scene& scene, ObjectPresenter& objects, const Spellbook* book,
                   const world::Camera& camera) {
    namespace uf = net::uf;
    auto* player = scene.player();
    auto* world = scene.world();
    if ((player == nullptr) || (world == nullptr)) {
        return;
    }
    const auto* self = session.objects().find(session.playerGuid());
    const std::uint32_t mount = self != nullptr ? session.mountDisplay(*self) : 0;
    // Death and the ghost the server turns us into afterwards: our own health and PLAYER_FLAGS say
    // so (Session::dead/ghost). Dead we lie still; a ghost walks, in the server's (slower) speeds,
    // and is drawn translucent. The server sends the ghost's speeds in the next update block.
    player->setDead(session.dead());
    player->setStandState(session.standState(), world->unitAnimationFinished(scene.playerUnit()));
    publishAnimationState(session, *world, scene.playerUnit(), self, *player);
    player->setGhost(session.ghost());
    player->setModel(world->unitHasKeyBone(scene.playerUnit(), world::kKeyBoneSpineLow),
                     world->unitHasKeyBone(scene.playerUnit(), world::kKeyBoneHead), mount != 0);
    if (session.ghost() && (self != nullptr)) {
        player->setSpeeds(self->speeds().run, self->speeds().walk, self->speeds().runBack, self->speeds().turnRate);
    }
    scene.setGhostLook(session.ghost());
    // orig: 0x004F88B0 runs from the world frame; the arena test has no source here (no battlefield status kept).
    const PlayerScreenState screen{
        .auras = session.spells().aurasOf(session.playerGuid()),
        .ghost = session.ghost(),
        .inArena = false,
        .bytes2Flags = self != nullptr ? self->byte(uf::PLAYER_FIELD_BYTES2, 3) : std::uint8_t{0},
    };
    scene.setScreenEffect(
        playerScreenEffect(screen, [book](std::uint32_t id) { return book != nullptr ? book->find(id) : nullptr; }));
    world->setWeatherIntensity(weatherIntensity(session));
    if (!session.ghost() && session.dead()) {
        player->setCombat(false, 0);
    }
    // Our own swings: the server says whether it has us attacking and which hand last reported a
    // hit; the interval is ours, and the animations come from our visible weapon (T-0459). No packet
    // carries an animation. The controller closes the distance to whatever we are attacking (the
    // HUD gives it that).
    const auto [mainSwing, offSwing] = (self != nullptr)
                                           ? objects.playerSwingAnimations(*self, *world, scene.playerUnit(), session)
                                           : scene.swingAnimations();
    player->setCombat(session.attacking(), (self != nullptr) ? self->u32(uf::UNIT_FIELD_BASEATTACKTIME) : 0, mainSwing,
                      offSwing, session.attackOffhand(session.playerGuid()));
    const PresentedTransports transports{objects, *world};
    auto& passenger = scene.passenger();
    // Our create block can name a transport before the new map's transport is shown (T-0423). Board with the block's
    // local position once it is, before afterMove can leave us by the ground under a world position from the old map.
    if (session.serverTransport() && passenger.boardFromServer(*session.serverTransport(), *player, transports)) {
        (void)session.takeServerTransport();
    }
    // Boarding or leaving a transport by where the move went (T-0358), before the move's packets go out.
    passenger.afterMove(*player, transports);
    const auto sentBefore = session.stats().moveSent;
    session.updateMover(moverState(*player, &passenger));
    if (session.stats().moveSent != sentBefore) {
        passenger.sent();
    }
    objects.sync(session.objects(), *world, session.playerGuid(), session.now(), session.attacks(), &session);
    if (self != nullptr) {
        if (const auto model = objects.syncSelf(*self, *world, scene.builtLook())) {
            scene.replacePlayerUnit(model->unit, model->scale, model->collision);
        }
    }
    // The transports moved: so do we, with ours.
    passenger.carry(*player, transports);
    // T-0461: once the vehicle has a world unit, hang our own model on the seat the server put us in.
    // The session only knows our seat, so other passengers are attached by ObjectPresenter::syncObject.
    scene.setPlayerVehicleSeat(ownVehicleSeat(session, objects, scene));
    scene.setPlayerMount(mount);
    scene.placePlayerUnit();
    objects.setSelfUnit(scene.playerUnit());
    objects.fadeUnits(session, *world, scene.playerUnit(), player->cameraFade());
    // The spells' visuals once everyone is where they are this frame; then our own cast animation,
    // which the controller plays from the next frame on.
    const auto me = session.playerGuid();
    // Our mover's model is kept posed: a missile trajectory leaves its hands (SpellBar::missileSource, T-0260).
    const auto mover = session.activeMover();
    world->setTrackedUnit(mover == 0 || mover == me ? scene.playerUnit() : objects.unitOf(mover));
    WorldModelHost host{*world};
    objects.spells().update(
        session.spellEvents(), host, [&](std::uint64_t guid) { return session.spells().castOf(guid) != nullptr; },
        [&](std::uint64_t guid) { return guid == me ? scene.playerUnit() : objects.unitOf(guid); }, session.now());
    // A kit's CharProc 6 tints the world's light (DayNight_UpdateLight 0x007F3230).
    world->setLightOverride(objects.spells().lightOverride(session.now()));
    // The kits' camera shakes, weighed from this frame's eye and the player's facing, for the next frame's camera
    // (the client's Camera_Update runs 0x00606970 before Camera_Collide; our spells update after the camera).
    player->setCameraShake(objects.spells().cameraShake(camera.position, player->orientation(), session.now()));
    objects.startEmotes(session.takeEmotes(), session, *player, *world, scene.playerUnit());
    const auto emote = objects.selfEmote(*player, world->unitAnimationFinished(scene.playerUnit()));
    if (const auto spell = objects.spells().animationOf(me, session.now())) {
        player->setSpellAnimation(spell->first, spell->second);
    } else if (emote) { // our emote's one-shot takes the spell's place (both play while we stand)
        player->setSpellAnimation(emote, false);
    } else {
        player->setSpellAnimation(std::nullopt, true);
    }
}

void logOnlineStatus(const client::Session& session, const ObjectPresenter& objects) {
    const auto& stats = session.stats();
    log::debug("online: {} objects, {} shown, {} packets in, {} out ({} moves)", session.objects().size(),
               objects.count(), stats.received, stats.sent, stats.moveSent);
    session.objects().forEach([&](const object::Object& o) {
        if (o.type() != net::ObjectTypeId::Player || o.guid() == session.playerGuid()) {
            return;
        }
        const auto est = o.estimate(session.now());
        log::debug("  player {:#x} at ({:.2f}, {:.2f}, {:.2f}) facing {:.3f}{}", o.guid(), est.position.x,
                   est.position.y, est.position.z, est.orientation, est.moving ? " moving" : "");
    });
}

} // namespace ow::app
