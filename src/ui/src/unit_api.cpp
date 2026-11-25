/// @file unit_api.cpp
/// The in-game unit functions (T-0327): UnitName, UnitHealth, UnitPower, UnitReaction and the rest of what
/// PlayerFrame, TargetFrame and their scripts ask, answered from the objects through ui::GameWorld
/// (game_world.hpp). Each resolves its token as the client does (0x0060ABF0, resolveUnit) and finds the
/// object; without the world or the object it answers as the original does when it has none (its group
/// fallbacks find nothing: there is no group yet). docs/re/ui.md "Units".

#include "lua_helpers.hpp"

#include "ow/core/strings.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"
#include "ow/ui/game_world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string_view>

namespace ow::ui {

// The unit `token` names (lua_helpers.hpp).
const object::Object* lua::unitOf(lua_State* L, std::string_view token) {
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr) {
        return nullptr;
    }
    const UnitToken t = resolveUnit(*world, token);
    if (!t.valid) {
        return nullptr;
    }
    const auto* o = world->objects().find(t.guid);
    return o != nullptr && object::isUnit(*o) ? o : nullptr;
}

namespace {

namespace uf = net::uf;
using lua::owner;

int pushNils2(lua_State* L) {
    lua_pushnil(L);
    lua_pushnil(L);
    return 2;
}

/// The GUID `token` names (orig: 0x0060C1C0): 0 for no token, kNoUnit for a token naming nobody.
std::uint64_t guidOf(lua_State* L, std::string_view token) {
    const GameWorld* world = lua::worldOf(L);
    return world != nullptr ? resolveUnit(*world, token).guid : 0;
}

using lua::unitOf;

bool isPlayerToken(std::string_view token) { return core::iequals(token, "player"); }

/// The player and its pet, the "self or group member" of 0x00512A30 while there is no group (its charm or
/// summon counts there too).
bool isSelfOrGroup(lua_State* L, std::uint64_t guid) {
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr || guid == 0) {
        return false;
    }
    if (guid == world->player()) {
        return true;
    }
    const auto* self = world->objects().find(world->player());
    return self != nullptr && (guid == self->u64(uf::UNIT_FIELD_CHARM) || guid == self->u64(uf::UNIT_FIELD_SUMMON));
}

/// Feign Death shown to others: the dead dynamic flag on a unit that is not us or ours (the test
/// UnitHealth, UnitPower and UnitIsDead share).
bool showsFeigned(lua_State* L, const object::Object& unit) {
    return (unit.u32(uf::UNIT_DYNAMIC_FLAGS) & object::kDynamicFlagDead) != 0 && !isSelfOrGroup(L, unit.guid());
}

// The power types' tokens (orig: 0x007FE4B0); "" past them.
constexpr std::array<const char*, 7> kPowerToken{
    "MANA", "RAGE", "FOCUS", "ENERGY", "HAPPINESS", "RUNES", "RUNIC_POWER",
};
/// The type a unit's bars show (UNIT_FIELD_BYTES_0 byte 3; orig: CGUnit_C+0xD0 +0x47).
int displayPower(const object::Object& unit) { return unit.byte(uf::UNIT_FIELD_BYTES_0, 3); }

/// The power type argument of UnitPower/UnitPowerMax: 7 (the unit's own) when absent; nullopt when it lies
/// outside 0..7, which answers 0.
std::optional<int> powerArg(lua_State* L) {
    if (lua_isnumber(L, 2) == 0) {
        return 7;
    }
    const int type = static_cast<int>(lua_tointeger(L, 2));
    if (type < 0 || type > 7) {
        return std::nullopt;
    }
    return type;
}

// --- the functions --------------------------------------------------------------------------------------

