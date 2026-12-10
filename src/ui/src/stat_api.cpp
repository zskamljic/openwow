/// @file stat_api.cpp
/// The character stats PaperDollFrame shows (T-0348): UnitStat, UnitArmor, UnitAttackPower, UnitDamage, the
/// ratings and the chances, read from the unit's and the player's update fields as the client's functions read
/// them, and the game tables (gt*.dbc) the rating bonuses and the crit and regeneration chances scale by.
/// docs/re/paperdoll.md "Stats".
///
/// The client reads the unit's fields at CGUnit_C+0xD0 (UNIT fields from index 6) and the active player's at
/// CGPlayer_C+0x1008 (PLAYER fields from 0x94); the PLAYER ones only for the active player (0x004D3790's GUID),
/// 0 for any other player.

#include "lua_helpers.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/query.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/skills.hpp"
#include "ow/object/unit.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/skill_lines.hpp"
#include "ow/ui/stat_api.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::ui {

/// What the stat functions read from the client's tables, built once per database (StatTables::of).
struct StatTables {
    /// A game table (orig: the twelve at 0x00AF4FC0, in this order; their sizes from GameTables.dbc by name,
    /// 0x007F6A10).
    enum class Gt : std::uint8_t {
        BarberShopCostBase,
        CombatRatings,
        ChanceToMeleeCrit,
        ChanceToMeleeCritBase,
        ChanceToSpellCrit,
        ChanceToSpellCritBase,
        NpcManaCostScaler,
        OctRegenHp,
        OctRegenMp,
        RegenHpPerSpt,
        RegenMpPerSpt,
        OctClassCombatRatingScalar,
    };
    struct Table {
        std::vector<float> values;
        std::uint32_t rows = 0; ///< GameTables.dbc's NumRows: the row stride
    };
    std::array<Table, 12> tables;
    int armorIndex = -1;            ///< the Resistances.dbc row with flag 1 (orig: 0x00AD2F90, set by 0x00634AE0)
    std::uint32_t defenseSpell = 0; ///< the Defense skill's spell (orig: 0x00C9D33C, 0x006E0340)
    std::vector<std::uint32_t> dualWieldSpells; ///< spells whose first effect is DUAL_WIELD (40)
    /// The weapon skill's spell by Item.dbc subclass (orig: 0x00C9EB50, filled by 0x006E0340).
    std::array<std::uint32_t, 32> weaponSpells{};
    /// The weapon-spell index for an empty hand (orig: 0x006337C0: ItemSubClass.dbc's unarmed row, field 4).
    std::size_t unarmedWeaponIndex = 0;
    const db::Database* from = nullptr;

    /// The value at `column` of row `row` (orig: 0x007F6990 -> 0x007F69B0, or 0x007F69E0 for the two-field
    /// OCTClassCombatRatingScalar, whose value follows the id): values[rows * row + column]. 0 past the table,
    /// which the client reads past.
    [[nodiscard]] float at(Gt gt, int column, int row) const {
        const Table& t = tables[static_cast<std::size_t>(gt)];
        const long long index = (static_cast<long long>(t.rows) * row) + column;
        if (column < 0 || row < 0 || std::cmp_greater_equal(index, t.values.size())) {
            return 0.0f;
        }
        return t.values[static_cast<std::size_t>(index)];
    }

    static std::shared_ptr<const StatTables> build(const db::Database& db);
};

namespace {

namespace uf = net::uf;
namespace schema = db::schema;
using Gt = StatTables::Gt;
using lua::owner, lua::pushZeros;

template <typename Schema> void loadTable(const db::Database& db, StatTables& out, Gt gt, std::size_t valueOffset) {
    const auto table = db.table<Schema>();
    const auto* file = table ? table->get().file() : nullptr;
    if (file == nullptr) {
        return;
    }
    auto& values = out.tables[static_cast<std::size_t>(gt)].values;
    values.reserve(file->recordCount());
    for (std::uint32_t i = 0; i < file->recordCount(); ++i) {
        values.push_back(file->record(i).getFloat(valueOffset));
    }
}

constexpr std::array<std::string_view, 12> kGameTableNames{
    "BarberShopCostBase", "CombatRatings",         "ChanceToMeleeCrit", "ChanceToMeleeCritBase",
    "ChanceToSpellCrit",  "ChanceToSpellCritBase", "NPCManaCostScaler", "OCTRegenHP",
    "OCTRegenMP",         "RegenHPPerSpt",         "RegenMPPerSpt",     "OCTClassCombatRatingScalar",
};

/// GameTables.dbc: Name, NumRows, NumColumns; the first row of each name (0x007F6A10 stops at it).
void loadSizes(const db::Database& db, StatTables& out) {
    constexpr std::size_t kName = 0;
    constexpr std::size_t kNumRows = 4;
    const auto sizes = db.table<schema::GameTables>();
    if (!sizes) {
        return;
    }
    for (std::size_t t = 0; t < kGameTableNames.size(); ++t) {
        for (const auto row : sizes->get()) {
            if (row.getString(kName) == kGameTableNames[t]) {
                out.tables[t].rows = row.getUInt32(kNumRows);
                break;
            }
        }
    }
}

/// Resistances.dbc: the last row with flag 1 (physical) is the armour's index; flags at +4 (0x00634AE0 reads at
/// most 7 rows).
void loadArmorIndex(const db::Database& db, StatTables& out) {
    constexpr std::size_t kResistanceFlags = 4;
    const auto resistances = db.table<schema::Resistances>();
    const auto* file = resistances ? resistances->get().file() : nullptr;
    if (file == nullptr) {
        return;
    }
    for (std::uint32_t i = 0; i < std::min(file->recordCount(), 7u); ++i) {
        if ((file->record(i).getUInt32(kResistanceFlags) & 1) != 0) {
            out.armorIndex = static_cast<int>(i);
        }
    }
}

/// Spell.dbc from its last row down (0x006E0340): the first passive (Attributes 0x40) spell whose first effect is
/// DEFENSE (26) is the Defense skill's; a passive spell for class 2 with a single subclass bit is that subclass's
/// weapon-skill spell (0x00C9EB50). Player_AddSpell (0x006E7B00) keeps the last spell learned whose first effect
/// is DUAL_WIELD (40) in 0x00C9EAC8 and Player_RemoveSpell clears it; here: any of them known.
void loadSkillSpells(const db::Database& db, StatTables& out) {
    constexpr std::uint32_t kPassive = 0x40;
    constexpr std::uint32_t kEffectDefense = 26;
    constexpr std::uint32_t kEffectDualWield = 40;
    const auto spells = db.table<schema::Spell>();
    const auto* file = spells ? spells->get().file() : nullptr;
    if (file == nullptr) {
        return;
    }
    // 0x00634CC0 picks the weapon-class ItemSubClass.dbc row whose field 16 has flag 4, and 0x006337C0 returns
    // that row's subclass (byte offset 4) as the index into the weapon-spell table for an empty hand.
    constexpr std::uint32_t kUnarmedField = 16;
    constexpr std::uint32_t kUnarmedFlag = 0x4;
    const auto subclasses = db.table<schema::ItemSubClass>();
    if (subclasses) {
        for (const auto row : subclasses->get()) {
            if (row.getUInt32(schema::ItemSubClass::kClassId) == schema::ItemClass::kWeaponId &&
                (row.getUInt32(kUnarmedField) & kUnarmedFlag) != 0) {
                out.unarmedWeaponIndex = row.getUInt32(schema::ItemSubClass::kSubClassId);
            }
        }
    }
    for (std::uint32_t i = file->recordCount(); i-- > 0;) {
        const auto row = file->record(i);
        const std::uint32_t effect = row.getUInt32(schema::Spell::kEffect0);
        if (effect == kEffectDualWield) {
            out.dualWieldSpells.push_back(row.getUInt32(schema::Spell::kId));
        }
        if ((row.getUInt32(schema::Spell::kAttributes) & kPassive) == 0) {
            continue;
        }
        if (out.defenseSpell == 0 && effect == kEffectDefense) {
            out.defenseSpell = row.getUInt32(schema::Spell::kId);
        }
        if (row.getUInt32(schema::Spell::kEquippedItemClass) != schema::ItemClass::kWeaponId) {
            continue;
        }
        const std::uint32_t mask = row.getUInt32(schema::Spell::kEquippedItemSubClassMask);
        if (mask == 0 || (mask & (mask - 1)) != 0) {
            continue;
        }
        const auto subclass = static_cast<std::size_t>(std::countr_zero(mask));
        // 0x006E0340 bounds the index by ItemSubClass.dbc's highest weapon subclass + 1 (0x00C9EB4C).
        if (subclass < out.weaponSpells.size() && subclass < file->recordCount()) {
            out.weaponSpells[subclass] = row.getUInt32(schema::Spell::kId);
        }
    }
}

} // namespace

