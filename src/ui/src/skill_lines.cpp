/// @file skill_lines.cpp
/// The skill frame's list (SkillInfo.cpp in the client; docs/re/skills.md).

#include "ow/ui/skill_lines.hpp"

#include "ow/core/client_qsort.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/object/skills.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/quest_text.hpp"

#include <algorithm>
#include <span>
#include <utility>

namespace ow::ui {

namespace {

namespace schema = db::schema;
namespace uf = net::uf;

std::uint32_t bit(std::uint8_t id) { return id >= 1 && id <= 32 ? 1u << (id - 1u) : 0u; }

std::uint8_t race(const object::Object& player) { return player.byte(uf::UNIT_FIELD_BYTES_0, 0); }
std::uint8_t classId(const object::Object& player) { return player.byte(uf::UNIT_FIELD_BYTES_0, 1); }

} // namespace

// --- the tables --------------------------------------------------------------------------------------------------

SkillTables::SkillTables(const db::Database& db) : m_db(&db) {
    // Both of the client's lookups are hash maps of the rows in record order (0x00810ED0, 0x00810F50).
    if (const auto infos = db.table<schema::SkillRaceClassInfo>(); infos && infos->get().file() != nullptr) {
        const auto* file = infos->get().file();
        for (std::uint32_t i = 0; i < file->recordCount(); ++i) {
            m_infoRows[file->record(i).getUInt32(schema::SkillRaceClassInfo::kSkill)].push_back(i);
        }
    }
    if (const auto costs = db.table<schema::SkillCostsData>(); costs && costs->get().file() != nullptr) {
        const auto* file = costs->get().file();
        for (std::uint32_t i = 0; i < file->recordCount(); ++i) {
            m_costRows[file->record(i).getUInt32(schema::SkillCostsData::kSkillCostsId)].push_back(i);
        }
    }
}

std::optional<db::RecordView> SkillTables::raceClassInfo(std::uint8_t race, std::uint8_t cls,
                                                         std::uint32_t skill) const {
    using R = schema::SkillRaceClassInfo;
    const auto rows = m_infoRows.find(skill);
    const auto infos = m_db->table<R>();
    if (rows == m_infoRows.end() || !infos) {
        return std::nullopt;
    }
    for (const std::uint32_t index : rows->second) {
        const auto row = infos->get().file()->record(index);
        const std::uint32_t raceMask = row.getUInt32(R::kRaceMask);
        const std::uint32_t classMask = row.getUInt32(R::kClassMask);
        if ((raceMask == 0 || (raceMask & bit(race)) != 0) && (classMask == 0 || (classMask & bit(cls)) != 0)) {
            return row;
        }
    }
    return std::nullopt;
}

std::int32_t SkillTables::stepCost(const db::RecordView& info, std::uint32_t step) const {
    const auto tiers = m_db->table<schema::SkillTiers>();
    const std::uint32_t tier = info.getUInt32(schema::SkillRaceClassInfo::kSkillTierId);
    if (tier == 0 || step > 15 || !tiers) {
        return 0;
    }
    const auto row = tiers->get().find(tier);
    return row ? row->getInt32(schema::SkillTiers::kCost + (step * 4)) : 0;
}

std::int32_t SkillTables::rankCost(const db::RecordView& info, std::int32_t rank) const {
    const auto lines = m_db->table<schema::SkillLine>();
    const auto costs = m_db->table<schema::SkillCostsData>();
    if (!lines || !costs || rank < 1) {
        return 0;
    }
    const auto line = lines->get().find(info.getUInt32(schema::SkillRaceClassInfo::kSkill));
    const std::uint32_t group = line ? line->getUInt32(schema::SkillLine::kSkillCostsId) : 0;
    const auto rows = group != 0 ? m_costRows.find(group) : m_costRows.end();
    // The client indexes the cost column without a bound; SkillRaceClassInfo's are 0..2.
    const std::uint32_t column = info.getUInt32(schema::SkillRaceClassInfo::kSkillCostIndex);
    if (rows == m_costRows.end() || std::cmp_greater(rank, rows->second.size()) || column > 2) {
        return 0;
    }
    const auto row = costs->get().file()->record(rows->second[static_cast<std::size_t>(rank - 1)]);
    return row.getInt32(schema::SkillCostsData::kCost + (column * 4));
}

SkillSlotValues skillSlotValues(const object::Object& player, std::uint32_t skill) {
    const auto slot = object::skillSlot(player, skill);
    if (!slot) {
        return {};
    }
    const auto bonus = player.u32(static_cast<std::uint16_t>(object::skillField(*slot) + 2));
    return SkillSlotValues{
        .value = object::skillValue(player, *slot),
        .max = object::skillMax(player, *slot),
        .step = object::skillStep(player, *slot),
        .temporary = static_cast<std::int16_t>(bonus & 0xFFFF),
    };
}

// --- the list ----------------------------------------------------------------------------------------------------

const SkillTables* SkillLines::tables(const db::Database* db) {
    if (db == nullptr) {
        return nullptr;
    }
    if (!m_tables || &m_tables->database() != db) {
        m_tables.emplace(*db);
    }
    return &*m_tables;
}

bool SkillLines::sync(const GameWorld& world) {
    const object::Object* player = world.objects().find(world.player());
    const SkillTables* skillTables = tables(world.database());
    if (player == nullptr || skillTables == nullptr) {
        m_player = 0;
        return false;
    }
    std::array<std::uint32_t, 256> fields{};
    for (std::uint16_t slot = 0; slot < object::kSkillSlots; ++slot) {
        const auto base = object::skillField(slot);
        fields[static_cast<std::size_t>(slot) * 2] =
            player->u32(static_cast<std::uint16_t>(base + 1)) & 0xFFFF; // value, +0x7A4
        fields[(static_cast<std::size_t>(slot) * 2) + 1] =
            player->u32(static_cast<std::uint16_t>(base + 2)) & 0xFFFF; // temporary, +0x7A8
    }
    // A new player (entering the world) counts as every field arriving.
    if (player->guid() == m_player && fields == m_fields) {
        return false;
    }
    m_player = player->guid();
    m_fields = fields;
    rebuild(*player, *skillTables);
    return true;
}

void SkillLines::rebuild(const object::Object& player, const SkillTables& tables) {
    using R = schema::SkillRaceClassInfo;
    const auto& db = tables.database();
    const auto lines = db.table<schema::SkillLine>();
    const auto categories = db.table<schema::SkillLineCategory>();
    m_expandedMask = 0xFFFFFFFFu;
    m_lines.clear();
    m_categories.clear();
    m_numVisible = 0;
    m_pendingCost = 0;
    if (!lines || !categories) {
        refresh(tables);
        return;
    }
    const auto level = static_cast<std::int32_t>(player.u32(uf::UNIT_FIELD_LEVEL));
    for (std::uint16_t slot = 0; slot < object::kSkillSlots; ++slot) {
        const auto base = object::skillField(slot);
        const std::uint32_t skill = player.u32(base) & 0xFFFF;
        if (skill == 0) {
            continue;
        }
        const auto line = lines->get().find(skill);
        const auto info = tables.raceClassInfo(race(player), classId(player), skill);
        const std::uint32_t category = line ? line->getUInt32(schema::SkillLine::kCategory) : 0;
        if (!line || !info || !categories->get().find(category)) {
            continue;
        }
        const std::uint32_t flags = info->getUInt32(R::kFlags);
        const std::uint32_t value = player.u32(static_cast<std::uint16_t>(base + 1)) & 0xFFFF;
        // 2: never shown; 1: always; 4: from SkillRaceClassInfo's level; otherwise once it has a value.
        const bool shown = (flags & 2) == 0 && ((flags & 1) != 0 || value != 0 ||
                                                ((flags & 4) != 0 && info->getInt32(R::kMinLevel) <= level));
        if (!shown) {
            continue;
        }
        m_lines.push_back(Line{.skill = skill, .category = category, .unlearned = value == 0});
        if (std::ranges::none_of(m_categories, [&](const Category& c) { return c.id == category; })) {
            m_categories.push_back(Category{.id = category});
            m_lines.push_back(Line{.skill = 0, .category = category});
        }
    }
    refresh(tables);
}

void SkillLines::refresh(const SkillTables& tables) {
    updateVisibility();
    sortLines(tables.database());
}

void SkillLines::updateVisibility() {
    for (std::size_t i = 0; i < m_categories.size(); ++i) {
        m_categories[i].collapsed = i >= 32 || (m_expandedMask & (1u << i)) == 0;
    }
    m_numVisible = static_cast<int>(m_lines.size());
    for (Line& line : m_lines) {
        if (line.skill == 0) {
            line.visible = true;
            continue;
        }
        const auto it = std::ranges::find(m_categories, line.category, &Category::id);
        if (it == m_categories.end()) {
            continue;
        }
        line.visible = !it->collapsed; // 0x00C22AFC, which would also hide unlearned lines, is never set
        m_numVisible -= line.visible ? 0 : 1;
    }
}

int SkillLines::compareLines(const Line& a, const Line& b, const db::Database& db) const {
    if (!a.visible || !b.visible) {
        if (a.visible == b.visible) {
            return 0;
        }
        return a.visible ? -1 : 1;
    }
    const auto position = [&](std::uint32_t category) {
        return std::ranges::find(m_categories, category, &Category::id) - m_categories.begin();
    };
    if (const auto pa = position(a.category), pb = position(b.category); pa != pb) {
        return pa < pb ? -1 : 1;
    }
    if (a.skill == 0 || b.skill == 0) {
        return a.skill == 0 ? -1 : 1;
    }
    if (a.unlearned != b.unlearned) {
        return a.unlearned ? 1 : -1;
    }
    const auto skills = db.table<schema::SkillLine>();
    const auto ra = skills ? skills->get().find(a.skill) : std::nullopt;
    const auto rb = skills ? skills->get().find(b.skill) : std::nullopt;
    return ra && rb ? compareText(ra->getString(schema::SkillLine::kDisplayName),
                                  rb->getString(schema::SkillLine::kDisplayName))
                    : 0;
}

void SkillLines::sortLines(const db::Database& db) {
    // The headers by SkillLineCategory's sort index (0x005CD430, which never answers "equal"), then the lines
    // (0x005CD4A0): the visible ones first, by their header's position, the header before its lines, learned before
    // unlearned, then by name. Both with the client's qsort, whose order of equal lines the scripts can see.
    const auto categoryRows = db.table<schema::SkillLineCategory>();
    const auto sortIndex = [&](const Category& c) {
        const auto row = categoryRows ? categoryRows->get().find(c.id) : std::nullopt;
        return row ? row->getInt32(schema::SkillLineCategory::kSortIndex) : 0;
    };
    core::clientQsort(std::span{m_categories},
                      [&](const Category& a, const Category& b) { return sortIndex(b) <= sortIndex(a) ? 1 : -1; });
    core::clientQsort(std::span{m_lines}, [&](const Line& a, const Line& b) { return compareLines(a, b, db); });
}

const SkillLines::Line* SkillLines::line(int index) const {
    return index >= 0 && index < size() ? &m_lines[static_cast<std::size_t>(index)] : nullptr;
}

std::optional<std::size_t> SkillLines::categoryOf(int index) const {
    const Line* l = line(index);
    if (l == nullptr) {
        return std::nullopt;
    }
    const auto it = std::ranges::find(m_categories, l->category, &Category::id);
    return it != m_categories.end() ? std::optional{static_cast<std::size_t>(it - m_categories.begin())} : std::nullopt;
}

bool SkillLines::expanded(int index) const {
    const auto category = categoryOf(index);
    return category && !m_categories[*category].collapsed;
}

bool SkillLines::setExpanded(int index, bool expand, const SkillTables& tables) {
    if (index < 0) {
        m_expandedMask = expand ? 0xFFFFFFFFu : 0u;
    } else {
        const auto category = categoryOf(index);
        if (!category || *category >= 32) {
            return false;
        }
        const std::uint32_t mask = 1u << *category;
        m_expandedMask = expand ? (m_expandedMask | mask) : (m_expandedMask & ~mask);
    }
    refresh(tables);
    return true;
}

void SkillLines::select(int index) {
    const Line* l = line(index);
    m_selected = l != nullptr ? l->skill : 0;
}

int SkillLines::selected() const {
    if (m_selected == 0) {
        return -1;
    }
    for (int i = 0; i < m_numVisible && i < size(); ++i) {
        if (m_lines[static_cast<std::size_t>(i)].skill == m_selected) {
            return i;
        }
    }
    return -1;
}

bool SkillLines::addSkillUp(int index, const object::Object& player, const SkillTables& tables) {
    const Line* l = line(index);
    const auto lines = tables.database().table<schema::SkillLine>();
    if (l == nullptr || !lines || !lines->get().find(l->skill)) {
        return false;
    }
    const auto info = tables.raceClassInfo(race(player), classId(player), l->skill);
    if (!info) {
        return false;
    }
    const SkillSlotValues slot = skillSlotValues(player, l->skill);
    if (l->pendingUps + slot.value >= slot.max) {
        return false;
    }
    const std::int32_t cost = tables.rankCost(*info, l->pendingUps + 1 + slot.value);
    const auto points = static_cast<std::int32_t>(player.u32(uf::PLAYER_CHARACTER_POINTS2));
    if (m_pendingCost + cost > points) {
        return false;
    }
    ++m_lines[static_cast<std::size_t>(index)].pendingUps;
    m_pendingCost += cost;
    return true;
}

bool SkillLines::removeSkillUp(int index, const object::Object& player, const SkillTables& tables) {
    const Line* l = line(index);
    const auto lines = tables.database().table<schema::SkillLine>();
    if (l == nullptr || l->pendingUps == 0 || !lines || !lines->get().find(l->skill)) {
        return false;
    }
    const auto info = tables.raceClassInfo(race(player), classId(player), l->skill);
    if (!info) {
        return false;
    }
    const SkillSlotValues slot = skillSlotValues(player, l->skill);
    const std::int32_t cost = tables.rankCost(*info, l->pendingUps + slot.value);
    --m_lines[static_cast<std::size_t>(index)].pendingUps;
    m_pendingCost -= cost;
    return true;
}

std::optional<std::vector<std::pair<std::uint32_t, std::uint32_t>>> SkillLines::takeSkillUps() {
    if (m_pendingCost == 0) {
        return std::nullopt;
    }
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ups;
    for (int i = 0; i < m_numVisible && i < size(); ++i) {
        const Line& l = m_lines[static_cast<std::size_t>(i)];
        if (l.skill != 0 && l.pendingUps != 0) {
            ups.emplace_back(l.skill, static_cast<std::uint32_t>(l.pendingUps));
        }
    }
    cancelSkillUps();
    return ups;
}

void SkillLines::cancelSkillUps() {
    for (Line& l : m_lines) {
        l.pendingUps = 0;
    }
    m_pendingCost = 0;
}

} // namespace ow::ui
