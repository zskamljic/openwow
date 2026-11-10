// The online glue's pure parts (tests/online_test.cpp): what a character looks like and what our
// mover tells the server. They need no window, device or socket, so they live in ow_app.

#include "ow/app/online_helpers.hpp"

#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

#include <cmath>
#include <format>
#include <numbers>

namespace ow::app {

std::optional<std::string> mapDirectory(const db::Database& db, std::uint32_t mapId) {
    const auto maps = db.table<db::schema::Map>();
    if (!maps) return std::nullopt;
    const auto row = maps->get().find(mapId);
    if (!row) return std::nullopt;
    return std::string(row->getString(db::schema::Map::kDirectory));
}

// orig: 0x006D5E70 (docs/re/chat-frame.md): the race byte of UNIT_FIELD_BYTES_0, its ChrRaces row's +0x1C, 0 for no
// row; we let the caller keep what it has instead of sending language 0.
std::optional<std::uint32_t> raceLanguage(const db::Database& db, std::uint8_t race) {
    const auto races = db.table<db::schema::ChrRaces>();
    if (!races) {
        return std::nullopt;
    }
    const auto row = races->get().find(race);
    if (!row) {
        return std::nullopt;
    }
    return row->getUInt32(db::schema::ChrRaces::kBaseLanguage);
}

std::expected<std::string, std::string> resolveMap(const db::Database& db, std::string_view value) {
    using db::schema::Map;
    const auto maps = db.table<Map>();
    if (!maps) {
        return std::string(value);
    }
    const auto id = core::parseNumber<std::uint32_t>(value); // a map id, if the whole value is one
    std::string known;
    for (const auto row : maps->get()) {
        const auto directory = row.getString(Map::kDirectory);
        if ((id && row.getUInt32(Map::kId) == *id) || core::iequals(directory, value) ||
            core::iequals(row.getLocString(Map::kMapName), value)) {
            return std::string(directory);
        }
        known += known.empty() ? "" : ", ";
        known += directory;
    }
    return std::unexpected(std::format("--map {}: no such map in Map.dbc (an id, a name or one of: {})", value, known));
}

world::CharacterAppearance appearanceOf(const net::CharacterInfo& c) {
    return {
        .race = c.race,
        .gender = c.gender,
        .skin = c.skin,
        .face = c.face,
        .hairStyle = c.hairStyle,
        .hairColor = c.hairColor,
        .facialHair = c.facialHair,
    };
}

world::Equipment equipmentOf(const net::CharacterInfo& c) {
    world::Equipment e;
    for (std::size_t slot = 0; slot < e.displayIds.size(); ++slot) {
        e.displayIds[slot] = c.equipment[slot].displayId;
        e.inventoryTypes[slot] = c.equipment[slot].inventoryType;
    }
    return e;
}

client::MoverState moverState(const world::PlayerController& player) {
    const auto& m = player.moveState();
    client::MoverState s;
    s.position = {
        .x = static_cast<float>(player.position().x),
        .y = static_cast<float>(player.position().y),
        .z = static_cast<float>(player.position().z),
    };
    s.orientation = std::remainder(player.orientation(), 2.0f * std::numbers::pi_v<float>);
    if (s.orientation < 0) s.orientation += 2.0f * std::numbers::pi_v<float>; // the server keeps [0, 2pi)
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
    if (m.launch) {
        s.launch = net::MovementInfo::Jump{
            .zSpeed = m.launch->zSpeed,
            .cosAngle = m.launch->cosAngle,
            .sinAngle = m.launch->sinAngle,
            .xySpeed = m.launch->xySpeed,
        };
    }
    s.motionForward = m.motion.forward;
    s.motionBackward = m.motion.backward;
    s.motionStrafeLeft = m.motion.strafeLeft;
    s.motionStrafeRight = m.motion.strafeRight;
    s.fallingFar = m.fallingFar;
    s.swimming = m.swimming;
    s.swimBackward = m.swimBackward;
    s.flying = m.flying;
    s.rising = m.rising;
    s.sinking = m.sinking;
    s.pitch = m.pitch;
    return s;
}

} // namespace ow::app
