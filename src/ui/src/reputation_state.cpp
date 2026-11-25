#include "ow/ui/reputation_state.hpp"

#include "ow/db/dbc_schemas.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <optional>
#include <ranges>
#include <utility>

namespace ow::ui {

namespace {

// 0x005D0600, with the tables at 0x00A2D2FC and 0x00A2D300.
constexpr std::array<std::int32_t, 8> kBarMin{-42000, -6000, -3000, 0, 3000, 9000, 21000, 42000};
constexpr std::array<std::int32_t, 8> kBarMax{-6000, -3000, 0, 3000, 9000, 21000, 42000, 43000};
// 0x00A2D2FC: each rank's lowest standing, then 43000 and the two zero dwords after it, which 0x0058C790 reaches
// with a cap of 8 (the upward cap reads index + 1). A cap past them reads unrelated data: no cap here.
constexpr std::array<std::int32_t, 11> kRankFloor{-42000, -6000, -3000, 0, 3000, 9000, 21000, 42000, 43000, 0, 0};
// 0x00ACF160: the mask bit of each of the five rewards.
constexpr std::array<std::uint32_t, 5> kRewardBits{0x1, 0x2, 0x4, 0x8, 0x10};

constexpr std::uint8_t kVisible = 0x01, kAtWar = 0x02, kHidden = 0x04, kHeader = 0x08, kNoToggle = 0x10,
                       kInactive = 0x20;

std::string_view headerName(std::uint32_t id) {
    if (id == kInactiveHeader) {
        return "FACTION_INACTIVE";
    }
    if (id == kOtherHeader) {
        return "FACTION_OTHER";
    }
    return {};
}

bool maskMatches(std::uint32_t mask, std::uint8_t value) {
    return mask == 0 || (mask & (1U << ((value - 1U) & 31U))) != 0;
}

std::string_view standingKey(const FactionStandingChangeView& change, float referBonus) {
    if (change.generic) {
        return change.delta > 0 ? "FACTION_STANDING_INCREASED_GENERIC" : "FACTION_STANDING_DECREASED_GENERIC";
    }
    if (change.delta <= 0) {
        return "FACTION_STANDING_DECREASED";
    }
    return referBonus > 0.0f ? "FACTION_STANDING_INCREASED_BONUS" : "FACTION_STANDING_INCREASED";
}

// The client compares localized names case-insensitively (0x005D1710/0x005D02F0).
bool iless(std::string_view a, std::string_view b) {
    return std::ranges::lexicographical_compare(a, b, [](char ca, char cb) {
        return std::tolower(static_cast<unsigned char>(ca)) < std::tolower(static_cast<unsigned char>(cb));
    });
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity) one branch per client message form (0x0050B8C0,
// 0x0050BA10); the order is the order the original prints them in.
std::vector<ChatLineView> factionStandingLines(const FactionStandingEventView& packet,
                                               core::FunctionRef<std::string(std::uint32_t)> name,
                                               core::FunctionRef<std::string(std::string_view)> globalText) {
    std::vector<ChatLineView> out;
    for (const auto& change : packet.changes) {
        const std::string faction = name(change.factionId);
        if (change.message && change.delta != 0) {
            const bool increased = change.delta > 0;
            const std::string key(standingKey(change, packet.referBonus));
            ChatLineView line;
            line.origin = ChatLineView::Origin::Formatted;
            line.type = 0x23; // CombatFactionChange, as Chat_AddLine's second argument in 0x0050B8C0
            line.notice = key;
            line.noticeArgs.push_back(faction);
            if (!change.generic) {
                line.noticeArgs.push_back(std::format("{}", std::abs(static_cast<std::int64_t>(change.delta))));
                if (increased && packet.referBonus > 0.0f) {
                    line.noticeArgs.push_back(std::format("{:.1f}", packet.referBonus));
                }
            }
            out.push_back(std::move(line));
        }
        if (change.rankMessage) {
            ChatLineView line;
            line.origin = ChatLineView::Origin::Formatted;
            line.type = 0; // System, as Chat_AddLine's second argument in 0x0050BA10
            line.notice = "FACTION_STANDING_CHANGED";
            line.noticeArgs.push_back(globalText(std::format("FACTION_STANDING_LABEL{}", change.newRank + 1)));
            line.noticeArgs.push_back(faction);
            out.push_back(std::move(line));
        }
    }
    return out;
}
// NOLINTEND(readability-function-cognitive-complexity)

void ReputationState::load(const db::Database& db) {
    m_definitions.clear();
    m_byId.clear();
    m_children.clear();
    m_questRewards.clear();
    if (const auto rewards = db.table<db::schema::QuestFactionReward>()) {
        using Q = db::schema::QuestFactionReward;
        for (const auto row : rewards->get()) {
            auto& amounts = m_questRewards[row.getUInt32(Q::kId)];
            for (std::size_t i = 0; i < amounts.size(); ++i) {
                amounts[i] = row.getInt32(Q::kDifficulty + i * 4);
            }
        }
    }
    const auto table = db.table<db::schema::Faction>();
    if (!table) {
        return;
    }
    using F = db::schema::Faction;
    for (const auto row : table->get()) {
        FactionDefinition def;
        def.id = row.getUInt32(F::kId);
        def.reputationIndex = row.getInt32(F::kReputationIndex);
        def.parent = row.getUInt32(F::kParent);
        for (std::size_t i = 0; i < 2; ++i) {
            def.parentMods[i] = row.getFloat(F::kParentMod + i * 4);
            def.parentCaps[i] = row.getInt32(F::kParentCap + i * 4);
        }
        for (std::size_t i = 0; i < 4; ++i) {
            def.raceMasks[i] = row.getUInt32(F::kReputationRaceMask + i * 4);
            def.classMasks[i] = row.getUInt32(F::kReputationClassMask + i * 4);
            def.bases[i] = row.getInt32(F::kReputationBase + i * 4);
            def.flags[i] = row.getUInt32(F::kReputationFlags + i * 4);
        }
        def.name = row.getLocString(F::kName);
        def.description = row.getLocString(F::kDescription);
        m_definitions.push_back(std::move(def));
    }
    std::ranges::sort(m_definitions,
                      [](const FactionDefinition& a, const FactionDefinition& b) { return a.id < b.id; });
    for (std::size_t i = 0; i < m_definitions.size(); ++i) {
        m_byId.emplace(m_definitions[i].id, i);
        // 0x005D2BC0 lists a faction under its parent when it has a reputation index (0..127) and a parent. It
        // appends from the last row to the first and 0x0058C790 reads the list backwards, so: row order. Our
        // rows are in id order, which is Faction.dbc's.
        const auto& def = m_definitions[i];
        if (def.parent != 0 && def.reputationIndex >= 0 && std::cmp_less(def.reputationIndex, net::kFactionCount)) {
            m_children[def.parent].push_back(i);
        }
    }
}

const FactionDefinition* ReputationState::definition(std::uint32_t id) const {
    const auto it = m_byId.find(id);
    return it != m_byId.end() ? &m_definitions[it->second] : nullptr;
}

const FactionDefinition* ReputationState::definitionForIndex(std::int32_t index) const {
    if (index < 0 || !std::cmp_less(index, net::kFactionCount)) {
        return nullptr;
    }
    return m_byIndex.at(static_cast<std::size_t>(index));
}

bool ReputationState::applicable(const FactionDefinition& def, std::uint8_t race, std::uint8_t cls) {
    for (std::size_t pair = 0; pair < 4; ++pair) {
        const auto raceMask = def.raceMasks[pair];
        const auto classMask = def.classMasks[pair];
        if (raceMask == 0 && classMask == 0) {
            continue;
        }
        if (maskMatches(raceMask, race) && maskMatches(classMask, cls)) {
            return true;
        }
    }
    return false;
}

std::int32_t ReputationState::total(const FactionDefinition* def, std::int32_t standing) const {
    if (def == nullptr) {
        return 0;
    }
    std::int32_t value = standing;
    for (std::size_t pair = 0; pair < 4; ++pair) {
        const auto raceMask = def->raceMasks[pair];
        const auto classMask = def->classMasks[pair];
        if (raceMask == 0 && classMask == 0) {
            continue;
        }
        if ((raceMask == 0 || maskMatches(raceMask, m_race)) && (classMask == 0 || maskMatches(classMask, m_cls))) {
            value = def->bases[pair] + standing; // later matches overwrite, as in 0x005D2BC0
        }
    }
    return value;
}

int ReputationState::rankForStanding(std::int32_t standing) {
    // 0x005E1460's exact ladder, matching rankOf without a race/class base.
    if (standing > 41999) {
        return 7;
    }
    if (standing > 20999) {
        return 6;
    }
    if (standing > 8999) {
        return 5;
    }
    if (standing > 2999) {
        return 4;
    }
    if (standing >= 0) {
        return 3;
    }
    if (standing >= -3000) {
        return 2;
    }
    return standing > -6001 ? 1 : 0;
}

int ReputationState::rankOf(const FactionDefinition* def, std::int32_t standing) const {
    const std::int32_t value = total(def, standing);
    if (value > 41999) {
        return 7;
    }
    if (value > 20999) {
        return 6;
    }
    if (value > 8999) {
        return 5;
    }
    if (value > 2999) {
        return 4;
    }
    if (value >= 0) {
        return 3;
    }
    if (value >= -3000) {
        return 2;
    }
    return value > -6001 ? 1 : 0;
}

void ReputationState::addHeader(std::uint32_t id) {
    if (m_headerById.contains(id)) {
        return;
    }
    Header header;
    header.id = id;
    header.name = std::string(headerName(id));
    if (const FactionDefinition* def = definition(id); def != nullptr) {
        header.parent = def->parent;
        header.name = def->name;
    }
    // 0x005D2BC0 collapses the inactive header at first, but only when it has a row.
    header.collapsed = id == kInactiveHeader;
    m_headerById.emplace(id, m_headers.size());
    m_headers.push_back(std::move(header));
}

// NOLINTBEGIN(readability-function-cognitive-complexity) the stages are 0x005D2BC0's passes in their original
// order: base lookup, raw rows, parent headers, header rows, visibility and sorting.
void ReputationState::rebuild(std::span<const net::FactionStanding> standings, std::uint8_t race, std::uint8_t cls,
                              std::int32_t watchedIndex) {
    m_race = race;
    m_cls = cls;
    m_watchedIndex = watchedIndex;
    m_standings.assign(standings.begin(), standings.end());
    m_byIndex.fill(nullptr);
    // 0x005D2BC0 walks Faction.dbc from its last row to its first: the lowest id for an index wins.
    for (const auto& def : m_definitions | std::views::reverse) {
        if (def.reputationIndex >= 0 && std::cmp_less(def.reputationIndex, net::kFactionCount) &&
            applicable(def, race, cls)) {
            m_byIndex.at(static_cast<std::size_t>(def.reputationIndex)) = &def;
        }
    }

    m_headers.clear();
    m_headerById.clear();
    m_raw.clear();
    m_visible.clear();

    // One row per visible standing record. 0x005D2BC0 adds a faction to the raw list only when one of its
    // race/class pairs applies and the server's visible flag (0x1) is set.
    for (const auto& def : m_definitions | std::views::reverse) {
        const auto index = static_cast<std::size_t>(def.reputationIndex);
        if (def.reputationIndex < 0 || index >= m_standings.size() || !applicable(def, race, cls)) {
            continue;
        }
        if ((m_standings[index].flags & kVisible) == 0 || (m_standings[index].flags & kHidden) != 0) {
            continue;
        }
        Row row;
        row.reputationIndex = def.reputationIndex;
        row.factionId = def.id;
        row.parent = def.parent;
        row.isHeader = (m_standings[index].flags & kHeader) != 0; // 0x005D08D0
        row.hasRep = false;
        for (std::size_t pair = 0; pair < 4; ++pair) {
            if (maskMatches(def.raceMasks[pair], race) && maskMatches(def.classMasks[pair], cls) &&
                (def.flags[pair] & 0x80) != 0) {
                row.hasRep = true;
            }
        }
        m_raw.push_back(row);
    }

    // Parent chains become headers (0x005D1490/0x005D01F0), and a faction that is a parent of a row is
    // itself a header row. FACTION_OTHER (id 0) is the root of unparented factions.
    for (const auto& row : m_raw) {
        std::uint32_t parent = row.parent;
        for (int guard = 0; guard < 64 && parent != kOtherHeader && parent != kInactiveHeader; ++guard) {
            addHeader(parent);
            const FactionDefinition* def = definition(parent);
            if (def == nullptr || def->parent == parent) {
                break;
            }
            parent = def->parent;
        }
    }
    addHeader(kOtherHeader);
    // 0x005D01F0 also appends a header row for a parent that is not itself in the standing list.
    for (const auto& header : m_headers) {
        if (header.id == kOtherHeader || header.id == kInactiveHeader) {
            continue;
        }
        const bool present =
            std::ranges::any_of(m_raw, [id = header.id](const Row& row) { return row.factionId == id; });
        if (present) {
            continue;
        }
        const FactionDefinition* def = definition(header.id);
        Row row;
        row.factionId = header.id;
        row.reputationIndex = def != nullptr ? def->reputationIndex : -1;
        row.parent = header.parent;
        row.isHeader = true;
        m_raw.push_back(row);
    }

    // The inactive header appears only when at least one visible row is inactive (0x005D2BC0's row -1).
    const bool anyInactive = std::ranges::any_of(m_raw, [&](const Row& row) {
        return row.reputationIndex >= 0 && static_cast<std::size_t>(row.reputationIndex) < m_standings.size() &&
               (m_standings.at(row.reputationIndex).flags & kInactive) != 0;
    });
    if (anyInactive) {
        addHeader(kInactiveHeader);
        Row row;
        row.factionId = kInactiveHeader;
        row.isHeader = true;
        row.parent = kInactiveHeader;
        m_raw.push_back(row);
    }

    sortHeaders();
    // Assign each row to its header after sorting; a header row belongs to its own header.
    for (auto& row : m_raw) {
        const std::uint32_t parent = row.isHeader ? row.factionId : row.parent;
        if (const auto it = m_headerById.find(parent); it != m_headerById.end()) {
            row.header = it->second;
        }
    }
    applyVisibility();
    sortRows();
    refreshVisible();
}
// NOLINTEND(readability-function-cognitive-complexity)

// NOLINTBEGIN(readability-function-cognitive-complexity) the comparator is the client's full header order
// (0x005D1710), kept in one place so the parent/root/name tie-breaks stay in that order.
void ReputationState::sortHeaders() {
    const auto empty = [this](std::uint32_t id) {
        return std::ranges::none_of(m_raw, [id](const Row& row) { return !row.isHeader && row.parent == id; });
    };
    const auto root = [this](std::uint32_t id) {
        std::uint32_t last = id;
        for (int guard = 0; guard < 64; ++guard) {
            const FactionDefinition* def = definition(last);
            const std::uint32_t parent = def != nullptr ? def->parent : kOtherHeader;
            if (parent == kOtherHeader || parent == kInactiveHeader || parent == last) {
                return last;
            }
            last = parent;
        }
        return last;
    };
    const auto name = [this](std::uint32_t id) {
        const auto it = m_headerById.find(id);
        return it != m_headerById.end() ? m_headers[it->second].name : std::string{};
    };
    std::ranges::stable_sort(m_headers, [&](const Header& a, const Header& b) {
        // 0x005D1710 puts a header after its own parent, before comparing anything else: Classic
        // (parent 0) comes before Alliance (parent Classic), whichever names they have.
        if (a.parent != kOtherHeader && a.parent == b.id) {
            return false;
        }
        if (b.parent != kOtherHeader && b.parent == a.id) {
            return true;
        }
        if (empty(a.id) != empty(b.id)) {
            return !empty(a.id);
        }
        const std::string ra = name(root(a.id));
        const std::string rb = name(root(b.id));
        if (iless(ra, rb)) {
            return true;
        }
        if (iless(rb, ra)) {
            return false;
        }
        const std::string na = name(a.id);
        const std::string nb = name(b.id);
        if (iless(na, nb)) {
            return true;
        }
        if (iless(nb, na)) {
            return false;
        }
        return static_cast<int>(a.id) < static_cast<int>(b.id);
    });
    m_headerById.clear();
    for (std::size_t i = 0; i < m_headers.size(); ++i) {
        m_headerById.emplace(m_headers[i].id, i);
    }
}
// NOLINTEND(readability-function-cognitive-complexity)

// 0x005D02F0: group by header, headers before their children, then by localized name.
void ReputationState::sortRows() {
    const auto name = [this](const Row& row) -> std::string_view {
        if (row.factionId == kInactiveHeader) {
            return headerName(kInactiveHeader);
        }
        const FactionDefinition* def = definition(row.factionId);
        return def != nullptr ? std::string_view{def->name} : std::string_view{};
    };
    std::ranges::stable_sort(m_raw, [&](const Row& a, const Row& b) {
        if (a.header != b.header) {
            return a.header < b.header;
        }
        if (a.isHeader != b.isHeader) {
            return a.isHeader;
        }
        if (iless(name(a), name(b))) {
            return true;
        }
        if (iless(name(b), name(a))) {
            return false;
        }
        return a.factionId < b.factionId;
    });
}

bool ReputationState::hiddenByParent(std::size_t header) const {
    std::uint32_t id = m_headers.at(header).id;
    for (int guard = 0; guard < 64; ++guard) {
        const auto& h = m_headers.at(m_headerById.at(id));
        if (h.collapsed) {
            return true;
        }
        if (h.parent == kInactiveHeader || h.parent == h.id || h.parent == kOtherHeader) {
            return false;
        }
        id = h.parent;
        if (!m_headerById.contains(id)) {
            return false;
        }
    }
    return false;
}

void ReputationState::applyVisibility() {
    for (auto& row : m_raw) {
        row.visible = !hiddenByParent(row.header);
        if (row.isHeader) {
            row.visible = false; // set below, once the children are known
        }
    }
    for (const auto& header : m_headers) {
        bool hasChild = false;
        for (const auto& row : m_raw) {
            if (!row.isHeader && row.parent == header.id && row.visible) {
                hasChild = true;
                break;
            }
        }
        // A Faction.dbc row that is itself a header (flags bit 0x8) is shown even when it has no
        // children: Classic's header is a standalone row in the original's list.
        const bool hasHeaderRow = std::ranges::any_of(m_raw, [id = header.id](const Row& row) {
            return row.isHeader && row.factionId == id && row.reputationIndex >= 0;
        });
        if (!hasChild && !hasHeaderRow) {
            continue;
        }
        for (auto& row : m_raw) {
            if (row.isHeader && row.factionId == header.id) {
                row.visible = !hiddenByParent(row.header);
            }
        }
    }
}

// 0x005D1880 keeps the raw rows and counts only the visible ones: collapsing must not lose the rows.
void ReputationState::refreshVisible() {
    m_visible.clear();
    for (const auto& row : m_raw) {
        if (row.visible) {
            m_visible.push_back(row);
        }
    }
}

FactionInfo ReputationState::makeInfo(const Row& row) const {
    FactionInfo out;
    const FactionDefinition* def = definition(row.factionId);
    out.name = def != nullptr ? def->name : std::string(headerName(row.factionId));
    if (def != nullptr) {
        out.description = def->description;
    }
    const bool hasStanding =
        row.reputationIndex >= 0 && static_cast<std::size_t>(row.reputationIndex) < m_standings.size();
    const std::int32_t standing = hasStanding ? m_standings.at(row.reputationIndex).standing : 0;
    const std::uint8_t flags = hasStanding ? m_standings.at(row.reputationIndex).flags : 0;
    const std::int32_t value = total(def, standing);
    const int rank = rankOf(def, standing);
    out.standingID = rank + 1;
    out.barMin = kBarMin.at(rank);
    out.barMax = kBarMax.at(rank);
    out.barValue = value;
    out.atWarWith = (flags & kAtWar) != 0;
    out.canToggleAtWar = value >= -3000 && (flags & kNoToggle) == 0;
    const auto header = m_headerById.find(row.factionId);
    out.isHeader = row.isHeader || header != m_headerById.end();
    if (header != m_headerById.end()) {
        out.isCollapsed = m_headers.at(header->second).collapsed;
    }
    out.hasRep = row.hasRep && def != nullptr && def->reputationIndex >= 0;
    out.isWatched = row.reputationIndex == m_watchedIndex && m_watchedIndex >= 0;
    // isChild asks the row's *header* (0x005D06E0), not its parent: an Alliance city's header is
    // Alliance, whose own parent is Classic, while Alliance's header is itself a child of Classic.
    if (row.header < m_headers.size()) {
        out.isChild =
            m_headers.at(row.header).parent != kOtherHeader && m_headers.at(row.header).parent != kInactiveHeader;
    }
    return out;
}

std::optional<FactionInfo> ReputationState::info(int index) const {
    if (index < 1 || static_cast<std::size_t>(index) > m_visible.size()) {
        return std::nullopt;
    }
    return makeInfo(m_visible.at(static_cast<std::size_t>(index - 1)));
}

std::optional<FactionInfo> ReputationState::infoById(std::uint32_t id) const {
    const FactionDefinition* def = definition(id);
    if (def == nullptr) {
        return std::nullopt;
    }
    Row row;
    row.factionId = id;
    row.reputationIndex = def->reputationIndex;
    row.parent = def->parent;
    row.isHeader = m_headerById.contains(id);
    const std::uint32_t headerId = row.isHeader ? id : row.parent;
    if (const auto h = m_headerById.find(headerId); h != m_headerById.end()) {
        row.header = h->second;
    }
    for (std::size_t pair = 0; pair < 4; ++pair) {
        if (maskMatches(def->raceMasks[pair], m_race) && maskMatches(def->classMasks[pair], m_cls) &&
            (def->flags[pair] & 0x80) != 0) {
            row.hasRep = true;
        }
    }
    return makeInfo(row);
}

std::optional<WatchedFactionInfo> ReputationState::watchedInfo() const {
    const FactionDefinition* def = definitionForIndex(m_watchedIndex);
    if (def == nullptr || m_standings.size() <= static_cast<std::size_t>(m_watchedIndex)) {
        return std::nullopt;
    }
    const std::int32_t standing = m_standings.at(m_watchedIndex).standing;
    const int rank = rankOf(def, standing);
    return WatchedFactionInfo{
        .name = def->name,
        .standingID = rank + 1,
        .barMin = kBarMin.at(rank),
        .barMax = kBarMax.at(rank),
        .barValue = total(def, standing),
    };
}

std::optional<std::uint32_t> ReputationState::factionIdAt(int index) const {
    if (index < 1 || static_cast<std::size_t>(index) > m_visible.size()) {
        return std::nullopt;
    }
    return m_visible.at(static_cast<std::size_t>(index - 1)).factionId;
}

std::optional<std::uint32_t> ReputationState::factionIdForIndex(int index) const {
    const FactionDefinition* def = definitionForIndex(index);
    return def != nullptr ? std::optional(def->id) : std::nullopt;
}

std::optional<int> ReputationState::reputationIndexAt(int index) const {
    if (index < 1 || static_cast<std::size_t>(index) > m_visible.size()) {
        return std::nullopt;
    }
    const auto value = m_visible.at(static_cast<std::size_t>(index - 1)).reputationIndex;
    return value >= 0 ? std::optional<int>(value) : std::nullopt;
}

bool ReputationState::headerAt(int index) const {
    const auto rowInfo = info(index);
    return rowInfo.has_value() && rowInfo->isHeader;
}

bool ReputationState::inactiveAt(int index) const {
    const auto repIndex = reputationIndexAt(index);
    if (!repIndex) {
        return false;
    }
    return m_standings.size() > static_cast<std::size_t>(*repIndex) &&
           (m_standings.at(static_cast<std::size_t>(*repIndex)).flags & kInactive) != 0;
}

int ReputationState::selectedIndex() const {
    for (std::size_t i = 0; i < m_visible.size(); ++i) {
        if (m_visible[i].factionId == m_selected) {
            return static_cast<int>(i + 1);
        }
    }
    return 0;
}

void ReputationState::setCollapsed(std::uint32_t headerId, bool collapsed) {
    const auto it = m_headerById.find(headerId);
    if (it == m_headerById.end()) {
        return;
    }
    m_headers.at(it->second).collapsed = collapsed;
    // 0x005D1D20 applies the change to the header's descendants too.
    for (auto& header : m_headers) {
        std::uint32_t parent = header.parent;
        for (int guard = 0; guard < 64; ++guard) {
            if (parent == headerId) {
                header.collapsed = collapsed;
                break;
            }
            const FactionDefinition* def = definition(parent);
            if (def == nullptr || def->parent == parent) {
                break;
            }
            parent = def->parent;
        }
    }
    applyVisibility();
    sortRows();
    refreshVisible();
}

void ReputationState::setAllCollapsed(bool collapsed) {
    for (auto& header : m_headers) {
        header.collapsed = collapsed;
    }
    applyVisibility();
    sortRows();
    refreshVisible();
}

// The standing 0x005D05B0 reads: the faction's reputation index's base plus what the server sent, 0 for a
// faction without one.
std::int32_t ReputationState::current(const FactionDefinition& def) const {
    if (def.reputationIndex < 0 || !std::cmp_less(def.reputationIndex, net::kFactionCount)) {
        return 0;
    }
    const auto index = static_cast<std::size_t>(def.reputationIndex);
    const std::int32_t standing = index < m_standings.size() ? m_standings[index].standing : 0;
    const auto* owner = definitionForIndex(def.reputationIndex);
    return total(owner != nullptr ? owner : &def, standing);
}

namespace {

// 0x0058C790's rank caps: the standing the row would reach, clamped to the cap; nothing when it starts past the cap.
// The caps are compared x 100 with the standing in whole points, as the client does.
std::optional<std::int32_t> cappedStanding(std::int32_t now, std::int32_t amount, std::int32_t capUp,
                                           std::int32_t capDown) {
    const std::int32_t next = now + amount;
    if (amount < 1) {
        if (capDown < 0 || !std::cmp_less(capDown, kRankFloor.size())) {
            return next;
        }
        const std::int32_t limit = kRankFloor[static_cast<std::size_t>(capDown)] * 100;
        if (std::min(now, limit) < next) {
            return next;
        }
        return now < limit ? std::nullopt : std::optional(limit);
    }
    if (capUp < 0 || !std::cmp_less(capUp + 1, kRankFloor.size())) {
        return next;
    }
    const std::int32_t limit = kRankFloor[static_cast<std::size_t>(capUp) + 1] * 100 - 100;
    if (next < std::max(now, limit)) {
        return next;
    }
    return limit < now ? std::nullopt : std::optional(limit);
}

// x87 FILD/FMUL/FISTP: the exact product, rounded to nearest even.
std::int32_t spillShare(std::int32_t amount, float mod) {
    return static_cast<std::int32_t>(std::llrint(static_cast<long double>(amount) * mod));
}

} // namespace

// orig: QuestFrame_AddReputationRow @ 0x0058C790 (docs/re/quests.md "Reward reputations"). The row keeps the uncapped
// amount. The recursion adds a row at each level, so it stops within ten rows.
// NOLINTNEXTLINE(misc-no-recursion) the client's own recursion, bounded by the ten rows
void ReputationState::addRewardRow(ReputationRewardRows& out, std::uint32_t faction, std::int32_t amount,
                                   std::int32_t capUp, std::int32_t capDown, std::uint32_t from, bool noSpill) const {
    const auto* def = definition(faction);
    if (def == nullptr) {
        return;
    }
    const std::int32_t now = current(*def);
    const auto next = cappedStanding(now, amount, capUp, capDown);
    if (!next || *next == now || out.count >= out.rows.size()) {
        return;
    }
    out.rows.at(out.count++) = {.faction = faction, .amount = amount};
    if (noSpill) {
        return;
    }
    if (def->parent != 0 && def->parent != from) {
        if (const std::int32_t up = spillShare(amount, def->parentMods[1]); up != 0) {
            addRewardRow(out, def->parent, up, def->parentCaps[1], -1, def->id, false);
        }
    }
    const auto children = m_children.find(def->id);
    if (children == m_children.end()) {
        return;
    }
    for (const std::size_t i : children->second) {
        const auto& child = m_definitions[i];
        if (child.id == from) {
            continue;
        }
        if (const std::int32_t down = spillShare(amount, child.parentMods[0]); down != 0) {
            addRewardRow(out, child.id, down, child.parentCaps[0], -1, def->id, false);
        }
    }
}

// orig: QuestFrame_SetReputationRows @ 0x0058D050
ReputationRewardRows ReputationState::rewardRows(std::span<const QuestRewardReputation> rewards,
                                                 std::uint32_t mask) const {
    ReputationRewardRows out;
    for (std::size_t i = 0; i < rewards.size() && i < kRewardBits.size(); ++i) {
        const auto& reward = rewards[i];
        const auto* def = definition(reward.faction);
        if (def == nullptr) {
            continue;
        }
        // QuestFactionReward row 1 for a positive value id, 2 for a negative one; the amount by its absolute value.
        const auto table = m_questRewards.find(reward.valueId < 0 ? 2U : 1U);
        const std::uint32_t column = reward.valueId < 0 ? 0U - static_cast<std::uint32_t>(reward.valueId)
                                                        : static_cast<std::uint32_t>(reward.valueId);
        if (table == m_questRewards.end() || column >= table->second.size()) {
            continue;
        }
        const std::int32_t amount = table->second[column];
        if (amount == 0) {
            continue;
        }
        addRewardRow(out, def->id, reward.override != 0 ? reward.override : amount * 100, -1, -1, 0,
                     (kRewardBits[i] & mask) != 0);
    }
    return out;
}

} // namespace ow::ui
