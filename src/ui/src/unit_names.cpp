/// @file unit_names.cpp
/// The names over units: which, what they say, their colour (unit_names.hpp; docs/re/unit-names.md).

#include "ow/ui/unit_names.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/formats/m2.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"
#include "ow/ui/chat.hpp"
#include "ow/vfs/filesystem.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ow::ui {

namespace {

namespace uf = net::uf;
namespace schema = db::schema;

constexpr std::uint8_t kStandFlagCreep = 0x2;            // UNIT_FIELD_BYTES_1 byte 2
constexpr std::uint8_t kPvpFlagged = 0x1, kFfaPvp = 0x8; // UNIT_FIELD_BYTES_2 byte 1
constexpr std::uint32_t kTypeCritter = 8, kTypeTotem = 11, kTypeNonCombatPet = 12, kTypeBeast = 1;
constexpr std::uint32_t kEffectSummon = 28; // Spell.dbc effect SUMMON
constexpr std::uint8_t kGenderFemale = 1;

bool has(std::uint32_t mask, std::uint32_t bit) { return (mask & bit) != 0; }

bool creeping(const object::Object& unit) { return (unit.byte(uf::UNIT_FIELD_BYTES_1, 2) & kStandFlagCreep) != 0; }

const object::Object* findUnit(const GameWorld& world, std::uint64_t guid) {
    const auto* o = guid != 0 ? world.objects().find(guid) : nullptr;
    return o != nullptr && object::isUnit(*o) ? o : nullptr;
}

/// The unit's owner as the name code takes it: UNIT_FIELD_CHARMEDBY, else UNIT_FIELD_CREATEDBY (0x004F5F20).
std::uint64_t ownerGuid(const object::Object& unit) {
    const std::uint64_t by = unit.u64(uf::UNIT_FIELD_CHARMEDBY);
    return by != 0 ? by : unit.u64(uf::UNIT_FIELD_CREATEDBY);
}

bool canAttack(const GameWorld& world, const object::Object* self, const object::Object& unit) {
    return self != nullptr && world.canAttack(*self, unit);
}

/// The selectable test (orig: CGUnit_C vtable +0xA4, 0x0071A390): an unselectable unit is no name's, unless it is
/// the pet we created. The client compares PetInfo_GetPetGuid; openwow takes our UNIT_FIELD_SUMMON for it.
bool selectable(const GameWorld& world, const object::Object& unit) {
    if ((unit.u32(uf::UNIT_FIELD_FLAGS) & net::unit_flag::NotSelectable) == 0) {
        return true;
    }
    const auto* self = world.objects().find(world.player());
    return self != nullptr && unit.u64(uf::UNIT_FIELD_CREATEDBY) == self->guid() &&
           self->u64(uf::UNIT_FIELD_SUMMON) == unit.guid();
}

/// 0x0071B600: UNIT_FIELD_CREATEDBY when neither charmed nor summoned, else 0.
std::uint64_t guardianCreator(const object::Object& unit) {
    if (unit.u64(uf::UNIT_FIELD_CHARMEDBY) != 0 || unit.u64(uf::UNIT_FIELD_SUMMONEDBY) != 0) {
        return 0;
    }
    return unit.u64(uf::UNIT_FIELD_CREATEDBY);
}

/// What a unit owned by a player shows (0x00729C70 after the player tests); `self` may be null.
bool ownedUnitShows(const GameWorld& world, const object::Object* self, const object::Object& unit,
                    std::uint32_t mask) {
    const bool attackable = canAttack(world, self, unit);
    if (attackable && creeping(unit)) {
        return false;
    }
    const bool creatorOnly = unit.u64(uf::UNIT_FIELD_CREATEDBY) != 0 && unit.u64(uf::UNIT_FIELD_SUMMONEDBY) == 0 &&
                             (unit.u32(uf::UNIT_FIELD_FLAGS) & net::unit_flag::ImmuneToNpc) != 0;
    const std::uint32_t type = creatureType(world, unit);
    if (creatorOnly || type == kTypeCritter || type == kTypeNonCombatPet) {
        return has(mask, unitname::kNonCombatCreature);
    }
    if (type == kTypeTotem) {
        return has(mask, attackable ? unitname::kEnemyTotem : unitname::kFriendlyTotem);
    }
    if (guardianCreator(unit) != 0) {
        // Friend or foe, the client tests the enemy guardian bit only (UnitNameFriendlyGuardianName is never read).
        return has(mask, unitname::kEnemyGuardian);
    }
    if (self != nullptr && sameSideFriend(world, *self, unit)) {
        return has(mask, unitname::kFriendlyPet);
    }
    // A charmed unit is friendly when its charmer controls it (the charmer's +0x790, which openwow takes to be its
    // UNIT_FIELD_CHARM) and the charmer is us or our friend.
    const auto* charmer = findUnit(world, unit.u64(uf::UNIT_FIELD_CHARMEDBY));
    if (charmer == nullptr || charmer->u64(uf::UNIT_FIELD_CHARM) != unit.guid()) {
        return has(mask, unitname::kEnemyPet);
    }
    const bool friendly = charmer == self || (self != nullptr && sameSideFriend(world, *self, *charmer));
    return has(mask, friendly ? unitname::kFriendlyPet : unitname::kEnemyPet);
}

/// The record's localised text at `offset`, empty without the table or row.
template <typename Schema> std::string_view dbText(const GameWorld& world, std::uint32_t id, std::uint32_t offset) {
    const db::Database* db = world.database();
    const auto table = db != nullptr ? db->table<Schema>() : std::unexpected(std::string());
    const auto row = table ? table->get().find(id) : std::nullopt;
    return row ? row->getLocString(offset) : std::string_view();
}

/// The name with its PvP title when `withTitle` (orig: 0x0072A290); `lines` grows by the PvP medal's line.
std::string nameWithTitle(const GameWorld& world, const object::Object& unit, std::string_view name, bool withTitle,
                          int& lines, const UnitNameStrings& strings) {
    lines = 1;
    const std::uint32_t chosen = unit.type() == object::ObjectTypeId::Player ? unit.u32(uf::PLAYER_CHOSEN_TITLE) : 0;
    if (!withTitle || chosen == 0) {
        return std::string(name);
    }
    // 0x00719900: the row whose mask id is the chosen title; no row, no name at all.
    const db::Database* db = world.database();
    const auto titles = db != nullptr ? db->table<schema::CharTitles>() : std::unexpected(std::string());
    if (!titles) {
        return {};
    }
    std::optional<db::RecordView> row;
    for (const auto& r : titles->get()) {
        if (r.getUInt32(schema::CharTitles::kMaskId) == chosen) {
            row = r;
            break;
        }
    }
    if (!row) {
        return {};
    }
    // The sex: our own PLAYER_BYTES_3 byte 0, another's UNIT_FIELD_BYTES_0 byte 2.
    const std::uint8_t sex =
        unit.guid() == world.player() ? unit.byte(uf::PLAYER_BYTES_3, 0) : unit.byte(uf::UNIT_FIELD_BYTES_0, 2);
    const std::string_view male = row->getLocString(schema::CharTitles::kName);
    const std::string_view female = row->getLocString(schema::CharTitles::kNameFemale);
    std::string_view format = male;
    if (sex == kGenderFemale ? !female.empty() : male.empty()) {
        format = female;
    }
    std::string text = fillFormat(format, std::array{std::string(name)});
    // PLAYER_BYTES_3 byte 2: a PvP medal on a second line (no 3.3.5a server sets it).
    if (const std::uint8_t medal = unit.byte(uf::PLAYER_BYTES_3, 2); medal != 0) {
        text += '\n';
        text += strings("PVP_MEDAL" + std::to_string(medal));
        lines = 2;
    }
    return text;
}

/// The owned unit's "<Owner's Pet>" line (orig: 0x0061E830): the summon spell's SummonProperties title, else
/// UNITNAME_SUMMON_TITLE1 for a beast and 3 for the rest; filled with the owner's (or its owner's) name.
std::string summonTitle(const GameWorld& world, const object::Object& unit, const UnitNameStrings& strings) {
    std::uint64_t owner = ownerGuid(unit);
    if (owner == 0) {
        return {};
    }
    if (const auto* o = findUnit(world, owner); o != nullptr && ownerGuid(*o) != 0) {
        owner = ownerGuid(*o);
    }
    std::string key = creatureType(world, unit) == kTypeBeast ? "UNITNAME_SUMMON_TITLE1" : "UNITNAME_SUMMON_TITLE3";
    const db::Database* db = world.database();
    const auto spells = db != nullptr ? db->table<schema::Spell>() : std::unexpected(std::string());
    const auto spell = spells ? spells->get().find(unit.u32(uf::UNIT_CREATED_BY_SPELL)) : std::nullopt;
    for (std::uint32_t i = 0; spell && i < 3; ++i) {
        if (spell->getUInt32(schema::Spell::kEffect0 + (4 * i)) != kEffectSummon) {
            continue;
        }
        const auto props = db->table<schema::SummonProperties>();
        const auto row =
            props ? props->get().find(spell->getUInt32(schema::Spell::kEffectMiscValueB0 + (4 * i))) : std::nullopt;
        const std::int32_t title = row ? row->getInt32(schema::SummonProperties::kTitle) : -1;
        if (title == 0) {
            return {};
        }
        if (title != -1) {
            key = "UNITNAME_SUMMON_TITLE" + std::to_string(title);
        }
        break;
    }
    const auto* ownerObject = world.objects().find(owner);
    const std::string_view ownerName = ownerObject != nullptr ? world.name(*ownerObject) : std::string_view();
    return fillFormat(strings(key), std::array{std::string(ownerName)});
}

/// A player's prefixes (orig: CGPlayer_C vtable +0x108..+0x114): <AFK>, <DND>, <GM>, <Dev>.
std::string playerPrefixes(const object::Object& unit, const UnitNameStrings& strings) {
    const std::uint32_t flags = unit.u32(uf::PLAYER_FLAGS);
    std::string text;
    // 0x006DC8D0 also shows <AFK> on us while the client's own AFK flag (0x00BCEFEC) is up; openwow keeps none.
    if (has(flags, net::player_flag::Afk)) {
        text += strings("CHAT_FLAG_AFK");
    }
    if (has(flags, net::player_flag::Dnd)) {
        text += strings("CHAT_FLAG_DND");
    }
    if (has(flags, net::player_flag::Gm) && !has(flags, net::player_flag::Developer)) {
        text += strings("CHAT_FLAG_GM");
    }
    if (has(flags, net::player_flag::Developer)) {
        text += "<Dev>";
    }
    return text;
}

} // namespace

