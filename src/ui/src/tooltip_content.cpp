/// @file tooltip_content.cpp
/// GameTooltip's content setters (T-0333; docs/re/tooltip.md): spells (SetSpell, SetSpellByID, SetAction, a
/// "spell:" link; orig: the builder 0x006238A0), units (SetUnit; 0x00621070) and items (SetInventoryItem,
/// SetBagItem, SetLootItem, an item action, an "item:" link; 0x006277F0). The lines' texts are the client's
/// GlobalStrings formats, filled with its own string.format.

#include "lua_helpers.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/spell.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/loot_frame.hpp"
#include "ow/ui/spell_text.hpp"

#include <glm/vec4.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::ui {

namespace {

using db::schema::Spell;
using lua::displayName, lua::frameSelf, lua::owner;
namespace uf = net::uf;

// The tooltip's colours (orig: 0x00AD2D2C..; ARGB).
constexpr glm::vec4 kGold{1.0f, 210.0f / 255.0f, 0.0f, 1.0f};                       // 0xFFFFD200: headers, descriptions
constexpr glm::vec4 kWhite{1.0f};                                                   // 0xFFFFFFFF
constexpr glm::vec4 kRed{1.0f, 32.0f / 255.0f, 32.0f / 255.0f, 1.0f};               // 0xFFFF2020: a requirement not met
constexpr glm::vec4 kGrey{128.0f / 255.0f, 128.0f / 255.0f, 128.0f / 255.0f, 1.0f}; // 0xFF808080: a rank
constexpr glm::vec4 kGreen{0.0f, 1.0f, 0.0f, 1.0f};                                 // 0xFF00FF00: Use:, Equip:

struct Line {
    // NOLINTBEGIN(readability-redundant-member-init) lets a designated initializer leave them out (clang warns)
    std::string left = {};
    std::string right = {};
    // NOLINTEND(readability-redundant-member-init)
    glm::vec4 leftColor = kWhite;
    glm::vec4 rightColor = kWhite;
    bool wrap = false;

