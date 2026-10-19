#include "ow/app/spellbook.hpp"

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
                const char e = line[++i];
                text += e == 'n' ? '\n' : e;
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
        m_strings = parseGlobalStrings(
            std::string_view(reinterpret_cast<const char*>(lua->data()), lua->size()));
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
    info.gcdCategory = row->getUInt32(S::kStartRecoveryCategory);
    info.gcd = row->getUInt32(S::kStartRecoveryTime);
    info.schoolMask = row->getUInt32(S::kSchoolMask);
    info.visual = row->getUInt32(S::kSpellVisual0);
    info.passive = (row->getUInt32(S::kAttributes) & kAttrPassive) != 0;
    info.attack = row->getUInt32(S::kEffect0) == kEffectAttack;
    // The first effect that names a unit target decides; the others are what it does to it.
    for (std::uint32_t e = 0; e < 3 && info.target == SpellTarget::None; ++e)
        info.target = targetOf(row->getUInt32(S::kEffectImplicitTargetA0 + e * 4));
    if (const auto times = m_db.table<schema::SpellCastTimes>())
        if (const auto t = times->get().find(row->getUInt32(S::kCastingTimeIndex)))
            info.castTime = static_cast<std::uint32_t>(std::max(0, t->getInt32(schema::SpellCastTimes::kBase)));
    if (const auto ranges = m_db.table<schema::SpellRange>()) {
        if (const auto r = ranges->get().find(row->getUInt32(S::kRangeIndex))) {
            info.maxRange = r->getFloat(schema::SpellRange::kRangeMax0);
            info.maxRangeFriendly = r->getFloat(schema::SpellRange::kRangeMax0 + 4);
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

std::string Spellbook::castError(std::uint8_t result) const {
    return text(std::format("SPELL_FAILED_{}", net::castResultName(result)));
}

} // namespace ow::app