// orig: 0x0071F300
std::uint32_t creatureType(const GameWorld& world, const object::Object& unit) {
    const db::Database* db = world.database();
    // The form only without the unit's +0x9F4 override (not modelled).
    if (const std::uint8_t form = unit.byte(uf::UNIT_FIELD_BYTES_2, 3); form != 0 && db != nullptr) {
        const auto forms = db->table<schema::SpellShapeshiftForm>();
        const auto row = forms ? forms->get().find(form) : std::nullopt;
        if (const std::int32_t type = row ? row->getInt32(schema::SpellShapeshiftForm::kCreatureType) : 0; type > 0) {
            return static_cast<std::uint32_t>(type);
        }
    }
    if (const auto* record = world.creature(unit); record != nullptr) {
        return record->type;
    }
    const auto races = db != nullptr ? db->table<schema::ChrRaces>() : std::unexpected(std::string());
    const auto race = races ? races->get().find(unit.byte(uf::UNIT_FIELD_BYTES_0, 0)) : std::nullopt;
    const std::int32_t type = race ? race->getInt32(schema::ChrRaces::kCreatureType) : 0;
    return type > 0 ? static_cast<std::uint32_t>(type) : 0;
}

// orig: 0x00717AD0 (from UNIT_FIELD_DISPLAYID) multiplied by the unit's vtable +0x7C; the no-model branch of
// 0x007E5420 reads the same product from the unit's cached +0xAC and +0x98.
double unitModelHeight(const GameWorld& world, const object::Object& unit) {
    const db::Database* db = world.database();
    const auto displays = db != nullptr ? db->table<schema::CreatureDisplayInfo>() : std::unexpected(std::string());
    const auto display = displays ? displays->get().find(unit.u32(uf::UNIT_FIELD_DISPLAYID)) : std::nullopt;
    if (!display) {
        return 0.0;
    }
    const auto models = db->table<schema::CreatureModelData>();
    const auto model =
        models ? models->get().find(display->getUInt32(schema::CreatureDisplayInfo::kModelId)) : std::nullopt;
    if (!model) {
        return 0.0;
    }
    const float displayScale = display->getFloat(schema::CreatureDisplayInfo::kCreatureModelScale);
    const double scale = static_cast<double>(unit.f32(uf::OBJECT_FIELD_SCALE_X)) *
                         (displayScale > 0.0f ? static_cast<double>(displayScale) : 1.0);
    return scale * static_cast<double>(model->getFloat(schema::CreatureModelData::kGeoBoxMaxZ) -
                                       model->getFloat(schema::CreatureModelData::kGeoBoxMinZ));
}