std::shared_ptr<const StatTables> StatTables::build(const db::Database& db) {
    auto out = std::make_shared<StatTables>();
    out->from = &db;
    loadTable<schema::GtBarberShopCostBase>(db, *out, Gt::BarberShopCostBase, 0);
    loadTable<schema::GtCombatRatings>(db, *out, Gt::CombatRatings, 0);
    loadTable<schema::GtChanceToMeleeCrit>(db, *out, Gt::ChanceToMeleeCrit, 0);
    loadTable<schema::GtChanceToMeleeCritBase>(db, *out, Gt::ChanceToMeleeCritBase, 0);
    loadTable<schema::GtChanceToSpellCrit>(db, *out, Gt::ChanceToSpellCrit, 0);
    loadTable<schema::GtChanceToSpellCritBase>(db, *out, Gt::ChanceToSpellCritBase, 0);
    loadTable<schema::GtNPCManaCostScaler>(db, *out, Gt::NpcManaCostScaler, 0);
    loadTable<schema::GtOCTRegenHP>(db, *out, Gt::OctRegenHp, 0);
    loadTable<schema::GtOCTRegenMP>(db, *out, Gt::OctRegenMp, 0);
    loadTable<schema::GtRegenHPPerSpt>(db, *out, Gt::RegenHpPerSpt, 0);
    loadTable<schema::GtRegenMPPerSpt>(db, *out, Gt::RegenMpPerSpt, 0);
    loadTable<schema::GtOCTClassCombatRatingScalar>(db, *out, Gt::OctClassCombatRatingScalar, 4);
    loadSizes(db, *out);
    loadArmorIndex(db, *out);
    loadSkillSpells(db, *out);
    return out;
}

namespace {

/// The tables of the world's database, built on first use; null without the world or its database.
const StatTables* tablesOf(lua_State* L) {
    auto& env = owner(L).environment();
    const db::Database* db = env.world != nullptr ? env.world->database() : nullptr;
    if (db == nullptr) {
        return nullptr;
    }
    if (!env.statTables || env.statTables->from != db) {
        env.statTables = StatTables::build(*db);
    }
    return env.statTables.get();
}

/// The active player's object as the client finds it (ObjectManager_FindByGuid(0x004D3790's GUID, type 0x10));
/// null without it.
const object::Object* activePlayer(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr) {
        return nullptr;
    }
    const auto* o = world->objects().find(world->player());
    return o != nullptr && o->type() == net::ObjectTypeId::Player ? o : nullptr;
}

bool isActivePlayer(lua_State* L, const object::Object& unit) {
    const GameWorld* world = lua::worldOf(L);
    return world != nullptr && unit.guid() == world->player();
}
int i32(const object::Object& o, std::uint16_t field) { return static_cast<std::int32_t>(o.u32(field)); }
/// A signed field, negative as 0 (the client's `v & ((v < 0) - 1)`).
int nonNegative(const object::Object& o, std::uint16_t field) { return std::max(0, i32(o, field)); }
/// A PLAYER field as the client reads it through 0x00578210 and friends: the active player's, else 0.
int playerI32(lua_State* L, const object::Object& unit, std::uint16_t field) {
    return isActivePlayer(L, unit) ? i32(unit, field) : 0;
}
float playerF32(lua_State* L, const object::Object& unit, std::uint16_t field) {
    return isActivePlayer(L, unit) ? unit.f32(field) : 0.0f;
}
int level(const object::Object& unit) { return i32(unit, uf::UNIT_FIELD_LEVEL); }
int classId(const object::Object& unit) { return unit.byte(uf::UNIT_FIELD_BYTES_0, 1); }

/// The client's 0.001f (0x009E1134), added and multiplied in the x87's extended precision: as a double here.
constexpr double kMilli = static_cast<double>(0.001f);

/// An attack time in ms as the client turns it into seconds: unsigned, times 0.001f (1000 ms is 1.0000000475).
double seconds(const object::Object& unit, std::uint16_t field) {
    return static_cast<double>(static_cast<float>(unit.u32(field))) * kMilli;
}

/// The x87 FISTP the client rounds with: to nearest, ties to even.
int rounded(double value) { return static_cast<int>(std::lrint(value)); }

void pushNumber(lua_State* L, double value) { lua_pushnumber(L, value); }

/// A rating's bonus (orig: 0x006DE410): the rating over gtCombatRatings for the level, times the class's
/// gtOCTClassCombatRatingScalar; 0 when either is 0 or without the tables. The stat functions the client calls this
/// from only ever pass the active player; the weapon skills call it on the unit they were asked about.
double ratingBonus(lua_State* L, const object::Object& player, int rating, bool activeOnly = true) {
    const StatTables* tables = tablesOf(L);
    if (tables == nullptr) {
        return 0.0;
    }
    const float perPoint = tables->at(Gt::CombatRatings, level(player) - 1, rating);
    const float scalar = tables->at(Gt::OctClassCombatRatingScalar, rating + 1, classId(player) - 1);
    if (perPoint == 0.0f || scalar == 0.0f) {
        return 0.0;
    }
    const int value = activeOnly
                          ? playerI32(L, player, static_cast<std::uint16_t>(uf::PLAYER_FIELD_COMBAT_RATING_1 + rating))
                          : i32(player, static_cast<std::uint16_t>(uf::PLAYER_FIELD_COMBAT_RATING_1 + rating));
    return (static_cast<double>(value) / perPoint) * scalar;
}

/// The whole points of a rating the skill functions add: the bonus as a float, less 0.5, rounded.
int ratingPoints(lua_State* L, const object::Object& player, int rating, bool activeOnly = true) {
    return rounded(static_cast<double>(static_cast<float>(ratingBonus(L, player, rating, activeOnly))) - 0.5);
}

/// The resistance fields of one school (orig: 0x004F54D0): base (the total less the buffs), the total and
/// itself clamped at 0, the positive and negative buffs.
struct Resistance {
    int base = 0, effective = 0, total = 0, positive = 0, negative = 0;
};
Resistance resistance(const object::Object& unit, int school) {
    const auto i = static_cast<std::uint16_t>(school);
    const int total = i32(unit, uf::UNIT_FIELD_RESISTANCES + i);
    Resistance r;
    r.positive = i32(unit, uf::UNIT_FIELD_RESISTANCEBUFFMODSPOSITIVE + i);
    r.negative = i32(unit, uf::UNIT_FIELD_RESISTANCEBUFFMODSNEGATIVE + i);
    r.base = total - r.positive - r.negative;
    r.effective = r.total = std::max(total, 0);
    return r;
}

/// The unit a stat function's first argument names, or a usage error.
const object::Object* unitArg(lua_State* L, const char* usage) { return lua::unitOf(L, lua::checkString(L, 1, usage)); }

/// The pet info's pet (orig: 0x00C23500, PetInfo_GetPetGuid). openwow takes our UNIT_FIELD_SUMMON for it, as
/// unit_names.cpp does.
const object::Object* petUnit(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    const std::uint64_t guid = self != nullptr ? self->u64(uf::UNIT_FIELD_SUMMON) : 0;
    const auto* pet = guid != 0 ? world->objects().find(guid) : nullptr;
    return pet != nullptr && object::isUnit(*pet) ? pet : nullptr;
}

/// A hunter's pet (orig: 0x0071B630): a pet number, and its creator a player whose class is hunter (3).
bool isHunterPet(lua_State* L, const object::Object& unit) {
    if (unit.u32(uf::UNIT_FIELD_PETNUMBER) == 0) {
        return false;
    }
    const auto* owner = lua::worldOf(L)->objects().find(unit.u64(uf::UNIT_FIELD_CREATEDBY));
    return owner != nullptr && object::isPlayer(*owner) && classId(*owner) == 3;
}

/// The test of the "...FromAgility" functions (0x0060E130 and friends): the active player (0x004CEE50) or a pet.
bool isSelfOrPet(lua_State* L, const object::Object& unit) {
    return isActivePlayer(L, unit) || unit.u32(uf::UNIT_FIELD_PETNUMBER) != 0;
}

/// The item object in the player's inventory slot (0-based), null for none.
const object::Object* inventoryItem(lua_State* L, const object::Object& player, int slot) {
    const std::uint64_t guid = player.u64(static_cast<std::uint16_t>(uf::PLAYER_FIELD_INV_SLOT_HEAD + (slot * 2)));
    return guid != 0 ? lua::worldOf(L)->objects().find(guid) : nullptr;
}
/// Item.dbc's row for an item object's entry (Item_GetDbcClass 0x00707220 reads +4, 0x00707250 +8).
std::optional<db::RecordView> itemRow(lua_State* L, const object::Object& item) {
    const db::Database* db = lua::worldOf(L)->database();
    const auto items = db != nullptr ? db->table<schema::Item>() : std::unexpected(std::string());
    return items ? items->get().find(item.u32(uf::OBJECT_FIELD_ENTRY)) : std::nullopt;
}

constexpr int kSlotMainHand = 15;
constexpr int kSlotOffHand = 16;
constexpr int kSlotRanged = 17;
constexpr std::uint32_t kItemClassWeapon = 2;
constexpr std::uint32_t kSubclassWand = 19;
/// Combat rating indices (0x006E0C30, 0x006E0D30): weapon skill, its main/off-hand and ranged variants.
constexpr int kRatingWeaponSkill = 0;
constexpr int kRatingMainHandSkill = 20;
constexpr int kRatingOffHandSkill = 21;
constexpr int kRatingRangedSkill = 22;

