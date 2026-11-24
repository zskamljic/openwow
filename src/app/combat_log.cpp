/// @file combat_log.cpp
/// Turns log packets into combat-log entries (T-0363; docs/re/combat-log.md).

#include "ow/app/combat_log.hpp"

#include "ow/app/spellbook.hpp"
#include "ow/app/targeting.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/query.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/game_world.hpp"

#include <algorithm>
#include <limits>
#include <string>
#include <string_view>

namespace ow::app {

namespace {

// FrameXML Interface/FrameXML/Constants.lua; the same bits 0x0074DCB0 writes.
constexpr std::uint32_t kAffiliationMine = 0x00000001, kAffiliationParty = 0x00000002,
                        kAffiliationOutsider = 0x00000008;
constexpr int kNeutralReactionValue = 3; // GameWorld::reaction is 0..7; Lua's UnitReaction adds one
constexpr std::uint32_t kReactionFriendlyFlag = 0x00000010, kReactionNeutralFlag = 0x00000020,
                        kReactionHostileFlag = 0x00000040;
constexpr std::uint32_t kControlPlayer = 0x00000100, kControlNpc = 0x00000200;
constexpr std::uint32_t kTypePlayer = 0x00000400, kTypeNpc = 0x00000800, kTypePet = 0x00001000,
                        kTypeObject = 0x00004000;
constexpr std::uint32_t kTarget = 0x00010000, kFocus = 0x00020000, kNone = 0x80000000;

std::uint32_t affiliation(const ui::GameWorld& world, std::uint64_t guid) {
    if (guid == world.player()) {
        return kAffiliationMine;
    }
    for (const auto& member : world.partyMembers()) {
        if (member.guid == guid) {
            return kAffiliationParty;
        }
    }
    return kAffiliationOutsider;
}

std::uint32_t reaction(const ui::GameWorld& world, std::uint64_t guid, bool player) {
    const auto* self = world.objects().find(world.player());
    const auto* other = world.objects().find(guid);
    if (self != nullptr && other != nullptr) {
        const int value = world.reaction(*other, *self);
        if (value > kNeutralReactionValue) {
            return kReactionFriendlyFlag;
        }
        return value == kNeutralReactionValue ? kReactionNeutralFlag : kReactionHostileFlag;
    }
    // The client leaves the reaction bits clear when it cannot find the unit; a player guid still gets the
    // friendly bit (0x0074DCB0 calls CGUnit_C::UnitReaction only for a known object).
    return player ? kReactionFriendlyFlag : 0;
}

std::string nameFor(const ui::GameWorld& world, std::uint64_t guid) {
    if (guid == 0) {
        return {}; // nil in the Lua payload; 0x0074E290 pushes no name
    }
    const auto* object = world.objects().find(guid);
    const std::string_view name = object != nullptr ? world.name(*object) : world.playerName(guid);
    // 0x0074FD40's fallback for a guid whose name it cannot resolve.
    return name.empty() ? "UNKNOWNOBJECT" : std::string(name);
}

std::string enchantName(const ui::GameWorld& world, std::uint32_t id) {
    const auto* db = world.database();
    if (db == nullptr) {
        return {};
    }
    auto table = db->table<db::schema::SpellItemEnchantment>();
    if (!table) {
        return {};
    }
    const auto row = table->get().find(id);
    if (!row) {
        return {};
    }
    // SpellItemEnchantment.dbc column 14, byte offset 56: the localised enchant name (0x00751050's +0x38).
    return std::string(row->getLocString(db::schema::SpellItemEnchantment::kName));
}

std::string itemName(const ui::GameWorld& world, std::uint32_t entry) {
    const auto* stats = world.cachedItem(entry);
    return stats != nullptr && stats->found && !stats->name.empty() ? stats->name : "UNKNOWNOBJECT";
}

} // namespace

bool acceptsEnchantmentLog(const ui::GameWorld& world, std::uint32_t spell) {
    const auto* db = world.database();
    if (db == nullptr) {
        return false;
    }
    auto table = db->table<db::schema::SpellItemEnchantment>();
    if (!table) {
        return false;
    }
    const auto row = table->get().find(spell);
    return row.has_value() && (row->getUInt8(db::schema::SpellItemEnchantment::kGateByte) & 2U) == 0;
}

std::uint32_t combatLogFlags(const ui::GameWorld& world, std::uint64_t guid) {
    if (guid == 0 || guid == std::numeric_limits<std::uint64_t>::max()) {
        return kNone;
    }
    const auto high = static_cast<std::uint32_t>(guid >> 32);
    const std::uint32_t kind = high & 0xF0F00000U;
    const bool player = high == 0;
    const bool pet = kind == 0xF0400000U;
    const bool npc = kind == 0xF0300000U || kind == 0xF0500000U;
    std::uint32_t flags = player ? kControlPlayer | kTypePlayer : kControlNpc;
    if (npc) {
        flags |= kTypeNpc;
    } else if (pet) {
        flags |= kTypePet;
    } else if (!player) {
        flags |= kTypeObject;
    }
    flags |= affiliation(world, guid);
    flags |= reaction(world, guid, player);
    if (guid == world.target()) {
        flags |= kTarget;
    }
    if (guid == world.focus()) {
        flags |= kFocus;
    }
    return flags;
}

bool hiddenFromCombatLog(const SpellInfo& spell) {
    constexpr std::uint32_t kAttr0Hidden = 0x180;
    constexpr std::uint32_t kEffectLearnSpell = 36;
    constexpr std::uint32_t kAttr4HiddenInLog = 0x1;
    return (spell.attributes[0] & kAttr0Hidden) != 0 || spell.name.empty() ||
           std::ranges::contains(spell.effect, kEffectLearnSpell) || (spell.attributes[4] & kAttr4HiddenInLog) != 0;
}

bool hasCastTime(const SpellInfo& spell) {
    constexpr std::uint32_t kAttr0Infinite = 0x2;
    return spell.castTime > 0 || (spell.attributes[0] & kAttr0Infinite) != 0;
}

ui::CombatLogEntry spellCastEntry(const ui::GameWorld& world, std::uint8_t type, const SpellInfo& spell,
                                  std::uint64_t caster, std::uint64_t target, std::optional<std::string_view> failText,
                                  double timestamp) {
    constexpr std::uint32_t kAttr4NoSource = 0x2000;
    const std::uint64_t source = (spell.attributes[4] & kAttr4NoSource) == 0 ? caster : 0;
    const std::string sourceName = nameFor(world, source);
    const std::string destName = nameFor(world, target);
    ui::CombatLogEntry entry;
    entry.event = ui::combatLogEventName(type);
    entry.type = type;
    entry.sourceGuid = source;
    entry.destGuid = target;
    entry.sourceFlags = combatLogFlags(world, source);
    entry.destFlags = combatLogFlags(world, target);
    entry.spellId = spell.id;
    entry.args.reserve(12);
    entry.args.emplace_back(timestamp);
    entry.args.emplace_back(entry.event);
    entry.args.emplace_back(ui::combatLogGuid(source));
    entry.args.emplace_back(sourceName.empty() ? ui::kEventNil : ui::EventArg(sourceName));
    entry.args.emplace_back(static_cast<double>(static_cast<std::int32_t>(entry.sourceFlags)));
    entry.args.emplace_back(ui::combatLogGuid(target));
    entry.args.emplace_back(destName.empty() ? ui::kEventNil : ui::EventArg(destName));
    entry.args.emplace_back(static_cast<double>(static_cast<std::int32_t>(entry.destFlags)));
    entry.args.emplace_back(static_cast<double>(spell.id));
    entry.args.emplace_back(spell.name);
    entry.args.emplace_back(static_cast<double>(spell.schoolMask));
    if (failText) {
        entry.args.emplace_back(std::string(*failText)); // 0x0074D1E0: flag 0x2, the text at +0x58
    }
    return entry;
}

ui::CombatLogEntry enchantmentLogEntry(const ui::GameWorld& world, const ui::EnchantmentLogView& log,
                                       double timestamp) {
    const bool applied = log.caster != 0;
    const auto type = applied ? ui::kEnchantApplied : ui::kEnchantRemoved;
    const auto source = log.caster;
    const auto dest = log.target;
    const std::string sourceName = nameFor(world, source);
    const std::string destName = nameFor(world, dest);
    // A removal has no caster: its flags are COMBATLOG_OBJECT_NONE (combatLogFlags of 0), as the original shows.
    const std::uint32_t sourceFlags = combatLogFlags(world, source);
    const std::uint32_t destFlags = combatLogFlags(world, dest);

    ui::CombatLogEntry entry;
    entry.event = ui::combatLogEventName(type);
    entry.type = type;
    entry.sourceGuid = source;
    entry.destGuid = dest;
    entry.sourceFlags = sourceFlags;
    entry.destFlags = destFlags;
    entry.args.reserve(11);
    entry.args.emplace_back(timestamp);
    entry.args.emplace_back(entry.event);
    entry.args.emplace_back(ui::combatLogGuid(source));
    entry.args.emplace_back(sourceName.empty() ? ui::kEventNil : ui::EventArg(sourceName));
    // 0x0074E290 pushes the flags as a signed int (0x0084E2D0): COMBATLOG_OBJECT_NONE is -2147483648.
    entry.args.emplace_back(static_cast<double>(static_cast<std::int32_t>(sourceFlags)));
    entry.args.emplace_back(ui::combatLogGuid(dest));
    entry.args.emplace_back(destName.empty() ? ui::kEventNil : ui::EventArg(destName));
    entry.args.emplace_back(static_cast<double>(static_cast<std::int32_t>(destFlags)));
    // 0x0074E290 pushes flag 0x1000 (the enchant name) before 0x200 (item id, item name).
    entry.args.emplace_back(enchantName(world, log.enchantSpell));
    entry.args.emplace_back(static_cast<double>(log.itemEntry));
    entry.args.emplace_back(itemName(world, log.itemEntry));
    return entry;
}

} // namespace ow::app