// orig: 0x007E5420 for a unit
double unitNameScale(const GameWorld& world, const object::Object& unit) {
    constexpr double kTall = 4.0;
    constexpr double kTallFactor = 0.25 * 1.5;
    const double height = unitModelHeight(world, unit);
    return height > kTall ? height * kTallFactor : 1.0;
}

glm::dvec3 unitNamePoint(const UnitNamePointInput& input) {
    if (input.drawn) {
        return *input.drawn;
    }
    return input.position + glm::dvec3(0.0, 0.0, input.modelHeight * 1.25);
}

// orig: 0x00729B30
bool sameSideFriend(const GameWorld& world, const object::Object& viewer, const object::Object& other) {
    if (viewer.guid() == other.guid() || viewer.u64(uf::UNIT_FIELD_CHARMEDBY) != 0 ||
        other.u64(uf::UNIT_FIELD_CHARMEDBY) != 0) {
        return false;
    }
    const auto ours = world.factionGroup(viewer.u32(uf::UNIT_FIELD_FACTIONTEMPLATE));
    const auto theirs = world.factionGroup(other.u32(uf::UNIT_FIELD_FACTIONTEMPLATE));
    if (ours && theirs && *ours != *theirs) {
        return false;
    }
    return !world.canAttack(viewer, other);
}