// UnitExists("unit") (orig: 0x0060C2A0): 1 when the unit's object is there (or it is us or in our group).
int unitExists(lua_State* L) {
    const char* token = lua_tostring(L, 1);
    if (token == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    return lua::pushFlag(L, unitOf(L, token) != nullptr || isSelfOrGroup(L, guidOf(L, token)));
}

// UnitGUID("unit") (orig: 0x0060E630): "0x" and the 16 hex digits (0x0074D0D0), nil for no unit. The client
// also masks a creature's or vehicle's counter when its cache record has type flag 0x4000; we keep no such
// flag apart, so that GUID is shown whole.
int unitGuid(lua_State* L) {
    const std::uint64_t guid = guidOf(L, lua::checkString(L, 1, "Usage: UnitGUID(\"unit\")"));
    if (guid == 0 || guid == kNoUnit) {
        lua_pushnil(L);
        return 1;
    }
    const std::string text = std::format("0x{:016X}", guid);
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

// UnitName("unit") (orig: 0x0060E740): "player" (exactly, any case) is the selected character's name; another
// token the unit's name from the caches, "Unknown" (UNKNOWNOBJECT) while it is not known; nil, nil for no unit.
// The realm (the second value) is nil: everyone is on ours.
int unitName(lua_State* L) {
    const char* token = lua::checkString(L, 1, "Usage: UnitName(\"unit\")");
    if (isPlayerToken(token)) {
        lua_pushstring(L, owner(L).environment().character.name.c_str());
        lua_pushnil(L);
        return 2;
    }
    // orig: 0x0060E740: a unit we have answers its own name; one out of sight, its party (or raid, battleground)
    // record's (0x00513CB0, the name SMSG_GROUP_LIST sent), else the player name cache (0x0067D770, which asks the
    // server and answers "Unknown" until then). A pet's name comes from its own cache (0x0067EA30), the answer to
    // CMSG_PET_NAME_QUERY keyed by UNIT_FIELD_PETNUMBER, not the creature cache's name.
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr) {
        return pushNils2(L);
    }
    if (core::iequals(token, "pet")) {
        const std::string_view petName = world->petName();
        if (!petName.empty()) {
            lua_pushlstring(L, petName.data(), petName.size());
            lua_pushnil(L);
            return 2;
        }
    }
    const std::uint64_t guid = guidOf(L, token);
    if (guid == 0 || guid == kNoUnit) {
        return pushNils2(L);
    }
    std::string_view name;
    if (const auto* unit = unitOf(L, token)) {
        name = world->name(*unit);
    } else {
        const auto party = world->partyMembers();
        const auto member = std::ranges::find(party, guid, &net::PartyMember::guid);
        name = member != party.end() ? std::string_view(member->name) : world->playerName(guid);
    }
    if (name.empty()) {
        lua_getglobal(L, "UNKNOWNOBJECT"); // the client's localised global string (0x00819D40)
        if (lua_isstring(L, -1) == 0) {
            lua_pop(L, 1);
            lua_pushstring(L, "Unknown");
        }
    } else {
        lua_pushlstring(L, name.data(), name.size());
    }
    lua_pushnil(L);
    return 2;
}

// UnitInRange("unit") (orig: 0x00612F10): 1 when the unit is one we have, ourselves or a member of our group
// (Unit_IsSelfOrGroupMember), and within 40 yards (0x00A0FF3C) of the unit our controls move; nil otherwise.
int unitInRange(lua_State* L) {
    constexpr double kRange = 40.0;
    const char* token = lua::checkString(L, 1, "Usage: UnitInRange(\"unit\")");
    const GameWorld* world = lua::worldOf(L);
    const auto* unit = world != nullptr ? unitOf(L, token) : nullptr;
    if (unit == nullptr) {
        return lua::pushFlag(L, false);
    }
    const auto party = world->partyMembers();
    const bool group =
        unit->guid() == world->player() || std::ranges::contains(party, unit->guid(), &net::PartyMember::guid);
    const auto mover = world->activeMover() != 0 ? world->activeMover() : world->player();
    const auto* from = group ? world->objects().find(mover) : nullptr;
    if (from == nullptr) {
        return lua::pushFlag(L, false);
    }
    const auto a = unit->position();
    const auto b = from->position();
    const double d =
        std::hypot(static_cast<double>(a.x - b.x), static_cast<double>(a.y - b.y), static_cast<double>(a.z - b.z));
    return lua::pushFlag(L, d < kRange);
}

// UnitHealth("unit") (orig: 0x0060EB60): the health (the predicted value with predictedHealth on, which is the
// field: 0x0073F330 copies it there on every change); 0 for a unit feigning death to us, or without the unit.
int unitHealth(lua_State* L) {
    const auto* unit = unitOf(L, lua::checkString(L, 1, "Usage: UnitHealth(\"unit\")"));
    const bool shown = unit != nullptr && !showsFeigned(L, *unit);
    lua_pushnumber(L, shown ? static_cast<std::int32_t>(unit->u32(uf::UNIT_FIELD_HEALTH)) : 0);
    return 1;
}

// UnitHealthMax("unit") (orig: 0x0060EC60): 0 without the unit.
int unitHealthMax(lua_State* L) {
    const auto* unit = unitOf(L, lua::checkString(L, 1, "Usage: UnitHealthMax(\"unit\")"));
    lua_pushnumber(L, unit != nullptr ? static_cast<std::int32_t>(unit->u32(uf::UNIT_FIELD_MAXHEALTH)) : 0);
    return 1;
}

// UnitPower("unit"[, type]) (orig: 0x0060ED40): the unit's power of `type` (its own type without one, or with 7)
// in display units (kPowerDivisor). Another type answers only for the player; feigning death to us answers 0.
// With predictedPower on the client shows its locally regenerated value (CGUnit_C+0xFB4); we show the field.
int unitPower(lua_State* L) {
    const char* token = lua::checkString(L, 1, R"(Usage: UnitPower("unit"[, type]))");
    const auto type = powerArg(L);
    const auto* unit = type.has_value() ? unitOf(L, token) : nullptr;
    if (!type.has_value() || unit == nullptr || showsFeigned(L, *unit)) {
        lua_pushnumber(L, 0);
        return 1;
    }
    const int t = *type == 7 ? displayPower(*unit) : *type;
    if (t != displayPower(*unit) && unit->guid() != lua::worldOf(L)->player()) {
        lua_pushnumber(L, 0);
        return 1;
    }
    const auto field = static_cast<std::uint16_t>(uf::UNIT_FIELD_POWER1 + t);
    lua_pushnumber(L, t < 7 ? unit->u32(field) / powerDivisor(t) : 0);
    return 1;
}

// UnitPowerMax("unit"[, type]) (orig: 0x0060EF40): as UnitPower, from the maximum, for any type.
int unitPowerMax(lua_State* L) {
    const char* token = lua::checkString(L, 1, R"(Usage: UnitPowerMax("unit"[, type]))");
    const auto type = powerArg(L);
    const auto* unit = type.has_value() ? unitOf(L, token) : nullptr;
    if (!type.has_value() || unit == nullptr) {
        lua_pushnumber(L, 0);
        return 1;
    }
    const int t = *type == 7 ? displayPower(*unit) : *type;
    const auto field = static_cast<std::uint16_t>(uf::UNIT_FIELD_MAXPOWER1 + t);
    lua_pushnumber(L, t < 7 ? unit->u32(field) / powerDivisor(t) : 0);
    return 1;
}

// UnitPowerType("unit"[, index]) (orig: 0x0060F100): the unit's power type and its token; 0 and "" for an index
// other than 1, or without the unit. (A vehicle's own power bar, the five-value answer, waits for vehicles.)
int unitPowerType(lua_State* L) {
    const char* token = lua::checkString(L, 1, R"(Usage: UnitPowerType("unit"[, index]))");
    const bool first = lua_isnumber(L, 2) == 0 || lua_tointeger(L, 2) == 1;
    const auto* unit = first ? unitOf(L, token) : nullptr;
    if (unit == nullptr) {
        lua_pushnumber(L, 0);
        lua_pushstring(L, "");
        return 2;
    }
    const int t = displayPower(*unit);
    lua_pushnumber(L, t);
    lua_pushstring(L, t < 7 ? kPowerToken[static_cast<std::size_t>(t)] : "");
    return 2;
}

// UnitLevel("unit") (orig: 0x0060F9E0): the unit's level; -1 (the skull) for a boss (creature type flag 0x4,
// 0x00715D70) or a hostile unit ten or more levels above us. Without the object "player" is the selected
// character's level, anything else 0. (The client also lowers a hostile level while we are drunk, 0x0048BCF0;
// we keep no drunkenness.)
int unitLevel(lua_State* L) {
    const char* token = lua::checkString(L, 1, "Usage: UnitLevel(\"unit\")");
    const auto* unit = unitOf(L, token);
    if (unit == nullptr) {
        lua_pushnumber(L, isPlayerToken(token) ? owner(L).environment().character.level : 0);
        return 1;
    }
    const GameWorld& world = *lua::worldOf(L);
    const auto level = static_cast<std::int32_t>(unit->u32(uf::UNIT_FIELD_LEVEL));
    const auto* self = world.objects().find(world.player());
    const bool farAbove = self != nullptr && world.reaction(*unit, *self) <= 1 &&
                          level - 10 >= static_cast<std::int32_t>(self->u32(uf::UNIT_FIELD_LEVEL));
    const auto* creature = world.creature(*unit);
    const bool boss = creature != nullptr && (creature->typeFlags & 0x4) != 0;
    lua_pushnumber(L, farAbove || boss ? -1 : level);
    return 1;
}

/// The class or race name for the unit's sex (orig: 0x0072AAB0 / 0x0072AA70 -> 0x007159E0): UNIT_FIELD_BYTES_0
/// byte 2 is the sex, 1 female.
template <typename Row> int pushSexedRow(lua_State* L, const Row* row, bool female) {
    if (row == nullptr) {
        return pushNils2(L);
    }
    const std::string_view name = sexName(female, row->female, row->male, row->name);
    lua_pushlstring(L, name.data(), name.size());
    lua_pushstring(L, row->file.c_str());
    return 2;
}

template <typename Row> const Row* rowWithId(const std::vector<Row>& rows, int id) {
    for (const auto& r : rows) {
        if (r.id == id) {
            return &r;
        }
    }
    return nullptr;
}

// UnitClass("unit") (orig: 0x0060FEC0): the class's name for the unit's sex and its file name; "player" is the
// selected character's; nil, nil without the unit (the client then asks the player name cache, which keeps no
// class here).
int unitClass(lua_State* L) {
    const char* token = lua::checkString(L, 1, "Usage: UnitClass(\"unit\")");
    const auto& env = owner(L).environment();
    if (isPlayerToken(token)) {
        return pushSexedRow(L, rowWithId(env.classes, env.character.classId), env.character.sex == 1);
    }
    const auto* unit = unitOf(L, token);
    if (unit == nullptr) {
        return pushNils2(L);
    }
    return pushSexedRow(L, rowWithId(env.classes, unit->byte(uf::UNIT_FIELD_BYTES_0, 1)),
                        unit->byte(uf::UNIT_FIELD_BYTES_0, 2) == 1);
}

// UnitRace("unit") (orig: 0x0060FD40): as UnitClass, with the race (UNIT_FIELD_BYTES_0 byte 0) and its file
// name (the row's +0x2C).
int unitRace(lua_State* L) {
    const char* token = lua::checkString(L, 1, "Usage: UnitRace(\"unit\")");
    const auto& env = owner(L).environment();
    if (isPlayerToken(token)) {
        return pushSexedRow(L, rowWithId(env.races, env.character.race), env.character.sex == 1);
    }
    const auto* unit = unitOf(L, token);
    if (unit == nullptr) {
        return pushNils2(L);
    }
    return pushSexedRow(L, rowWithId(env.races, unit->byte(uf::UNIT_FIELD_BYTES_0, 0)),
                        unit->byte(uf::UNIT_FIELD_BYTES_0, 2) == 1);
}

// UnitSex("unit") (orig: 0x0060F8E0): 2 male, 3 female, 1 neither or unknown (the table at 0x009FE7EC).
int unitSex(lua_State* L) {
    constexpr std::array<int, 3> kSex{2, 3, 1};
    const char* token = lua::checkString(L, 1, "Usage: UnitSex(\"unit\")");
    int sex = 2; // past the table: "neither"
    if (isPlayerToken(token)) {
        sex = owner(L).environment().character.sex;
    } else if (const auto* unit = unitOf(L, token)) {
        sex = unit->byte(uf::UNIT_FIELD_BYTES_0, 2);
    }
    lua_pushnumber(L, sex >= 0 && sex < 3 ? kSex[static_cast<std::size_t>(sex)] : 1);
    return 1;
}

// UnitIsPlayer("unit") (orig: 0x0060C4B0): 1 for a player character's object (or a group member).
int unitIsPlayer(lua_State* L) {
    const char* token = lua_tostring(L, 1);
    const auto* unit = token != nullptr ? unitOf(L, token) : nullptr;
    return lua::pushFlag(L, unit != nullptr && unit->type() == net::ObjectTypeId::Player);
}

// UnitIsUnit("unit", "otherUnit") (orig: 0x0060C3D0): 1 when the two tokens are the same text (any case), or
// name the same unit.
int unitIsUnit(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: UnitIsUnit("unit", "otherUnit"))");
    }
    const char* a = lua_tostring(L, 1);
    const char* b = lua_tostring(L, 2);
    if (core::iequals(a, b)) {
        return lua::pushFlag(L, true);
    }
    const std::uint64_t ga = guidOf(L, a);
    return lua::pushFlag(L, ga != 0 && ga != kNoUnit && ga == guidOf(L, b));
}

