#include "online.hpp"

#include "scene.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/world/world.hpp"

#include <cmath>
#include <vector>

namespace ow::app {

std::optional<std::string> mapDirectory(const db::Database& db, std::uint32_t mapId) {
    const auto maps = db.table<db::schema::Map>();
    if (!maps) return std::nullopt;
    const auto row = maps->get().find(mapId);
    if (!row) return std::nullopt;
    return std::string(row->getString(db::schema::Map::kDirectory));
}

world::CharacterAppearance appearanceOf(const net::CharacterInfo& c) {
    return {c.race, c.gender, c.skin, c.face, c.hairStyle, c.hairColor, c.facialHair};
}

client::MoverState moverState(const world::PlayerController& player) {
    const auto& m = player.moveState();
    client::MoverState s;
    s.position = {static_cast<float>(player.position().x), static_cast<float>(player.position().y),
                  static_cast<float>(player.position().z)};
    s.orientation = std::remainder(player.orientation(), 2.0f * 3.14159265f);
    if (s.orientation < 0) s.orientation += 2.0f * 3.14159265f; // the server keeps [0, 2pi)
    s.forward = m.forward;
    s.backward = m.backward;
    s.strafeLeft = m.strafeLeft;
    s.strafeRight = m.strafeRight;
    s.turnLeft = m.turnLeft;
    s.turnRight = m.turnRight;
    s.walking = m.walking;
    s.airborne = m.airborne;
    s.jumped = m.jumped;
    s.airTimeMs = static_cast<std::uint32_t>(m.airTime * 1000.0f);
    s.takeoffAngle = m.takeoffAngle;
    s.takeoffSpeed = std::hypot(m.takeoffVelocity.x, m.takeoffVelocity.y);
    return s;
}

namespace {

// What an object looks like, as a key that changes whenever its model must be rebuilt. Key 0: show
// nothing (no display id yet, or not drawn).
struct LookSource {
    std::uint64_t key = 0;
    std::optional<world::CharacterAppearance> character; // players in their own form
    world::Equipment equipment;                          // ... and what they wear
    std::uint32_t displayId = 0;                         // creatures and other units
    std::string model;                                   // gameobjects
};

// AnimationData.dbc ids of the gameobject state animations.
namespace go_anim {
constexpr std::uint16_t kClose = 146, kClosed = 147, kOpen = 148, kOpened = 149, kDestroy = 150, kDestroyed = 151;
}
// GAMEOBJECT_BYTES_1: byte 0 the state (0 open/active, 1 closed/ready, 2 destroyed), byte 1 the type.
constexpr std::uint8_t kGoStateOpen = 0, kGoStateDestroyed = 2;
constexpr std::uint8_t kGoTypeMoTransport = 15;

// A player's visible equipment: PLAYER_VISIBLE_ITEM_n_ENTRYID holds item entries; Item.dbc gives
// their display ids. Items the client's Item.dbc lacks would need an item query (not done yet).
world::Equipment visibleEquipment(const object::Object& o, const db::Database& db) {
    namespace uf = net::uf;
    world::Equipment equipment;
    const auto items = db.table<db::schema::Item>();
    if (!items) return equipment;
    constexpr std::uint16_t kStride = uf::PLAYER_VISIBLE_ITEM_2_ENTRYID - uf::PLAYER_VISIBLE_ITEM_1_ENTRYID;
    for (std::size_t slot = 0; slot < equipment.displayIds.size(); ++slot) {
        const auto entry = o.u32(static_cast<std::uint16_t>(uf::PLAYER_VISIBLE_ITEM_1_ENTRYID + slot * kStride));
        if (entry == 0) continue;
        if (const auto row = items->get().find(entry))
            equipment.displayIds[slot] = row->getUInt32(db::schema::Item::kDisplayInfoId);
    }
    return equipment;
}

LookSource unitLook(const object::Object& o, const db::Database& db) {
    namespace uf = net::uf;
    LookSource l;
    const auto display = o.u32(uf::UNIT_FIELD_DISPLAYID);
    if (o.type() == net::ObjectTypeId::Player && display == o.u32(uf::UNIT_FIELD_NATIVEDISPLAYID)) {
        const world::CharacterAppearance a{o.byte(uf::UNIT_FIELD_BYTES_0, 0), o.byte(uf::UNIT_FIELD_BYTES_0, 2),
                                           o.byte(uf::PLAYER_BYTES, 0),       o.byte(uf::PLAYER_BYTES, 1),
                                           o.byte(uf::PLAYER_BYTES, 2),       o.byte(uf::PLAYER_BYTES, 3),
                                           o.byte(uf::PLAYER_BYTES_2, 0)};
        l.character = a;
        l.equipment = visibleEquipment(o, db);
        // bit 63 | race | gender | PLAYER_BYTES (skin, face, hair style, hair colour) | facial hair,
        // mixed with the equipment so that a gear change rebuilds the model.
        std::uint64_t worn = 0;
        for (const auto id : l.equipment.displayIds) worn = (worn ^ id) * 0x100000001B3ull; // FNV-style mix
        l.key = ((1ull << 63) | (std::uint64_t{a.race} << 48) | (std::uint64_t{a.gender} << 40) |
                 (std::uint64_t{o.u32(uf::PLAYER_BYTES)} << 8) | a.facialHair) ^
                (worn & 0x0000FFFFFFFFFFFFull);
    } else {
        l.displayId = display;
        l.key = display;
    }
    return l;
}

LookSource gameObjectLook(const object::Object& o, const db::Database& db) {
    namespace uf = net::uf;
    LookSource l;
    if (o.byte(uf::GAMEOBJECT_BYTES_1, 1) == kGoTypeMoTransport) return l; // moving WMOs: T-0061
    const auto display = o.u32(uf::GAMEOBJECT_DISPLAYID);
    const auto table = db.table<db::schema::GameObjectDisplayInfo>();
    if (!table) return l;
    const auto row = table->get().find(display);
    if (!row) return l;
    l.model = std::string(row->getString(db::schema::GameObjectDisplayInfo::kModel));
    if (l.model.empty() || core::iendsWith(l.model, ".wmo")) return {}; // WMO gameobjects: only transports seen
    l.key = (1ull << 62) | display;
    return l;
}

// The model, textures and geosets to draw for a look.
std::expected<world::CharacterLook, std::string> resolve(const LookSource& look,
                                                         const world::CharacterLibrary& library) {
    if (look.character) return library.character(*look.character, look.equipment);
    if (!look.model.empty()) { // a gameobject: its textures come with the model
        world::CharacterLook model;
        model.model = look.model;
        return model;
    }
    return library.creature(look.displayId);
}

} // namespace

ObjectPresenter::Pose ObjectPresenter::unitPose(const object::Object& o, const world::World& world,
                                                std::uint32_t now) const {
    namespace uf = net::uf;
    const auto e = o.estimate(now);
    Pose pose;
    pose.position = glm::dvec3(e.position.x, e.position.y, e.position.z);
    // Keep walking units on the ground we draw: server heights come from its own collision and dead
    // reckoning doesn't follow slopes. Flying units are far from any surface.
    if (const auto ground = world.groundHeight(pose.position, 2.0); ground && std::abs(*ground - pose.position.z) < 2.0)
        pose.position.z = *ground;
    pose.rotation = glm::angleAxis(e.orientation, glm::vec3(0.0f, 0.0f, 1.0f));
    if (o.u32(uf::UNIT_FIELD_HEALTH) == 0 && o.u32(uf::UNIT_FIELD_MAXHEALTH) != 0) {
        pose.animation = world::anim::kDeath;
        pose.loop = false;
    } else if (e.moving) {
        pose.animation = e.backward ? world::anim::kWalkBackwards : e.walking ? world::anim::kWalk : world::anim::kRun;
    }
    return pose;
}

ObjectPresenter::Pose ObjectPresenter::gameObjectPose(const object::Object& o, Shown& shown, std::uint32_t now) const {
    namespace uf = net::uf;
    Pose pose;
    const auto& p = o.position();
    pose.position = glm::dvec3(p.x, p.y, p.z);
    // The packed rotation (it can tilt); without one, the orientation float. The parent rotation
    // field is identity for ordinary gameobjects and repeats the rotation for elevators, so it is
    // not applied (unverified for objects on transports).
    if (const auto& q = o.rotation(); q && (q->x != 0 || q->y != 0 || q->z != 0))
        pose.rotation = glm::quat(q->w, q->x, q->y, q->z);
    else
        pose.rotation = glm::angleAxis(o.orientation(), glm::vec3(0.0f, 0.0f, 1.0f));

    // State animations: the one-shot (Open/Close/Destroy) when the state changes, then the held one.
    // Models without them fall back to Stand (World::setUnitAnimation).
    const auto state = o.byte(uf::GAMEOBJECT_BYTES_1, 0);
    const std::uint16_t held = state == kGoStateOpen        ? go_anim::kOpened
                               : state == kGoStateDestroyed ? go_anim::kDestroyed
                                                            : go_anim::kClosed;
    if (shown.state != 0xFF && state != shown.state) {
        const std::uint16_t change = state == kGoStateOpen        ? go_anim::kOpen
                                     : state == kGoStateDestroyed ? go_anim::kDestroy
                                                                  : go_anim::kClose;
        pose.animation = change;
        pose.loop = false;
    } else if (now < shown.transitionEnd) {
        pose.animation = shown.animation;
        pose.loop = false;
    } else {
        pose.animation = held;
    }
    shown.state = state;
    return pose;
}

void ObjectPresenter::sync(const object::ObjectManager& objects, world::World& world, std::uint64_t self,
                           std::uint32_t now) {
    namespace uf = net::uf;
    if (!world.characters()) return;
    for (auto& [guid, shown] : m_shown) shown.seen = false;

    objects.forEach([&](const object::Object& o) {
        if (o.guid() == self) return;
        const bool isUnit = o.type() == net::ObjectTypeId::Unit || o.type() == net::ObjectTypeId::Player;
        const bool isGameObject = o.type() == net::ObjectTypeId::GameObject;
        if (!isUnit && !isGameObject) return;
        const auto look = isUnit ? unitLook(o, m_db) : gameObjectLook(o, m_db);
        if (look.key == 0) return;
        auto [it, inserted] = m_shown.try_emplace(o.guid());
        Shown& shown = it->second;
        shown.seen = true;
        if (inserted || shown.lookKey != look.key) {
            if (shown.unit) world.removeUnit(shown.unit);
            shown = Shown{.lookKey = look.key, .seen = true};
            auto resolved = resolve(look, *world.characters());
            if (!resolved) {
                log::debug("object {:#x}: {}", o.guid(), resolved.error());
                return;
            }
            shown.unit = world.addUnit(*resolved);
            shown.lookScale = resolved->scale;
        }
        if (!shown.unit) return;

        const auto pose = isUnit ? unitPose(o, world, now) : gameObjectPose(o, shown, now);
        float scale = o.f32(uf::OBJECT_FIELD_SCALE_X);
        if (!(scale > 0.0f)) scale = 1.0f;
        world.setUnitTransform(shown.unit, pose.position, pose.rotation, scale * shown.lookScale);
        if (pose.animation != shown.animation) {
            world.setUnitAnimation(shown.unit, pose.animation, pose.loop);
            shown.animation = pose.animation;
            // A gameobject's one-shot (Open/Close/Destroy) plays to its end before the held animation.
            if (isGameObject && !pose.loop) shown.transitionEnd = now + world.unitAnimationDuration(shown.unit);
        }
    });

    std::erase_if(m_shown, [&](const auto& entry) {
        if (entry.second.seen) return false;
        if (entry.second.unit) world.removeUnit(entry.second.unit);
        return true;
    });
}

std::expected<void, std::string> applyServer(client::Session& session, Scene& scene, ObjectPresenter& objects,
                                             const db::Database& db, const world::Camera& camera) {
    if (!session.update()) return std::unexpected(std::format("disconnected: {}", session.disconnectReason()));
    if (auto tp = session.takeTeleport()) {
        const glm::dvec3 to(tp->position.x, tp->position.y, tp->position.z);
        if (tp->newMap) {
            const auto directory = mapDirectory(db, tp->mapId);
            if (!directory) return std::unexpected(std::format("map {} is not in Map.dbc", tp->mapId));
            log::info("moving to map {} ({})", tp->mapId, *directory);
            objects.clear(); // their world units die with the old world
            if (!scene.load(*directory, to, tp->orientation, camera))
                return std::unexpected(std::format("cannot load map {}", *directory));
            session.finishWorldPort();
        } else if (auto* player = scene.player()) {
            player->teleport(to, tp->orientation);
        }
        if (const auto* player = scene.player()) session.resetMover(moverState(*player));
    }
    if (auto* player = scene.player()) {
        // The server's speeds for us; PlayerController's own defaults are the client's.
        const auto& speeds = session.moverSpeeds();
        player->walkSpeed = speeds.walk;
        player->runSpeed = speeds.run;
        player->backwardSpeed = speeds.runBack;
        player->turnRate = speeds.turnRate;
        player->rooted = session.moverRooted();
    }
    return {};
}

void publishPlayer(client::Session& session, Scene& scene, ObjectPresenter& objects) {
    const auto* player = scene.player();
    auto* world = scene.world();
    if (!player || !world) return;
    session.updateMover(moverState(*player));
    objects.sync(session.objects(), *world, session.playerGuid(), session.now());
}

void logOnlineStatus(const client::Session& session, const ObjectPresenter& objects) {
    const auto& stats = session.stats();
    log::debug("online: {} objects, {} shown, {} packets in, {} out ({} moves)", session.objects().size(),
               objects.count(), stats.received, stats.sent, stats.moveSent);
    session.objects().forEach([&](const object::Object& o) {
        if (o.type() != net::ObjectTypeId::Player || o.guid() == session.playerGuid()) return;
        const auto est = o.estimate(session.now());
        log::debug("  player {:#x} at ({:.2f}, {:.2f}, {:.2f}) facing {:.3f}{}", o.guid(), est.position.x,
                   est.position.y, est.position.z, est.orientation, est.moving ? " moving" : "");
    });
}

} // namespace ow::app