// orig: CGUnit_C vtable +0xD0, 0x00729C70
bool unitShowsName(const GameWorld& world, const object::Object& unit, std::uint32_t mask, bool nameplate) {
    if (!object::isUnit(unit) || !selectable(world, unit) || nameplate) {
        return false;
    }
    // CGUnit_C_ShowsName @ 0x0071FFC0: ourselves (or the unit we move, which openwow does not separate from us).
    if (unit.guid() == world.player()) {
        return has(mask, unitname::kOwn);
    }
    if (unit.guid() == world.target()) {
        return true;
    }
    const auto* self = world.objects().find(world.player());
    if (unit.type() == object::ObjectTypeId::Player) {
        if (self != nullptr && sameSideFriend(world, *self, unit)) {
            return has(mask, unitname::kFriendlyPlayer);
        }
        return has(mask, unitname::kEnemyPlayer) && !creeping(unit);
    }
    const auto* owner = findUnit(world, ownerGuid(unit));
    if (owner != nullptr && owner->type() == object::ObjectTypeId::Player) {
        return ownedUnitShows(world, self, unit, mask);
    }
    if (creeping(unit) && canAttack(world, self, unit)) {
        return false;
    }
    const std::uint32_t type = creatureType(world, unit);
    return has(mask, type == kTypeCritter || type == kTypeNonCombatPet ? unitname::kNonCombatCreature : unitname::kNpc);
}