// UnitIsDead("unit") (orig: 0x0060F480 -> object::isDead): no health, or feigning death to someone else.
int unitIsDead(lua_State* L) {
    const auto* unit = unitOf(L, lua::checkString(L, 1, "Usage: UnitIsDead(\"unit\")"));
    if (unit == nullptr) {
        return lua::pushFlag(L, false);
    }
    return lua::pushFlag(L, static_cast<std::int32_t>(unit->u32(uf::UNIT_FIELD_HEALTH)) <= 0 || showsFeigned(L, *unit));
}

// UnitIsCharmed("unit") (orig: 0x0060D7D0): a unit someone charms, its UNIT_FIELD_CHARMEDBY guid not 0.
int unitIsCharmed(lua_State* L) {
    const auto* unit = unitOf(L, lua::checkString(L, 1, "Usage: UnitIsCharmed(\"unit\")"));
    return lua::pushFlag(L, unit != nullptr && unit->u64(uf::UNIT_FIELD_CHARMEDBY) != 0);
}

/// A player's ghost: PLAYER_FLAGS 0x10 (orig: the type test and +0x1008 +8 bit 4 in 0x0060F580).
bool isGhost(const object::Object& unit) {
    return unit.type() == net::ObjectTypeId::Player && (unit.u32(uf::PLAYER_FLAGS) & net::player_flag::Ghost) != 0;
}