/// The weapon-skill spell of the item in `slot` (orig: vtable +0x12C, 0x006E04D0: the class and subclass bytes of
/// the item cache's visible item, 0x006337C0 when there is none). A non-weapon has no spell; ratings still apply.
std::uint32_t weaponSpell(lua_State* L, const object::Object& player, int slot) {
    const StatTables* tables = tablesOf(L);
    if (tables == nullptr) {
        return 0;
    }
    // An empty slot uses 0x006337C0's unarmed index; an item of another class has no weapon spell at all.
    std::size_t subclass = tables->unarmedWeaponIndex;
    const auto* item = inventoryItem(L, player, slot);
    const auto row = item != nullptr ? itemRow(L, *item) : std::nullopt;
    if (item != nullptr) {
        subclass = row && row->getUInt32(schema::Item::kClass) == kItemClassWeapon
                       ? row->getUInt32(schema::Item::kSubclass)
                       : tables->weaponSpells.size();
    }
    return subclass < tables->weaponSpells.size() ? tables->weaponSpells[subclass] : 0;
}

/// The skill's value and modifier for one weapon slot (orig: 0x006DC230 -> 0x006E0C30 / 0x006E0D30): the spell of
/// the equipped weapon gives the skill line (0x00812410), its slot's value and temporary bonus (only the active
/// player's), plus the whole points of the common and hand-specific weapon-skill ratings. `clamp` is the both-hands
/// script's guard (0x00610450), which the ranged script does not have.
WeaponSkill weaponSkill(lua_State* L, const object::Object& player, int slot, int handRating, bool clamp) {
    const auto* world = lua::worldOf(L);
    const std::uint32_t spell = weaponSpell(L, player, slot);
    const std::uint32_t skill = world != nullptr ? world->spellSkillLine(spell) : 0;
    const auto slotIndex = skill != 0 ? object::skillSlot(player, skill) : std::nullopt;
    int value = 0;
    int temporary = 0;
    if (slotIndex) {
        value = object::skillValue(player, *slotIndex);
        if (isActivePlayer(L, player)) {
            const auto bonus = player.u32(static_cast<std::uint16_t>(object::skillField(*slotIndex) + 2));
            temporary = static_cast<std::int16_t>(bonus & 0xFFFF);
        }
    }
    return weaponSkillValues(value, temporary, ratingPoints(L, player, kRatingWeaponSkill, false),
                             ratingPoints(L, player, handRating, false), clamp);
}

// --- the unit functions -----------------------------------------------------------------------------------------

// UnitStat("unit", index) (orig: 0x00610300): the stat, itself clamped at 0, the positive and negative buffs;
// index 1..5 (strength .. spirit). 0 four times without the unit.
int unitStat(lua_State* L) {
    constexpr const char* kUsage = "Usage: UnitStat(\"unit\", statIndex)";
    if (lua_isstring(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "{}", kUsage);
    }
    const auto* unit = lua::unitOf(L, lua_tostring(L, 1));
    const int index = lua::truncatedArg(L, 2, kUsage) - 1;
    if (index < 0 || index > 4) {
        return lua::raise(L, "Invalid stat index in UnitStat");
    }
    if (unit == nullptr) {
        pushZeros(L, 4);
        return 4;
    }
    const auto i = static_cast<std::uint16_t>(index);
    pushNumber(L, i32(*unit, uf::UNIT_FIELD_STAT0 + i));
    pushNumber(L, nonNegative(*unit, uf::UNIT_FIELD_STAT0 + i));
    pushNumber(L, i32(*unit, uf::UNIT_FIELD_POSSTAT0 + i));
    pushNumber(L, i32(*unit, uf::UNIT_FIELD_NEGSTAT0 + i));
    return 4;
}

// UnitArmor("unit") (orig: 0x00610EC0): the armour school's resistance (0x004F54D0): base, effective, armor,
// positive, negative; 0 five times without the unit.
int unitArmor(lua_State* L) {
    const auto* unit = unitArg(L, "Usage: UnitArmor(\"unit\")");
    const StatTables* tables = unit != nullptr ? tablesOf(L) : nullptr;
    Resistance r;
    if (unit != nullptr && tables != nullptr && tables->armorIndex >= 0) {
        r = resistance(*unit, tables->armorIndex);
    }
    pushNumber(L, r.base);
    pushNumber(L, r.effective);
    pushNumber(L, r.total);
    pushNumber(L, r.positive);
    pushNumber(L, r.negative);
    return 5;
}

// UnitResistance("unit", index) (orig: 0x006101A0): index 0..6; base, total, bonus, malus. The active player's
// from 0x004F54D0, another unit's only its total clamped at 0 (twice); 0 four times without the unit.
int unitResistance(lua_State* L) {
    constexpr const char* kUsage = "Usage: UnitResistance(\"unit\", resistanceIndex)";
    if (lua_isstring(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "{}", kUsage);
    }
    const auto* unit = lua::unitOf(L, lua_tostring(L, 1));
    const auto index = static_cast<unsigned>(lua::truncatedArg(L, 2, kUsage));
    if (index > 6) {
        return lua::raise(L, "Invalid resistance index in UnitResistance");
    }
    int base = 0;
    int total = 0;
    int bonus = 0;
    int malus = 0;
    if (unit != nullptr && isActivePlayer(L, *unit)) {
        const Resistance r = resistance(*unit, static_cast<int>(index));
        base = r.base;
        total = r.effective;
        bonus = r.positive;
        malus = r.negative;
    } else if (unit != nullptr) {
        base = total = nonNegative(*unit, static_cast<std::uint16_t>(uf::UNIT_FIELD_RESISTANCES + index));
    }
    pushNumber(L, base);
    pushNumber(L, total);
    pushNumber(L, bonus);
    pushNumber(L, malus);
    return 4;
}

// UnitAttackBothHands("unit") (orig: 0x00610450): for the active player or a unit it summoned, the client asks its
// vtable +0x144 twice (hand 0 and 1): the player's 0x006E0C30 reads the weapon's skill and the whole points of
// ratings 0 and 20/21; another unit's 0x00734FA0 answers level * 5, 0. Each hand is pushed as base, modifier, and
// a negative sum is clamped by raising the modifier. 0 four times for any other unit or none.
int unitAttackBothHands(lua_State* L) {
    const auto* unit = unitArg(L, "Usage: UnitAttackBothHands(\"unit\")");
    const GameWorld* world = lua::worldOf(L);
    if (unit == nullptr || world == nullptr ||
        (!isActivePlayer(L, *unit) && unit->u64(uf::UNIT_FIELD_SUMMONEDBY) != world->player())) {
        pushZeros(L, 4);
        return 4;
    }
    const bool self = isActivePlayer(L, *unit);
    for (int hand = 0; hand < 2; ++hand) {
        const WeaponSkill skill = self ? weaponSkill(L, *unit, kSlotMainHand + hand,
                                                     hand == 0 ? kRatingMainHandSkill : kRatingOffHandSkill, true)
                                       : WeaponSkill{.base = level(*unit) * 5, .modifier = 0};
        pushNumber(L, skill.base);
        pushNumber(L, skill.modifier);
    }
    return 4;
}

// UnitRangedAttack("unit") (orig: 0x006107D0 -> 0x0071B740 -> 0x006E0D30): for a player only, the ranged weapon's
// skill and the whole points of ratings 0 and 22, as base, modifier; 0, 0 for any other unit or none. The client
// does not clamp the modifier here.
int unitRangedAttack(lua_State* L) {
    const auto* unit = unitArg(L, "Usage: UnitRangedAttack(\"unit\")");
    if (unit == nullptr || !object::isPlayer(*unit)) {
        pushZeros(L, 2);
        return 2;
    }
    const WeaponSkill skill = weaponSkill(L, *unit, kSlotRanged, kRatingRangedSkill, false);
    pushNumber(L, skill.base);
    pushNumber(L, skill.modifier);
    return 2;
}

// UnitAttackSpeed("unit") (orig: 0x00610A00): the main hand's attack time in seconds, and the off hand's for a
// player with a weapon (item class 2) there; nil for the off hand otherwise, and for the active player who cannot
// dual wield (0x00C9EAC8). 0 and nil without the unit.
int unitAttackSpeed(lua_State* L) {
    const auto* unit = unitArg(L, "Usage: UnitAttackSpeed(\"unit\")");
    if (unit == nullptr) {
        lua_pushnumber(L, 0);
        lua_pushnil(L);
        return 2;
    }
    pushNumber(L, seconds(*unit, uf::UNIT_FIELD_BASEATTACKTIME));
    if (object::isPlayer(*unit)) {
        const auto* item = inventoryItem(L, *unit, kSlotOffHand);
        const auto row = item != nullptr ? itemRow(L, *item) : std::nullopt;
        if (row && row->getUInt32(schema::Item::kClass) == kItemClassWeapon) {
            const StatTables* tables = tablesOf(L);
            const GameWorld* world = lua::worldOf(L);
            const bool dualWields =
                tables != nullptr && std::ranges::any_of(tables->dualWieldSpells, [&](std::uint32_t spell) {
                    return world->knowsSpell(spell, false);
                });
            if (!isActivePlayer(L, *unit) || dualWields) {
                pushNumber(L, seconds(*unit, uf::UNIT_FIELD_BASEATTACKTIME + 1));
                return 2;
            }
        }
    }
    lua_pushnil(L);
    return 2;
}

