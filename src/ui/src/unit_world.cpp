/// @file unit_world.cpp
/// The client's unit tokens and the unit events it fires from field changes (game_world.hpp; docs/re/ui.md
/// "Units").

#include "ow/ui/game_world.hpp"

#include "ow/core/strings.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::ui {

namespace {

namespace uf = net::uf;

/// The unit fields start after the object's (UNIT_FIELD_CHARM is the first); the event ids count from there.
constexpr std::uint16_t kUnitFieldBase = uf::UNIT_FIELD_CHARM;
/// The watched part of the unit fields: ids 0 to 0x8D (orig: the loop bound in 0x00614190).
constexpr std::size_t kWatchedFields = 0x8E;

/// The name table's first 0x8E entries (orig: 0x00608880 writes them to 0x00C24EB0 + 4 * id).
constexpr auto kFieldEvents = [] {
    std::array<const char*, kWatchedFields> t{};
    t[0x00] = t[0x02] = "UNIT_PET"; // UNIT_FIELD_CHARM, UNIT_FIELD_SUMMON
    t[0x0C] = "UNIT_TARGET";
    t[0x11] = "UNIT_DISPLAYPOWER"; // UNIT_FIELD_BYTES_0
    t[0x12] = "UNIT_HEALTH";
    t[0x13] = "UNIT_MANA";
    t[0x14] = "UNIT_RAGE";
    t[0x15] = "UNIT_FOCUS";
    t[0x16] = "UNIT_ENERGY";
    t[0x17] = "UNIT_HAPPINESS";
    t[0x19] = "UNIT_RUNIC_POWER";
    t[0x1A] = "UNIT_MAXHEALTH";
    t[0x1B] = "UNIT_MAXMANA";
    t[0x1C] = "UNIT_MAXRAGE";
    t[0x1D] = "UNIT_MAXFOCUS";
    t[0x1E] = "UNIT_MAXENERGY";
    t[0x1F] = "UNIT_MAXHAPPINESS";
    t[0x21] = "UNIT_MAXRUNIC_POWER";
    t[0x30] = "UNIT_LEVEL";
    t[0x31] = "UNIT_FACTION";
    t[0x35] = t[0x36] = "UNIT_FLAGS"; // UNIT_FIELD_FLAGS, UNIT_FIELD_FLAGS_2
    t[0x38] = t[0x39] = "UNIT_ATTACK_SPEED";
    for (std::size_t i = 0x40; i <= 0x43; ++i) {
        t[i] = "UNIT_DAMAGE";
    }
    t[0x47] = t[0x48] = "UNIT_PET_EXPERIENCE";
    t[0x49] = "UNIT_DYNAMIC_FLAGS";
    for (std::size_t i = 0x5D; i <= 0x71; ++i) {
        t[i] = "UNIT_RESISTANCES";
    }
    for (std::size_t i = 0x75; i <= 0x77; ++i) {
        t[i] = "UNIT_ATTACK_POWER";
    }
    for (std::size_t i = 0x78; i <= 0x7A; ++i) {
        t[i] = "UNIT_RANGED_ATTACK_POWER";
    }
    t[0x7D] = t[0x84] = "UNIT_MANA"; // the two power-regen arrays, one watcher each
    return t;
}();

/// A player's 19 visible items (entry and enchantment each), the range UNIT_INVENTORY_CHANGED watches.
std::array<std::uint32_t, 38> visibleItems(const object::Object& unit) {
    std::array<std::uint32_t, 38> out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = unit.u32(static_cast<std::uint16_t>(uf::PLAYER_VISIBLE_ITEM_1_ENTRYID + i));
    }
    return out;
}

/// A player's quest log (25 slots of 5 fields), the range UNIT_QUEST_LOG_CHANGED watches.
std::array<std::uint32_t, 125> questLogFields(const object::Object& unit) {
    std::array<std::uint32_t, 125> out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = unit.u32(static_cast<std::uint16_t>(uf::PLAYER_QUEST_LOG_1_1 + i));
    }
    return out;
}