// UnitIsGhost("unit") (orig: 0x0060F580).
int unitIsGhost(lua_State* L) {
    const auto* unit = unitOf(L, lua::checkString(L, 1, "Usage: UnitIsGhost(\"unit\")"));
    return lua::pushFlag(L, unit != nullptr && isGhost(*unit));
}

// UnitIsDeadOrGhost("unit") (orig: 0x0060F680): the unit's own dead test (vfunc +0x128: no health; a player's
// also its ghost) or feigning death to someone else.
int unitIsDeadOrGhost(lua_State* L) {
    const auto* unit = unitOf(L, lua::checkString(L, 1, "Usage: UnitIsDeadOrGhost(\"unit\")"));
    if (unit == nullptr) {
        return lua::pushFlag(L, false);
    }
    const bool dead = static_cast<std::int32_t>(unit->u32(uf::UNIT_FIELD_HEALTH)) <= 0 || isGhost(*unit);
    return lua::pushFlag(L, dead || showsFeigned(L, *unit));
}

// UnitIsConnected("unit") (orig: 0x0060F790): 1 while the unit's object is there; without one, the party
// status bit at 0x00BD0D08 (+8) for a member, or the presence of a party-pet record for a pet (0x00513CB0).
int unitIsConnected(lua_State* L) {
    const std::string_view token = lua::checkString(L, 1, "Usage: UnitIsConnected(\"unit\")");
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr) {
        return lua::pushFlag(L, false);
    }
    const UnitToken t = resolveUnit(*world, token);
    if (!t.valid || t.guid == 0) {
        return lua::pushFlag(L, false);
    }
    if (world->objects().find(t.guid) != nullptr) {
        return lua::pushFlag(L, true);
    }
    for (const net::PartyMember& member : world->partyMembers()) {
        if (member.guid == t.guid) {
            return lua::pushFlag(L, member.online());
        }
    }
    // The party-pet records are only filled by SMSG_PARTY_MEMBER_STATS; no pet stats are kept yet.
    return lua::pushFlag(L, false);
}