// orig: 0x0072D4F0 (its mirror-image branch, an aura 0x117 naming the caster instead, is not modelled)
UnitNameText unitNameText(const GameWorld& world, const object::Object& unit, std::uint32_t mask,
                          const UnitNameStrings& strings) {
    UnitNameText out;
    const bool player = unit.type() == object::ObjectTypeId::Player;
    std::string_view name = world.name(unit);
    const std::string unknown = name.empty() ? strings("UNKNOWNOBJECT") : std::string();
    if (name.empty()) {
        name = unknown; // CGUnit_C_GetDisplayName's answer while the cache has none
    }
    std::string text = player ? playerPrefixes(unit, strings) : std::string();
    text += nameWithTitle(world, unit, name, has(mask, unitname::kPlayerPvpTitle), out.lines, strings);
    if (player) {
        const net::GuildInfo* guild =
            has(mask, unitname::kPlayerGuild) ? world.guild(unit.u32(uf::PLAYER_GUILDID)) : nullptr;
        if (guild != nullptr && !guild->name.empty()) {
            text += "\n<" + guild->name + ">";
            ++out.lines;
        }
        // FOREIGN_SERVER_LABEL follows a name with a realm part (battlegroups); openwow's names have none.
    } else {
        const net::CreatureName* record = world.creature(unit);
        if (record != nullptr && !record->subName.empty() && unit.u32(uf::UNIT_FIELD_PETNUMBER) == 0) {
            text += "\n<" + record->subName + ">";
            ++out.lines;
        }
        if (const std::string title = summonTitle(world, unit, strings); !title.empty()) {
            text += "\n<" + title + ">";
            ++out.lines;
        }
    }
    out.text = std::move(text);
    return out;
}

namespace {

/// 0x00521BF0's colours (CImVector b, g, r, a in memory; written here as r, g, b).
constexpr std::array<UnitNameColor, 8> kReactionColors{
    UnitNameColor{.r = 0xFF, .g = 0x00, .b = 0x00}, // hated
    UnitNameColor{.r = 0xFF, .g = 0x00, .b = 0x00}, // hostile
    UnitNameColor{.r = 0xFF, .g = 0x80, .b = 0x00}, // unfriendly
    UnitNameColor{.r = 0xFF, .g = 0xFF, .b = 0x00}, // neutral
    UnitNameColor{.r = 0x00, .g = 0xFF, .b = 0x00}, // friendly
    UnitNameColor{.r = 0x00, .g = 0xFF, .b = 0x00}, // honored
    UnitNameColor{.r = 0x00, .g = 0xFF, .b = 0x00}, // revered
    UnitNameColor{.r = 0x00, .g = 0xFF, .b = 0x00}, // exalted
};
constexpr UnitNameColor kHostile{.r = 0xFF, .g = 0x00, .b = 0x00};
constexpr UnitNameColor kNeutral{.r = 0xFF, .g = 0xFF, .b = 0x00};
constexpr UnitNameColor kPlayerSelection{.r = 0x00, .g = 0x00, .b = 0xFF}; // 0x00BD0C8C, flag 0's blue
constexpr UnitNameColor kPlayerName{.r = 0x60, .g = 0x60, .b = 0xFF};      // 0x00BD0C90, the name flag's blue
constexpr UnitNameColor kPartyPvp{.r = 0xAA, .g = 0xFF, .b = 0xAA};        // 0x00BD0C84 (ARGB ffaaffaa)
constexpr UnitNameColor kParty{.r = 0xAA, .g = 0xAA, .b = 0xFF};           // 0x00BD0C88 (ARGB ffaaaaff)
constexpr UnitNameColor kFriend{.r = 0x53, .g = 0xC9, .b = 0xFF};          // 0x00BD0C80 (ARGB ff53c9ff)
constexpr UnitNameColor kAbsentPvp{.r = 0x00, .g = 0xFF, .b = 0x00};       // 0x00BD0CA4
constexpr std::uint16_t kMemberStatusPvp = 0x2;                            // the member record's +8 bit 1
constexpr UnitNameColor kDead{.r = 0x7F, .g = 0x7F, .b = 0x7F};            // 0x00ACC3F8

UnitNameColor reactionColor(const GameWorld& world, const object::Object& unit, const object::Object& self) {
    const int r = world.reaction(unit, self);
    return kReactionColors.at(static_cast<std::size_t>(r >= 0 && r < 8 ? r : 3));
}

} // namespace

