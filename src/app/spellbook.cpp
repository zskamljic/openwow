#include "ow/app/spellbook.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/spell.hpp"
#include "ow/vfs/filesystem.hpp"

#include <algorithm>
#include <format>

namespace ow::app {

namespace {

namespace schema = db::schema;

constexpr std::uint32_t kAttrPassive = 0x40; // SPELL_ATTR0_PASSIVE: never on a bar, never cast
constexpr std::uint32_t kEffectAttack = 78;  // SPELL_EFFECT_ATTACK

SpellTarget targetOf(std::uint32_t implicitTarget) {
    switch (implicitTarget) {
    case 6: return SpellTarget::Enemy;
    case 21:
    case 57:
    case 61: return SpellTarget::Friend;
    case 25: return SpellTarget::Any;
    default: return SpellTarget::None;
    }
}

// One Lua 5.1 escape after the backslash at `line[i]` (llex.c's read_string): the named ones, `\ddd`
// in decimal (up to three digits; GlobalStrings writes `|` as `\124`), and any other character as
// itself. Advances `i` to the escape's last character.
char unescape(std::string_view line, std::size_t& i) {
    const char e = line[++i];
    switch (e) {
    case 'a': return '\a';
    case 'b': return '\b';
    case 'f': return '\f';
    case 'n': return '\n';
    case 'r': return '\r';
    case 't': return '\t';
    case 'v': return '\v';
    default: break;
    }
    if (e < '0' || e > '9') return e;
    int value = e - '0';
    for (int digits = 1; digits < 3 && i + 1 < line.size() && line[i + 1] >= '0' && line[i + 1] <= '9'; ++digits)
        value = value * 10 + (line[++i] - '0');
    return static_cast<char>(value); // Lua refuses > 255 ("escape sequence too large"); the file has none
}

} // namespace

std::unordered_map<std::string, std::string> parseGlobalStrings(std::string_view lua) {
    std::unordered_map<std::string, std::string> out;
    std::size_t pos = 0;
    while (pos < lua.size()) {
        auto end = lua.find('\n', pos);
        if (end == std::string_view::npos) end = lua.size();
        const auto line = lua.substr(pos, end - pos);
        pos = end + 1;
        const auto eq = line.find(" = \"");
        if (eq == std::string_view::npos || eq == 0) continue;
        const auto key = line.substr(0, eq);
        if (key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") !=
            std::string_view::npos)
            continue;
        std::string text;
        bool closed = false;
        for (std::size_t i = eq + 4; i < line.size(); ++i) {
            const char c = line[i];
            if (c == '\\' && i + 1 < line.size()) {
                text += unescape(line, i);
            } else if (c == '"') {
                closed = true;
                break;
            } else {
                text += c;
            }
        }
        if (closed) out.insert_or_assign(std::string(key), std::move(text));
    }
    return out;
}

Spellbook::Spellbook(const db::Database& db, const vfs::FileSystem& fs) : m_db(db) {
    if (const auto lua = fs.read("Interface\\FrameXML\\GlobalStrings.lua")) {
        m_strings = parseGlobalStrings(core::asChars(*lua));
    }
    log::debug("spellbook: {} global strings", m_strings.size());
}

Spellbook::~Spellbook() = default;

const SpellInfo* Spellbook::find(std::uint32_t id) const {
    if (const auto it = m_spells.find(id); it != m_spells.end()) return it->second ? &*it->second : nullptr;
    auto& slot = m_spells[id];
    const auto spells = m_db.table<schema::Spell>();
    if (!spells) return nullptr;
    const auto row = spells->get().find(id);
    if (!row) return nullptr;

    using S = schema::Spell;
    SpellInfo info;
    info.id = id;
    info.name = row->getLocString(S::kSpellName);
    info.rank = row->getLocString(S::kRank);
    info.recovery = row->getUInt32(S::kRecoveryTime);
    info.categoryRecovery = row->getUInt32(S::kCategoryRecoveryTime);
    info.category = row->getUInt32(S::kCategory);
    if (const auto categories = m_db.table<schema::SpellCategory>()) {
        if (const auto c = categories->get().find(info.category)) {
            info.categoryFlags = c->getUInt32(schema::SpellCategory::kFlags);
        }
    }
    info.gcdCategory = row->getUInt32(S::kStartRecoveryCategory);
    info.gcd = row->getUInt32(S::kStartRecoveryTime);
    info.schoolMask = row->getUInt32(S::kSchoolMask);
    info.visual = row->getUInt32(S::kSpellVisual0);
    info.passive = (row->getUInt32(S::kAttributes) & kAttrPassive) != 0;
    info.attack = row->getUInt32(S::kEffect0) == kEffectAttack;
    for (std::uint32_t a = 0; a < info.attributes.size(); ++a)
        info.attributes[a] = row->getUInt32(S::kAttributes + a * 4);
    const auto u64 = [&](std::uint32_t offset) {
        return row->getUInt32(offset) | (std::uint64_t{row->getUInt32(offset + 4)} << 32);
    };
    info.stances = u64(S::kStances);
    info.stancesNot = u64(S::kStancesNot);
    info.targets = row->getUInt32(S::kTargets);
    for (std::size_t i = 0; i < info.totems.size(); ++i)
        info.totems[i] = row->getUInt32(S::kTotem0 + 4 * static_cast<std::uint32_t>(i));
    for (std::size_t i = 0; i < info.reagents.size(); ++i) {
        info.reagents[i] = row->getUInt32(S::kReagent0 + 4 * static_cast<std::uint32_t>(i));
        info.reagentCounts[i] = row->getUInt32(S::kReagentCount0 + 4 * static_cast<std::uint32_t>(i));
    }
    for (std::size_t i = 0; i < info.toolCategories.size(); ++i) {
        const auto category = row->getUInt32(S::kTotemCategory0 + 4 * static_cast<std::uint32_t>(i));
        info.toolCategories[i] = toolCategory(category).value_or(ToolCategory{.id = category});
    }
    info.equippedItemClass = static_cast<std::int32_t>(row->getUInt32(S::kEquippedItemClass));
    info.equippedItemSubClassMask = row->getUInt32(S::kEquippedItemSubClassMask);
    info.spellFamily = row->getUInt32(S::kSpellFamilyName);
    for (std::size_t i = 0; i < info.spellFamilyFlags.size(); ++i)
        info.spellFamilyFlags[i] = row->getUInt32(S::kSpellFamilyFlags0 + 4 * static_cast<std::uint32_t>(i));
    info.targetCreatureType = row->getUInt32(S::kTargetCreatureType);
    info.casterAuraState = row->getUInt32(S::kCasterAuraState);
    info.targetAuraState = row->getUInt32(S::kTargetAuraState);
    info.casterAuraStateNot = row->getUInt32(S::kCasterAuraStateNot);
    info.targetAuraStateNot = row->getUInt32(S::kTargetAuraStateNot);
    info.casterAuraSpell = row->getUInt32(S::kCasterAuraSpell);
    info.targetAuraSpell = row->getUInt32(S::kTargetAuraSpell);
    info.excludeCasterAuraSpell = row->getUInt32(S::kExcludeCasterAuraSpell);
    info.excludeTargetAuraSpell = row->getUInt32(S::kExcludeTargetAuraSpell);
    info.powerType = row->getInt32(S::kPowerType);
    info.manaCost = row->getUInt32(S::kManaCost);
    info.manaCostPerLevel = row->getUInt32(S::kManaCostPerLevel);
    info.manaCostPct = row->getUInt32(S::kManaCostPercentage);
    info.baseLevel = row->getUInt32(S::kBaseLevel);
    info.preventionType = row->getUInt32(S::kPreventionType);
    info.interruptFlags = row->getUInt32(S::kInterruptFlags);
    info.auraInterruptFlags = row->getUInt32(S::kAuraInterruptFlags);
    info.channelInterruptFlags = row->getUInt32(S::kChannelInterruptFlags);
    for (std::uint32_t e = 0; e < 3; ++e) {
        info.effect[e] = row->getUInt32(S::kEffect0 + e * 4);
        info.implicitTargetA[e] = row->getUInt32(S::kEffectImplicitTargetA0 + e * 4);
        info.implicitTargetB[e] = row->getUInt32(S::kEffectImplicitTargetB0 + e * 4);
        info.auraName[e] = row->getUInt32(S::kEffectApplyAuraName0 + e * 4);
        info.triggerSpell[e] = row->getUInt32(S::kEffectTriggerSpell0 + e * 4);
    }
    // The first effect that names a unit target decides; the others are what it does to it.
    for (std::uint32_t e = 0; e < 3 && info.target == SpellTarget::None; ++e)
        info.target = targetOf(info.implicitTargetA[e]);
    if (const auto times = m_db.table<schema::SpellCastTimes>())
        if (const auto t = times->get().find(row->getUInt32(S::kCastingTimeIndex)))
            info.castTime = static_cast<std::uint32_t>(std::max(0, t->getInt32(schema::SpellCastTimes::kBase)));
    if (const auto costs = m_db.table<schema::SpellRuneCost>()) {
        if (const auto c = costs->get().find(row->getUInt32(S::kRuneCostId))) {
            using RC = schema::SpellRuneCost;
            info.runeCost = {c->getUInt32(RC::kBlood), c->getUInt32(RC::kUnholy), c->getUInt32(RC::kFrost)};
        }
    }
    if (const auto ranges = m_db.table<schema::SpellRange>()) {
        if (const auto r = ranges->get().find(row->getUInt32(S::kRangeIndex))) {
            info.minRange = r->getFloat(schema::SpellRange::kRangeMin0);
            info.minRangeFriendly = r->getFloat(schema::SpellRange::kRangeMin0 + 4);
            info.maxRange = r->getFloat(schema::SpellRange::kRangeMax0);
            info.maxRangeFriendly = r->getFloat(schema::SpellRange::kRangeMax0 + 4);
            info.rangeFlags = r->getUInt32(schema::SpellRange::kFlags);
        }
    }
    if (const auto icons = m_db.table<schema::SpellIcon>())
        if (const auto i = icons->get().find(row->getUInt32(S::kSpellIconId)))
            info.icon = i->getString(schema::SpellIcon::kTextureFilename);
    slot = std::move(info);
    return &*slot;
}

std::string Spellbook::text(std::string_view key) const {
    const auto it = m_strings.find(std::string(key));
    return it == m_strings.end() ? std::string(key) : it->second;
}

std::string Spellbook::withArgument(std::string text, std::string_view argument) {
    if (const auto at = text.find("%s"); at != std::string::npos) {
        text.replace(at, 2, argument);
    }
    return text;
}

std::uint32_t Spellbook::nextRank(std::uint32_t spellId, std::uint8_t race, std::uint8_t cls) const {
    using A = schema::SkillLineAbility;
    const auto abilities = m_db.table<A>();
    if (!abilities) {
        return 0;
    }
    if (m_abilities.empty()) {
        std::uint32_t index = 0;
        for (const auto row : abilities->get()) {
            m_abilities.emplace(row.getUInt32(A::kSpell), index++);
        }
    }
    // The masks have a bit per race and class id (1-based); an id outside them matches no restricted row.
    const auto idBit = [](std::uint8_t id) { return id != 0 && id <= 32 ? 1u << (id - 1) : 0u; };
    const std::uint32_t raceBit = idBit(race);
    const std::uint32_t classBit = idBit(cls);
    const auto matches = [](std::uint32_t mask, std::uint32_t exclude, std::uint32_t bit) {
        return (mask == 0 || (mask & bit) != 0) && (exclude & bit) == 0;
    };
    const auto [first, last] = m_abilities.equal_range(spellId);
    for (auto it = first; it != last; ++it) {
        const auto row = abilities->get().file()->record(it->second);
        if (matches(row.getUInt32(A::kRaceMask), row.getUInt32(A::kExcludeRace), raceBit) &&
            matches(row.getUInt32(A::kClassMask), row.getUInt32(A::kExcludeClass), classBit)) {
            return row.getUInt32(A::kSupercededBySpell);
        }
    }
    return 0;
}

std::optional<ToolCategory> Spellbook::toolCategory(std::uint32_t id) const {
    const auto table = m_db.table<schema::TotemCategory>();
    const auto row = id != 0 && table ? table->get().find(id) : std::nullopt;
    if (!row) {
        return std::nullopt;
    }
    using T = schema::TotemCategory;
    return ToolCategory{.id = id, .type = row->getUInt32(T::kCategoryType), .mask = row->getUInt32(T::kCategoryMask)};
}

std::string Spellbook::toolCategoryName(std::uint32_t id) const {
    const auto table = m_db.table<schema::TotemCategory>();
    const auto row = id != 0 && table ? table->get().find(id) : std::nullopt;
    return row ? std::string{row->getLocString(schema::TotemCategory::kName)} : std::string{};
}

std::string Spellbook::castError(std::uint8_t result) const {
    return text(std::format("SPELL_FAILED_{}", net::castResultName(result)));
}

} // namespace ow::app