/// How many fields the watcher at `id` covers (orig: the size switch in 0x00614190, in bytes / 4): the
/// GUIDs two, the power-regen arrays seven, everything else one.
constexpr std::size_t watchedWords(std::size_t id) {
    switch (id) {
    case 0x00:
    case 0x02:
    case 0x06:
    case 0x0C: return 2;
    case 0x7D:
    case 0x84: return 7;
    default: return 1;
    }
}

/// `text` starts with `prefix` (any case): it is taken off, as the client's strnicmp then pointer bump.
bool take(std::string_view& text, std::string_view prefix) {
    if (text.size() < prefix.size() || !core::iequals(text.substr(0, prefix.size()), prefix)) {
        return false;
    }
    text.remove_prefix(prefix.size());
    return true;
}

/// The number after a group token ("party2"), as 0x0076F190 reads it (taken off `text`); 0 when there is none.
int takeIndex(std::string_view& text) {
    int value = 0;
    std::size_t digits = 0;
    for (; digits < text.size() && text[digits] >= '0' && text[digits] <= '9'; ++digits) {
        value = value * 10 + (text[digits] - '0');
    }
    text.remove_prefix(digits);
    return value;
}

/// A unit's pet: its charm, else its summon (orig: the "+0xD0 / +0xD0+8" pair in 0x0060ABF0 and 0x0060BB70).
std::uint64_t petOf(const object::Object& unit) {
    const std::uint64_t charm = unit.u64(uf::UNIT_FIELD_CHARM);
    return charm != 0 ? charm : unit.u64(uf::UNIT_FIELD_SUMMON);
}

std::uint64_t playerPet(const GameWorld& world) {
    const auto* self = world.objects().find(world.player());
    return self != nullptr ? petOf(*self) : 0;
}

/// The guid in party slot `index` (1..4), as 0x0052BC50 reads the table at 0x00BD1948.
std::uint64_t partyGuid(const GameWorld& world, int index) {
    const std::span<const net::PartyMember> party = world.partyMembers();
    if (index < 1 || static_cast<std::size_t>(index) > party.size()) {
        return 0;
    }
    return party[static_cast<std::size_t>(index) - 1].guid;
}

/// "partypetN" (0x0052C6E0): the member object's charm or summon, else its pet record from party stats,
/// which we do not keep. Offline members have no object, so their token names no unit.
std::uint64_t partyPet(const GameWorld& world, int index) {
    const std::uint64_t guid = partyGuid(world, index);
    if (guid == 0) {
        return 0;
    }
    const auto* member = world.objects().find(guid);
    return member != nullptr ? petOf(*member) : 0;
}

/// The "target"/"pet" suffixes after a base (orig: 0x0060AAA0). The player's own target is the UI's, anyone
/// else's their UNIT_FIELD_TARGET; "pet" only works on the player or a group member (or with the player's flag
/// at +0x1008+8 bit 19 - a GM's; not ours). False ends the token as no unit.
bool applySuffixes(const GameWorld& world, std::string_view rest, std::uint64_t& guid) {
    while (!rest.empty()) {
        if (rest.front() == '-') {
            rest.remove_prefix(1);
        }
        if (take(rest, "target")) {
            if (guid == world.player()) {
                guid = world.target();
            } else {
                const auto* unit = world.objects().find(guid);
                guid = (unit != nullptr && object::isUnit(*unit)) ? unit->u64(uf::UNIT_FIELD_TARGET) : 0;
            }
        } else if (take(rest, "pet")) {
            if (guid != world.player()) { // no group: nobody else's pet is known
                guid = 0;
                return false;
            }
            const auto* unit = world.objects().find(guid);
            guid = unit != nullptr ? petOf(*unit) : 0;
        } else {
            guid = 0;
            return false;
        }
    }
    return true;
}

