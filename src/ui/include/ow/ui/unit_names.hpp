#pragma once
/// @file unit_names.hpp
/// The names the client writes over units in the world (T-0373; docs/re/unit-names.md): which units get one, by the
/// UnitName* CVars, what the text says and its colour. The client's PlayerName.cpp keeps one entry per unit and draws
/// it as world text; the drawing is the app's (ow::app::Hud), the rules are here.

#include "ow/ui/game_world.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace ow::db {
class Database;
}
namespace ow::vfs {
class FileSystem;
}

namespace ow::ui {

/// The UnitName* CVars' bits in the client's mask (orig: CVar_RegisterUnitNames 0x007E6150; the mask 0x00D380A0 that
/// its callback 0x007E60E0 keeps).
namespace unitname {
inline constexpr std::uint32_t kOwn = 0x1;
inline constexpr std::uint32_t kNpc = 0x2;
inline constexpr std::uint32_t kPlayerGuild = 0x4;
inline constexpr std::uint32_t kPlayerPvpTitle = 0x8;
inline constexpr std::uint32_t kEnemyPlayer = 0x10;
inline constexpr std::uint32_t kEnemyPet = 0x20;
inline constexpr std::uint32_t kEnemyTotem = 0x40;
inline constexpr std::uint32_t kFriendlyPlayer = 0x80;
inline constexpr std::uint32_t kFriendlyPet = 0x100;
inline constexpr std::uint32_t kFriendlyTotem = 0x200;
inline constexpr std::uint32_t kNonCombatCreature = 0x400;
inline constexpr std::uint32_t kEnemyGuardian = 0x1000;
inline constexpr std::uint32_t kFriendlyGuardian = 0x2000; ///< registered, never tested (see unitShowsName)

struct CVarBit {
    std::string_view cvar;
    std::uint32_t bit;
};
/// Every UnitName* CVar and its bit, in the client's registration order.
inline constexpr std::array<CVarBit, 13> kCVars{
    CVarBit{.cvar = "UnitNameOwn", .bit = kOwn},
    CVarBit{.cvar = "UnitNameNPC", .bit = kNpc},
    CVarBit{.cvar = "UnitNamePlayerGuild", .bit = kPlayerGuild},
    CVarBit{.cvar = "UnitNamePlayerPVPTitle", .bit = kPlayerPvpTitle},
    CVarBit{.cvar = "UnitNameEnemyPlayerName", .bit = kEnemyPlayer},
    CVarBit{.cvar = "UnitNameEnemyPetName", .bit = kEnemyPet},
    CVarBit{.cvar = "UnitNameEnemyGuardianName", .bit = kEnemyGuardian},
    CVarBit{.cvar = "UnitNameEnemyTotemName", .bit = kEnemyTotem},
    CVarBit{.cvar = "UnitNameFriendlyPlayerName", .bit = kFriendlyPlayer},
    CVarBit{.cvar = "UnitNameFriendlyPetName", .bit = kFriendlyPet},
    CVarBit{.cvar = "UnitNameFriendlyGuardianName", .bit = kFriendlyGuardian},
    CVarBit{.cvar = "UnitNameFriendlyTotemName", .bit = kFriendlyTotem},
    CVarBit{.cvar = "UnitNameNonCombatCreatureName", .bit = kNonCombatCreature},
};
/// The mask with the CVars' defaults: other players' names, pets', guilds and titles; no NPCs and not our own.
inline constexpr std::uint32_t kDefaultMask =
    kPlayerGuild | kPlayerPvpTitle | kEnemyPlayer | kEnemyPet | kFriendlyPlayer | kFriendlyPet;
} // namespace unitname

/// The creature type (CreatureType.dbc) the client gives a unit (orig: 0x0071F300): its shapeshift form's
/// (SpellShapeshiftForm, UNIT_FIELD_BYTES_2 byte 3) when that is above 0, else a creature's cache record's, else its
/// race's (ChrRaces); 0 when none says. 8 is a critter, 11 a totem, 12 a non-combat pet.
[[nodiscard]] std::uint32_t creatureType(const GameWorld& world, const object::Object& unit);

/// How much bigger than a line of 0.2 yards the client writes `unit`'s name (orig: 0x007E5420 with 0x00717AD0): its
/// model's height (CreatureModelData's box times the unit's scale) times 0.375 when above 4 yards, else 1. The unit's
/// scale (its vtable +0x7C) is taken as OBJECT_FIELD_SCALE_X times CreatureDisplayInfo's scale.
inline constexpr double kUnitNameLineYards = 0.2;
[[nodiscard]] double unitNameScale(const GameWorld& world, const object::Object& unit);

/// The model height the client uses when it has no model: OBJECT_FIELD_SCALE_X times CreatureDisplayInfo's scale
/// times CreatureModelData's GeoBox height (CGUnit_C's +0xAC times +0x98, 0x007E5420). 0 without those rows.
[[nodiscard]] double unitModelHeight(const GameWorld& world, const object::Object& unit);

/// A mount's name point: M2 attachment 0x1D (0x0071FEF0 when +0x9C0 says mounted) in the model's own space, with
/// CreatureDisplayInfo's model scale. nullopt when the display or its M2 is missing or has no such attachment.
struct MountNamePoint {
    glm::vec3 local{0.0f};
    double scale = 1.0;
};
[[nodiscard]] std::optional<MountNamePoint> mountNamePoint(const vfs::FileSystem& fs, const db::Database& db,
                                                           std::uint32_t displayId);

/// The world point for a name, from the three cases of 0x0071FEF0: a mounted unit's attachment 0x1D first, a drawn
/// model's attachment 0x12 next, and lastly the unit's position plus 1.25 times its model height without a model.
struct UnitNamePointInput {
    glm::dvec3 position{0.0};
    float facing = 0.0f;
    double scale = 1.0;
    double modelHeight = 0.0;
    std::optional<glm::vec3> mountAttachment = std::nullopt;
    double mountScale = 1.0;
    std::optional<glm::dvec3> drawn = std::nullopt;
};
[[nodiscard]] glm::dvec3 unitNamePoint(const UnitNamePointInput& input);

/// The client's friend test `self` makes of `unit` (orig: 0x00729B30): not itself, neither charmed, and of the same
/// faction group (or one template unknown) - then a unit `self` cannot attack.
[[nodiscard]] bool sameSideFriend(const GameWorld& world, const object::Object& viewer, const object::Object& other);

/// Whether the client writes a name over `unit` with the UnitName* `mask` (orig: CGUnit_C vtable +0xD0, 0x00729C70).
/// `nameplate`: the unit has a nameplate while the UI shows (its +0xC38; openwow draws no nameplates yet).
[[nodiscard]] bool unitShowsName(const GameWorld& world, const object::Object& unit, std::uint32_t mask,
                                 bool nameplate = false);

/// A GlobalStrings value by key ("CHAT_FLAG_AFK"); empty when there is none.
using UnitNameStrings = std::function<std::string(std::string_view)>;

/// The text over a unit (orig: CGUnit_C vtable +0xCC 0x006E6FA0 -> 0x0072D4F0) and its line count (the client
/// raises the text by that many lines).
struct UnitNameText {
    std::string text;
    int lines = 1;
};
[[nodiscard]] UnitNameText unitNameText(const GameWorld& world, const object::Object& unit, std::uint32_t mask,
                                        const UnitNameStrings& strings);

/// A colour as the client keeps it (CImVector: blue, green, red, alpha bytes).
struct UnitNameColor {
    std::uint8_t r = 0, g = 0, b = 0, a = 0xFF;
    bool operator==(const UnitNameColor&) const = default;
};
/// The colour of `unit`'s name (orig: CGUnit_C vtable +0x78, 0x00718AC0 -> 0x00521BF0 with its name flag 1).
/// `attackPulse`: the green the client gives the red of the target we swing at (its +0xA30 bit 0x10, set by
/// 0x0073DAB0); nullopt when the unit is not that target. `inGroup` / `groupMember` / `raidListed`: the group the
/// client knows of (0x00BD1998, Party_IsSelfOrMember, the list 0x00C79F98); openwow has no groups yet.
[[nodiscard]] UnitNameColor unitNameColor(const GameWorld& world, const object::Object& unit,
                                          std::optional<std::uint8_t> attackPulse = std::nullopt);

/// The green of the target name's pulse at `nowMs` (orig: 0x0073DAB0): a ramp over 500 ms from 128 down to 0, then
/// up again, flipping each time 500 ms passed since the last flip. Keeps its own clock like the client's globals
/// 0x00CA12BC / 0x00CA12C0.
class AttackPulse {
public:
    [[nodiscard]] std::uint8_t at(std::uint32_t nowMs);

private:
    std::uint32_t m_flippedAt = 0; // 0x00CA12C0
    bool m_rising = false;         // 0x00CA12BC
};

} // namespace ow::ui