/// UnitAttackPower and UnitRangedAttackPower (orig: 0x00610B60, 0x00610CA0): the power, the positive and the
/// negative mods (two shorts), each times 1 + the multiplier, rounded; 0 three times without the unit.
int attackPower(lua_State* L, const char* usage, std::uint16_t power) {
    const auto* unit = unitArg(L, usage);
    if (unit == nullptr) {
        pushZeros(L, 3);
        return 3;
    }
    const double scale = static_cast<double>(unit->f32(power + 2)) + 1.0;
    const std::uint32_t mods = unit->u32(power + 1);
    pushNumber(L, rounded(scale * static_cast<float>(i32(*unit, power))));
    pushNumber(L, rounded(scale * static_cast<float>(static_cast<std::int16_t>(mods & 0xFFFF))));
    pushNumber(L, rounded(scale * static_cast<float>(static_cast<std::int16_t>(mods >> 16))));
    return 3;
}
int unitAttackPower(lua_State* L) {
    return attackPower(L, "Usage: UnitAttackPower(\"unit\")", uf::UNIT_FIELD_ATTACK_POWER);
}
int unitRangedAttackPower(lua_State* L) {
    return attackPower(L, "Usage: UnitRangedAttackPower(\"unit\")", uf::UNIT_FIELD_RANGED_ATTACK_POWER);
}

/// The damage bonuses of a school (orig: 0x00578210, 0x00578250, 0x00578290): the active player's
/// PLAYER_FIELD_MOD_DAMAGE_DONE_POS, _NEG and _PCT; a unit that is no player has 0, 0 and 1.
void pushDamageBonus(lua_State* L, const object::Object& unit, int school) {
    if (!object::isPlayer(unit)) {
        pushZeros(L, 2);
        lua_pushnumber(L, 1);
        return;
    }
    const auto s = static_cast<std::uint16_t>(school);
    pushNumber(L, playerI32(L, unit, uf::PLAYER_FIELD_MOD_DAMAGE_DONE_POS + s));
    pushNumber(L, playerI32(L, unit, uf::PLAYER_FIELD_MOD_DAMAGE_DONE_NEG + s));
    pushNumber(L, playerF32(L, unit, uf::PLAYER_FIELD_MOD_DAMAGE_DONE_PCT + s));
}

// UnitDamage("unit") (orig: 0x00610860): the main and off hands' minimum and maximum, then the physical school's
// bonuses; 0 seven times without the unit.
int unitDamage(lua_State* L) {
    const auto* unit = unitArg(L, "Usage: UnitDamage(\"unit\")");
    if (unit == nullptr) {
        pushZeros(L, 7);
        return 7;
    }
    for (std::uint16_t i = 0; i < 4; ++i) {
        pushNumber(L, unit->f32(uf::UNIT_FIELD_MINDAMAGE + i));
    }
    pushDamageBonus(L, *unit, 0);
    return 7;
}

// UnitRangedDamage("unit") (orig: 0x00610550): the ranged attack time in seconds, the minimum and maximum, then
// the bonuses of the ranged weapon's school: the first damage of the item in visible slot 17 (0x006DE330) with a
// maximum above 0 (the item cache, 0x0067CA30: +0xC0 maxima, +0xD0 schools), else physical. 0 six times
// without the unit.
int unitRangedDamage(lua_State* L) {
    const auto* unit = unitArg(L, "Usage: UnitRangedDamage(\"unit\")");
    if (unit == nullptr) {
        pushZeros(L, 6);
        return 6;
    }
    pushNumber(L, seconds(*unit, uf::UNIT_FIELD_RANGEDATTACKTIME));
    pushNumber(L, unit->f32(uf::UNIT_FIELD_MINRANGEDDAMAGE));
    pushNumber(L, unit->f32(uf::UNIT_FIELD_MINRANGEDDAMAGE + 1));
    int school = 0;
    if (object::isPlayer(*unit)) {
        const auto entry = static_cast<std::int32_t>(
            unit->u32(static_cast<std::uint16_t>(uf::PLAYER_VISIBLE_ITEM_1_ENTRYID + (kSlotRanged * 2))));
        const auto* item =
            entry != 0 ? lua::worldOf(L)->cachedItem(static_cast<std::uint32_t>(std::abs(entry))) : nullptr;
        if (item != nullptr) {
            const auto* const it = std::ranges::find_if(item->damage, [](const auto& d) { return d.max > 0.0f; });
            if (it != item->damage.end()) {
                school = static_cast<int>(it->school);
            }
        }
    }
    if (school < 0 || school > 6) {
        school = 0; // the client indexes its 7-wide fields with any school; ours stop at the 7 schools
    }
    pushDamageBonus(L, *unit, school);
    return 6;
}

// UnitDefense("unit") (orig: 0x00610DE0): for the active player or a unit it summoned, the unit's defense
// (vtable +0x140): the player's (0x006DE6D0) the Defense skill's value and permanent bonus, and its temporary
// bonus plus the defense rating's whole points (rating 1); any other unit's (0x00734F70) five per level and 0.
// The modifier never takes the total below 0. 0 and 0 otherwise.
int unitDefense(lua_State* L) {
    const auto* unit = unitArg(L, "Usage: UnitDefense(\"unit\")");
    int base = 0;
    int modifier = 0;
    const GameWorld* world = lua::worldOf(L);
    if (unit != nullptr && (isActivePlayer(L, *unit) || unit->u64(uf::UNIT_FIELD_SUMMONEDBY) == world->player())) {
        if (object::isPlayer(*unit)) {
            const StatTables* tables = tablesOf(L);
            const std::uint32_t skill =
                tables != nullptr && tables->defenseSpell != 0 ? world->spellSkillLine(tables->defenseSpell) : 0;
            const auto slot = skill != 0 ? object::skillSlot(*unit, skill) : std::nullopt;
            if (slot && isActivePlayer(L, *unit)) {
                base = object::skillValue(*unit, *slot);
                const std::uint32_t bonus = unit->u32(static_cast<std::uint16_t>(object::skillField(*slot) + 2));
                modifier = static_cast<std::int16_t>(bonus & 0xFFFF);
            }
            modifier += ratingPoints(L, *unit, 1);
        } else {
            base = level(*unit) * 5;
        }
    }
    if (base + modifier < 0) {
        modifier = -base;
    }
    pushNumber(L, base);
    pushNumber(L, modifier);
    return 2;
}

// UnitCharacterPoints("unit") (orig: 0x00610FB0): the active player's PLAYER_CHARACTER_POINTS1 and 2 (talent and
// profession points); 0 and 0 for any other unit or none.
int unitCharacterPoints(lua_State* L) {
    const auto* unit = unitArg(L, "Usage: UnitCharacterPoints(\"unit\")");
    if (unit == nullptr || !object::isPlayer(*unit)) {
        pushZeros(L, 2);
        return 2;
    }
    pushNumber(L, playerI32(L, *unit, uf::PLAYER_CHARACTER_POINTS1));
    pushNumber(L, playerI32(L, *unit, uf::PLAYER_CHARACTER_POINTS1 + 1));
    return 2;
}

// UnitHasRelicSlot("unit") (orig: 0x00611330): 1 for a player whose class has ChrClasses flag 8 (+0x24 in the
// client's row: the file's Flags).
int unitHasRelicSlot(lua_State* L) {
    const auto* unit = unitArg(L, "Usage: UnitHasRelicSlot(\"unit\")");
    const db::Database* db = unit != nullptr && object::isPlayer(*unit) ? lua::worldOf(L)->database() : nullptr;
    const auto classes = db != nullptr ? db->table<schema::ChrClasses>() : std::unexpected(std::string());
    const auto row = classes ? classes->get().find(static_cast<std::uint32_t>(classId(*unit))) : std::nullopt;
    return lua::pushFlag(L, row && (row->getUInt32(schema::ChrClasses::kFlags) & 8) != 0);
}

/// GetUnitMaxHealthModifier and friends' test, then `value` of the unit; 0 without it (0x00612870 and friends).
template <typename F> int selfOrPetValue(lua_State* L, const char* usage, F value) {
    const auto* unit = unitArg(L, usage);
    lua_pushnumber(L, unit != nullptr && isSelfOrPet(L, *unit) ? static_cast<double>(value(*unit)) : 0.0);
    return 1;
}

// GetUnitMaxHealthModifier("unit") (orig: 0x00612870): 1 + UNIT_FIELD_MAXHEALTHMODIFIER.
int getUnitMaxHealthModifier(lua_State* L) {
    return selfOrPetValue(L, "Usage: GetUnitMaxHealthModifier(\"unit\")",
                          [](const object::Object& unit) { return unit.f32(uf::UNIT_FIELD_MAXHEALTHMODIFIER) + 1.0f; });
}

// GetUnitHealthModifier / GetUnitPowerModifier("unit") (orig: 0x006127F0 -> 0x0071B8D0, 0x00612900 ->
// 0x0071B960): 1 for a hunter's pet, else the creature cache's health or power modifier (+0x34, +0x38) for the
// unit's entry. A player's entry is 0 and has no record: 0. Our creature records do not keep the modifiers, so
// any other creature answers 0 too.
int getUnitHealthModifier(lua_State* L) {
    return selfOrPetValue(L, "Usage: GetUnitHealthModifier(\"unit\")",
                          [L](const object::Object& unit) { return isHunterPet(L, unit) ? 1.0f : 0.0f; });
}
int getUnitPowerModifier(lua_State* L) {
    return selfOrPetValue(L, "Usage: GetUnitPowerModifier(\"unit\")",
                          [L](const object::Object& unit) { return isHunterPet(L, unit) ? 1.0f : 0.0f; });
}

