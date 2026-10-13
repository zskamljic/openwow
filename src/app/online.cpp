#include "online.hpp"

#include "scene.hpp"

#include "ow/core/log.hpp"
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

// What a unit looks like, as a key that changes whenever its model must be rebuilt.
struct LookSource {
    std::uint64_t key = 0;
    std::optional<world::CharacterAppearance> character; // players in their own form
    std::uint32_t displayId = 0;                         // everything else
};

LookSource lookOf(const object::Object& o) {
    namespace uf = net::uf;
    LookSource l;
    const auto display = o.u32(uf::UNIT_FIELD_DISPLAYID);
    if (o.type() == net::ObjectTypeId::Player && display == o.u32(uf::UNIT_FIELD_NATIVEDISPLAYID)) {
        const world::CharacterAppearance a{o.byte(uf::UNIT_FIELD_BYTES_0, 0), o.byte(uf::UNIT_FIELD_BYTES_0, 2),
                                           o.byte(uf::PLAYER_BYTES, 0),       o.byte(uf::PLAYER_BYTES, 1),
                                           o.byte(uf::PLAYER_BYTES, 2),       o.byte(uf::PLAYER_BYTES, 3),
                                           o.byte(uf::PLAYER_BYTES_2, 0)};
        l.character = a;
        // bit 63 | race | gender | PLAYER_BYTES (skin, face, hair style, hair colour) | facial hair
        l.key = (1ull << 63) | (std::uint64_t{a.race} << 48) | (std::uint64_t{a.gender} << 40) |
                (std::uint64_t{o.u32(uf::PLAYER_BYTES)} << 8) | a.facialHair;
    } else {
        l.displayId = display;
        l.key = display;
    }
    return l;
}

} // namespace

void UnitPresenter::sync(const object::ObjectManager& objects, world::World& world, std::uint64_t self,
                         std::uint32_t now) {
    namespace uf = net::uf;
    if (!world.characters()) return;
    for (auto& [guid, shown] : m_units) shown.seen = false;

    objects.forEach([&](const object::Object& o) {
        if (o.guid() == self) return;
        if (o.type() != net::ObjectTypeId::Unit && o.type() != net::ObjectTypeId::Player) return;
        const auto look = lookOf(o);
        if (look.key == 0) return; // no display id yet
        auto [it, inserted] = m_units.try_emplace(o.guid());
        Shown& shown = it->second;
        shown.seen = true;
        if (inserted || shown.lookKey != look.key) {
            if (shown.unit) world.removeUnit(shown.unit);
            shown = Shown{.lookKey = look.key, .seen = true};
            auto resolved = look.character ? world.characters()->character(*look.character)
                                           : world.characters()->creature(look.displayId);
            if (!resolved) {
                log::debug("unit {:#x}: {}", o.guid(), resolved.error());
                return;
            }
            shown.unit = world.addUnit(*resolved);
            shown.lookScale = resolved->scale;
        }
        if (!shown.unit) return;

        const auto e = o.estimate(now);
        glm::dvec3 position(e.position.x, e.position.y, e.position.z);
        // Keep walking units on the ground we draw: server heights come from its own collision
        // and dead reckoning doesn't follow slopes. Flying units are far from any surface.
        if (const auto ground = world.groundHeight(position, 2.0); ground && std::abs(*ground - position.z) < 2.0)
            position.z = *ground;
        float scale = o.f32(uf::OBJECT_FIELD_SCALE_X);
        if (!(scale > 0.0f)) scale = 1.0f;
        world.setUnitTransform(shown.unit, position, e.orientation, scale * shown.lookScale);

        std::uint16_t animation = world::anim::kStand;
        bool loop = true;
        if (o.u32(uf::UNIT_FIELD_HEALTH) == 0 && o.u32(uf::UNIT_FIELD_MAXHEALTH) != 0) {
            animation = world::anim::kDeath;
            loop = false;
        } else if (e.moving) {
            animation = e.backward ? world::anim::kWalkBackwards : e.walking ? world::anim::kWalk : world::anim::kRun;
        }
        if (animation != shown.animation) {
            world.setUnitAnimation(shown.unit, animation, loop);
            shown.animation = animation;
        }
    });

    std::erase_if(m_units, [&](const auto& entry) {
        if (entry.second.seen) return false;
        if (entry.second.unit) world.removeUnit(entry.second.unit);
        return true;
    });
}

std::expected<void, std::string> applyServer(client::Session& session, Scene& scene, UnitPresenter& units,
                                             const db::Database& db, const world::Camera& camera) {
    if (!session.update()) return std::unexpected(std::format("disconnected: {}", session.disconnectReason()));
    if (auto tp = session.takeTeleport()) {
        const glm::dvec3 to(tp->position.x, tp->position.y, tp->position.z);
        if (tp->newMap) {
            const auto directory = mapDirectory(db, tp->mapId);
            if (!directory) return std::unexpected(std::format("map {} is not in Map.dbc", tp->mapId));
            log::info("moving to map {} ({})", tp->mapId, *directory);
            units.clear(); // their world units die with the old world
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

void publishPlayer(client::Session& session, Scene& scene, UnitPresenter& units) {
    const auto* player = scene.player();
    auto* world = scene.world();
    if (!player || !world) return;
    session.updateMover(moverState(*player));
    units.sync(session.objects(), *world, session.playerGuid(), session.now());
}

void logOnlineStatus(const client::Session& session, const UnitPresenter& units) {
    const auto& stats = session.stats();
    log::debug("online: {} objects, {} units shown, {} packets in, {} out ({} moves)", session.objects().size(),
               units.count(), stats.received, stats.sent, stats.moveSent);
    session.objects().forEach([&](const object::Object& o) {
        if (o.type() != net::ObjectTypeId::Player || o.guid() == session.playerGuid()) return;
        const auto est = o.estimate(session.now());
        log::debug("  player {:#x} at ({:.2f}, {:.2f}, {:.2f}) facing {:.3f}{}", o.guid(), est.position.x,
                   est.position.y, est.position.z, est.orientation, est.moving ? " moving" : "");
    });
}

} // namespace ow::app