/// The two units of a two-unit function, or nulls.
std::pair<const object::Object*, const object::Object*> unitPair(lua_State* L, const char* usage) {
    if (lua_isstring(L, 1) == 0 || lua_isstring(L, 2) == 0) {
        lua::raise(L, "{}", usage);
    }
    return {unitOf(L, lua_tostring(L, 1)), unitOf(L, lua_tostring(L, 2))};
}

// UnitReaction("unit", "otherUnit") (orig: 0x0060D280): CGUnit_C::UnitReaction plus one (1 hated .. 8 exalted).
int unitReaction(lua_State* L) {
    const auto [a, b] = unitPair(L, R"(Usage: UnitReaction("unit", "otherUnit"))");
    if (a == nullptr || b == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushnumber(L, lua::worldOf(L)->reaction(*a, *b) + 1);
    return 1;
}

// UnitIsEnemy("unit", "otherUnit") (orig: 0x0060D330): reaction hated or hostile (below 2).
int unitIsEnemy(lua_State* L) {
    const auto [a, b] = unitPair(L, R"(Usage: UnitIsEnemy("unit", "otherUnit"))");
    return lua::pushFlag(L, a != nullptr && b != nullptr && lua::worldOf(L)->reaction(*a, *b) < 2);
}

// UnitIsFriend("unit", "otherUnit") (orig: 0x0060D3D0): CGUnit_C::IsFriendlyTo (0x00514050: reaction friendly
// or better), or "player" against ourselves or our group (with no objects needed).
int unitIsFriend(lua_State* L) {
    const auto [a, b] = unitPair(L, R"(Usage: UnitIsFriend("unit", "otherUnit"))");
    if (a != nullptr && b != nullptr && lua::worldOf(L)->reaction(*a, *b) >= 4) {
        return lua::pushFlag(L, true);
    }
    const char* first = lua_tostring(L, 1);
    const char* second = lua_tostring(L, 2);
    return lua::pushFlag(L, (isPlayerToken(first) && isSelfOrGroup(L, guidOf(L, second))) ||
                                (isPlayerToken(second) && isSelfOrGroup(L, guidOf(L, first))));
}

// UnitCanAttack("unit", "otherUnit") (orig: 0x0060D730 -> CGUnit_C::CanAttack 0x00729740).
int unitCanAttack(lua_State* L) {
    const auto [a, b] = unitPair(L, R"(Usage: UnitCanAttack("unit", "otherUnit"))");
    return lua::pushFlag(L, a != nullptr && b != nullptr && lua::worldOf(L)->canAttack(*a, *b));
}

/// The one-unit tests on a field: 1 when the unit has any of `mask`'s bits in `field`, nil otherwise or without
/// it. The client's usage check comes first.
template <std::uint16_t Field, std::uint32_t Mask> int unitHasFlag(lua_State* L, const char* usage) {
    const auto* unit = unitOf(L, lua::checkString(L, 1, usage));
    return lua::pushFlag(L, unit != nullptr && (unit->u32(Field) & Mask) != 0);
}

// UnitAffectingCombat (orig: 0x0060F860): UNIT_FIELD_FLAGS 0x80000, in combat.
int unitAffectingCombat(lua_State* L) {
    return unitHasFlag<uf::UNIT_FIELD_FLAGS, net::unit_flag::InCombat>(L, "Usage: UnitAffectingCombat(\"unit\")");
}
// UnitPlayerControlled (orig: 0x0060CBA0): UNIT_FIELD_FLAGS 0x8.
int unitPlayerControlled(lua_State* L) {
    return unitHasFlag<uf::UNIT_FIELD_FLAGS, net::unit_flag::PlayerControlled>(L,
                                                                               "Usage: UnitPlayerControlled(\"unit\")");
}
// UnitIsTapped, UnitIsTappedByPlayer, UnitIsTappedByAllThreatList (orig: 0x00611130, 0x006111B0, 0x00611230):
// UNIT_DYNAMIC_FLAGS 0x4, 0x8, 0x80.
int unitIsTapped(lua_State* L) { return unitHasFlag<uf::UNIT_DYNAMIC_FLAGS, 0x4>(L, "Usage: UnitIsTapped(\"unit\")"); }
int unitIsTappedByPlayer(lua_State* L) {
    return unitHasFlag<uf::UNIT_DYNAMIC_FLAGS, 0x8>(L, "Usage: UnitIsTappedByPlayer(\"unit\")");
}
int unitIsTappedByAllThreatList(lua_State* L) {
    return unitHasFlag<uf::UNIT_DYNAMIC_FLAGS, 0x80>(L, "Usage: UnitIsTappedByAllThreatList(\"unit\")");
}

// UnitIsVisible("unit") (orig: 0x0060C350): 1 while the unit's object is there.
int unitIsVisible(lua_State* L) {
    const char* token = lua_tostring(L, 1);
    return lua::pushFlag(L, token != nullptr && unitOf(L, token) != nullptr);
}

// UnitIsCorpse("unit") (orig: 0x0060C6F0): 1 when the token names a corpse object (type mask 0x80).
int unitIsCorpse(lua_State* L) {
    const char* token = lua_tostring(L, 1);
    const GameWorld* world = lua::worldOf(L);
    if (token == nullptr || world == nullptr) {
        return lua::pushFlag(L, false);
    }
    const auto* o = world->objects().find(resolveUnit(*world, token).guid);
    return lua::pushFlag(L, o != nullptr && o->type() == net::ObjectTypeId::Corpse);
}

// UnitClassification("unit") (orig: 0x0060D970 -> 0x00718A00): the creature's rank by name (the table at
// 0x00AD21BC), "normal" for a pet (UNIT_FIELD_PETNUMBER set), a player or without the unit.
int unitClassification(lua_State* L) {
    constexpr std::array<const char*, 6> kRank{"normal", "elite", "rareelite", "worldboss", "rare", "trivial"};
    const char* token = lua_tostring(L, 1);
    const auto* unit = token != nullptr ? unitOf(L, token) : nullptr;
    std::uint32_t rank = 0;
    if (unit != nullptr && unit->u32(uf::UNIT_FIELD_PETNUMBER) == 0) {
        if (const auto* creature = lua::worldOf(L)->creature(*unit)) {
            rank = creature->rank;
        }
    }
    lua_pushstring(L, rank < kRank.size() ? kRank[rank] : "normal");
    return 1;
}

// GetQuestGreenRange() (orig: 0x005E51A0 -> 0x005E2860): how many levels below ours still count as green, from
// the table at 0x00A1C4A0 by our level / 5 (capped at 19); 0 without the player object.
int getQuestGreenRange(lua_State* L) {
    constexpr std::array<int, 20> kGreen{4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8};
    const GameWorld* world = lua::worldOf(L);
    const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    if (self == nullptr) {
        lua_pushnumber(L, 0);
        return 1;
    }
    const std::uint32_t row = std::min<std::uint32_t>(self->u32(uf::UNIT_FIELD_LEVEL) / 5, 19);
    lua_pushnumber(L, kGreen[row]);
    return 1;
}

// UnitPVPName("unit") (orig: 0x0060E9A0): the unit's name with its chosen title (0x0072A290, CharTitles' format);
// nil without the unit. CharTitles' names are not loaded yet: a titled player shows the plain name.
int unitPVPName(lua_State* L) {
    const auto* unit = unitOf(L, lua::checkString(L, 1, "Usage: UnitPVPName(\"unit\")"));
    const std::string_view name = unit != nullptr ? lua::worldOf(L)->name(*unit) : std::string_view();
    if (unit == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushlstring(L, name.data(), name.size());
    }
    return 1;
}

// IsTitleKnown(id) (orig: 0x0051B410): bit `id` of PLAYER__FIELD_KNOWN_TITLES, 1 or 0 (0 for id 0 or without the
// player). GetCurrentTitle() (orig: 0x0051B3B0): PLAYER_CHOSEN_TITLE.
int isTitleKnown(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: IsTitleKnown(titleMaskID)");
    }
    const auto id = static_cast<std::uint32_t>(std::lround(lua_tonumber(L, 1)));
    const GameWorld* world = lua::worldOf(L);
    const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    bool known = false;
    if (self != nullptr && id != 0 && id < 192) {
        const auto word = self->u32(static_cast<std::uint16_t>(uf::PLAYER__FIELD_KNOWN_TITLES + (id / 32)));
        known = ((word >> (id % 32)) & 1u) != 0;
    }
    lua_pushnumber(L, known ? 1 : 0);
    return 1;
}
int getCurrentTitle(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    lua_pushnumber(L, self != nullptr ? static_cast<std::int32_t>(self->u32(uf::PLAYER_CHOSEN_TITLE)) : 0);
    return 1;
}