// GetCritChanceFromAgility("unit") (orig: 0x0060E130 -> 0x0071BAE0): (gtChanceToMeleeCrit for the class and level
// times the agility + gtChanceToMeleeCritBase for the class) * 100; 0 when the per-point value is 0.
// GetSpellCritChanceFromIntellect (0x0060E1B0 -> 0x0071BB70): the same with intellect and the spell tables.
double critFrom(lua_State* L, const object::Object& unit, Gt perPoint, Gt base, std::uint16_t stat) {
    const StatTables* tables = tablesOf(L);
    if (tables == nullptr) {
        return 0.0;
    }
    const int cls = classId(unit) - 1;
    const float flat = tables->at(base, 0, cls);
    const float per = tables->at(perPoint, level(unit) - 1, cls);
    if (per == 0.0f) {
        return 0.0;
    }
    return ((static_cast<double>(per) * nonNegative(unit, stat)) + flat) * 100.0;
}
int getCritChanceFromAgility(lua_State* L) {
    return selfOrPetValue(L, "Usage: GetCritChanceFromAgility(\"unit\")", [L](const object::Object& unit) {
        return critFrom(L, unit, Gt::ChanceToMeleeCrit, Gt::ChanceToMeleeCritBase, uf::UNIT_FIELD_STAT0 + 1);
    });
}
int getSpellCritChanceFromIntellect(lua_State* L) {
    return selfOrPetValue(L, "Usage: GetSpellCritChanceFromIntellect(\"unit\")", [L](const object::Object& unit) {
        return critFrom(L, unit, Gt::ChanceToSpellCrit, Gt::ChanceToSpellCritBase, uf::UNIT_FIELD_STAT0 + 3);
    });
}

// GetUnitHealthRegenRateFromSpirit("unit") (orig: 0x00612980 -> 0x0071BA60): the spirit up to 50 (0x00ADAA10)
// times gtOCTRegenHP, the rest times gtRegenHPPerSpt, for the class and level.
int getUnitHealthRegenRateFromSpirit(lua_State* L) {
    return selfOrPetValue(L, "Usage: GetUnitHealthRegenRateFromSpirit(\"unit\")", [L](const object::Object& unit) {
        const StatTables* tables = tablesOf(L);
        if (tables == nullptr) {
            return 0.0;
        }
        constexpr int kCap = 50;
        const int spirit = nonNegative(unit, uf::UNIT_FIELD_STAT0 + 4);
        const int capped = std::min(spirit, kCap);
        const int cls = classId(unit) - 1;
        const int lvl = level(unit) - 1;
        return (capped * static_cast<double>(tables->at(Gt::OctRegenHp, lvl, cls))) +
               (static_cast<double>(tables->at(Gt::RegenHpPerSpt, lvl, cls)) * (spirit - capped));
    });
}
// GetUnitManaRegenRateFromSpirit("unit") (orig: 0x00612A00 -> 0x0071B9F0): sqrt(intellect) * gtRegenMPPerSpt *
// spirit, plus 0.001.
int getUnitManaRegenRateFromSpirit(lua_State* L) {
    return selfOrPetValue(L, "Usage: GetUnitManaRegenRateFromSpirit(\"unit\")", [L](const object::Object& unit) {
        const StatTables* tables = tablesOf(L);
        if (tables == nullptr) {
            return 0.0;
        }
        const double per = tables->at(Gt::RegenMpPerSpt, level(unit) - 1, classId(unit) - 1);
        return (std::sqrt(static_cast<double>(nonNegative(unit, uf::UNIT_FIELD_STAT0 + 3))) * per *
                nonNegative(unit, uf::UNIT_FIELD_STAT0 + 4)) +
               kMilli;
    });
}

// --- the player functions -----------------------------------------------------------------------------------

/// The rating index argument of GetCombatRating and friends: 1..25, else the client's range error.
int ratingArg(lua_State* L, const char* usage) {
    const int index = lua::checkInt(L, 1, usage);
    if (index < 1 || index > 25) {
        return lua::raise(L, "ratingIndex is in the range 1 .. {}", 25);
    }
    return index - 1;
}

// GetCombatRating(index) (orig: 0x0060DDB0): PLAYER_FIELD_COMBAT_RATING_1 + index - 1; 0 without the player.
int getCombatRating(lua_State* L) {
    const int rating = ratingArg(L, "Usage: GetCombatRating(ratingIndex)");
    const auto* player = activePlayer(L);
    lua_pushnumber(
        L, player != nullptr ? i32(*player, static_cast<std::uint16_t>(uf::PLAYER_FIELD_COMBAT_RATING_1 + rating)) : 0);
    return 1;
}
// GetCombatRatingBonus(index) (orig: 0x0060DE70): the rating's bonus (0x006DE410).
int getCombatRatingBonus(lua_State* L) {
    const int rating = ratingArg(L, "Usage: GetCombatRatingBonus(ratingIndex)");
    const auto* player = activePlayer(L);
    lua_pushnumber(L, player != nullptr ? ratingBonus(L, *player, rating) : 0.0);
    return 1;
}
// GetMaxCombatRatingBonus(index) (orig: 0x006082C0): the resilience ratings' cap (15..17: the double at
// 0x00A1F778), -1 for the others.
int getMaxCombatRatingBonus(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetMaxCombatRatingBonus(ratingIndex)");
    }
    const int rating = ratingArg(L, "Usage: GetMaxCombatRatingBonus(ratingIndex)");
    constexpr double kResilienceCap = 33.000001311302185; // 0x404080000B000000
    lua_pushnumber(L, rating >= 14 && rating <= 16 ? kResilienceCap : -1.0);
    return 1;
}

/// A PLAYER float of the active player, 0 without it (GetDodgeChance and friends).
int playerFloat(lua_State* L, std::uint16_t field) {
    const auto* player = activePlayer(L);
    lua_pushnumber(L, player != nullptr ? player->f32(field) : 0.0f);
    return 1;
}
// GetBlockChance, GetDodgeChance, GetParryChance, GetCritChance, GetRangedCritChance (orig: 0x0060DF90,
// 0x0060DF30, 0x0060E070, 0x0060E0D0, 0x0060E230).
int getBlockChance(lua_State* L) { return playerFloat(L, uf::PLAYER_BLOCK_PERCENTAGE); }
int getDodgeChance(lua_State* L) { return playerFloat(L, uf::PLAYER_DODGE_PERCENTAGE); }
int getParryChance(lua_State* L) { return playerFloat(L, uf::PLAYER_PARRY_PERCENTAGE); }
int getCritChance(lua_State* L) { return playerFloat(L, uf::PLAYER_CRIT_PERCENTAGE); }
int getRangedCritChance(lua_State* L) { return playerFloat(L, uf::PLAYER_RANGED_CRIT_PERCENTAGE); }

/// A school argument 1..7 (GetSpellCritChance, GetSpellBonusDamage), 0-based; `usage` past it.
int schoolArg(lua_State* L, const char* usage) {
    const int school = lua::truncatedArg(L, 1, usage) - 1;
    if (school < 0 || school > 6) {
        return lua::raise(L, "{}", usage);
    }
    return school;
}
// GetSpellCritChance(school) (orig: 0x0060E290): PLAYER_SPELL_CRIT_PERCENTAGE1 + school - 1.
int getSpellCritChance(lua_State* L) {
    const int school = schoolArg(L, "Usage: GetSpellCritChance(school)");
    return playerFloat(L, static_cast<std::uint16_t>(uf::PLAYER_SPELL_CRIT_PERCENTAGE1 + school));
}
// GetSpellBonusDamage(school) (orig: 0x0060E310): the school's MOD_DAMAGE_DONE_POS + _NEG.
int getSpellBonusDamage(lua_State* L) {
    const int school = schoolArg(L, "Usage: GetSpellBonusDamage(school)");
    const auto* player = activePlayer(L);
    const auto s = static_cast<std::uint16_t>(school);
    lua_pushnumber(L, player != nullptr ? i32(*player, uf::PLAYER_FIELD_MOD_DAMAGE_DONE_POS + s) +
                                              i32(*player, uf::PLAYER_FIELD_MOD_DAMAGE_DONE_NEG + s)
                                        : 0);
    return 1;
}