/// The base of a token: its GUID and the text after it; nullopt when it is none of the bases.
std::optional<std::uint64_t> base(const GameWorld& world, std::string_view& text) {
    if (take(text, "player")) {
        return world.player();
    }
    if (take(text, "vehicle")) {
        // Our player's vehicle (its transport GUID, vtable +0x40); only our own seat is known.
        const auto seat = world.vehicleSeat(world.player());
        return seat ? seat->vehicle : 0;
    }
    if (take(text, "pet")) {
        return playerPet(world);
    }
    if (take(text, "target")) {
        return world.target();
    }
    // The group tokens (orig: 0x0060ABF0 -> 0x00512A60 / 0x00512A70): "partyN" is the slot's guid,
    // including an offline member; "partypetN" is that member's charm or summon from its object, or its
    // cached pet guid (0x00BD0E68 + N*0xC4, only filled by party-member stats we do not keep yet). Check
    // "partypet" before "party", "raidpet" before "raid" and "arenapet" before "arena", as the client does.
    if (take(text, "partypet")) {
        const int index = takeIndex(text);
        return partyPet(world, index);
    }
    if (take(text, "party")) {
        const int index = takeIndex(text);
        return partyGuid(world, index);
    }
    for (const std::string_view group : {"raidpet", "raid", "boss", "arenapet", "arena", "commentator"}) {
        if (take(text, group)) {
            takeIndex(text);
            return 0;
        }
    }
    if (take(text, "mouseover")) {
        // Only an object we have (or a group member): a unit that left the world leaves no mouseover.
        const std::uint64_t guid = world.mouseover();
        return world.objects().find(guid) != nullptr ? guid : 0;
    }
    if (take(text, "focus")) {
        return world.focus();
    }
    // "npc", "questnpc" and "none" compare the whole rest (length 0x7FFFFFFF): a suffix is not taken.
    if (core::iequals(text, "npc")) {
        text = {};
        return world.npcUnit(); // g_npcGuid 0x00BD07A8
    }
    if (core::iequals(text, "questnpc")) {
        text = {};
        return world.questNpcUnit(); // the quest dialog's giver, 0x00C0D648
    }
    if (core::iequals(text, "none")) {
        text = {};
        return ~0ull; // the client's -1: no object has it
    }
    return std::nullopt;
}

// The party frame's names (0x0060A360) are checked before pet names in 0x0060A630. The group list already
// put them in the name cache; an object need not exist (or be named yet).
std::uint64_t partyByName(const GameWorld& world, std::string_view name) {
    for (const net::PartyMember& member : world.partyMembers()) {
        if (member.guid != 0 && core::iequals(world.playerName(member.guid), name)) {
            return member.guid;
        }
    }
    return 0;
}

/// A name standing for a unit (orig: 0x0060A630): the player's, then the four party members' (0x0052BD10
/// names from the party frame), then its pet's, compared whole and in any case, with "-target"/"-pet" suffixes
/// after it. Only the first 0x30 characters before them count.
UnitToken byName(const GameWorld& world, std::string_view token) {
    std::string_view name = token;
    std::string_view rest;
    for (std::size_t i = 0; i < token.size(); ++i) {
        if (token[i] == '-') {
            const std::string_view suffix = token.substr(i);
            const auto startsWith = [&](std::string_view p) {
                return suffix.size() >= p.size() && core::iequals(suffix.substr(0, p.size()), p);
            };
            if (core::iequals(suffix, "-target") || core::iequals(suffix, "-pet") || startsWith("-target-") ||
                startsWith("-pet-")) {
                name = token.substr(0, i);
                rest = suffix;
                break;
            }
        }
    }
    std::uint64_t guid = 0;
    const auto* self = world.objects().find(world.player());
    if (self != nullptr && core::iequals(world.name(*self), name)) {
        guid = self->guid();
    } else {
        guid = partyByName(world, name);
        if (guid == 0) {
            const auto* pet = world.objects().find(playerPet(world));
            if (pet != nullptr && core::iequals(world.name(*pet), name)) {
                guid = pet->guid();
            }
        }
    }
    if (guid == 0 || !applySuffixes(world, rest, guid)) {
        return {};
    }
    return {.valid = true, .guid = guid != 0 ? guid : kNoUnit};
}