/// The filter words of UnitAura's last argument (orig: 0x00608390's loop): split at spaces and '|', compared
/// without case; HELPFUL and HARMFUL take each other's place, the rest add up. A word the client does not know
/// is skipped.
std::uint8_t auraFilter(std::string_view words, std::uint8_t filter) {
    using Q = AuraQuery;
    constexpr auto kAdded = std::to_array<std::pair<std::string_view, std::uint8_t>>({
        {"PLAYER", Q::Player},
        {"RAID", Q::Raid},
        {"CANCELABLE", Q::Cancelable},
        {"NOT_CANCELABLE", Q::NotCancelable},
    });
    constexpr std::string_view kSeparators = " |";
    while (true) {
        const auto start = words.find_first_not_of(kSeparators);
        if (start == std::string_view::npos) {
            return filter;
        }
        words.remove_prefix(start);
        const std::string_view word = words.substr(0, words.find_first_of(kSeparators));
        words.remove_prefix(word.size());
        if (core::iequals(word, "HELPFUL")) {
            filter = static_cast<std::uint8_t>((filter & ~Q::Harmful) | Q::Helpful);
        } else if (core::iequals(word, "HARMFUL")) {
            filter = static_cast<std::uint8_t>((filter & ~Q::Helpful) | Q::Harmful);
        } else if (const auto* added =
                       std::ranges::find_if(kAdded, [&](const auto& w) { return core::iequals(word, w.first); });
                   added != kAdded.end()) {
            filter |= added->second;
        }
    }
}