/// A PLAYER int of the active player, `sign` times, 0 without it.
int playerInt(lua_State* L, std::uint16_t field, int sign = 1) {
    const auto* player = activePlayer(L);
    lua_pushnumber(L, player != nullptr ? sign * i32(*player, field) : 0);
    return 1;
}
// GetSpellBonusHealing, GetPetSpellBonusDamage (orig: 0x0060E3B0, 0x0060E410); GetSpellPenetration (0x0060E470):
// MOD_TARGET_RESISTANCE negated.
int getSpellBonusHealing(lua_State* L) { return playerInt(L, uf::PLAYER_FIELD_MOD_HEALING_DONE_POS); }
int getPetSpellBonusDamage(lua_State* L) { return playerInt(L, uf::PLAYER_PET_SPELL_POWER); }
int getSpellPenetration(lua_State* L) { return playerInt(L, uf::PLAYER_FIELD_MOD_TARGET_RESISTANCE, -1); }
// GetShieldBlock (orig: 0x0060DFF0): PLAYER_SHIELD_BLOCK, unsigned.
int getShieldBlock(lua_State* L) {
    const auto* player = activePlayer(L);
    lua_pushnumber(L, player != nullptr ? static_cast<double>(player->u32(uf::PLAYER_SHIELD_BLOCK)) : 0.0);
    return 1;
}
// GetExpertise (orig: 0x00612BF0): the main and off hands' expertise, unsigned; GetExpertisePercent (0x00612CB0):
// each a quarter percent.
int getExpertise(lua_State* L) {
    const auto* player = activePlayer(L);
    for (std::uint16_t i = 0; i < 2; ++i) {
        lua_pushnumber(L, player != nullptr ? static_cast<double>(player->u32(uf::PLAYER_EXPERTISE + i)) : 0.0);
    }
    return 2;
}
int getExpertisePercent(lua_State* L) {
    const auto* player = activePlayer(L);
    for (std::uint16_t i = 0; i < 2; ++i) {
        lua_pushnumber(L, player != nullptr ? static_cast<float>(i32(*player, uf::PLAYER_EXPERTISE + i)) * 0.25 : 0.0f);
    }
    return 2;
}
// GetArmorPenetration (orig: 0x0060E4E0): the armour penetration rating's bonus (rating 24), at most 100.
int getArmorPenetration(lua_State* L) {
    const auto* player = activePlayer(L);
    lua_pushnumber(L, player != nullptr ? std::min(ratingBonus(L, *player, 24), 100.0) : 0.0);
    return 1;
}

// GetAttackPowerForStat(stat, value) (orig: 0x0060E560 -> 0x006D7070): the attack power `value` points of a stat
// give the player's class (ChrClasses' DamageBonusStat, +4: 1 for the agility classes): strength (1) 2 per point
// above 10, 1 for those classes; agility (2) 1 per point above 10 for those classes, plus `value` in a form with
// SpellShapeshiftForm flag 0x20 (UNIT_FIELD_BYTES_2 byte 3, 0x0071AF70; no form while the byte at CGUnit_C+0x9F4
// is set, which is not told apart here); 0 for the other stats or without the class.
int getAttackPowerForStat(lua_State* L) {
    if (lua_isnumber(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: Script_GetAttackPowerForStat(stat, value)");
    }
    const auto* player = activePlayer(L);
    if (player == nullptr) {
        return lua::returnZero(L);
    }
    const int stat = lua::truncatedArg(L, 1, "") - 1;
    const int value = lua::truncatedArg(L, 2, "");
    const db::Database* db = lua::worldOf(L)->database();
    const auto classes = db != nullptr ? db->table<schema::ChrClasses>() : std::unexpected(std::string());
    const auto row = classes ? classes->get().find(static_cast<std::uint32_t>(classId(*player))) : std::nullopt;
    if (!row) {
        return lua::returnZero(L);
    }
    const bool agilityClass = row->getUInt32(schema::ChrClasses::kDamageBonusStat) == 1;
    const int above = std::max(value - 10, 0);
    int power = 0;
    if (stat == 0) {
        power = agilityClass ? above : above * 2;
    } else if (stat == 1) {
        power = agilityClass ? above : 0;
        const std::uint32_t form = player->byte(uf::UNIT_FIELD_BYTES_2, 3);
        const auto forms = db->table<schema::SpellShapeshiftForm>();
        const auto formRow = forms && form != 0 ? forms->get().find(form) : std::nullopt;
        if (formRow && (formRow->getUInt32(schema::SpellShapeshiftForm::kFlags) & 0x20) != 0) {
            power += value;
        }
    }
    lua_pushnumber(L, power);
    return 1;
}

/// The base regeneration of a power type (orig: 0x004F5300, the statics at 0x00B6BA80 by type and interrupted):
/// rage -12.5 and 0, focus 5 and 5, energy 10 and 10, runic power -12.5 and 0, the rest 0.
float baseRegen(int power, bool interrupted) {
    static constexpr std::array<float, 7> kRegen{0.0f, -12.5f, 5.0f, 10.0f, 0.0f, 0.0f, -12.5f};
    static constexpr std::array<float, 7> kInterrupted{0.0f, 0.0f, 5.0f, 10.0f, 0.0f, 0.0f, 0.0f};
    if (power < 0 || power >= 7) {
        return 0.0f;
    }
    return (interrupted ? kInterrupted : kRegen)[static_cast<std::size_t>(power)];
}
/// A power's regeneration (orig: 0x004F5390): the base plus UNIT_FIELD_POWER_REGEN_FLAT_MODIFIER (or the
/// interrupted one) of the type, then + 0.001 as the callers add.
void pushRegen(lua_State* L, const object::Object& player, int power) {
    for (const bool interrupted : {false, true}) {
        const auto field =
            static_cast<std::uint16_t>((interrupted ? uf::UNIT_FIELD_POWER_REGEN_INTERRUPTED_FLAT_MODIFIER
                                                    : uf::UNIT_FIELD_POWER_REGEN_FLAT_MODIFIER) +
                                       std::clamp(power, 0, 6));
        lua_pushnumber(L, static_cast<double>(baseRegen(power, interrupted)) + player.f32(field) + kMilli);
    }
}
// GetManaRegen (orig: 0x00612A90): mana's, for a player whose power is mana; 0 and 0 otherwise.
int getManaRegen(lua_State* L) {
    const auto* player = activePlayer(L);
    if (player == nullptr || player->byte(uf::UNIT_FIELD_BYTES_0, 3) != 0) {
        pushZeros(L, 2);
        return 2;
    }
    pushRegen(L, *player, 0);
    return 2;
}
// GetPowerRegen (orig: 0x00612B40): the player's own power type's.
int getPowerRegen(lua_State* L) {
    const auto* player = activePlayer(L);
    if (player == nullptr) {
        pushZeros(L, 2);
        return 2;
    }
    pushRegen(L, *player, player->byte(uf::UNIT_FIELD_BYTES_0, 3));
    return 2;
}

// HasWandEquipped (orig: 0x005EAE90): 1 when the ranged slot holds a wand (Item.dbc subclass 19).
int hasWandEquipped(lua_State* L) {
    const auto* player = activePlayer(L);
    const auto* item = player != nullptr ? inventoryItem(L, *player, kSlotRanged) : nullptr;
    const auto row = item != nullptr ? itemRow(L, *item) : std::nullopt;
    return lua::pushFlag(L, row && row->getUInt32(schema::Item::kSubclass) == kSubclassWand);
}

// HasPetUI() (orig: 0x005D3960): 1 for a pet that is not a player and has a pet number, and 1 again when it is a
// hunter's (0x0071B630: it can gain experience); nil and nil otherwise.
int hasPetUI(lua_State* L) {
    const auto* pet = petUnit(L);
    if (pet == nullptr || object::isPlayer(*pet) || pet->u32(uf::UNIT_FIELD_PETNUMBER) == 0) {
        lua_pushnil(L);
        lua_pushnil(L);
        return 2;
    }
    lua_pushnumber(L, 1);
    lua::pushFlag(L, isHunterPet(L, *pet));
    return 2;
}

// GetPetHappiness() (orig: 0x005D3B00 with FUN_0071F390/FUN_0071F400): the hunter pet's happiness state and
// damage percentage. The client reads POWER5 (its unit fields +0x5C, i.e. field 0x1D past the six object
// fields) against the one-third and two-third steps of the 0..1000000 power; the table's percentages are
// 0.75, 1.0 and 1.25 times 100 (float constant 0x009E8CC8). Without a hunter pet: nil, 0.
int getPetHappiness(lua_State* L) {
    const object::Object* pet = petUnit(L);
    if (pet == nullptr || !isHunterPet(L, *pet)) {
        lua_pushnil(L);
        lua_pushnumber(L, 0);
        return 2;
    }
    constexpr std::uint32_t kStep = 1000000 / 3; // 333333: 0x0071F400's second threshold is 2 * kStep
    const auto power = pet->u32(uf::UNIT_FIELD_POWER5);
    int index = 0;
    if (power >= 2 * kStep) {
        index = 2;
    } else if (power >= kStep) {
        index = 1;
    }
    lua_pushnumber(L, index + 1);
    lua_pushnumber(L, 75.0 + 25.0 * static_cast<double>(index));
    return 2;
}

// --- the skill frame (T-0617): the list is SkillLines (skill_lines.hpp), docs/re/skills.md ---------------------

void pushNils(lua_State* L, int count) {
    for (int i = 0; i < count; ++i) {
        lua_pushnil(L);
    }
}

/// The player and the skill tables the skill functions read; null members without them.
struct SkillContext {
    SkillLines& lines;
    GameWorld* world;
    const object::Object* player;
    const SkillTables* tables;
};
SkillContext skillContext(lua_State* L) {
    auto& env = lua::owner(L).environment();
    GameWorld* world = env.world;
    const object::Object* player = world != nullptr ? world->objects().find(world->player()) : nullptr;
    const SkillTables* tables = world != nullptr ? env.skillLines.tables(world->database()) : nullptr;
    return {.lines = env.skillLines, .world = world, .player = player, .tables = tables};
}

/// The weapon-skill ratings GetSkillLineInfo adds to a skill (orig: Script_GetSkillLineInfo @ 0x005CDE20): for the
/// first of the main hand, off hand and ranged weapons whose weapon skill (0x006D6660) is `skill`, the whole points of
/// the common rating plus that hand's.
int skillRatingPoints(lua_State* L, const object::Object& player, std::uint32_t skill) {
    const auto* world = lua::worldOf(L);
    constexpr std::array<int, 3> kHandRatings{kRatingMainHandSkill, kRatingOffHandSkill, kRatingRangedSkill};
    for (int hand = 0; hand < 3; ++hand) {
        const std::uint32_t spell = weaponSpell(L, player, kSlotMainHand + hand);
        if (world != nullptr && world->spellSkillLine(spell) == skill) {
            return ratingPoints(L, player, kRatingWeaponSkill, false) +
                   ratingPoints(L, player, kHandRatings.at(static_cast<std::size_t>(hand)), false);
        }
    }
    return 0;
}

// GetNumSkillLines() (orig: 0x005CD1B0): the visible lines.
int getNumSkillLines(lua_State* L) {
    lua_pushnumber(L, lua::owner(L).environment().skillLines.numVisible());
    return 1;
}

/// A number, or nil for 0 (GetSkillLineInfo's isAbandonable and costs).
void pushNonZero(lua_State* L, std::int32_t value) {
    if (value == 0) {
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, value);
    }
}