    static Line one(std::string l, glm::vec4 col = kWhite, bool w = false) {
        return Line{.left = std::move(l), .right = {}, .leftColor = col, .rightColor = kWhite, .wrap = w};
    }
    static Line two(std::string l, std::string r, glm::vec4 lCol = kWhite, glm::vec4 rCol = kWhite) {
        return Line{.left = std::move(l), .right = std::move(r), .leftColor = lCol, .rightColor = rCol, .wrap = false};
    }
};

// A GlobalStrings value formatted with the client's string.format (the Lua one: positional %1$s, %c, ...).
std::string formatGlobal(const FrameScript& script, std::string_view key, std::span<const EventArg> args) {
    lua_State* L = script.state();
    const int top = lua_gettop(L);
    lua_getfield(L, LUA_GLOBALSINDEX, "string");
    lua_getfield(L, -1, "format");
    const std::string format = script.globalText(key);
    lua_pushlstring(L, format.data(), format.size());
    for (const auto& a : args) {
        lua::pushArg(L, a);
    }
    std::string out;
    if (lua_pcall(L, static_cast<int>(args.size()) + 1, 1, 0) == 0 && lua_isstring(L, -1) != 0) {
        out = lua_tostring(L, -1);
    }
    lua_settop(L, top);
    return out;
}
std::string formatGlobal(const FrameScript& script, std::string_view key, std::initializer_list<EventArg> args) {
    return formatGlobal(script, key, std::span<const EventArg>(args.begin(), args.size()));
}

void show(FrameScript& script, Frame& tooltip, const std::vector<Line>& lines) {
    for (const auto& line : lines) {
        script.addTooltipLine(tooltip, line.left, line.right, line.leftColor, line.rightColor, line.wrap);
    }
}

// --- spells (orig: 0x006238A0) ------------------------------------------------------------------------------

constexpr std::array<std::string_view, 7> kCostFormats{
    "MANA_COST", "RAGE_COST", "FOCUS_COST", "ENERGY_COST", "HAPPINESS_COST", "RUNE_COST", "RUNIC_POWER_COST",
};

// What an item requirement is called: ItemSubClassMask.dbc's row for exactly the class and mask, else the
// subclasses' names, joined (orig: the loops over 0x00AD3F3C and 0x00AD3F60).
std::string itemKindName(const db::Database& db, std::int32_t itemClass, std::uint32_t mask) {
    using M = db::schema::ItemSubClassMask;
    using C = db::schema::ItemSubClass;
    if (const auto masks = db.table<M>()) {
        for (const auto row : masks->get()) {
            if (row.getInt32(M::kClass) == itemClass && row.getUInt32(M::kMask) == mask) {
                return std::string(row.getLocString(M::kName));
            }
        }
    }
    std::string out;
    if (const auto subclasses = db.table<C>()) {
        for (const auto row : subclasses->get()) {
            const auto bit = row.getUInt32(C::kSubClassId);
            if (row.getInt32(C::kClassId) == itemClass && bit < 32 && (mask & (1u << bit)) != 0) {
                std::string_view name = row.getLocString(C::kVerboseName); // verbose name, else display name
                if (name.empty()) {
                    name = row.getLocString(C::kDisplayName);
                }
                out += out.empty() ? "" : ", ";
                out += name;
            }
        }
    }
    return out;
}

// The forms a spell asks for (Stances: bit n is SpellShapeshiftForm n + 1), their names joined.
std::string formNames(const db::Database& db, std::uint64_t stances) {
    std::string out;
    const auto forms = db.table<db::schema::SpellShapeshiftForm>();
    for (std::uint32_t bit = 0; bit < 64 && forms; ++bit) {
        if ((stances & (std::uint64_t{1} << bit)) == 0) {
            continue;
        }
        if (const auto row = forms->get().find(bit + 1)) {
            out += out.empty() ? "" : ", ";
            out += row->getLocString(db::schema::SpellShapeshiftForm::kName);
        }
    }
    return out;
}

std::string secondsText(const FrameScript& script, std::string_view secKey, std::string_view minKey, std::int32_t ms) {
    if (ms >= 60000) {
        return formatGlobal(script, minKey, {ms / 60000.0});
    }
    return formatGlobal(script, secKey, {ms / 1000.0});
}

// A spell's cost text (orig: part of 0x006238A0).
std::string spellCost(const FrameScript& script, const db::Database& db, const db::RecordView& row,
                      const SpellNumbers& numbers) {
    std::string cost;
    if (numbers.cost > 0) {
        const std::string_view key = numbers.powerType >= 0 && numbers.powerType < 7
                                         ? kCostFormats[static_cast<std::size_t>(numbers.powerType)]
                                         : std::string_view("HEALTH_COST");
        if (numbers.powerType != 5) {
            cost = formatGlobal(script, key, {static_cast<double>(numbers.cost)});
        }
    }
    if (numbers.powerType == 5) { // runes: blood, unholy, frost, space-separated (orig: SpellRuneCost.dbc)
        const auto runes = db.table<db::schema::SpellRuneCost>();
        if (const auto r = runes ? runes->get().find(row.getUInt32(Spell::kRuneCostId)) : std::nullopt) {
            using R = db::schema::SpellRuneCost;
            for (const auto& [offset, key] : {
                     std::pair{R::kBlood, "RUNE_COST_BLOOD"},
                     std::pair{R::kUnholy, "RUNE_COST_UNHOLY"},
                     std::pair{R::kFrost, "RUNE_COST_FROST"},
                 }) {
                if (const auto n = r->getUInt32(offset); n != 0) {
                    cost += cost.empty() ? "" : " ";
                    cost += formatGlobal(script, key, {static_cast<double>(n)});
                }
            }
        }
    }
    return cost;
}

// A spell's range text (orig: part of 0x006238A0); none for a next-swing attack or attr3's 0x40000000.
std::string spellReach(const FrameScript& script, const db::Database& db, const db::RecordView& row,
                       const SpellNumbers& numbers, const std::uint32_t attr0, const std::uint32_t attr3) {
    std::string reach;
    if ((attr0 & 0x404) == 0 && (attr3 & 0x40000000) == 0) {
        const auto ranges = db.table<db::schema::SpellRange>();
        const auto range = ranges ? ranges->get().find(row.getUInt32(Spell::kRangeIndex)) : std::nullopt;
        if (range && (range->getUInt32(db::schema::SpellRange::kFlags) & 1) != 0) {
            reach = script.globalText("MELEE_RANGE"); // orig: 0x007FF380, the range's flag 1
        } else if (numbers.maxRange >= 50000.0f) {
            reach = script.globalText("SPELL_RANGE_UNLIMITED");
        } else if (numbers.maxRange > 0.0f) {
            const auto yards = numbers.minRange > 0.0f
                                   ? std::format("{}-{}", std::lround(numbers.minRange), std::lround(numbers.maxRange))
                                   : std::format("{}", std::lround(numbers.maxRange));
            reach = formatGlobal(script, "SPELL_RANGE", {yards});
        }
    }
    return reach;
}

// Cast time and cooldown text (passive / trade-skill / Auto Attack get none).
std::pair<std::string, std::string> spellCastCooldown(const FrameScript& script, const SpellNumbers& numbers,
                                                      const std::uint32_t attr0, const std::uint32_t attr1,
                                                      const std::uint32_t attr6) {
    std::string cast;
    if (numbers.castMs >= 1) {
        cast = secondsText(script, "SPELL_CAST_TIME_SEC", "SPELL_CAST_TIME_MIN", numbers.castMs);
    } else if ((attr1 & 0x44) != 0) {
        cast = script.globalText("SPELL_CAST_CHANNELED");
    } else if ((attr0 & 0x404) != 0) {
        cast = script.globalText("SPELL_ON_NEXT_SWING");
    } else if ((attr0 & 0x2) != 0) {
        cast = script.globalText("SPELL_CAST_TIME_INSTANT"); // measured: Auto Shot, Serpent Sting
    } else {
        cast = script.globalText(numbers.powerType == 0 && numbers.cost > 0 ? "SPELL_CAST_TIME_INSTANT"
                                                                            : "SPELL_CAST_TIME_INSTANT_NO_MANA");
    }
    std::string cooldown;
    if (numbers.cooldownMs > 0 && (attr6 & 1) == 0) {
        cooldown = secondsText(script, "SPELL_RECAST_TIME_SEC", "SPELL_RECAST_TIME_MIN", numbers.cooldownMs);
    }
    return {std::move(cast), std::move(cooldown)};
}

// The player's crit chance for Auto Attack (effect 0x4E), dodge/parry/block for those passives.
void chanceLine(const FrameScript& script, const GameWorld& world, const std::uint32_t effect0, const bool passive,
                std::vector<Line>& lines) {
    const auto* me = world.objects().find(world.player());
    if (me == nullptr) {
        return;
    }
    const char* key = nullptr;
    std::uint16_t field = 0;
    if (effect0 == 0x4E) {
        key = "CHANCE_TO_CRIT";
        field = uf::PLAYER_CRIT_PERCENTAGE;
    } else if (passive && effect0 == 0x14) {
        key = "CHANCE_TO_DODGE";
        field = uf::PLAYER_DODGE_PERCENTAGE;
    } else if (passive && effect0 == 0x16) {
        key = "CHANCE_TO_PARRY";
        field = uf::PLAYER_PARRY_PERCENTAGE;
    } else if (passive && effect0 == 0x17) {
        key = "CHANCE_TO_BLOCK";
        field = uf::PLAYER_BLOCK_PERCENTAGE;
    }
    if (key != nullptr) {
        lines.push_back({.left = formatGlobal(script, key, {static_cast<double>(me->f32(field))})});
    }
}

// Item requirement, stances, crit/dodge/parry/block, "uses all", and description lines.
void spellRequirementLines(const FrameScript& script, const GameWorld& world, const db::Database& db,
                           const db::RecordView& row, const SpellNumbers& numbers, const std::uint32_t attr1,
                           const std::uint32_t effect0, const bool passive, std::vector<Line>& lines) {
    const std::int32_t itemClass = row.getInt32(Spell::kEquippedItemClass);
    const std::uint32_t itemMask = row.getUInt32(Spell::kEquippedItemSubClassMask);
    if ((row.getUInt32(Spell::kTargets) & 0x10) == 0 && itemClass >= 0 && itemMask != 0) {
        const std::string name = itemKindName(db, itemClass, itemMask);
        if (!name.empty()) {
            lines.push_back({
                .left = formatGlobal(script, "SPELL_EQUIPPED_ITEM", {name}),
                .leftColor = world.wearsItemFor(itemClass, itemMask) ? kWhite : kRed,
            });
        }
    }
    const std::uint64_t stances =
        (std::uint64_t{row.getUInt32(Spell::kStances + 4)} << 32) | row.getUInt32(Spell::kStances);
    if (stances != 0 && (row.getUInt32(Spell::kAttributesEx2) & 0x80000) == 0) {
        const std::string names = formNames(db, stances);
        const auto* me = world.objects().find(world.player());
        const std::uint8_t form = me != nullptr ? me->byte(uf::UNIT_FIELD_BYTES_2, 3) : 0;
        const bool inForm = form != 0 && (stances & (std::uint64_t{1} << (form - 1))) != 0;
        if (!names.empty()) {
            lines.push_back(
                {.left = formatGlobal(script, "SPELL_REQUIRED_FORM", {names}), .leftColor = inForm ? kWhite : kRed});
        }
    }
    chanceLine(script, world, effect0, passive, lines);
    if ((attr1 & 0x2) != 0) {
        constexpr std::array<std::string_view, 4> kUseAll{
            "SPELL_USE_ALL_MANA",
            "SPELL_USE_ALL_RAGE",
            "SPELL_USE_ALL_FOCUS",
            "SPELL_USE_ALL_ENERGY",
        };
        const auto type = numbers.powerType;
        const std::string_view key =
            type >= 0 && type < 4 ? kUseAll[static_cast<std::size_t>(type)] : std::string_view("SPELL_USE_ALL_HEALTH");
        lines.push_back({.left = script.globalText(key)});
    }
}

std::vector<Line> spellLines(const FrameScript& script, const GameWorld& world, std::uint32_t id, bool showRank) {
    const db::Database* db = world.database();
    const auto spells = db != nullptr ? db->table<Spell>() : std::unexpected(std::string{});
    const auto row = spells ? spells->get().find(id) : std::nullopt;
    if (!row) {
        return {};
    }
    std::vector<Line> lines;
    const std::uint32_t attr0 = row->getUInt32(Spell::kAttributes);
    const std::uint32_t attr1 = row->getUInt32(Spell::kAttributesEx);
    const std::uint32_t attr3 = row->getUInt32(Spell::kAttributesEx3);
    const std::uint32_t attr6 = row->getUInt32(Spell::kAttributesEx6);
    const std::uint32_t effect0 = row->getUInt32(Spell::kEffect0);
    Line header{.left = std::string(row->getLocString(Spell::kSpellName))};
    if (showRank) {
        header.right = row->getLocString(Spell::kRank);
        header.rightColor = kGrey;
    }
    lines.push_back(std::move(header));
    const auto numbers = world.spellNumbers(id).value_or(SpellNumbers{});
    const std::string cost = spellCost(script, *db, *row, numbers);
    std::string reach = spellReach(script, *db, *row, numbers, attr0, attr3);
    if (!cost.empty()) {
        lines.push_back({.left = cost, .right = std::move(reach)});
    } else if (!reach.empty()) {
        lines.push_back({.left = std::move(reach)});
    }
    // The cast time and the cooldown (none for a passive spell, a trade skill or Auto Attack).
    const bool passive = (attr0 & 0x40) != 0 || effect0 == 0x2F;
    if (!passive && effect0 != 0x4E && (attr0 & 0x20) == 0) {
        auto [cast, cooldown] = spellCastCooldown(script, numbers, attr0, attr1, attr6);
        lines.push_back({.left = cast, .right = cooldown});
    }
    spellRequirementLines(script, world, *db, *row, numbers, attr1, effect0, passive, lines);
    const std::string description =
        formatSpellText(*db, id, row->getLocString(Spell::kDescription), world.spellTextContext());
    if (!description.empty()) {
        lines.push_back({.left = description, .leftColor = kGold, .wrap = true});
    }
    return lines;
}

// Fills `tooltip` with spell `id` and shows it; OnTooltipSetSpell. False for no such spell.
bool showSpell(lua_State* L, Frame& tooltip, std::uint32_t id, bool showRank) {
    FrameScript& script = owner(L);
    const GameWorld* world = lua::worldOf(L);
    script.clearTooltip(tooltip);
    const auto lines = world != nullptr ? spellLines(script, *world, id, showRank) : std::vector<Line>{};
    if (lines.empty()) {
        script.showTooltip(tooltip);
        return false;
    }
    show(script, tooltip, lines);
    tooltip.tooltip.spellId = id;
    script.run(tooltip, "OnTooltipSetSpell");
    script.showTooltip(tooltip);
    return true;
}

// --- items (orig: 0x006277F0) -------------------------------------------------------------------------------

constexpr std::array<std::string_view, 29> kInventoryTypes{
    "",
    "INVTYPE_HEAD",
    "INVTYPE_NECK",
    "INVTYPE_SHOULDER",
    "INVTYPE_BODY",
    "INVTYPE_CHEST",
    "INVTYPE_WAIST",
    "INVTYPE_LEGS",
    "INVTYPE_FEET",
    "INVTYPE_WRIST",
    "INVTYPE_HAND",
    "INVTYPE_FINGER",
    "INVTYPE_TRINKET",
    "INVTYPE_WEAPON",
    "INVTYPE_SHIELD",
    "INVTYPE_RANGED",
    "INVTYPE_CLOAK",
    "INVTYPE_2HWEAPON",
    "INVTYPE_BAG",
    "INVTYPE_TABARD",
    "INVTYPE_ROBE",
    "INVTYPE_WEAPONMAINHAND",
    "INVTYPE_WEAPONOFFHAND",
    "INVTYPE_HOLDABLE",
    "INVTYPE_AMMO",
    "INVTYPE_THROWN",
    "INVTYPE_RANGEDRIGHT",
    "INVTYPE_QUIVER",
    "INVTYPE_RELIC",
}; // orig: 0x00AC7FD8

// The stat names by stat type (orig: 0x00AD6640); "" where the table has none.
constexpr std::array<std::string_view, 49> kStatFormats{
    "ITEM_MOD_MANA",
    "ITEM_MOD_HEALTH",
    "",
    "ITEM_MOD_AGILITY",
    "ITEM_MOD_STRENGTH",
    "ITEM_MOD_INTELLECT",
    "ITEM_MOD_SPIRIT",
    "ITEM_MOD_STAMINA",
    "",
    "",
    "",
    "",
    "ITEM_MOD_DEFENSE_SKILL_RATING",
    "ITEM_MOD_DODGE_RATING",
    "ITEM_MOD_PARRY_RATING",
    "ITEM_MOD_BLOCK_RATING",
    "ITEM_MOD_HIT_MELEE_RATING",
    "ITEM_MOD_HIT_RANGED_RATING",
    "ITEM_MOD_HIT_SPELL_RATING",
    "ITEM_MOD_CRIT_MELEE_RATING",
    "ITEM_MOD_CRIT_RANGED_RATING",
    "ITEM_MOD_CRIT_SPELL_RATING",
    "ITEM_MOD_HIT_TAKEN_MELEE_RATING",
    "ITEM_MOD_HIT_TAKEN_RANGED_RATING",
    "ITEM_MOD_HIT_TAKEN_SPELL_RATING",
    "ITEM_MOD_CRIT_TAKEN_MELEE_RATING",
    "ITEM_MOD_CRIT_TAKEN_RANGED_RATING",
    "ITEM_MOD_CRIT_TAKEN_SPELL_RATING",
    "ITEM_MOD_HASTE_MELEE_RATING",
    "ITEM_MOD_HASTE_RANGED_RATING",
    "ITEM_MOD_HASTE_SPELL_RATING",
    "ITEM_MOD_HIT_RATING",
    "ITEM_MOD_CRIT_RATING",
    "ITEM_MOD_HIT_TAKEN_RATING",
    "ITEM_MOD_CRIT_TAKEN_RATING",
    "ITEM_MOD_RESILIENCE_RATING",
    "ITEM_MOD_HASTE_RATING",
    "ITEM_MOD_EXPERTISE_RATING",
    "ITEM_MOD_ATTACK_POWER",
    "ITEM_MOD_RANGED_ATTACK_POWER",
    "",
    "ITEM_MOD_SPELL_HEALING_DONE",
    "ITEM_MOD_SPELL_DAMAGE_DONE",
    "ITEM_MOD_MANA_REGENERATION",
    "ITEM_MOD_ARMOR_PENETRATION_RATING",
    "ITEM_MOD_SPELL_POWER",
    "ITEM_MOD_HEALTH_REGEN",
    "ITEM_MOD_SPELL_PENETRATION",
    "ITEM_MOD_BLOCK_VALUE",
};

// The item qualities' colours (orig: 0x00AD2A84, the escapes GetItemQualityColor answers).
glm::vec4 qualityColor(std::uint32_t quality) {
    constexpr std::array<std::uint32_t, 8> kColors{
        0x9d9d9d, 0xffffff, 0x1eff00, 0x0070dd, 0xa335ee, 0xff8000, 0xe6cc80, 0xe6cc80,
    };
    const std::uint32_t c = kColors[std::min<std::size_t>(quality, kColors.size() - 1)];
    const auto channel = [c](int shift) { return static_cast<float>((c >> shift) & 0xFF) / 255.0f; };
    return {channel(16), channel(8), channel(0), 1.0f};
}

// The name, conjured, soulbound or binding, uniqueness, quest starter.
void itemHeaderLines(const FrameScript& script, const net::ItemStats& item, const object::Object* object,
                     std::vector<Line>& lines) {
    lines.push_back({.left = item.name, .leftColor = qualityColor(item.quality)});
    if ((item.flags & net::item_flag::Conjured) != 0) {
        lines.push_back({.left = script.globalText("ITEM_CONJURED")});
    }
    const bool bound = object != nullptr && (object->u32(uf::ITEM_FIELD_FLAGS) & net::item_flag::Soulbound) != 0;
    if (bound) {
        lines.push_back({.left = script.globalText("ITEM_SOULBOUND")});
    } else if (item.bonding >= 1 && item.bonding <= 4) {
        constexpr std::array<std::string_view, 4> kBinding{
            "ITEM_BIND_ON_PICKUP",
            "ITEM_BIND_ON_EQUIP",
            "ITEM_BIND_ON_USE",
            "ITEM_BIND_QUEST",
        };
        lines.push_back({.left = script.globalText(kBinding[item.bonding - 1])});
    }
    if (item.itemClass != 10) {
        if ((item.flags & 0x80000) != 0) {
            lines.push_back({.left = script.globalText("ITEM_UNIQUE_EQUIPPABLE")});
        } else if (item.maxCount == 1) {
            lines.push_back({.left = script.globalText("ITEM_UNIQUE")});
        } else if (item.maxCount > 1) {
            lines.push_back(
                {.left = formatGlobal(script, "ITEM_UNIQUE_MULTIPLE", {static_cast<double>(item.maxCount)})});
        }
    }
    if (item.startQuest != 0) {
        lines.push_back({.left = script.globalText("ITEM_STARTS_QUEST")});
    }
}

// The item's kind: ItemSubClass.dbc's name unless its display flag 1 hides it, never for a cloak.
std::string itemKind(const GameWorld& world, const net::ItemStats& item) {
    const db::Database* db = world.database();
    const auto subclasses = db != nullptr && item.inventoryType != 16 ? db->table<db::schema::ItemSubClass>()
                                                                      : std::unexpected(std::string{});
    if (!subclasses) {
        return {};
    }
    using C = db::schema::ItemSubClass;
    for (const auto row : subclasses->get()) {
        if (row.getUInt32(C::kClassId) == item.itemClass && row.getUInt32(C::kSubClassId) == item.subClass) {
            return (row.getUInt32(C::kDisplayFlags) & 1) == 0 ? std::string(row.getLocString(C::kDisplayName))
                                                              : std::string{};
        }
    }
    return {};
}

// Damage and speed, damage per second, armor, block.
void itemCombatLines(const FrameScript& script, const net::ItemStats& item, std::vector<Line>& lines) {
    const auto& damage = item.damage[0];
    if (damage.max > 0.0f && item.delay > 0) {
        const auto lo = std::lround(damage.min);
        const auto hi = std::lround(damage.max);
        const std::string text =
            lo == hi ? formatGlobal(script, "SINGLE_DAMAGE_TEMPLATE", {static_cast<double>(lo)})
                     : formatGlobal(script, "DAMAGE_TEMPLATE", {static_cast<double>(lo), static_cast<double>(hi)});
        lines.push_back(
            {.left = text, .right = std::format("{} {:.2f}", script.globalText("SPEED"), item.delay / 1000.0)});
        const double dps = (damage.min + damage.max) / 2.0 / (item.delay / 1000.0);
        lines.push_back({.left = formatGlobal(script, "DPS_TEMPLATE", {dps})});
    }
    if (item.armorAndResistances[0] > 0) {
        lines.push_back(
            {.left = formatGlobal(script, "ARMOR_TEMPLATE", {static_cast<double>(item.armorAndResistances[0])})});
    }
    if (item.block > 0) {
        lines.push_back({.left = formatGlobal(script, "SHIELD_BLOCK_TEMPLATE", {static_cast<double>(item.block)})});
    }
}

// The primary stats (+/-) into `lines`; the rating stats as Equip: lines into `equips`, which come after the spells.
void itemStatLines(const FrameScript& script, const net::ItemStats& item, std::vector<Line>& lines,
                   std::vector<Line>& equips) {
    for (const auto& stat : item.stats) {
        if (stat.value == 0 || stat.type >= kStatFormats.size() || kStatFormats[stat.type].empty()) {
            continue;
        }
        if (stat.type < 12) {
            const std::string sign = stat.value < 0 ? "-" : "+";
            lines.push_back({
                .left = formatGlobal(script, kStatFormats[stat.type],
                                     {std::string(sign), static_cast<double>(std::abs(stat.value))}),
                .wrap = true,
            });
        } else {
            equips.push_back({
                .left = std::format("{} {}", script.globalText("ITEM_SPELL_TRIGGER_ONEQUIP"),
                                    formatGlobal(script, kStatFormats[stat.type], {static_cast<double>(stat.value)})),
                .leftColor = kGreen,
                .wrap = true,
            });
        }
    }
}

// Durability and the level the item needs (red when we are below it).
void itemRequirementLines(const FrameScript& script, const GameWorld& world, const net::ItemStats& item,
                          const object::Object* object, std::vector<Line>& lines) {
    if (item.maxDurability > 0) {
        const std::uint32_t now = object != nullptr ? object->u32(uf::ITEM_FIELD_DURABILITY) : item.maxDurability;
        const std::array<EventArg, 2> args{static_cast<double>(now), static_cast<double>(item.maxDurability)};
        lines.push_back({.left = formatGlobal(script, "DURABILITY_TEMPLATE", std::span<const EventArg>(args))});
    }
    if (item.requiredLevel > 1) {
        const auto* me = world.objects().find(world.player());
        const bool met = me != nullptr && me->u32(uf::UNIT_FIELD_LEVEL) >= item.requiredLevel;
        lines.push_back({
            .left = formatGlobal(script, "ITEM_MIN_LEVEL", {static_cast<double>(item.requiredLevel)}),
            .leftColor = met ? kWhite : kRed,
        });
    }
}

// The spells: trigger 0 Use:, 1 Equip:, 2 Chance on hit:, their descriptions.
void itemSpellLines(const FrameScript& script, const GameWorld& world, const net::ItemStats& item,
                    std::vector<Line>& lines) {
    const db::Database* db = world.database();
    const auto spells = db != nullptr ? db->table<Spell>() : std::unexpected(std::string{});
    if (!spells) {
        return;
    }
    constexpr std::array<std::string_view, 3> kTriggers{
        "ITEM_SPELL_TRIGGER_ONUSE",
        "ITEM_SPELL_TRIGGER_ONEQUIP",
        "ITEM_SPELL_TRIGGER_ONPROC",
    };
    for (const auto& s : item.spells) {
        const auto row = s.id != 0 ? spells->get().find(s.id) : std::nullopt;
        if (!row || s.trigger > 2) {
            continue;
        }
        const std::string text =
            formatSpellText(*db, s.id, row->getLocString(Spell::kDescription), world.spellTextContext());
        if (!text.empty()) {
            lines.push_back({
                .left = std::format("{} {}", script.globalText(kTriggers[s.trigger]), text),
                .leftColor = kGreen,
                .wrap = true,
            });
        }
    }
}

// The item's lines (orig: 0x006277F0, its usual path): name, binding, uniqueness, slot and kind, damage and speed,
// damage per second, armor, block, stats, durability, the level it needs, its spells' Use:/Equip:/Chance on hit:,
// the rating stats as Equip: lines, its flavour text. `object` is the item itself when there is one (soulbound,
// durability). Not done yet: sockets, sets, random enchants, class/race/skill/reputation requirements, charges,
// cooldowns left, "Item Level", and the red of a requirement not met.
std::vector<Line> itemLines(const FrameScript& script, const GameWorld& world, const net::ItemStats& item,
                            const object::Object* object) {
    std::vector<Line> lines;
    itemHeaderLines(script, item, object, lines);
    // The slot and, on the right, the kind.
    const std::string slot = item.inventoryType < kInventoryTypes.size() && item.inventoryType != 0
                                 ? script.globalText(kInventoryTypes[item.inventoryType])
                                 : std::string{};
    std::string kind = itemKind(world, item);
    if (!slot.empty() || !kind.empty()) {
        lines.push_back(slot.empty() ? Line{.left = std::move(kind)} : Line{.left = slot, .right = std::move(kind)});
    }
    itemCombatLines(script, item, lines);
    std::vector<Line> equips;
    itemStatLines(script, item, lines, equips);
    itemRequirementLines(script, world, item, object, lines);
    itemSpellLines(script, world, item, lines);
    lines.insert(lines.end(), equips.begin(), equips.end());
    if (!item.description.empty()) {
        lines.push_back({.left = std::format("\"{}\"", item.description), .leftColor = kGold, .wrap = true});
    }
    return lines;
}

// Fills `tooltip` with the item and shows it: OnTooltipSetItem, and OnTooltipAddMoney(sell price) for one that
// sells (FrameXML adds the " " line and the money). False while the item is not cached.
bool showItem(lua_State* L, Frame& tooltip, std::uint32_t entry, const object::Object* object) {
    FrameScript& script = owner(L);
    const GameWorld* world = lua::worldOf(L);
    script.clearTooltip(tooltip);
    const net::ItemStats* item = world != nullptr && entry != 0 ? world->item(entry) : nullptr;
    if (item == nullptr || !item->found) {
        script.showTooltip(tooltip);
        return false;
    }
    show(script, tooltip, itemLines(script, *world, *item, object));
    auto& tip = tooltip.tooltip;
    tip.itemName = item->name;
    const auto* me = world->objects().find(world->player());
    tip.itemLink = itemLink(*item, entry, 0, 0, 0, me != nullptr ? me->u32(uf::UNIT_FIELD_LEVEL) : 0);
    if (item->sellPrice > 0) {
        lua_pushnumber(L, item->sellPrice);
        lua_pushnil(L);
        script.run(tooltip, "OnTooltipAddMoney", 2);
    }
    script.run(tooltip, "OnTooltipSetItem");
    script.showTooltip(tooltip);
    return true;
}

// --- units (orig: 0x00621070) -------------------------------------------------------------------------------

// The level text: "??" for a hostile creature ten or more levels above us.
std::string unitLevelText(const GameWorld& world, const object::Object& unit, bool player) {
    const auto level = unit.u32(uf::UNIT_FIELD_LEVEL);
    const auto* me = world.objects().find(world.player());
    if (!player && me != nullptr && world.canAttack(*me, unit) && world.reaction(unit, *me) < 2 &&
        level >= me->u32(uf::UNIT_FIELD_LEVEL) + 10) {
        return "??";
    }
    return std::format("{}", level);
}

// What the level line names: a player's race and class, or a creature's type as the class; "Player" or the
// creature's rank as the type.
struct UnitKind {
    std::string race;
    std::string cls;
    std::string type;
};

UnitKind playerKind(const FrameScript& script, const object::Object& unit) {
    UnitKind kind;
    const auto raceId = unit.byte(uf::UNIT_FIELD_BYTES_0, 0);
    const auto classId = unit.byte(uf::UNIT_FIELD_BYTES_0, 1);
    const bool female = unit.byte(uf::UNIT_FIELD_BYTES_0, 2) == 1;
    for (const auto& r : script.environment().races) {
        if (std::cmp_equal(r.id, raceId)) {
            kind.race = female && !r.female.empty() ? r.female : r.name;
        }
    }
    for (const auto& c : script.environment().classes) {
        if (std::cmp_equal(c.id, classId)) {
            kind.cls = female && !c.female.empty() ? c.female : c.name;
        }
    }
    kind.type = script.globalText("PLAYER");
    return kind;
}

UnitKind creatureKind(const FrameScript& script, const GameWorld& world, const net::CreatureName& creature) {
    UnitKind kind;
    const db::Database* db = world.database();
    const auto types =
        db != nullptr && creature.type != 10 ? db->table<db::schema::CreatureType>() : std::unexpected(std::string{});
    if (const auto row = types ? types->get().find(creature.type) : std::nullopt) {
        kind.cls = row->getLocString(db::schema::CreatureType::kName);
    }
    if ((creature.typeFlags & 4) != 0) {
        kind.type = script.globalText("BOSS");
    } else if (creature.rank == 1 || creature.rank == 2) {
        kind.type = script.globalText("ELITE");
    }
    return kind;
}

// The TOOLTIP_UNIT_LEVEL format for what the kind has.
std::string unitLevelLine(const FrameScript& script, const std::string& level, const UnitKind& k) {
    if (!k.race.empty() && !k.type.empty()) {
        return formatGlobal(script, "TOOLTIP_UNIT_LEVEL_RACE_CLASS_TYPE", {level, k.race, k.cls, k.type});
    }
    if (!k.race.empty()) {
        return formatGlobal(script, "TOOLTIP_UNIT_LEVEL_RACE_CLASS", {level, k.race, k.cls});
    }
    if (!k.cls.empty() && !k.type.empty()) {
        return formatGlobal(script, "TOOLTIP_UNIT_LEVEL_CLASS_TYPE", {level, k.cls, k.type});
    }
    if (!k.cls.empty()) {
        return formatGlobal(script, "TOOLTIP_UNIT_LEVEL_CLASS", {level, k.cls});
    }
    if (!k.type.empty()) {
        return formatGlobal(script, "TOOLTIP_UNIT_LEVEL_TYPE", {level, k.type});
    }
    return formatGlobal(script, "TOOLTIP_UNIT_LEVEL", {level});
}

// The unit's lines: its name; a creature's subname; "Level %s %s %s (%s)" from the TOOLTIP_UNIT_LEVEL formats with
// the level ("??" for a hostile one ten or more above us), a player's race and class or a creature's type, and
// "Player" or the creature's rank; PvP when flagged; a corpse's looters. Not done yet: guild, title, realm, faction
// standing in colourblind mode, corpse, quest objectives (before the looters), threat; creature lines are from the
// decompile only (not compared with the original yet).
std::vector<Line> unitLines(const FrameScript& script, const GameWorld& world, const object::Object& unit) {
    std::vector<Line> lines;
    lines.push_back({.left = std::string(world.name(unit)), .leftColor = kGold});
    const bool player = unit.type() == net::ObjectTypeId::Player;
    const net::CreatureName* creature = player ? nullptr : world.creature(unit);
    if (creature != nullptr && !creature->subName.empty()) {
        lines.push_back({.left = std::format("<{}>", creature->subName)});
    }
    UnitKind kind;
    if (player) {
        kind = playerKind(script, unit);
    } else if (creature != nullptr) {
        kind = creatureKind(script, world, *creature);
    }
    lines.push_back({.left = unitLevelLine(script, unitLevelText(world, unit, player), kind)});
    if (player && (unit.u32(uf::PLAYER_FLAGS) & net::player_flag::PvP) != 0) {
        lines.push_back({.left = script.globalText("PVP_ENABLED")});
    }
    // A dead unit's looters from SMSG_LOOT_LIST (unit +0xC40, +0xC48): "Master Looter: name", "Looter: name", each
    // once the name cache has the name. The client builds the tooltip again when the name arrives (the callback
    // 0x0061DDD0); here the line shows from the next SetUnit.
    if (const auto looters = object::isDead(unit) ? world.lootList(unit.guid()) : std::nullopt) {
        for (const auto& [key, guid] :
             {std::pair{"MASTER_LOOTER", looters->masterLooter}, std::pair{"LOOTER", looters->looter}}) {
            const std::string_view name = guid != 0 ? world.playerName(guid) : std::string_view{};
            if (!name.empty()) {
                lines.push_back({.left = std::format("{}: {}", script.globalText(key), name)});
            }
        }
    }
    return lines;
}

// --- the Lua methods ----------------------------------------------------------------------------------------

std::uint32_t numberAt(lua_State* L, int index) {
    return lua_isnumber(L, index) != 0 ? static_cast<std::uint32_t>(std::lround(lua_tonumber(L, index))) : 0;
}

// SetSpell(index, "bookType") (orig: 0x006259E0): the book's spell, its rank shown.
int setSpell(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    const GameWorld* world = lua::worldOf(L);
    const SpellBook* book = world != nullptr ? world->spellBook() : nullptr;
    const int index = static_cast<int>(numberAt(L, 2)) - 1;
    const bool pet = lua_isstring(L, 3) != 0 && core::iequals(lua_tostring(L, 3), "pet");
    std::uint32_t id = 0;
    if (!pet && book != nullptr && index >= 0 && static_cast<std::size_t>(index) < book->spells.size()) {
        id = book->spells[static_cast<std::size_t>(index)];
    }
    lua::pushFlag(L, id != 0 && showSpell(L, tooltip, id, true));
    return 1;
}
// SetSpellByID(id) (orig: 0x00625B90).
int setSpellById(lua_State* L) {
    showSpell(L, frameSelf(L), numberAt(L, 2), true);
    return 0;
}
// SetAction(slot) (orig: 0x00631000): a spell slot's spell with its rank, an item slot's item.
int setAction(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    const GameWorld* world = lua::worldOf(L);
    const std::uint32_t slot = numberAt(L, 2);
    const std::uint32_t value =
        world != nullptr && slot >= 1 && slot <= net::kActionButtons ? world->action(slot - 1) : 0;
    bool shown = false;
    if (value != 0 && net::isSpellAction(value)) {
        shown = showSpell(L, tooltip, net::actionId(value), true);
    } else if (net::isItemAction(value)) {
        shown = showItem(L, tooltip, net::actionId(value), nullptr);
    } else {
        owner(L).clearTooltip(tooltip);
        owner(L).showTooltip(tooltip);
    }
    lua::pushFlag(L, shown);
    return 1;
}
// SetHyperlink("spell:ID" or "item:ID:...") (orig: 0x0062DAE0): a spell without its rank, an item from the cache.
int setHyperlink(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: {}:SetHyperlink("link"))", displayName(tooltip));
    }
    std::string_view link = lua_tostring(L, 2);
    if (const auto at = link.find("|H"); at != std::string_view::npos) {
        link = link.substr(at + 2);
    }
    const auto colon = link.find(':');
    const std::string_view kind = link.substr(0, colon);
    std::uint32_t id = 0;
    if (colon != std::string_view::npos) {
        const auto rest = link.substr(colon + 1);
        if (std::from_chars(std::to_address(rest.begin()), std::to_address(rest.end()), id).ec != std::errc{}) {
            id = 0;
        }
    }
    if (core::iequals(kind, "spell") || core::iequals(kind, "enchant")) {
        showSpell(L, tooltip, id, false);
    } else if (core::iequals(kind, "item")) {
        showItem(L, tooltip, id, nullptr);
    } else {
        owner(L).clearTooltip(tooltip);
        owner(L).showTooltip(tooltip);
    }
    return 0;
}
// SetInventoryItem("unit", slot) (orig: 0x0062E050): the player's worn item; answers whether it has one, then the
// cooldown's start, duration and enable (not followed yet: 0, 0, 1).
int setInventoryItem(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    const GameWorld* world = lua::worldOf(L);
    const std::uint32_t slot = numberAt(L, 3);
    const object::Object* object = nullptr;
    if (world != nullptr && lua_isstring(L, 2) != 0 && core::iequals(lua_tostring(L, 2), "player") && slot >= 1 &&
        slot <= 150) {
        object = itemAt(*world, ItemPlace{.bag = 255, .slot = static_cast<std::uint8_t>(slot - 1)});
    }
    const bool shown = object != nullptr && showItem(L, tooltip, object->u32(uf::OBJECT_FIELD_ENTRY), object);
    if (!shown) {
        owner(L).clearTooltip(tooltip);
        owner(L).showTooltip(tooltip);
    }
    lua::pushFlag(L, shown);
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 1);
    return 4;
}
// SetBagItem(bag, slot) (orig: 0x0062F420): the container's item; then its cooldown's start, duration and enable
// (not followed yet: 0, 0, 1).
int setBagItem(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    const GameWorld* world = lua::worldOf(L);
    const object::Object* object = nullptr;
    if (world != nullptr && lua_isnumber(L, 2) != 0 && lua_isnumber(L, 3) != 0) {
        const auto place = containerPlace(*world, static_cast<int>(std::lround(lua_tonumber(L, 2))),
                                          static_cast<int>(std::lround(lua_tonumber(L, 3))) - 1);
        object = place ? itemAt(*world, *place) : nullptr;
    }
    const bool shown = object != nullptr && showItem(L, tooltip, object->u32(uf::OBJECT_FIELD_ENTRY), object);
    if (!shown) {
        owner(L).clearTooltip(tooltip);
        owner(L).showTooltip(tooltip);
    }
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 1);
    return 3;
}
// SetLootItem(slot) (orig: 0x0062E520): the loot window's row (LootFrame's numbering).
int setLootItem(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    bool money = false;
    const LootFrame::Row* row = owner(L).environment().loot.row(static_cast<int>(numberAt(L, 2)) - 1, &money);
    const std::uint32_t entry = row != nullptr && !money ? row->itemId : 0;
    if (entry == 0 || !showItem(L, tooltip, entry, nullptr)) {
        owner(L).clearTooltip(tooltip);
        owner(L).showTooltip(tooltip);
    }
    return 0;
}
// SetUnit("unit"[, hideStatus]) (orig: 0x00625E10 -> 0x00621070): the unit's lines, OnTooltipSetUnit, Show.
int setUnit(lua_State* L) {
    Frame& tooltip = frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: {}:SetUnit("unit"[, hideStatus]))", displayName(tooltip));
    }
    FrameScript& script = owner(L);
    const GameWorld* world = lua::worldOf(L);
    const auto token = world != nullptr ? resolveUnit(*world, lua_tostring(L, 2)) : UnitToken{};
    const object::Object* unit = token.valid && token.guid != kNoUnit ? world->objects().find(token.guid) : nullptr;
    script.clearTooltip(tooltip);
    if (unit == nullptr) {
        script.showTooltip(tooltip);
        lua_pushnil(L);
        return 1;
    }
    show(script, tooltip, unitLines(script, *world, *unit));
    tooltip.tooltip.unit = unit->guid();
    tooltip.tooltip.unitToken = lua_tostring(L, 2);
    script.run(tooltip, "OnTooltipSetUnit");
    script.showTooltip(tooltip);
    lua_pushnumber(L, 1);
    return 1;
}
// GetUnit() (orig: 0x0061DAD0): the unit's name and the token it was set with; nothing for none.
int getUnit(lua_State* L) {
    const auto& tip = frameSelf(L).tooltip;
    const GameWorld* world = lua::worldOf(L);
    const object::Object* unit = world != nullptr && tip.unit != 0 ? world->objects().find(tip.unit) : nullptr;
    if (unit == nullptr) {
        return 0;
    }
    const std::string name(world->name(*unit));
    lua_pushstring(L, name.c_str());
    lua_pushstring(L, tip.unitToken.c_str());
    return 2;
}
// IsUnit("unit") (orig: 0x0061DA20): 1 when the tooltip shows that unit.
int isUnit(lua_State* L) {
    const auto& tip = frameSelf(L).tooltip;
    const GameWorld* world = lua::worldOf(L);
    const auto token =
        world != nullptr && lua_isstring(L, 2) != 0 ? resolveUnit(*world, lua_tostring(L, 2)) : UnitToken{};
    lua::pushFlag(L, tip.unit != 0 && token.valid && token.guid == tip.unit);
    return 1;
}
// GetSpell() (orig: 0x0061F0F0): name, rank, id of the spell shown; nothing for none.
int getSpell(lua_State* L) {
    const auto& tip = frameSelf(L).tooltip;
    const GameWorld* world = lua::worldOf(L);
    const db::Database* db = world != nullptr ? world->database() : nullptr;
    const auto spells = db != nullptr ? db->table<Spell>() : std::unexpected(std::string{});
    const auto row = spells && tip.spellId != 0 ? spells->get().find(tip.spellId) : std::nullopt;
    if (!row) {
        return 0;
    }
    const std::string name(row->getLocString(Spell::kSpellName));
    const std::string rank(row->getLocString(Spell::kRank));
    lua_pushstring(L, name.c_str());
    lua_pushstring(L, rank.c_str());
    lua_pushnumber(L, tip.spellId);
    return 3;
}

constexpr auto kTooltipContentMethods = std::to_array<luaL_Reg>({
    {.name = "SetSpell", .func = setSpell},
    {.name = "SetSpellByID", .func = setSpellById},
    {.name = "SetAction", .func = setAction},
    {.name = "SetHyperlink", .func = setHyperlink},
    {.name = "SetInventoryItem", .func = setInventoryItem},
    {.name = "SetBagItem", .func = setBagItem},
    {.name = "SetLootItem", .func = setLootItem},
    {.name = "SetUnit", .func = setUnit},
    {.name = "GetUnit", .func = getUnit},
    {.name = "IsUnit", .func = isUnit},
    {.name = "GetSpell", .func = getSpell},
});

} // namespace

namespace lua {
std::span<const luaL_Reg> tooltipContentMethods() { return kTooltipContentMethods; }
} // namespace lua

} // namespace ow::ui