/// The unit flags and UNIT_FIELD_BYTES_2 PvP bits the assist test reads (orig: 0x007293D0).
constexpr std::uint8_t kPvpFlagged = 0x1, kPvpFreeForAll = 0x4, kPvpSanctuary = 0x8;
/// Creature cache type flags (+0xC of the record at unit +0x964): 0x00715F90 reads bit 12, 0x00715DF0 bit 26.
constexpr std::uint32_t kTypeFlagBit12 = 0x1000, kTypeFlagBit26 = 0x04000000;
constexpr int kReactionFriendly = 4;
constexpr std::uint8_t kStandStateDead = 7;

bool creatureTypeFlag(const GameWorld& world, const object::Object& unit, std::uint32_t flag) {
    const auto* record = world.creature(unit);
    return record != nullptr && (record->typeFlags & flag) != 0;
}

/// The player that controls `unit` (orig: 0x00718B70): itself if a player, else the player behind its
/// UNIT_FIELD_CHARMEDBY (or, when that is 0, UNIT_FIELD_CREATEDBY), or that unit's own controller one step on.
const object::Object* controllingPlayer(const GameWorld& world, const object::Object& unit) {
    const auto controller = [&](const object::Object& u) {
        const std::uint64_t by = u.u64(uf::UNIT_FIELD_CHARMEDBY);
        return world.objects().find(by != 0 ? by : u.u64(uf::UNIT_FIELD_CREATEDBY));
    };
    const object::Object* first = &unit;
    if (unit.u64(uf::UNIT_FIELD_CHARMEDBY) != 0 || unit.u64(uf::UNIT_FIELD_CREATEDBY) != 0) {
        first = controller(unit);
    }
    if (first == nullptr || !object::isUnit(*first)) {
        return nullptr;
    }
    if (first->type() == object::ObjectTypeId::Player) {
        return first;
    }
    const object::Object* second = controller(*first);
    return second != nullptr && second->type() == object::ObjectTypeId::Player ? second : nullptr;
}

/// The unit's own dead test (vfunc +0x128: no health, or a player's ghost), the dead dynamic flag, or the dead
/// stand state (vfunc +0x138 == 7): GameUI_TabFilter's mode 1 test, the name search's 10000-yard penalty.
bool looksDead(const object::Object& unit) {
    const bool ghost =
        unit.type() == object::ObjectTypeId::Player && (unit.u32(uf::PLAYER_FLAGS) & net::player_flag::Ghost) != 0;
    return static_cast<std::int32_t>(unit.u32(uf::UNIT_FIELD_HEALTH)) <= 0 || ghost ||
           (unit.u32(uf::UNIT_DYNAMIC_FLAGS) & object::kDynamicFlagDead) != 0 ||
           unit.byte(uf::UNIT_FIELD_BYTES_1, 0) == kStandStateDead;
}

/// GameUI_TabFilter (orig: 0x00518E40) for the modes the name search is called with here.
bool tabFilter(const GameWorld& world, const object::Object& self, const object::Object& unit, int mode) {
    if (mode == 3) { // a friend: the assist test, and some health
        return canAssist(world, self, unit) && static_cast<std::int32_t>(unit.u32(uf::UNIT_FIELD_HEALTH)) >= 1;
    }
    return true; // mode 0 (and the modes no caller uses yet) filter nothing here
}

} // namespace

