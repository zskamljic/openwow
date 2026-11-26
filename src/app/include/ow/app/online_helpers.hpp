#pragma once

#include "ow/app/passenger.hpp"
#include "ow/client/movement_sender.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/world/character.hpp"
#include "ow/world/player.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace ow::db {
class Database;
}

namespace ow::app {

// Map.dbc: the directory under World\Maps for a map id.
std::optional<std::string> mapDirectory(const db::Database& db, std::uint32_t mapId);
// ChrRaces.dbc: a race's own language (BaseLanguage, a Languages.dbc id), the client's default chat language
// (orig 0x006D5E70); nullopt for a race the table lacks, or without the table.
std::optional<std::uint32_t> raceLanguage(const db::Database& db, std::uint8_t race);
// Emotes.dbc: an emote's animation (AnimId, an AnimationData.dbc id); nullopt for an emote the table lacks.
std::optional<std::uint32_t> emoteAnimationId(const db::Database& db, std::uint32_t emote);

// What the client looks at on a unit before it plays an emote's animation (SMSG_EMOTE).
struct EmoteUnit {
    std::uint8_t standState = 0;    // UNIT_FIELD_BYTES_1 byte 0
    bool swimming = false;          // movement flag Swimming
    std::uint32_t channelSpell = 0; // UNIT_CHANNEL_SPELL
    std::uint32_t unitFlags = 0;    // UNIT_FIELD_FLAGS
    bool attacking = false;         // it has an attack target
    std::uint16_t current = 0xFFFF; // the animation it plays now
};
// The animation a unit plays once for SMSG_EMOTE, or nullopt where the client plays none: asleep, swimming, the
// emote's animation out of AnimationData's range or already playing, channelling, or fighting (UNIT_FIELD_FLAGS
// 0x800 or an attack target) unless the animation is LiftOff or Land (192, 200).
std::optional<std::uint16_t> emoteAnimation(std::uint32_t animationId, const EmoteUnit& unit);

// --map's value as that directory: a directory ("Azeroth", any case), a map id ("0") or a map's English name
// ("Eastern Kingdoms", any case). Unknown: an error that lists every directory. Without Map.dbc the value as given.
std::expected<std::string, std::string> resolveMap(const db::Database& db, std::string_view value);

// The race, gender and customisation a character from SMSG_CHAR_ENUM is drawn with.
world::CharacterAppearance appearanceOf(const net::CharacterInfo& c);

// AnimationData.dbc ids of a game object's state animations (names/fallbacks verified against the DBC).
namespace goAnim {
constexpr std::uint16_t kClose = 146, kClosed = 147, kOpen = 148, kOpened = 149, kDestroy = 150, kDestroyed = 151;

// The type handler's animation state (its +0x10), not GAMEOBJECT_BYTES_1 byte 0. The table at 0x00ADA938
// maps handler states 0..7 to Spawn, Closed, Open, Opened, Close, Destroy, Destroyed, Rebuild.
constexpr std::uint8_t kSpawned = 0, kClosedHandler = 1, kOpening = 2, kOpenedHandler = 3, kClosing = 4,
                       kDestroying = 5, kDestroyedHandler = 6, kRebuilding = 7;

constexpr std::uint16_t animationId(std::uint8_t handler) {
    switch (handler) {
    case kSpawned: return 145; // Spawn
    case kClosedHandler: return kClosed;
    case kOpening: return kOpen;
    case kOpenedHandler: return kOpened;
    case kClosing: return kClose;
    case kDestroying: return kDestroy;
    case kDestroyedHandler: return kDestroyed;
    case kRebuilding: return 152; // Rebuild
    default: return kClosed;
    }
}

// GAMEOBJECT_BYTES_1 byte 0: the one-shot played on a change, and the sequence held afterwards. Verified
// in the original client: a door played handler 4 (Close) then held 1 (Closed), and handler 2 (Open) for
// its 3000 ms sequence before holding 3 (Opened); a chest's 667 ms sequences had finished by the next
// frame sample. An object that spawns in its final state goes straight to the held animation.
constexpr std::uint8_t oneShot(std::uint8_t state) {
    if (state == 0) {
        return kOpening;
    }
    if (state == 2) {
        return kDestroying;
    }
    return kClosing;
}
constexpr std::uint8_t held(std::uint8_t state) {
    if (state == 0) {
        return kOpenedHandler;
    }
    if (state == 2) {
        return kDestroyedHandler;
    }
    return kClosedHandler;
}

} // namespace goAnim

// What a character from SMSG_CHAR_ENUM wears.
world::Equipment equipmentOf(const net::CharacterInfo& c);

// What the character screen shows a character from SMSG_CHAR_ENUM wearing (orig: 0x004E3CD0's item loop): no helm
// with the "hide helm" flag (0x400), no cloak with "hide cloak" (0x800); a hunter (class 3) holds the ranged weapon
// and no hand weapons, anyone else no ranged weapon. The client hangs the ranged item on hand point 2 from the
// Weapon directory (CCharacterComponent_WeaponAttachment 0x004EACD0, slot 17 unsheathed), as it does a non-shield
// off hand, so it is given here as the off hand. The bags (slots 19..22) go along for the quiver.
world::Equipment characterSelectEquipment(const net::CharacterInfo& c);

// The scale of the character screen's pet (orig: 0x004E3CD0): CreatureModelData's model scale times
// CreatureDisplayInfo's for its display; with a CreatureFamily row for its family, instead that family's scale at
// its level: min + (max - min) * (level - minLevel) / (maxLevel - minLevel), the level held to that range. nullopt
// without a display or model row (the client draws no pet then).
std::optional<float> characterSelectPetScale(const db::Database& db, const net::CharacterInfo& c);

// The player controller's state in network terms.
// `passenger`: the transport we ride, whose block (Passenger::transportInfo) every packet then carries.
client::MoverState moverState(const world::PlayerController& player, const Passenger* passenger = nullptr);

} // namespace ow::app
