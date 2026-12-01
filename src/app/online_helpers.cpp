// The online glue's pure parts (tests/online_test.cpp): what a character looks like and what our
// mover tells the server. They need no window, device or socket, so they live in ow_app.

#include "ow/app/online_helpers.hpp"

#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <utility>

namespace ow::app {

std::optional<std::string> mapDirectory(const db::Database& db, std::uint32_t mapId) {
    const auto maps = db.table<db::schema::Map>();
    if (!maps) {
        return std::nullopt;
    }
    const auto row = maps->get().find(mapId);
    if (!row) {
        return std::nullopt;
    }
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

std::optional<std::uint32_t> emoteAnimationId(const db::Database& db, std::uint32_t emote) {
    const auto emotes = db.table<db::schema::Emotes>();
    if (!emotes) {
        return std::nullopt;
    }
    const auto row = emotes->get().find(emote);
    if (!row) {
        return std::nullopt;
    }
    return row->getUInt32(db::schema::Emotes::kAnimId);
}

// orig: NetClient_HandleEmote @ 0x006CFE70 (asleep, swimming) and the unit's emote, 0x0073AB90 (the rest). Not
// checked: CGUnit_C+0xA38 & 0x400, a unit state flag nobody has identified (docs/re/stand-state.md).
std::optional<std::uint16_t> emoteAnimation(std::uint32_t animationId, const EmoteUnit& unit) {
    constexpr std::uint8_t kSleep = 3;               // stand state
    constexpr std::uint32_t kAnimationLimit = 0x1FA; // AnimationData.dbc's 506 rows
    constexpr std::uint32_t kLiftOff = 192;
    constexpr std::uint32_t kLand = 200;
    constexpr std::uint32_t kPetInCombat = 0x800; // UNIT_FIELD_FLAGS bit 11 (0x0071AFB0)
    if (unit.standState == kSleep || unit.swimming || animationId >= kAnimationLimit) {
        return std::nullopt;
    }
    const auto animation = static_cast<std::uint16_t>(animationId);
    if (unit.current == animation || unit.channelSpell != 0) {
        return std::nullopt;
    }
    const bool fighting = (unit.unitFlags & kPetInCombat) != 0 || unit.attacking;
    if (fighting && animationId != kLiftOff && animationId != kLand) {
        return std::nullopt;
    }
    return animation;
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

world::Equipment characterSelectEquipment(const net::CharacterInfo& c) {
    constexpr std::uint32_t kHideHelm = 0x400;
    constexpr std::uint32_t kHideCloak = 0x800;
    constexpr std::uint8_t kHunter = 3;
    world::Equipment e = equipmentOf(c);
    const auto clear = [&](world::EquipmentSlot slot) {
        e.displayIds[std::to_underlying(slot)] = 0;
        e.inventoryTypes[std::to_underlying(slot)] = 0;
    };
    if ((c.flags & kHideHelm) != 0) {
        clear(world::EquipmentSlot::Head);
    }
    if ((c.flags & kHideCloak) != 0) {
        clear(world::EquipmentSlot::Back);
    }
    if (c.cls == kHunter) {
        clear(world::EquipmentSlot::MainHand);
        e.displayIds[std::to_underlying(world::EquipmentSlot::OffHand)] = e.displayId(world::EquipmentSlot::Ranged);
        e.inventoryTypes[std::to_underlying(world::EquipmentSlot::OffHand)] =
            e.inventoryType(world::EquipmentSlot::Ranged);
    }
    clear(world::EquipmentSlot::Ranged);
    constexpr std::size_t kFirstBag = 19;
    for (std::size_t i = 0; i < e.bagDisplayIds.size(); ++i) {
        e.bagDisplayIds.at(i) = c.equipment.at(kFirstBag + i).displayId;
    }
    return e;
}

std::optional<float> characterSelectPetScale(const db::Database& db, const net::CharacterInfo& c) {
    using db::schema::CreatureDisplayInfo;
    using db::schema::CreatureFamily;
    using db::schema::CreatureModelData;
    const auto displays = db.table<CreatureDisplayInfo>();
    const auto models = db.table<CreatureModelData>();
    if (!displays || !models || c.petDisplayId == 0) {
        return std::nullopt;
    }
    const auto display = displays->get().find(c.petDisplayId);
    const auto model = display ? models->get().find(display->getUInt32(CreatureDisplayInfo::kModelId)) : std::nullopt;
    if (!model) {
        return std::nullopt;
    }
    float scale =
        model->getFloat(CreatureModelData::kModelScale) * display->getFloat(CreatureDisplayInfo::kCreatureModelScale);
    const auto families = db.table<CreatureFamily>();
    const auto family = families ? families->get().find(c.petFamily) : std::nullopt;
    if (family) {
        const auto minLevel = static_cast<std::int64_t>(family->getUInt32(CreatureFamily::kMinScaleLevel));
        const auto span = static_cast<std::int64_t>(family->getUInt32(CreatureFamily::kMaxScaleLevel)) - minLevel;
        const float minScale = family->getFloat(CreatureFamily::kMinScale);
        // The client divides by the span as it is; a family with none (0) would give it no number: the minimum here.
        const std::int64_t into = std::clamp<std::int64_t>(static_cast<std::int64_t>(c.petLevel) - minLevel, 0,
                                                           std::max<std::int64_t>(span, 0));
        scale = span > 0 ? minScale + ((family->getFloat(CreatureFamily::kMaxScale) - minScale) *
                                       (static_cast<float>(into) / static_cast<float>(span)))
                         : minScale;
    }
    return scale;
}

client::MoverState moverState(const world::PlayerController& player, const Passenger* passenger) {
    const auto& m = player.moveState();
    client::MoverState s;
    if (passenger != nullptr) {
        s.transport = passenger->transportInfo();
    }
    s.position = {
        .x = static_cast<float>(player.position().x),
        .y = static_cast<float>(player.position().y),
        .z = static_cast<float>(player.position().z),
    };
    s.orientation = std::remainder(player.orientation(), 2.0f * std::numbers::pi_v<float>);
    if (s.orientation < 0) {
        s.orientation += 2.0f * std::numbers::pi_v<float>; // the server keeps [0, 2pi)
    }
    s.forward = m.forward;
    s.backward = m.backward;
    s.strafeLeft = m.strafeLeft;
    s.strafeRight = m.strafeRight;
    s.turnLeft = m.turnLeft;
    s.turnRight = m.turnRight;
    s.walking = m.walking;
    s.airborne = m.airborne;
    s.jumped = m.jumped;
    if (m.jumped) {
        s.takeoff = net::Vec3{
            .x = static_cast<float>(m.takeoffPosition.x),
            .y = static_cast<float>(m.takeoffPosition.y),
            .z = static_cast<float>(m.takeoffPosition.z),
        };
    }
    // The fall time adds up whole-millisecond frames (the client's +0x80 is whole ms): rounded, as a float sum of
    // them may fall a hair short.
    s.airTimeMs = static_cast<std::uint32_t>(std::lround(m.airTime * 1000.0f));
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
    s.ascendReleased = m.ascendReleased;
    s.fallReset = m.fallReset;
    s.pitch = m.pitch;
    return s;
}

} // namespace ow::app