// orig: CGUnit_C__CanAssist @ 0x007293D0, flag 0 (docs/re/click-to-move.md "Follow")
bool canAssist(const GameWorld& world, const object::Object& self, const object::Object& target) {
    const std::uint32_t targetFlags = target.u32(uf::UNIT_FIELD_FLAGS);
    if ((targetFlags & net::unit_flag::NotSelectable) != 0) {
        return false;
    }
    const bool selfControlled = (self.u32(uf::UNIT_FIELD_FLAGS) & net::unit_flag::PlayerControlled) != 0;
    if ((targetFlags & (selfControlled ? net::unit_flag::ImmuneToPc : net::unit_flag::ImmuneToNpc)) != 0) {
        return false;
    }
    if (world.reaction(self, target) < kReactionFriendly && !creatureTypeFlag(world, self, kTypeFlagBit26)) {
        return false;
    }
    const std::uint8_t targetPvp = target.byte(uf::UNIT_FIELD_BYTES_2, 1);
    if ((targetFlags & net::unit_flag::PlayerControlled) == 0) {
        // An NPC: a player-controlled helper needs it PvP-flagged, or one of its two creature type flags.
        return !selfControlled || (targetPvp & kPvpFlagged) != 0 || creatureTypeFlag(world, target, kTypeFlagBit12) ||
               creatureTypeFlag(world, target, kTypeFlagBit26);
    }
    // In a duel (the target's player has a PLAYER_DUEL_TEAM), only our own side of the same duel.
    const auto* ours = controllingPlayer(world, self);
    const auto* theirs = controllingPlayer(world, target);
    if (ours != nullptr && theirs != nullptr && theirs->u32(uf::PLAYER_DUEL_TEAM) != 0 &&
        (ours->u64(uf::PLAYER_DUEL_ARBITER) != theirs->u64(uf::PLAYER_DUEL_ARBITER) ||
         ours->u32(uf::PLAYER_DUEL_TEAM) != theirs->u32(uf::PLAYER_DUEL_TEAM))) {
        return false;
    }
    const std::uint8_t selfPvp = self.byte(uf::UNIT_FIELD_BYTES_2, 1);
    if ((targetPvp & kPvpFreeForAll) != 0 && (selfPvp & kPvpFreeForAll) == 0) {
        return false;
    }
    return (selfPvp & kPvpSanctuary) == 0 || (targetPvp & kPvpSanctuary) != 0 || (targetPvp & kPvpFlagged) == 0;
}

// orig: GameUI_ResolveUnitByTokenOrName @ 0x00520190, the name search; its visitor 0x0051FFE0 scores each object
std::uint64_t unitByName(const GameWorld& world, std::string_view text, std::uint32_t typeMask, int mode, bool exact) {
    const auto* self = world.objects().find(world.player());
    if (self == nullptr) {
        return 0; // the client needs the active player first
    }
    constexpr float kSelfScore = 2.5e9F;     // 0x00A02A3C: the player matches only when nothing else does
    constexpr float kDeadPenalty = 10000.0F; // 0x00AC8A74, added to a dead unit's squared distance
    constexpr std::uint32_t kTypeUnit = 0x8;
    std::uint64_t best = 0;
    float bestScore = std::numeric_limits<float>::max(); // FollowUnit passes FLT_MAX (0x009EA8FC)
    world.objects().forEach([&](const object::Object& o) {
        const std::uint32_t type = o.u32(uf::OBJECT_FIELD_TYPE);
        if ((type & typeMask) == 0) {
            return;
        }
        const bool unit = (type & kTypeUnit) != 0;
        if (unit && !tabFilter(world, *self, o, mode)) {
            return;
        }
        float score = 0;
        if (o.guid() == self->guid()) {
            score = kSelfScore;
        } else {
            const float dx = o.position().x - self->position().x;
            const float dy = o.position().y - self->position().y;
            const float dz = o.position().z - self->position().z;
            score = (dx * dx) + (dy * dy) + (dz * dz);
            // The arena test (its last argument) is off for every caller here.
            if (unit && looksDead(o)) {
                score += kDeadPenalty;
            }
        }
        // A '-' in the text compares a player's "name-realm"; there are no realm names here, so the name alone.
        const std::string_view name = world.name(o);
        if (score < bestScore && !name.empty() && (exact ? core::iequals(name, text) : core::istartsWith(name, text))) {
            best = o.guid();
            bestScore = score;
        }
    });
    return best;
}

UnitToken resolveUnit(const GameWorld& world, std::string_view token) {
    if (token.empty()) {
        return {}; // the client's empty string is the target only when asked to (0x00520190 asks: FollowUnit)
    }
    // A base whose suffixes do not parse, or text that is no base, is tried as a name (the client's last
    // block: the GUID is 0 by then either way).
    std::string_view rest = token;
    if (const auto guid = base(world, rest)) {
        std::uint64_t g = *guid;
        if (applySuffixes(world, rest, g)) {
            return {.valid = true, .guid = g != 0 ? g : kNoUnit};
        }
    }
    return byName(world, token);
}