namespace {

// orig: 0x00521BF0 for a unit that has an object. `nameFlag` is its last argument: 1 for names (0x00718AC0), 0 for
// UnitSelectionColor (0x0060DA00). The party (0x00BD0C84/88) and friend-list (0x00C79F98 -> 0x00BD0C80) colours
// are the name flag's only.
UnitNameColor unitColor(const GameWorld& world, const object::Object& unit, bool nameFlag) {
    const UnitNameColor blue = nameFlag ? kPlayerName : kPlayerSelection; // 0x00BD0C8C[flag]
    // The client asks from the unit we see through (a possessed unit or far sight); openwow's is always us.
    // Without our own player object the client stops with a fatal error (0x008889B0); we answer the blue.
    const auto* self = world.objects().find(world.player());
    if (self == nullptr) {
        return blue;
    }
    if ((unit.u32(uf::UNIT_FIELD_FLAGS) & net::unit_flag::PlayerControlled) == 0) {
        if (nameFlag && (static_cast<std::int32_t>(unit.u32(uf::UNIT_FIELD_HEALTH)) <= 0 ||
                         (unit.u32(uf::UNIT_DYNAMIC_FLAGS) & object::kDynamicFlagDead) != 0)) {
            return kDead;
        }
        return reactionColor(world, unit, *self);
    }
    if (world.canAttack(unit, *self)) {
        return world.canAttack(*self, unit) ? kHostile : blue;
    }
    if (world.canAttack(*self, unit)) {
        return kNeutral;
    }
    // Both flagged for PvP, neither free-for-all, and not in a sanctuary (0x00BEA570 == 4; not modelled).
    const std::uint8_t theirs = unit.byte(uf::UNIT_FIELD_BYTES_2, 1);
    const bool pvp = (theirs & kPvpFlagged) != 0 && (theirs & kFfaPvp) == 0 &&
                     (self->byte(uf::UNIT_FIELD_BYTES_2, 1) & kFfaPvp) == 0;
    // 0x00521BF0 asks Party_IsSelfOrMember first and FriendList_FindFriendByNameGuid second, but only for
    // names (flag 1); the party colour depends on the PvP predicate and needs a nonempty group. openwow has
    // the group table; the friend list has no counterpart yet, so the world answers false by default.
    if (nameFlag) {
        if (world.isGroupMember(unit.guid())) {
            return pvp ? kPartyPvp : kParty;
        }
        if (world.isFriend(unit.guid())) {
            return kFriend;
        }
    }
    return pvp ? reactionColor(world, unit, *self) : blue;
}

} // namespace

// orig: 0x00718AC0 -> 0x00521BF0 (name flag 1)
UnitNameColor unitNameColor(const GameWorld& world, const object::Object& unit,
                            std::optional<std::uint8_t> attackPulse) {
    if (attackPulse) {
        return {.r = 0xFF, .g = *attackPulse, .b = 0x00}; // 0x00ADAA98: red with the pulse's green
    }
    return unitColor(world, unit, true);
}

// orig: 0x0060DA00 -> 0x00521BF0 (name flag 0)
UnitNameColor unitSelectionColor(const GameWorld& world, std::uint64_t guid) {
    // ObjectManager_FindByGuid's type mask 0x8: units and players.
    if (const auto* unit = world.objects().find(guid); unit != nullptr && object::isUnit(*unit)) {
        return unitColor(world, *unit, false);
    }
    // No unit: the member record of the party (0x0052BEE0), the raid list (0x005727B0) or the five-entry table
    // (0x005497C0), by 0x00513C30's order; openwow keeps only the party's.
    if (guid != 0) {
        if (const auto status = world.partyMemberStatus(guid); status && (*status & kMemberStatusPvp) != 0) {
            return kAbsentPvp;
        }
    }
    return kPlayerSelection;
}

// orig: 0x0073DAB0 (the pulse of the target we swing at)
std::uint8_t AttackPulse::at(std::uint32_t nowMs) {
    constexpr std::uint32_t kPeriodMs = 500;
    if (static_cast<std::int32_t>(nowMs - m_flippedAt) >= static_cast<std::int32_t>(kPeriodMs)) {
        m_rising = !m_rising;
        m_flippedAt = nowMs;
    }
    const float t = static_cast<float>(m_flippedAt + kPeriodMs - nowMs) * 0.002f; // 1 down to 0
    const float f = m_rising ? 1.0f - t : t;
    return static_cast<std::uint8_t>(std::lround(f * 128.0f));
}

} // namespace ow::ui