/// GetSkillLineInfo for a header: its SkillLineCategory name, 1, 1 when expanded (else nil), 0 four times, nil
/// three times, 0 twice (12 values); 0 without the category's row.
int pushSkillHeader(lua_State* L, const SkillContext& c, const SkillLines::Line& line, int index) {
    const auto categories = c.tables->database().table<schema::SkillLineCategory>();
    const auto row = categories ? categories->get().find(line.category) : std::nullopt;
    if (!row) {
        return 0;
    }
    lua::pushString(L, row->getString(schema::SkillLineCategory::kName));
    lua_pushnumber(L, 1);
    pushNonZero(L, c.lines.expanded(index) ? 1 : 0);
    lua::pushZeros(L, 4);
    pushNils(L, 3);
    lua::pushZeros(L, 2);
    return 12;
}

/// GetSkillLineInfo for a skill (13 values); 0 without its SkillLine or SkillRaceClassInfo row (the client reads
/// the latter without a check; the list only holds skills with one).
int pushSkillLine(lua_State* L, const SkillContext& c, const SkillLines::Line& line) {
    using R = schema::SkillRaceClassInfo;
    const auto skills = c.tables->database().table<schema::SkillLine>();
    const auto row = skills ? skills->get().find(line.skill) : std::nullopt;
    const auto info = c.tables->raceClassInfo(c.player->byte(uf::UNIT_FIELD_BYTES_0, 0),
                                              c.player->byte(uf::UNIT_FIELD_BYTES_0, 1), line.skill);
    if (!row || !info) {
        return 0;
    }
    const std::uint32_t flags = info->getUInt32(R::kFlags);
    const SkillSlotValues slot = skillSlotValues(*c.player, line.skill);
    int value = slot.value + skillRatingPoints(L, *c.player, line.skill);
    int max = slot.max;
    if ((flags & 0x400) != 0) {
        max = 1;
        value = std::min(value, 1);
    }
    lua::pushString(L, row->getString(schema::SkillLine::kDisplayName));
    pushNils(L, 2);
    lua_pushnumber(L, value);
    lua_pushnumber(L, static_cast<double>(static_cast<std::uint32_t>(line.pendingUps)));
    lua_pushnumber(L, slot.temporary);
    lua_pushnumber(L, max);
    pushNonZero(L, slot.step != 0 && (flags & 0x20) != 0 ? 1 : 0);
    const bool buysSteps = (flags & 8) != 0 || (slot.step == 0 && (flags & 4) != 0);
    pushNonZero(L, buysSteps ? c.tables->stepCost(*info, static_cast<std::uint32_t>(slot.step)) : 0);
    pushNonZero(L, c.tables->rankCost(*info, value + 1 + line.pendingUps));
    lua_pushnumber(L, info->getInt32(R::kMinLevel));
    lua_pushnumber(L, info->getInt32(R::kSkillCostIndex) + 1);
    lua::pushString(L, row->getString(schema::SkillLine::kDescription));
    return 13;
}

// GetSkillLineInfo(index) (orig: 0x005CDE20): skillName, header, isExpanded, skillRank, numTempPoints,
// skillModifier, skillMaxRank, isAbandonable, stepCost, rankCost, minLevel, skillCostType, skillDescription.
// A line that does not exist: nil three times, 0 four times, nil three times, 0 twice, nil. The client reads past
// the visible lines too.
int getSkillLineInfo(lua_State* L) {
    const int index = lua::roundedArg(L, 1, "Usage: GetSkillLineInfo(index)") - 1;
    const SkillContext c = skillContext(L);
    const SkillLines::Line* line = c.player != nullptr && c.tables != nullptr ? c.lines.line(index) : nullptr;
    if (line != nullptr) {
        if (const int pushed = line->skill == 0 ? pushSkillHeader(L, c, *line, index) : pushSkillLine(L, c, *line)) {
            return pushed;
        }
    }
    pushNils(L, 3);
    lua::pushZeros(L, 4);
    pushNils(L, 3);
    lua::pushZeros(L, 2);
    lua_pushnil(L);
    return 13;
}

/// CollapseSkillHeader / ExpandSkillHeader(index) (orig: 0x005CE3A0, 0x005CE400): the line's header, every header
/// for index 0; SKILL_LINES_CHANGED when anything was done.
int setSkillHeader(lua_State* L, bool expand, const char* usage) {
    const int index = lua::truncatedArg(L, 1, usage) - 1;
    const SkillContext c = skillContext(L);
    if (c.tables != nullptr && c.lines.setExpanded(index, expand, *c.tables)) {
        lua::fireEvent(L, "SKILL_LINES_CHANGED");
    }
    return 0;
}
int collapseSkillHeader(lua_State* L) { return setSkillHeader(L, false, "Usage: CollapseSkillHeader(index)"); }
int expandSkillHeader(lua_State* L) { return setSkillHeader(L, true, "Usage: ExpandSkillHeader(index)"); }

// SetSelectedSkill(index) / GetSelectedSkill() (orig: 0x005CD860, 0x005CD8F0): the selection is the line's skill;
// GetSelectedSkill finds it among the visible lines, 0 for none.
int setSelectedSkill(lua_State* L) {
    const int index = lua::roundedArg(L, 1, "Usage: SetSelectedSkill(index)") - 1;
    lua::owner(L).environment().skillLines.select(index);
    return 0;
}
int getSelectedSkill(lua_State* L) {
    lua_pushnumber(L, lua::owner(L).environment().skillLines.selected() + 1);
    return 1;
}

// AbandonSkill(index) (orig: 0x005CE2C0): CMSG_UNLEARN_SKILL with the line's skill (0 for a header, as the client).
int abandonSkill(lua_State* L) {
    const int index = lua::roundedArg(L, 1, "Usage: AbandonSkill(index)") - 1;
    const SkillContext c = skillContext(L);
    if (const SkillLines::Line* line = c.lines.line(index); line != nullptr && c.world != nullptr) {
        c.world->unlearnSkill(line->skill);
    }
    return 0;
}

/// AddSkillUp / RemoveSkillUp(index) (orig: 0x005CE460, 0x005CE4D0): a point on the line, kept until
/// AcceptSkillUps; SKILL_LINES_CHANGED when it changed.
int changeSkillUp(lua_State* L, bool add, const char* usage) {
    const int index = lua::roundedArg(L, 1, usage) - 1;
    const SkillContext c = skillContext(L);
    if (c.player == nullptr || c.tables == nullptr) {
        return 0;
    }
    if (add ? c.lines.addSkillUp(index, *c.player, *c.tables) : c.lines.removeSkillUp(index, *c.player, *c.tables)) {
        lua::fireEvent(L, "SKILL_LINES_CHANGED");
    }
    return 0;
}
int addSkillUp(lua_State* L) { return changeSkillUp(L, true, "Usage: AddSkillUp(index)"); }
int removeSkillUp(lua_State* L) { return changeSkillUp(L, false, "Usage: RemoveSkillUp(index)"); }

// AcceptSkillUps() (orig: 0x005CE5D0): with points pending, CMSG_SKILL_BUY_RANK with them; no event.
int acceptSkillUps(lua_State* L) {
    const SkillContext c = skillContext(L);
    if (const auto ups = c.lines.takeSkillUps(); ups && c.world != nullptr) {
        c.world->buySkillRanks(*ups);
    }
    return 0;
}

// CancelSkillUps() (orig: 0x005CD820): every pending point dropped, then SKILL_LINES_CHANGED (always).
int cancelSkillUps(lua_State* L) {
    lua::owner(L).environment().skillLines.cancelSkillUps();
    lua::fireEvent(L, "SKILL_LINES_CHANGED");
    return 0;
}

// GetAdjustedSkillPoints() (orig: 0x005CE540): PLAYER_CHARACTER_POINTS2 less the pending points' cost; 0 without
// a player.
int getAdjustedSkillPoints(lua_State* L) {
    const SkillContext c = skillContext(L);
    const std::int32_t points =
        c.player != nullptr
            ? static_cast<std::int32_t>(c.player->u32(uf::PLAYER_CHARACTER_POINTS2)) - c.lines.pendingCost()
            : 0;
    lua_pushnumber(L, points);
    return 1;
}