std::vector<std::string> unitTokens(const GameWorld& world, std::uint64_t guid) {
    std::vector<std::string> tokens;
    if (guid == 0 || world.objects().find(world.player()) == nullptr) {
        return tokens; // the client answers nothing before the player object exists
    }
    if (guid == world.player()) {
        tokens.emplace_back("player");
    }
    if (guid == playerPet(world)) {
        tokens.emplace_back("pet");
    }
    if (guid == world.target()) {
        tokens.emplace_back("target");
    }
    if (guid == world.focus()) {
        tokens.emplace_back("focus");
    }
    return tokens;
}

std::string unitTokenOf(const GameWorld& world, std::uint64_t guid) {
    const auto* self = world.objects().find(world.player());
    if (guid == 0 || self == nullptr) {
        return {};
    }
    const std::uint64_t pet = petOf(*self);
    // The direct tokens, in the client's order (the vehicle between player and pet, the group's and the arena's
    // after the pet: none of those yet).
    if (guid == world.player()) {
        return "player";
    }
    if (guid == pet) {
        return "pet";
    }
    const auto roles = std::to_array<std::pair<std::uint64_t, const char*>>({
        {world.target(), "target"},
        {world.focus(), "focus"},
        {world.npcUnit(), "npc"},
        {world.mouseover(), "mouseover"},
    });
    for (const auto& [role, token] : roles) {
        if (guid == role) {
            return token;
        }
    }
    // Then through the unit's controller (UNIT_FIELD_CHARMEDBY, else CREATEDBY) and the unit it controls
    // (UNIT_FIELD_CHARM, else SUMMON).
    const auto* unit = world.objects().find(guid);
    if (unit == nullptr || !object::isUnit(*unit)) {
        return {};
    }
    const auto first = [&](std::uint16_t a, std::uint16_t b) {
        return unit->u64(a) != 0 ? unit->u64(a) : unit->u64(b);
    };
    const std::uint64_t owner = first(uf::UNIT_FIELD_CHARMEDBY, uf::UNIT_FIELD_CREATEDBY);
    const std::uint64_t minion = first(uf::UNIT_FIELD_CHARM, uf::UNIT_FIELD_SUMMON);
    const auto either = [&](std::uint64_t who) { return who != 0 && (owner == who || minion == who); };
    if (either(world.player())) {
        return "player";
    }
    if (either(pet)) {
        return "pet";
    }
    for (const auto& [role, token] : roles) {
        if (either(role)) {
            return token;
        }
    }
    return {};
}

const char* unitFieldEvent(std::size_t unitField) {
    return unitField < kFieldEvents.size() ? kFieldEvents[unitField] : nullptr;
}

namespace {

// Pushes `name` for each of the unit's tokens, asking for them the first time one is needed (`tokens` keeps them).
template <typename Event>
void fireForUnit(const GameWorld& world, std::uint64_t guid, const char* name, std::vector<std::string>& tokens,
                 std::vector<Event>& events) {
    if (tokens.empty()) {
        tokens = unitTokens(world, guid);
    }
    for (const auto& token : tokens) {
        events.push_back({.name = name, .unit = token});
    }
}

// Whether a word of [id, end) differs from what was seen (or was not seen yet).
bool fieldChanged(std::span<const std::uint32_t> old, std::span<const std::uint32_t> now, std::size_t id,
                  std::size_t end) {
    return std::ranges::any_of(std::views::iota(id, end),
                               [&](std::size_t i) { return i >= old.size() || old[i] != now[i]; });
}

} // namespace

