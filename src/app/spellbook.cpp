#include "ow/app/spellbook.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/spell.hpp"
#include "ow/vfs/filesystem.hpp"

#include <algorithm>
#include <format>

namespace ow::app {

namespace {

namespace schema = db::schema;

constexpr std::uint32_t kEffectAttack = 78; // SPELL_EFFECT_ATTACK

// The weapon or armour it needs worn (EquippedItem*), and its spell family.
void readEquippedAndFamily(const db::RecordView& row, SpellInfo& info) {
    using S = schema::Spell;
    info.equippedItemClass = static_cast<std::int32_t>(row.getUInt32(S::kEquippedItemClass));
    info.equippedItemSubClassMask = row.getUInt32(S::kEquippedItemSubClassMask);
    info.equippedItemInventoryTypeMask = row.getUInt32(S::kEquippedItemInventoryTypeMask);
    info.spellFamily = row.getUInt32(S::kSpellFamilyName);
    for (std::size_t i = 0; i < info.spellFamilyFlags.size(); ++i) {
        info.spellFamilyFlags[i] = row.getUInt32(S::kSpellFamilyFlags0 + 4 * static_cast<std::uint32_t>(i));
    }
}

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
    if (e < '0' || e > '9') {
        return e;
    }
    int value = e - '0';
    for (int digits = 1; digits < 3 && i + 1 < line.size() && line[i + 1] >= '0' && line[i + 1] <= '9'; ++digits) {
        value = value * 10 + (line[++i] - '0');
    }
    return static_cast<char>(value); // Lua refuses > 255 ("escape sequence too large"); the file has none
}

} // namespace