// BuySkillTier(index) (orig: 0x005CE6F0): CMSG_SKILL_BUY_STEP for a line that sells its next step (SRCI flag 8, or
// flag 4 before the first step) at a SkillTiers cost the player's PLAYER_CHARACTER_POINTS2 covers.
int buySkillTier(lua_State* L) {
    using R = schema::SkillRaceClassInfo;
    const int index = lua::roundedArg(L, 1, "Usage: BuySkillTier(index)") - 1;
    const SkillContext c = skillContext(L);
    const SkillLines::Line* line = c.player != nullptr && c.tables != nullptr ? c.lines.line(index) : nullptr;
    if (line == nullptr || c.world == nullptr) {
        return 0;
    }
    const auto skills = c.tables->database().table<schema::SkillLine>();
    const auto info = c.tables->raceClassInfo(c.player->byte(uf::UNIT_FIELD_BYTES_0, 0),
                                              c.player->byte(uf::UNIT_FIELD_BYTES_0, 1), line->skill);
    if (!skills || !skills->get().find(line->skill) || !info) {
        return 0;
    }
    const std::uint32_t flags = info->getUInt32(R::kFlags);
    const int step = skillSlotValues(*c.player, line->skill).step;
    if ((flags & 8) == 0 && (step != 0 || (flags & 4) == 0)) {
        return 0;
    }
    const std::int32_t cost = c.tables->stepCost(*info, static_cast<std::uint32_t>(step));
    const auto points = static_cast<std::int32_t>(c.player->u32(uf::PLAYER_CHARACTER_POINTS2)); // signed, as 0x005CD970
    if (cost != 0 && cost <= points) {
        c.world->buySkillStep(line->skill);
    }
    return 0;
}

// --- the pet paper doll (T-0617) ---------------------------------------------------------------------------------

/// CreatureFamily.dbc's row of a unit's creature record (orig: 0x007153E0, CGUnit_C+0x964 -> +0x14).
std::optional<db::RecordView> creatureFamily(lua_State* L, const object::Object& unit) {
    const GameWorld* world = lua::worldOf(L);
    const net::CreatureName* creature = world != nullptr ? world->creature(unit) : nullptr;
    const db::Database* db = world != nullptr ? world->database() : nullptr;
    if (creature == nullptr || creature->family == 0 || db == nullptr) {
        return std::nullopt;
    }
    const auto families = db->table<schema::CreatureFamily>();
    return families ? families->get().find(creature->family) : std::nullopt;
}

// GetPetExperience() (orig: 0x005D3A20): the hunter pet's UNIT_FIELD_PETEXPERIENCE and PETNEXTLEVELEXP; 0, 0
// without one.
int getPetExperience(lua_State* L) {
    const object::Object* pet = petUnit(L);
    if (pet == nullptr || !isHunterPet(L, *pet)) {
        lua::pushZeros(L, 2);
        return 2;
    }
    lua_pushnumber(L, pet->u32(uf::UNIT_FIELD_PETEXPERIENCE));
    lua_pushnumber(L, pet->u32(uf::UNIT_FIELD_PETNEXTLEVELEXP));
    return 2;
}

// GetPetFoodTypes() (orig: 0x005D3BD0): the names of the ItemPetFood.dbc rows, in record order, whose bit (id - 1)
// is in the hunter pet's CreatureFamily.dbc pet food mask; nothing without one.
int getPetFoodTypes(lua_State* L) {
    const object::Object* pet = petUnit(L);
    const auto family = pet != nullptr && isHunterPet(L, *pet) ? creatureFamily(L, *pet) : std::nullopt;
    if (!family) {
        return 0; // creatureFamily had the world and its database
    }
    const auto foods = lua::worldOf(L)->database()->table<schema::ItemPetFood>();
    if (!foods) {
        return 0;
    }
    const std::uint32_t mask = family->getUInt32(schema::CreatureFamily::kPetFoodMask);
    int count = 0;
    for (const auto row : foods->get()) {
        // The client shifts by (id - 1) & 0x1F.
        if ((mask & (1u << ((row.getUInt32(schema::ItemPetFood::kId) - 1u) & 0x1Fu))) != 0) {
            lua_checkstack(L, 1);
            lua::pushString(L, row.getString(schema::ItemPetFood::kName));
            ++count;
        }
    }
    return count;
}

// UnitCreatureFamily("unit") (orig: 0x00611820): the unit's CreatureFamily.dbc name, nil without one (players).
int unitCreatureFamily(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: UnitCreatureFamily("unit"))");
    }
    const object::Object* unit = lua::unitOf(L, lua_tostring(L, 1));
    const auto family = unit != nullptr ? creatureFamily(L, *unit) : std::nullopt;
    if (family) {
        lua::pushString(L, family->getString(schema::CreatureFamily::kName));
    } else {
        lua_pushnil(L);
    }
    return 1;
}

constexpr auto kStatGlobals = std::to_array<luaL_Reg>({
    {.name = "UnitStat", .func = unitStat},
    {.name = "UnitArmor", .func = unitArmor},
    {.name = "UnitResistance", .func = unitResistance},
    {.name = "UnitAttackBothHands", .func = unitAttackBothHands},
    {.name = "UnitRangedAttack", .func = unitRangedAttack},
    {.name = "UnitAttackSpeed", .func = unitAttackSpeed},
    {.name = "UnitAttackPower", .func = unitAttackPower},
    {.name = "UnitRangedAttackPower", .func = unitRangedAttackPower},
    {.name = "UnitDamage", .func = unitDamage},
    {.name = "UnitRangedDamage", .func = unitRangedDamage},
    {.name = "UnitDefense", .func = unitDefense},
    {.name = "UnitCharacterPoints", .func = unitCharacterPoints},
    {.name = "UnitHasRelicSlot", .func = unitHasRelicSlot},
    {.name = "GetUnitMaxHealthModifier", .func = getUnitMaxHealthModifier},
    {.name = "GetUnitHealthModifier", .func = getUnitHealthModifier},
    {.name = "GetUnitPowerModifier", .func = getUnitPowerModifier},
    {.name = "GetCritChanceFromAgility", .func = getCritChanceFromAgility},
    {.name = "GetSpellCritChanceFromIntellect", .func = getSpellCritChanceFromIntellect},
    {.name = "GetUnitHealthRegenRateFromSpirit", .func = getUnitHealthRegenRateFromSpirit},
    {.name = "GetUnitManaRegenRateFromSpirit", .func = getUnitManaRegenRateFromSpirit},
    {.name = "GetCombatRating", .func = getCombatRating},
    {.name = "GetCombatRatingBonus", .func = getCombatRatingBonus},
    {.name = "GetMaxCombatRatingBonus", .func = getMaxCombatRatingBonus},
    {.name = "GetBlockChance", .func = getBlockChance},
    {.name = "GetDodgeChance", .func = getDodgeChance},
    {.name = "GetParryChance", .func = getParryChance},
    {.name = "GetCritChance", .func = getCritChance},
    {.name = "GetRangedCritChance", .func = getRangedCritChance},
    {.name = "GetSpellCritChance", .func = getSpellCritChance},
    {.name = "GetSpellBonusDamage", .func = getSpellBonusDamage},
    {.name = "GetSpellBonusHealing", .func = getSpellBonusHealing},
    {.name = "GetPetSpellBonusDamage", .func = getPetSpellBonusDamage},
    {.name = "GetSpellPenetration", .func = getSpellPenetration},
    {.name = "GetShieldBlock", .func = getShieldBlock},
    {.name = "GetExpertise", .func = getExpertise},
    {.name = "GetExpertisePercent", .func = getExpertisePercent},
    {.name = "GetArmorPenetration", .func = getArmorPenetration},
    {.name = "GetAttackPowerForStat", .func = getAttackPowerForStat},
    {.name = "GetManaRegen", .func = getManaRegen},
    {.name = "GetPowerRegen", .func = getPowerRegen},
    {.name = "HasWandEquipped", .func = hasWandEquipped},
    {.name = "HasPetUI", .func = hasPetUI},
    {.name = "GetPetHappiness", .func = getPetHappiness},
    {.name = "GetPetExperience", .func = getPetExperience},
    {.name = "GetPetFoodTypes", .func = getPetFoodTypes},
    {.name = "UnitCreatureFamily", .func = unitCreatureFamily},
    {.name = "GetNumSkillLines", .func = getNumSkillLines},
    {.name = "GetSkillLineInfo", .func = getSkillLineInfo},
    {.name = "CollapseSkillHeader", .func = collapseSkillHeader},
    {.name = "ExpandSkillHeader", .func = expandSkillHeader},
    {.name = "SetSelectedSkill", .func = setSelectedSkill},
    {.name = "GetSelectedSkill", .func = getSelectedSkill},
    {.name = "AbandonSkill", .func = abandonSkill},
    {.name = "AddSkillUp", .func = addSkillUp},
    {.name = "RemoveSkillUp", .func = removeSkillUp},
    {.name = "AcceptSkillUps", .func = acceptSkillUps},
    {.name = "CancelSkillUps", .func = cancelSkillUps},
    {.name = "GetAdjustedSkillPoints", .func = getAdjustedSkillPoints},
    {.name = "BuySkillTier", .func = buySkillTier},
});

} // namespace

void FrameScript::registerStatApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kStatGlobals); }

} // namespace ow::ui