void UnitEventWatch::compare(const GameWorld& world, const object::Object& unit, Watched& was,
                             std::span<const std::uint32_t> watched, std::vector<Event>& events) {
    // The name cache answered (orig: 0x00608370 -> 0x00512B00 for a player's name query; a creature's record the
    // client asks for when the unit is made, which we ask for here).
    if (!was.named && !world.name(unit).empty()) {
        was.named = true;
        for (const auto& token : unitTokens(world, unit.guid())) {
            events.push_back({.name = "UNIT_NAME_UPDATE", .unit = token});
        }
    }
    if (was.version == unit.valuesVersion()) {
        return; // nothing was applied to it since (a second role of the same unit lands here too)
    }
    was.version = unit.valuesVersion();
    std::vector<std::string> tokens; // asked once, when the first event needs them
    for (std::size_t id = 0; id < watched.size(); ++id) {
        if (kFieldEvents[id] != nullptr &&
            fieldChanged(was.old, watched, id, std::min(id + watchedWords(id), watched.size()))) {
            fireForUnit(world, unit.guid(), kFieldEvents[id], tokens, events);
        }
    }
    was.old.assign(watched.begin(), watched.end());
    if (unit.type() != net::ObjectTypeId::Player) {
        return;
    }
    // A player's quest log (orig: the player watcher in 0x00614190 over PLAYER_QUEST_LOG, 0x1F4 bytes from +0x28,
    // -> 0x0060C280): UNIT_QUEST_LOG_CHANGED once for the whole range.
    if (const auto quests = questLogFields(unit); quests != was.questLog) {
        was.questLog = quests;
        fireForUnit(world, unit.guid(), "UNIT_QUEST_LOG_CHANGED", tokens, events);
    }
    // A player's equipment as others see it (orig: the player watcher in 0x00614190 over PLAYER_VISIBLE_ITEM, 0x98
    // bytes, -> 0x0060C260): UNIT_INVENTORY_CHANGED once for the whole range.
    if (const auto visible = visibleItems(unit); visible != was.visible) {
        was.visible = visible;
        fireForUnit(world, unit.guid(), "UNIT_INVENTORY_CHANGED", tokens, events);
    }
}

std::vector<UnitEventWatch::Event> UnitEventWatch::poll(const GameWorld& world) {
    // The units with a role (orig: 0x00720960's mask): the player, its pet, the target, the focus. A unit that
    // lost its role (or its object) is forgotten; one that got one starts from its values now.
    const std::array<std::uint64_t, 4> roles{world.player(), playerPet(world), world.target(), world.focus()};
    std::erase_if(m_units, [&](const Watched& w) {
        const auto* unit = world.objects().find(w.guid);
        return unit == nullptr || std::ranges::find(roles, w.guid) == roles.end();
    });
    std::vector<Event> events;
    for (const std::uint64_t guid : roles) {
        const auto* unit = guid != 0 ? world.objects().find(guid) : nullptr;
        if (unit == nullptr || !object::isUnit(*unit)) {
            continue;
        }
        const auto fields = unit->fields();
        const auto current = fields.size() > kUnitFieldBase ? fields.subspan(kUnitFieldBase) : fields.first(0);
        const auto watched = current.first(std::min(current.size(), kWatchedFields));
        const auto was = std::ranges::find(m_units, guid, &Watched::guid);
        if (was != m_units.end()) {
            compare(world, *unit, *was, watched, events);
            continue;
        }
        // Asking for the name also sends the query when the caches do not have it yet.
        m_units.push_back({
            .guid = guid,
            .version = unit->valuesVersion(),
            .named = !world.name(*unit).empty(),
            .old = {watched.begin(), watched.end()},
            .visible =
                unit->type() == net::ObjectTypeId::Player ? visibleItems(*unit) : std::array<std::uint32_t, 38>{},
            .questLog =
                unit->type() == net::ObjectTypeId::Player ? questLogFields(*unit) : std::array<std::uint32_t, 125>{},
        });
    }
    // UNIT_AURA (0x8E): each aura packet queues the event for its unit (orig: 0x006143F0 at the end of
    // 0x0072F5D0, whatever the packet changed) unless it is queued already, and the queue goes out once a frame
    // (0x00614760 from CGGameUI_UpdateTimers), under every token the unit has. So once per unit and frame.
    const auto updated = world.auraUpdates();
    for (auto it = updated.begin(); it != updated.end(); ++it) {
        if (std::find(updated.begin(), it, *it) != it) {
            continue;
        }
        for (auto& token : unitTokens(world, *it)) {
            events.push_back({.name = "UNIT_AURA", .unit = std::move(token)});
        }
    }
    return events;
}

} // namespace ow::ui