/// The arguments Script_ReadUnitAuraArgs 0x006110A0 and Script_ParseAuraArgs 0x00608390 read for the aura
/// functions. The strings point into Lua's stack and stay valid for the callback.
struct AuraArgs {
    const char* token;
    AuraQuery query;
};

AuraArgs readAuraArgs(lua_State* L, const char* usage) {
    if (lua_isstring(L, 1) == 0 || (lua_isnumber(L, 2) == 0 && lua_isstring(L, 2) == 0)) {
        lua::raise(L, "{}", usage);
        return {}; // never reached: lua_error longjmps
    }
    AuraArgs args{.token = lua_tostring(L, 1), .query = {}};
    int filterArg = 3;
    if (lua_isnumber(L, 2) != 0) {
        // Index 1 is the first; 0 and below name nothing (the client's index - 1 is then negative, with no name).
        const auto n = lua_tointeger(L, 2);
        args.query.index = n < 1 ? -1 : static_cast<int>(std::min<lua_Integer>(n - 1, 256));
    } else {
        args.query.name = lua_tostring(L, 2);
        if (const char* rank = lua_tostring(L, 3)) {
            args.query.rank = rank;
        }
        filterArg = 4;
    }
    if (lua_isstring(L, filterArg) != 0) {
        args.query.filter = auraFilter(lua_tostring(L, filterArg), args.query.filter);
    }
    return args;
}

/// UnitAura, UnitBuff and UnitDebuff (orig: 0x00614D40, 0x00614CA0, 0x00614CF0 over 0x006110A0 for the arguments
/// and 0x006147C0 for the answer): ("unit", index[, "filter"]) or ("unit", "name"[, "rank"[, "filter"]]). The
/// filter starts as HELPFUL; UnitBuff and UnitDebuff then force theirs. Answers name, rank, icon, count,
/// debuffType, duration, expirationTime, unitCaster, isStealable, shouldConsolidate, spellId - nothing for no
/// such aura or a unit that is not in the world.
int unitAuraWith(lua_State* L, const char* usage, std::uint8_t forced) {
    AuraArgs args = readAuraArgs(L, usage);
    if (forced == AuraQuery::Helpful) {
        args.query.filter = static_cast<std::uint8_t>((args.query.filter & ~AuraQuery::Harmful) | AuraQuery::Helpful);
    } else if (forced == AuraQuery::Harmful) {
        args.query.filter = static_cast<std::uint8_t>((args.query.filter & ~AuraQuery::Helpful) | AuraQuery::Harmful);
    }
    const GameWorld* world = lua::worldOf(L);
    const auto* unit = unitOf(L, args.token);
    // 0x006147C0: a unit we cannot see, or one with aura flag 0x10000 at UNIT_FIELD_FLAGS, is answered from
    // the party member's stats record (spell ids at +0x20/+0x68, flags at +0x120/+0x168).
    constexpr std::uint32_t kAuraFromPartyStats = 0x10000;
    std::optional<AuraView> aura;
    if (unit != nullptr && (unit->u32(uf::UNIT_FIELD_FLAGS) & kAuraFromPartyStats) == 0) {
        aura = world->aura(*unit, args.query);
    } else if (world != nullptr) {
        const std::uint64_t guid = resolveUnit(*world, args.token).guid;
        if (guid != 0 && guid != kNoUnit) {
            aura = world->partyAura(guid, args.query);
        }
    }
    if (!aura) {
        return 0;
    }
    const auto pushText = [&](const std::string& text, bool nilIfEmpty) {
        if (nilIfEmpty && text.empty()) {
            lua_pushnil(L);
        } else {
            lua_pushlstring(L, text.data(), text.size());
        }
    };
    pushText(aura->name, false);
    pushText(aura->rank, false);
    pushText(aura->icon, true);
    lua_pushnumber(L, aura->count);
    if (aura->debuffType) {
        pushText(*aura->debuffType, false);
    } else {
        lua_pushnil(L);
    }
    lua_pushnumber(L, aura->duration);
    lua_pushnumber(L, aura->expiration);
    pushText(unitTokenOf(*world, aura->caster), true);
    lua::pushFlag(L, aura->stealable);
    lua::pushFlag(L, aura->consolidate);
    lua_pushnumber(L, aura->spellId);
    return 11;
}
int unitAura(lua_State* L) {
    return unitAuraWith(L, R"(Usage: UnitAura("unit", [index] or ["name", "rank"][, "filter"]))", 0);
}
int unitBuff(lua_State* L) {
    return unitAuraWith(L, R"(Usage: UnitBuff("unit", [index] or ["name", "rank"][, "filter"]))", AuraQuery::Helpful);
}
int unitDebuff(lua_State* L) {
    return unitAuraWith(L, R"(Usage: UnitDebuff("unit", [index] or ["name", "rank"][, "filter"]))", AuraQuery::Harmful);
}

