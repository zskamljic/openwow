// The online glue's pure parts (tests/online_test.cpp): what a character looks like and what our
// mover tells the server. They need no window, device or socket, so they live in ow_app.

#include "ow/app/online_helpers.hpp"

#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

#include <charconv>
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

std::expected<std::string, std::string> resolveMap(const db::Database& db, std::string_view value) {
    using db::schema::Map;
    const auto maps = db.table<Map>();
    if (!maps) {
        return std::string(value);
    }
    std::uint32_t id = 0;
    const auto* const end = value.data() + value.size();
    const auto [ptr, ec] = std::from_chars(value.data(), end, id);
    const bool isId = !value.empty() && ec == std::errc{} && ptr == end;
    std::string known;
    for (const auto row : maps->get()) {
        const auto directory = row.getString(Map::kDirectory);
        if ((isId && row.getUInt32(Map::kId) == id) || core::iequals(directory, value) ||
            core::iequals(row.getLocString(Map::kMapName), value)) {
            return std::string(directory);
        }
        known += known.empty() ? "" : ", ";
        known += directory;
    }
    return std::unexpected(std::format("--map {}: no such map in Map.dbc (an id, a name or one of: {})", value, known));
}

world::CharacterAppearance appearanceOf(const net::CharacterInfo& c) {
    return {c.race, c.gender, c.skin, c.face, c.hairStyle, c.hairColor, c.facialHair};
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
    s.position = {static_cast<float>(player.position().x), static_cast<float>(player.position().y),
                  static_cast<float>(player.position().z)};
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
    s.motionForward = m.motion.forward;
    s.motionBackward = m.motion.backward;
    s.motionStrafeLeft = m.motion.strafeLeft;
    s.motionStrafeRight = m.motion.strafeRight;
    s.fallingFar = m.fallingFar;
    s.swimming = m.swimming;
    s.swimBackward = m.swimBackward;
    s.rising = m.rising;
    s.sinking = m.sinking;
    s.pitchUp = m.pitchUp;
    s.pitchDown = m.pitchDown;
    return s;
}

} // namespace ow::app