std::unordered_map<std::string, std::string> parseGlobalStrings(std::string_view lua) {
    std::unordered_map<std::string, std::string> out;
    while (!lua.empty()) {
        const auto line = core::nextLine(lua);
        const auto eq = line.find(" = \"");
        if (eq == std::string_view::npos || eq == 0) {
            continue;
        }
        const auto key = line.substr(0, eq);
        if (key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") !=
            std::string_view::npos) {
            continue;
        }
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
        if (closed) {
            out.insert_or_assign(std::string(key), std::move(text));
        }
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

std::uint32_t Spellbook::categoryFlags(std::uint32_t category) const {
    if (const auto categories = m_db.table<schema::SpellCategory>()) {
        if (const auto c = categories->get().find(category)) {
            return c->getUInt32(schema::SpellCategory::kFlags);
        }
    }
    return 0;
}

void Spellbook::readMissile(SpellInfo& info, std::uint32_t missile) const {
    if (const auto missiles = m_db.table<schema::SpellMissile>(); missiles && missile != 0) {
        if (const auto r = missiles->get().find(missile)) {
            info.missile = readSpellMissile(*r);
        }
    }
    if (const auto visuals = m_db.table<schema::SpellVisual>(); visuals && info.missile) {
        if (const auto v = visuals->get().find(info.visual)) {
            info.missileAttachment = v->getInt32(schema::SpellVisual::kMissileAttachment);
            for (std::size_t k = 0; k < 3; ++k) {
                info.missileCastOffset.at(k) = v->getFloat(schema::SpellVisual::kMissileCastOffset + (4 * k));
            }
        }
    }
}

void Spellbook::readLinks(SpellInfo& info, const Links& links) const {
    if (const auto times = m_db.table<schema::SpellCastTimes>()) {
        if (const auto t = times->get().find(links.castTimes)) {
            // orig: 0x007FF180 takes the base, at least the row's minimum (the per-level term: castTime's comment).
            info.castTime =
                std::max(t->getInt32(schema::SpellCastTimes::kBase), t->getInt32(schema::SpellCastTimes::kMinimum));
        }
    }
    if (const auto costs = m_db.table<schema::SpellRuneCost>()) {
        if (const auto c = costs->get().find(links.runeCost)) {
            using RC = schema::SpellRuneCost;
            info.runeCost = {c->getUInt32(RC::kBlood), c->getUInt32(RC::kUnholy), c->getUInt32(RC::kFrost)};
        }
    }
    if (const auto ranges = m_db.table<schema::SpellRange>()) {
        if (const auto r = ranges->get().find(links.range)) {
            info.minRange = r->getFloat(schema::SpellRange::kRangeMin0);
            info.minRangeFriendly = r->getFloat(schema::SpellRange::kRangeMin0 + 4);
            info.maxRange = r->getFloat(schema::SpellRange::kRangeMax0);
            info.maxRangeFriendly = r->getFloat(schema::SpellRange::kRangeMax0 + 4);
            info.rangeFlags = r->getUInt32(schema::SpellRange::kFlags);
        }
    }
    readMissile(info, links.missile);
    if (const auto radii = m_db.table<schema::SpellRadius>()) {
        for (std::size_t e = 0; e < links.radius.size(); ++e) {
            if (const auto r = radii->get().find(links.radius.at(e))) {
                info.radius.at(e) = r->getFloat(schema::SpellRadius::kRadius);
                info.radiusPerLevel.at(e) = r->getFloat(schema::SpellRadius::kRadiusPerLevel);
            }
        }
    }
    if (const auto icons = m_db.table<schema::SpellIcon>()) {
        if (const auto i = icons->get().find(links.icon)) {
            info.icon = i->getString(schema::SpellIcon::kTextureFilename);
        }
        if (const auto i = info.activeIconId != 0 ? icons->get().find(info.activeIconId) : std::nullopt) {
            info.activeIcon = i->getString(schema::SpellIcon::kTextureFilename);
        }
    }
}

const SpellInfo* Spellbook::find(std::uint32_t id) const {
    if (const auto it = m_spells.find(id); it != m_spells.end()) {
        return it->second ? &*it->second : nullptr;
    }
    auto& slot = m_spells[id];
    const auto spells = m_db.table<schema::Spell>();
    if (!spells) {
        return nullptr;
    }
    const auto row = spells->get().find(id);
    if (!row) {
        return nullptr;
    }
    using S = schema::Spell;
    SpellInfo info;
    info.id = id;
    info.name = row->getLocString(S::kSpellName);
    info.rank = row->getLocString(S::kRank);
    info.recovery = row->getUInt32(S::kRecoveryTime);
    info.categoryRecovery = row->getUInt32(S::kCategoryRecoveryTime);
    info.category = row->getUInt32(S::kCategory);
    info.categoryFlags = categoryFlags(info.category);
    info.gcdCategory = row->getUInt32(S::kStartRecoveryCategory);
    info.gcd = row->getUInt32(S::kStartRecoveryTime);
    info.dmgClass = row->getUInt32(S::kDmgClass);
    info.schoolMask = row->getUInt32(S::kSchoolMask);
    info.visual = row->getUInt32(S::kSpellVisual0);
    info.passive = (row->getUInt32(S::kAttributes) & kAttr0Passive) != 0;
    info.attack = row->getUInt32(S::kEffect0) == kEffectAttack;
    if (const auto properties = m_db.table<schema::SummonProperties>()) {
        const auto p = properties->get().find(row->getUInt32(S::kEffectMiscValueB0));
        info.summonSlot = p ? p->getUInt32(schema::SummonProperties::kSlot) : 0;
    }
    if (row->getUInt32(S::kEffectApplyAuraName0) == kAuraMounted) {
        info.companion = true;
    } else if (row->getUInt32(S::kEffect0) == kEffectSpellSummon) {
        info.companion = info.summonSlot == kSummonSlotCompanion;
    }
    for (std::uint32_t a = 0; a < info.attributes.size(); ++a) {
        info.attributes[a] = row->getUInt32(S::kAttributes + a * 4);
    }
    const auto u64 = [&](std::uint32_t offset) {
        return row->getUInt32(offset) | (std::uint64_t{row->getUInt32(offset + 4)} << 32);
    };
    info.stances = u64(S::kStances);
    info.stancesNot = u64(S::kStancesNot);
    info.targets = row->getUInt32(S::kTargets);
    for (std::size_t i = 0; i < info.totems.size(); ++i) {
        info.totems[i] = row->getUInt32(S::kTotem0 + 4 * static_cast<std::uint32_t>(i));
    }
    for (std::size_t i = 0; i < info.reagents.size(); ++i) {
        info.reagents[i] = row->getUInt32(S::kReagent0 + 4 * static_cast<std::uint32_t>(i));
        info.reagentCounts[i] = row->getUInt32(S::kReagentCount0 + 4 * static_cast<std::uint32_t>(i));
    }
    for (std::size_t i = 0; i < info.toolCategories.size(); ++i) {
        const auto category = row->getUInt32(S::kTotemCategory0 + 4 * static_cast<std::uint32_t>(i));
        info.toolCategories[i] = toolCategory(category).value_or(ToolCategory{.id = category});
    }
    readEquippedAndFamily(*row, info);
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
    info.manaPerSecond = row->getUInt32(S::kManaPerSecond);
    info.manaPerSecondPerLevel = row->getUInt32(S::kManaPerSecondPerLevel);
    info.baseLevel = row->getUInt32(S::kBaseLevel);
    info.maxLevel = row->getUInt32(S::kMaxLevel);
    info.preventionType = row->getUInt32(S::kPreventionType);
    info.stanceBarOrder = row->getInt32(S::kStanceBarOrder);
    info.dispel = row->getUInt32(S::kDispelType);
    info.requiredAuraVision = row->getUInt32(S::kRequiredAuraVision);
    info.interruptFlags = row->getUInt32(S::kInterruptFlags);
    info.auraInterruptFlags = row->getUInt32(S::kAuraInterruptFlags);
    info.channelInterruptFlags = row->getUInt32(S::kChannelInterruptFlags);
    for (std::uint32_t e = 0; e < 3; ++e) {
        info.effect[e] = row->getUInt32(S::kEffect0 + e * 4);
        info.implicitTargetA[e] = row->getUInt32(S::kEffectImplicitTargetA0 + e * 4);
        info.implicitTargetB[e] = row->getUInt32(S::kEffectImplicitTargetB0 + e * 4);
        info.auraName[e] = row->getUInt32(S::kEffectApplyAuraName0 + e * 4);
        info.triggerSpell[e] = row->getUInt32(S::kEffectTriggerSpell0 + e * 4);
        info.miscValue[e] = row->getInt32(S::kEffectMiscValue0 + e * 4);
        info.miscValueB[e] = row->getInt32(S::kEffectMiscValueB0 + e * 4);
        info.basePoints[e] = row->getInt32(S::kEffectBasePoints0 + e * 4);
        info.pointsPerLevel[e] = row->getFloat(S::kEffectRealPointsPerLevel0 + e * 4);
    }
    // The first effect that names a unit target decides; the others are what it does to it.
    for (std::uint32_t e = 0; e < 3 && info.target == SpellTarget::None; ++e) {
        info.target = targetOf(info.implicitTargetA[e]);
    }
    info.activeIconId = row->getUInt32(S::kActiveIconId);
    readLinks(info, {
                        .castTimes = row->getUInt32(S::kCastingTimeIndex),
                        .runeCost = row->getUInt32(S::kRuneCostId),
                        .range = row->getUInt32(S::kRangeIndex),
                        .icon = row->getUInt32(S::kSpellIconId),
                        .missile = row->getUInt32(S::kSpellMissileId),
                        .radius =
                            {
                                row->getUInt32(S::kEffectRadiusIndex0),
                                row->getUInt32(S::kEffectRadiusIndex0 + 4),
                                row->getUInt32(S::kEffectRadiusIndex0 + 8),
                            },
                    });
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

namespace {

// The masks have a bit per race and class id (1-based); an id outside them matches no restricted row.
std::uint32_t idBit(std::uint8_t id) { return id != 0 && id <= 32 ? 1u << (id - 1) : 0u; }

// A SkillLineAbility row's race or class mask with its exclusion: 0 is everyone.
bool abilityMatches(std::uint32_t mask, std::uint32_t exclude, std::uint32_t bit) {
    return (mask == 0 || (mask & bit) != 0) && (exclude & bit) == 0;
}

} // namespace

// The number in a rank's text ("Rank 12" -> 12); 0 when there is no digit (orig: 0x0053B540 reads the spell name at
// +0x224 and returns the first contiguous decimal digit run, stopping at the first non-digit after it).
std::uint32_t spellRankNumber(std::string_view rank) {
    std::uint32_t n = 0;
    bool sawDigit = false;
    for (const char c : rank) {
        const bool digit = c >= '0' && c <= '9';
        if (!digit) {
            if (sawDigit) {
                return n;
            }
            continue;
        }
        sawDigit = true;
        n = n * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return n;
}

namespace {

// orig: 0x00542030 leaves out Attributes 0x80 (hidden) and 0x20 (trade skills), AttributesEx4 0x8000, and the
// companions and mounts (0x008009B0).
bool inBook(const SpellInfo& info) {
    return (info.attributes[0] & (kAttr0DoNotDisplay | kAttr0TradeSkill)) == 0 &&
           (info.attributes[4] & kAttr4NotInSpellbook) == 0 && !info.companion;
}

// The spells in a tab (orig: 0x0053C8B0): by name, the rank's number, the rank's text.
bool spellBefore(const SpellInfo& a, const SpellInfo& b) {
    if (!core::iequals(a.name, b.name)) {
        return std::is_lt(core::icompare(a.name, b.name));
    }
    if (const auto ra = spellRankNumber(a.rank), rb = spellRankNumber(b.rank); ra != rb) {
        return ra < rb;
    }
    return std::is_lt(core::icompare(a.rank, b.rank));
}

// The tabs (orig: 0x0053BA40): General (skill 0) first, then by the skill line's name.
bool tabBefore(const std::pair<std::uint32_t, std::string>& a, const std::pair<std::uint32_t, std::string>& b) {
    if ((a.first == 0) != (b.first == 0)) {
        return a.first == 0;
    }
    return std::is_lt(core::icompare(a.second, b.second));
}

// A tab's icon (orig: 0x0053BE70): Ability_Kick for General, else its SkillLine's SpellIcon.
std::string tabIcon(const db::Database& db, std::uint32_t skill) {
    if (skill == 0) {
        return "Interface\\Icons\\Ability_Kick";
    }
    const auto lines = db.table<schema::SkillLine>();
    const auto row = lines ? lines->get().find(skill) : std::nullopt;
    const auto icons = db.table<schema::SpellIcon>();
    const auto icon = row && icons ? icons->get().find(row->getUInt32(schema::SkillLine::kSpellIcon)) : std::nullopt;
    return icon ? std::string(icon->getString(schema::SpellIcon::kTextureFilename)) : std::string();
}

} // namespace

std::vector<std::uint32_t> Spellbook::abilityRows(std::uint32_t spellId) const {
    using A = schema::SkillLineAbility;
    const auto abilities = m_db.table<A>();
    if (!abilities) {
        return {};
    }
    if (m_abilities.empty()) {
        std::uint32_t index = 0;
        for (const auto row : abilities->get()) {
            m_abilities.emplace(row.getUInt32(A::kSpell), index++);
        }
    }
    std::vector<std::uint32_t> rows;
    const auto [first, last] = m_abilities.equal_range(spellId);
    for (auto it = first; it != last; ++it) {
        rows.push_back(it->second);
    }
    std::ranges::sort(rows); // the table's order
    return rows;
}

std::uint32_t Spellbook::skillLine(std::uint32_t spellId, std::uint8_t race, std::uint8_t cls) const {
    using A = schema::SkillLineAbility;
    const auto abilities = m_db.table<A>();
    if (!abilities) {
        return 0;
    }
    const std::uint32_t raceBit = idBit(race);
    const std::uint32_t classBit = idBit(cls);
    for (const std::uint32_t index : abilityRows(spellId)) {
        const auto row = abilities->get().file()->record(index);
        if (abilityMatches(row.getUInt32(A::kRaceMask), row.getUInt32(A::kExcludeRace), raceBit) &&
            abilityMatches(row.getUInt32(A::kClassMask), row.getUInt32(A::kExcludeClass), classBit)) {
            return row.getUInt32(A::kSkillLine);
        }
    }
    return 0;
}

// orig: 0x00812030 walks SkillLineAbility in table order. A row of the skill line it is counting adds to the run; a
// row of another line whose SkillLine row has CanLink starts a new run; any other row ends the run (it keeps the
// line, so a later row of it adds nothing). 0x008104A0 takes a line's first run.
std::vector<Spellbook::LinkRecipe> Spellbook::linkRecipes(std::uint32_t skillLine) const {
    using A = schema::SkillLineAbility;
    const auto abilities = m_db.table<A>();
    const auto lines = m_db.table<schema::SkillLine>();
    if (!abilities || !lines) {
        return {};
    }
    if (!m_linkRunsBuilt) {
        m_linkRunsBuilt = true;
        std::optional<std::uint32_t> counting; // the line of the last run started (local_18)
        std::pair<std::uint32_t, std::uint32_t>* run = nullptr;
        std::uint32_t index = 0;
        for (const auto row : abilities->get()) {
            const std::uint32_t line = row.getUInt32(A::kSkillLine);
            if (counting == line) {
                if (run != nullptr) {
                    ++run->second;
                }
            } else if (const auto skill = lines->get().find(line);
                       skill && skill->getUInt32(schema::SkillLine::kCanLink) != 0) {
                // A later run of a line goes into an entry 0x008104A0 never finds: only the first is kept.
                const auto [it, added] = m_linkRuns.try_emplace(line, index, 1);
                run = added ? &it->second : nullptr;
                counting = line;
            } else {
                run = nullptr;
            }
            ++index;
        }
    }
    const auto found = m_linkRuns.find(skillLine);
    if (found == m_linkRuns.end()) {
        return {};
    }
    std::vector<LinkRecipe> recipes;
    recipes.reserve(found->second.second);
    for (std::uint32_t i = 0; i < found->second.second; ++i) {
        const auto row = abilities->get().file()->record(found->second.first + i);
        recipes.push_back({
            .spell = row.getUInt32(A::kSpell),
            .raceMask = row.getUInt32(A::kRaceMask),
            .classMask = row.getUInt32(A::kClassMask),
        });
    }
    return recipes;
}

std::uint32_t Spellbook::nextRank(std::uint32_t spellId, std::uint8_t race, std::uint8_t cls) const {
    using A = schema::SkillLineAbility;
    const auto abilities = m_db.table<A>();
    if (!abilities) {
        return 0;
    }
    const std::uint32_t raceBit = idBit(race);
    const std::uint32_t classBit = idBit(cls);
    for (const std::uint32_t index : abilityRows(spellId)) {
        const auto row = abilities->get().file()->record(index);
        if (abilityMatches(row.getUInt32(A::kRaceMask), row.getUInt32(A::kExcludeRace), raceBit) &&
            abilityMatches(row.getUInt32(A::kClassMask), row.getUInt32(A::kExcludeClass), classBit)) {
            return row.getUInt32(A::kSupercededBySpell);
        }
    }
    return 0;
}

std::uint32_t Spellbook::tabSkill(std::uint32_t spellId, std::uint8_t race, std::uint8_t cls) const {
    using A = schema::SkillLineAbility;
    using R = schema::SkillRaceClassInfo;
    const auto abilities = m_db.table<A>();
    const auto infos = m_db.table<R>();
    if (!abilities || !infos) {
        return 0;
    }
    // The spell's ability row for this race and class, else its first (Unit_FindSkillLineAbility).
    const auto rows = abilityRows(spellId);
    if (rows.empty()) {
        return 0;
    }
    std::uint32_t chosen = rows.front();
    for (const std::uint32_t index : rows) {
        const auto row = abilities->get().file()->record(index);
        if (abilityMatches(row.getUInt32(A::kRaceMask), row.getUInt32(A::kExcludeRace), idBit(race)) &&
            abilityMatches(row.getUInt32(A::kClassMask), row.getUInt32(A::kExcludeClass), idBit(cls))) {
            chosen = index;
            break;
        }
    }
    const std::uint32_t skill = abilities->get().file()->record(chosen).getUInt32(A::kSkillLine);
    // orig: 0x00810ED0, the skill's first SkillRaceClassInfo row whose race and class masks (0: all) take us.
    for (const auto row : infos->get()) {
        if (row.getUInt32(R::kSkill) != skill) {
            continue;
        }
        const std::uint32_t raceMask = row.getUInt32(R::kRaceMask);
        const std::uint32_t classMask = row.getUInt32(R::kClassMask);
        if ((raceMask == 0 || (raceMask & idBit(race)) != 0) && (classMask == 0 || (classMask & idBit(cls)) != 0)) {
            return (row.getUInt32(R::kFlags) & 0x80) == 0 ? skill : 0;
        }
    }
    return 0;
}

ui::SpellBook Spellbook::book(std::span<const std::uint32_t> known, std::uint8_t race, std::uint8_t cls) const {
    struct Entry {
        const SpellInfo* info;
        std::uint32_t skill;
    };
    std::vector<Entry> entries;
    for (const std::uint32_t id : known) {
        if (const SpellInfo* info = find(id); info != nullptr && inBook(*info)) {
            entries.push_back({.info = info, .skill = tabSkill(id, race, cls)});
        }
    }
    using Tab = std::pair<std::uint32_t, std::string>; // skill, name
    const auto skillLines = m_db.table<schema::SkillLine>();
    std::vector<Tab> tabs;
    for (const auto& e : entries) {
        if (std::ranges::find(tabs, e.skill, &Tab::first) != tabs.end()) {
            continue;
        }
        std::string name;
        if (e.skill == 0) {
            name = text("GENERAL_SPELLS");
        } else if (const auto row = skillLines ? skillLines->get().find(e.skill) : std::nullopt) {
            name = row->getLocString(schema::SkillLine::kDisplayName);
        }
        tabs.emplace_back(e.skill, std::move(name));
    }
    std::ranges::sort(tabs, tabBefore);
    const auto tabOf = [&](std::uint32_t skill) {
        return static_cast<std::size_t>(std::ranges::find(tabs, skill, &Tab::first) - tabs.begin());
    };
    std::ranges::stable_sort(entries, [&](const Entry& a, const Entry& b) {
        const auto ta = tabOf(a.skill);
        const auto tb = tabOf(b.skill);
        return ta != tb ? ta < tb : spellBefore(*a.info, *b.info);
    });
    ui::SpellBook book;
    for (const auto& [skill, name] : tabs) {
        book.tabs.push_back({.name = name, .icon = tabIcon(m_db, skill), .count = 0, .highestCount = 0});
    }
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        auto& tab = book.tabs[tabOf(e.skill)];
        book.spells.push_back(e.info->id);
        ++tab.count;
        // The highest-rank list keeps the last of each name in its tab.
        const bool last = i + 1 == entries.size() || entries[i + 1].skill != e.skill ||
                          !core::iequals(entries[i + 1].info->name, e.info->name);
        if (last) {
            book.highest.push_back(e.info->id);
            ++tab.highestCount;
        }
    }
    book.forms = forms(known);
    return book;
}

// orig: SpellBook_AddSpell 0x00542030 puts a learned spell in the list (0x00BE8E2C, count 0x00BE8E28) unless its
// AttributesEx2 has 0x2, when an effect applies MOD_SHAPESHIFT (36) or AttributesEx2 has 0x10 (the paladin auras,
// the death knight presences), then sorts it with 0x0053C680; SpellBook_RemoveSpell 0x0053FAD0 takes it out. A new
// rank that replaces one takes its place without a sort; sorting the whole set gives the same order, since a
// spell's ranks share their StanceBarOrder. Unlike the book, hidden spells are not left out.
std::vector<std::uint32_t> Spellbook::forms(std::span<const std::uint32_t> known) const {
    std::vector<const SpellInfo*> list;
    for (const std::uint32_t id : known) {
        const SpellInfo* info = find(id);
        if (info == nullptr || (info->attributes[2] & kAttr2NotOnFormsBar) != 0) {
            continue;
        }
        const bool onBar =
            (info->attributes[2] & kAttr2OnFormsBar) != 0 || std::ranges::contains(info->auraName, kAuraModShapeshift);
        if (onBar && !std::ranges::contains(list, info)) {
            list.push_back(info);
        }
    }
    // orig: 0x0053C680: by StanceBarOrder, -1 last; two negative ones by spell id.
    std::ranges::sort(list, [](const SpellInfo* a, const SpellInfo* b) {
        const std::int32_t oa = a->stanceBarOrder;
        const std::int32_t ob = b->stanceBarOrder;
        if (oa < 0 && ob < 0) {
            return a->id < b->id;
        }
        if (oa == -1 || ob == -1) {
            return ob == -1 && oa != -1;
        }
        return oa < ob;
    });
    std::vector<std::uint32_t> ids;
    ids.reserve(list.size());
    for (const SpellInfo* info : list) {
        ids.push_back(info->id);
    }
    return ids;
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