// CancelUnitBuff ("unit", [index] or ["name", "rank"][, "filter"]) (orig: 0x00804220). The player's aura is turned
// off when its slot is cancelable (flag 0x10) or the filter asks for PLAYER (bit 4); the aura effect and the packet
// are 0x00802F80's. The branch for another unit only leaves a vehicle, which openwow does not model here.
int cancelUnitBuff(lua_State* L) {
    const AuraArgs args = readAuraArgs(L, R"(Usage: CancelUnitBuff("unit", [index] or ["name", "rank"][, "filter"]))");
    GameWorld* world = lua::worldOf(L);
    const auto* unit = unitOf(L, args.token);
    if (world == nullptr || unit == nullptr || unit->guid() != world->player()) {
        return 0;
    }
    const auto aura = world->aura(*unit, args.query);
    if (!aura || (!aura->cancelable && (args.query.filter & AuraQuery::Player) == 0)) {
        return 0;
    }
    world->turnSpellOff(aura->spellId, static_cast<int>(aura->slot), ow_taint_get(L) != OW_TAINT_SECURE);
    return 0;
}

constexpr auto kUnitGlobals = std::to_array<luaL_Reg>({
    {.name = "UnitAura", .func = unitAura},
    {.name = "UnitBuff", .func = unitBuff},
    {.name = "UnitDebuff", .func = unitDebuff},
    {.name = "CancelUnitBuff", .func = cancelUnitBuff},
    {.name = "UnitExists", .func = unitExists},
    {.name = "UnitGUID", .func = unitGuid},
    {.name = "UnitName", .func = unitName},
    {.name = "UnitInRange", .func = unitInRange},
    {.name = "UnitHealth", .func = unitHealth},
    {.name = "UnitHealthMax", .func = unitHealthMax},
    {.name = "UnitPower", .func = unitPower},
    {.name = "UnitPowerMax", .func = unitPowerMax},
    {.name = "UnitPowerType", .func = unitPowerType},
    {.name = "UnitLevel", .func = unitLevel},
    {.name = "UnitClass", .func = unitClass},
    {.name = "UnitRace", .func = unitRace},
    {.name = "UnitSex", .func = unitSex},
    {.name = "UnitIsPlayer", .func = unitIsPlayer},
    {.name = "UnitIsUnit", .func = unitIsUnit},
    {.name = "UnitIsDead", .func = unitIsDead},
    {.name = "UnitIsCharmed", .func = unitIsCharmed},
    {.name = "UnitIsGhost", .func = unitIsGhost},
    {.name = "UnitIsDeadOrGhost", .func = unitIsDeadOrGhost},
    {.name = "UnitIsConnected", .func = unitIsConnected},
    {.name = "UnitReaction", .func = unitReaction},
    {.name = "UnitIsEnemy", .func = unitIsEnemy},
    {.name = "UnitIsFriend", .func = unitIsFriend},
    {.name = "UnitCanAttack", .func = unitCanAttack},
    {.name = "UnitAffectingCombat", .func = unitAffectingCombat},
    {.name = "UnitPlayerControlled", .func = unitPlayerControlled},
    {.name = "UnitIsTapped", .func = unitIsTapped},
    {.name = "UnitIsTappedByPlayer", .func = unitIsTappedByPlayer},
    {.name = "UnitIsTappedByAllThreatList", .func = unitIsTappedByAllThreatList},
    {.name = "UnitIsVisible", .func = unitIsVisible},
    {.name = "UnitIsCorpse", .func = unitIsCorpse},
    {.name = "UnitClassification", .func = unitClassification},
    {.name = "GetQuestGreenRange", .func = getQuestGreenRange},
    {.name = "UnitPVPName", .func = unitPVPName},
    {.name = "IsTitleKnown", .func = isTitleKnown},
    {.name = "GetCurrentTitle", .func = getCurrentTitle},
});

} // namespace

void FrameScript::registerUnitApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kUnitGlobals); }

} // namespace ow::ui
