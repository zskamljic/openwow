/// @file achievement_state.cpp
/// The achievement tables, lists and packets (AchievementInfo.cpp; docs/re/achievements.md, T-0618).

#include "ow/ui/achievement_state.hpp"

#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/ui/game_world.hpp"

#include <algorithm>
#include <array>
#include <ctime>
#include <utility>

namespace ow::ui {

namespace {

namespace schema = db::schema;
using Kind = net::AchievementPacket::Kind;

constexpr std::int32_t kCriteriaTypes = 0x7C; // 0x005B6DF0 keeps the criteria of the types below this
constexpr std::size_t kMaxTracked = 10;       // 0x005B23E0
constexpr int kLatestScan = 5;                // 0x005B2520 / 0x005B2CB0: the old entries looked at

// The trackedAchievements cvar (0x00766F70 / 0x00766720): "v\x01", then three characters per id in base 93 from
// '#'; ids from 93^3 up are not written, nor ids once the buffer reached 0xFD characters.
constexpr std::array<char, 2> kTrackedHeader{'v', '\x01'};
constexpr int kBase = 93;
constexpr int kDigit0 = '#';
constexpr std::uint32_t kMaxTrackedId = kBase * kBase * kBase; // 0xC4605
constexpr std::size_t kTrackedCap = 0xFD;
// The format before the header (0x00766F00): three characters per id in base 220 from '#'.
constexpr int kOldBase = 220;

template <class Record>
const Record* byId(const std::vector<Record>& rows, const std::unordered_map<std::int32_t, std::size_t>& index,
                   std::int32_t id) {
    const auto it = index.find(id);
    return it != index.end() ? &rows[it->second] : nullptr;
}

const std::vector<const AchievementCriteriaRecord*>& noCriteria() {
    static const std::vector<const AchievementCriteriaRecord*> none;
    return none;
}

// 0x0076C890's or 0x0076C7B0's field test: either side unset (negative) does not count.
bool bothSet(std::int32_t a, std::int32_t b) { return a >= 0 && b >= 0; }

} // namespace

// ---- the tables -----------------------------------------------------------------------------------------------

AchievementCatalog::AchievementCatalog(std::vector<AchievementRecord> achievements,
                                       std::vector<AchievementCategoryRecord> categories,
                                       std::vector<AchievementCriteriaRecord> criteria)
    : m_achievements(std::move(achievements)), m_categories(std::move(categories)), m_criteria(std::move(criteria)) {
    // A repeated id keeps its first row, as the client's by-id array is filled in file order (the last write wins
    // there; no 3.3.5 table repeats an id).
    for (std::size_t i = 0; i < m_achievements.size(); ++i) {
        m_achievementById.try_emplace(m_achievements[i].id, i);
    }
    for (std::size_t i = 0; i < m_categories.size(); ++i) {
        m_categoryById.try_emplace(m_categories[i].id, i);
    }
    for (std::size_t i = 0; i < m_criteria.size(); ++i) {
        m_criteriaById.try_emplace(m_criteria[i].id, i);
    }
    // orig: 0x005B6DF0's second loop: each criterion whose achievement exists and whose type is below 0x7C joins
    // that achievement's list, in file order.
    for (const auto& c : m_criteria) {
        if (achievement(c.achievement) != nullptr && c.type >= 0 && c.type < kCriteriaTypes) {
            m_criteriaOf[c.achievement].push_back(&c);
        }
    }
}

AchievementCatalog AchievementCatalog::load(const db::Database& db) {
    std::vector<AchievementRecord> achievements;
    std::vector<AchievementCategoryRecord> categories;
    std::vector<AchievementCriteriaRecord> criteria;
    const auto icons = db.table<schema::SpellIcon>();
    if (const auto table = db.table<schema::Achievement>()) {
        achievements.reserve(table->get().size());
        for (const auto& row : table->get()) {
            AchievementRecord r{
                .id = row.getInt32(schema::Achievement::kId),
                .faction = row.getInt32(schema::Achievement::kFaction),
                .map = row.getInt32(schema::Achievement::kMap),
                .previous = row.getInt32(schema::Achievement::kPrevious),
                .name = std::string(row.getLocString(schema::Achievement::kTitle)),
                .description = std::string(row.getLocString(schema::Achievement::kDescription)),
                .category = row.getInt32(schema::Achievement::kCategory),
                .points = row.getInt32(schema::Achievement::kPoints),
                .order = row.getInt32(schema::Achievement::kOrder),
                .flags = row.getUInt32(schema::Achievement::kFlags),
                .icon = {},
                .reward = std::string(row.getLocString(schema::Achievement::kReward)),
                .requiredCount = row.getInt32(schema::Achievement::kRequiredCount),
                .sharesCriteria = row.getInt32(schema::Achievement::kSharesCriteria),
            };
            const auto icon = icons ? icons->get().find(row.getUInt32(schema::Achievement::kIcon)) : std::nullopt;
            if (icon) {
                r.icon = std::string(icon->getString(schema::SpellIcon::kTextureFilename));
            }
            achievements.push_back(std::move(r));
        }
    } else {
        log::warn("achievements: {}", table.error());
    }
    if (const auto table = db.table<schema::AchievementCategory>()) {
        for (const auto& row : table->get()) {
            categories.push_back({
                .id = row.getInt32(schema::AchievementCategory::kId),
                .parent = row.getInt32(schema::AchievementCategory::kParent),
                .name = std::string(row.getLocString(schema::AchievementCategory::kName)),
                .order = row.getInt32(schema::AchievementCategory::kOrder),
            });
        }
    } else {
        log::warn("achievements: {}", table.error());
    }
    if (const auto table = db.table<schema::AchievementCriteria>()) {
        criteria.reserve(table->get().size());
        for (const auto& row : table->get()) {
            criteria.push_back({
                .id = row.getInt32(schema::AchievementCriteria::kId),
                .achievement = row.getInt32(schema::AchievementCriteria::kAchievement),
                .type = row.getInt32(schema::AchievementCriteria::kType),
                .asset = row.getInt32(schema::AchievementCriteria::kAsset),
                .quantity = row.getInt32(schema::AchievementCriteria::kQuantity),
                .description = std::string(row.getLocString(schema::AchievementCriteria::kDescription)),
                .flags = row.getUInt32(schema::AchievementCriteria::kFlags),
                .timerTime = row.getInt32(schema::AchievementCriteria::kTimerTime),
            });
        }
    } else {
        log::warn("achievements: {}", table.error());
    }
    return {std::move(achievements), std::move(categories), std::move(criteria)};
}

const AchievementRecord* AchievementCatalog::achievement(std::int32_t id) const {
    return byId(m_achievements, m_achievementById, id);
}
const AchievementCategoryRecord* AchievementCatalog::category(std::int32_t id) const {
    return byId(m_categories, m_categoryById, id);
}
const AchievementCriteriaRecord* AchievementCatalog::criteria(std::int32_t id) const {
    return byId(m_criteria, m_criteriaById, id);
}

const std::vector<const AchievementCriteriaRecord*>* AchievementCatalog::criteriaListOf(std::int32_t id) const {
    const AchievementRecord* r = achievement(id);
    if (r == nullptr) {
        return nullptr;
    }
    if (r->sharesCriteria != 0) {
        r = achievement(r->sharesCriteria);
        if (r == nullptr) {
            return nullptr;
        }
    }
    const auto it = m_criteriaOf.find(r->id);
    return it != m_criteriaOf.end() ? &it->second : &noCriteria();
}

bool AchievementCatalog::underStatistics(const AchievementCategoryRecord& c) const {
    for (const auto* p = category(c.parent); p != nullptr; p = category(p->parent)) {
        if (p->id == kStatisticsCategory) {
            return true;
        }
    }
    return false;
}

// orig: 0x005B0D50
bool AchievementCatalog::isAchievement(std::int32_t id) const {
    const AchievementRecord* r = achievement(id);
    const AchievementCategoryRecord* c = r != nullptr ? category(r->category) : nullptr;
    return c != nullptr && c->id != kStatisticsCategory && !underStatistics(*c);
}

// orig: 0x005B0DE0
bool AchievementCatalog::isStatisticCriteria(std::int32_t criteriaId) const {
    const AchievementCriteriaRecord* crit = criteria(criteriaId);
    const AchievementRecord* r = crit != nullptr ? achievement(crit->achievement) : nullptr;
    const AchievementCategoryRecord* c = r != nullptr ? category(r->category) : nullptr;
    return c != nullptr && (c->id == kStatisticsCategory || underStatistics(*c));
}

// ---- the lists ------------------------------------------------------------------------------------------------

const AchievementProgress* AchievementBook::findProgress(std::uint32_t criteria) const {
    const auto it = std::ranges::find(progress, criteria, &AchievementProgress::id);
    return it != progress.end() ? &*it : nullptr;
}

const AchievementCompleted* AchievementBook::findCompleted(std::uint32_t achievement) const {
    const auto it = std::ranges::find(completed, achievement, &AchievementCompleted::id);
    return it != completed.end() ? &*it : nullptr;
}

// orig: 0x0076C890
bool sameAchievementDate(const net::AchievementDate& a, const net::AchievementDate& b) {
    for (std::size_t i = 0; i < 6; ++i) {
        if (bothSet(a.fields[i], b.fields[i]) && a.fields[i] != b.fields[i]) {
            return false;
        }
    }
    return true;
}

// orig: 0x0076C7B0 (`a` is `this`): year, then 0x0076C5E0 month, 0x0076C610 day, 0x0076C640 weekday, 0x0076C670
// hour, 0x0076C6A0 minute; the first set pair that differs decides.
bool laterAchievementDate(const net::AchievementDate& a, const net::AchievementDate& b) {
    for (std::size_t i = 6; i-- > 0;) {
        if (bothSet(a.fields[i], b.fields[i]) && a.fields[i] != b.fields[i]) {
            return a.fields[i] > b.fields[i];
        }
    }
    return false;
}

AchievementState::AchievementState(Clock clock) : m_clock(std::move(clock)) {}

void AchievementState::setCatalog(AchievementCatalog catalog) {
    m_catalog = std::move(catalog);
    m_catalogLoaded = true;
}

std::int64_t AchievementState::now() const {
    return m_clock ? m_clock() : static_cast<std::int64_t>(std::time(nullptr));
}

// orig: 0x005B28D0 (the player's, which needs the achievement's row) and 0x005B2AB0 (the comparison unit's, which
// does not; there a missing row just never stops the walk among equal dates).
void AchievementState::setCompleted(AchievementBook& book, std::uint32_t id, const net::AchievementDate& date) const {
    const bool comparison = &book == &m_comparison;
    const AchievementRecord* r = m_catalog.achievement(static_cast<std::int32_t>(id));
    if (r == nullptr && !comparison) {
        return;
    }
    auto& list = book.completed;
    if (const auto it = std::ranges::find(list, id, &AchievementCompleted::id); it != list.end()) {
        it->date = date;
        return;
    }
    // Newest first: past every entry at least as late; among equal dates, past those whose order is at least ours.
    const auto atLeast = [&date](const AchievementCompleted& e) {
        return sameAchievementDate(e.date, date) || laterAchievementDate(e.date, date);
    };
    std::size_t pos = 0;
    bool stop = false;
    while (pos < list.size() && atLeast(list[pos]) && !stop) {
        if (!sameAchievementDate(list[pos].date, date)) {
            ++pos;
            continue;
        }
        while (pos < list.size() && atLeast(list[pos]) && !stop) {
            const AchievementRecord* other = m_catalog.achievement(static_cast<std::int32_t>(list[pos].id));
            if (r == nullptr || other == nullptr || r->order <= other->order) {
                ++pos;
            } else {
                stop = true;
            }
        }
    }
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(pos), {.id = id, .date = date});
}

// orig: 0x005B2520 (the player's) and 0x005B2CB0 (the comparison unit's: no delete flag; the latest statistics
// drop an old entry only for the same criterion).
void AchievementState::setProgress(AchievementBook& book, const net::CriteriaProgress& p, std::int64_t now) {
    const bool comparison = &book == &m_comparison;
    auto it = std::ranges::find(book.progress, p.criteria, &AchievementProgress::id);
    if (it == book.progress.end()) {
        AchievementProgress fresh;
        fresh.id = p.criteria;
        book.progress.push_back(fresh);
        it = book.progress.end() - 1;
    }
    it->counter = p.counter;
    it->flags = p.flags;
    it->date = p.date;
    it->player = p.player;
    it->started = now - static_cast<std::int64_t>(p.elapsed);
    it->updated = now - static_cast<std::int64_t>(p.second);
    if (!comparison && (p.flags & 1U) != 0) {
        book.progress.erase(it);
        return;
    }
    if (!m_catalog.isStatisticCriteria(static_cast<std::int32_t>(p.criteria))) {
        return;
    }
    auto& latest = book.latestStats;
    latest.insert(latest.begin(), *it);
    const AchievementCriteriaRecord* mine = m_catalog.criteria(static_cast<std::int32_t>(p.criteria));
    std::size_t i = 1; // the old head
    for (int step = 0; step < kLatestScan; ++step) {
        if (i >= latest.size()) {
            return;
        }
        if (comparison) {
            if (latest[i].id == p.criteria) {
                latest.erase(latest.begin() + static_cast<std::ptrdiff_t>(i));
                return;
            }
            ++i;
            continue;
        }
        // A criterion without a row does not move the walk on (0x005B2520 only steps past a row it read).
        const AchievementCriteriaRecord* old = m_catalog.criteria(static_cast<std::int32_t>(latest[i].id));
        if (old == nullptr) {
            continue;
        }
        if (latest[i].id == p.criteria || old->achievement == mine->achievement) {
            latest.erase(latest.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
        ++i;
    }
    if (i < latest.size()) {
        latest.erase(latest.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

std::vector<AchievementState::Event> AchievementState::sync(GameWorld& world) {
    std::vector<Event> out;
    const auto packets = world.takeAchievementPackets();
    if (packets.empty()) {
        return out;
    }
    if (!m_catalogLoaded) {
        if (const db::Database* db = world.database()) {
            setCatalog(AchievementCatalog::load(*db));
        }
    }
    for (const auto& p : packets) {
        apply(p, world.player(), out);
    }
    return out;
}

// NOLINTBEGIN(readability-function-cognitive-complexity) one case per packet handler
void AchievementState::apply(const net::AchievementPacket& packet, std::uint64_t self, std::vector<Event>& out) {
    const auto trackedUpdate = [&out](std::int32_t id) {
        out.push_back({.name = "TRACKED_ACHIEVEMENT_UPDATE", .args = {static_cast<double>(id)}});
    };
    // A timed criterion's TRACKED_ACHIEVEMENT_UPDATE "%d%d%d%d" (0x005B3257, 0x005B343E).
    const auto timed = [&out](const AchievementCriteriaRecord& c, std::uint32_t elapsed) {
        out.push_back({
            .name = "TRACKED_ACHIEVEMENT_UPDATE",
            .args =
                {
                    static_cast<double>(c.achievement),
                    static_cast<double>(c.id),
                    static_cast<double>(static_cast<std::int32_t>(elapsed)),
                    static_cast<double>(c.timerTime),
                },
        });
    };
    switch (packet.kind) {
    case Kind::Earned: { // orig: 0x005B3020
        const auto& e = packet.earned;
        if (e.player == self) {
            setCompleted(m_player, e.achievement, e.date);
        }
        // Unless the achievement has flag 0x4, the client also starts an effect on that unit (0x006F9D70 /
        // 0x006F9260 kind 0xB), which openwow does not draw yet.
        if (m_catalog.achievement(static_cast<std::int32_t>(e.achievement)) != nullptr && e.quiet == 0 &&
            e.player == self) {
            untrack(e.achievement, out);
            out.push_back({.name = "ACHIEVEMENT_EARNED", .args = {static_cast<double>(e.achievement)}});
        }
        break;
    }
    case Kind::Criteria: { // orig: 0x005B3160
        m_canShow = true;
        if (packet.data.criteria.empty()) {
            break;
        }
        const auto& p = packet.data.criteria.front();
        setProgress(m_player, p, packet.now);
        out.push_back({.name = "CRITERIA_UPDATE", .args = {}});
        const AchievementCriteriaRecord* c = m_catalog.criteria(static_cast<std::int32_t>(p.criteria));
        if (c == nullptr) {
            break;
        }
        if (c->timerTime != 0) {
            timed(*c, p.elapsed);
            break;
        }
        for (const std::uint32_t id : std::vector(m_tracked)) {
            const AchievementRecord* t = m_catalog.achievement(static_cast<std::int32_t>(id));
            if (std::cmp_equal(id, c->achievement) || (t != nullptr && t->sharesCriteria == c->achievement)) {
                trackedUpdate(static_cast<std::int32_t>(id));
            }
        }
        break;
    }
    case Kind::All: // orig: 0x005B32F0 (nothing is cleared first)
        m_canShow = true;
        for (const auto& a : packet.data.achievements) {
            setCompleted(m_player, a.id, a.date);
        }
        for (const auto& p : packet.data.criteria) {
            setProgress(m_player, p, packet.now);
            const AchievementCriteriaRecord* c = m_catalog.criteria(static_cast<std::int32_t>(p.criteria));
            if (c != nullptr && c->timerTime != 0) {
                timed(*c, p.elapsed);
            }
        }
        out.push_back({.name = "CRITERIA_UPDATE", .args = {}});
        out.push_back({.name = "RECEIVED_ACHIEVEMENT_LIST", .args = {}});
        break;
    case Kind::Inspect: // orig: 0x005B34A0: kept only for the comparison unit (0x005B2AB0, 0x005B2CB0)
        if (packet.data.player == m_comparisonUnit) {
            for (const auto& a : packet.data.achievements) {
                setCompleted(m_comparison, a.id, a.date);
            }
            for (const auto& p : packet.data.criteria) {
                setProgress(m_comparison, p, packet.now);
            }
        }
        out.push_back({.name = "INSPECT_ACHIEVEMENT_READY", .args = {}});
        break;
    case Kind::CriteriaDeleted: // orig: 0x005B36F0
        if (const auto it = std::ranges::find(m_player.progress, packet.id, &AchievementProgress::id);
            it != m_player.progress.end()) {
            m_player.progress.erase(it);
            out.push_back({.name = "CRITERIA_UPDATE", .args = {}});
        }
        break;
    case Kind::AchievementDeleted: // orig: 0x005B3610
        if (const auto it = std::ranges::find(m_player.completed, packet.id, &AchievementCompleted::id);
            it != m_player.completed.end()) {
            m_player.completed.erase(it);
            out.push_back({.name = "ACHIEVEMENT_EARNED", .args = {static_cast<double>(packet.id)}});
        }
        break;
    }
}
// NOLINTEND(readability-function-cognitive-complexity)

// ---- tracking -------------------------------------------------------------------------------------------------

bool AchievementState::isTracked(std::uint32_t id) const { return std::ranges::contains(m_tracked, id); }

// orig: 0x005B23E0
bool AchievementState::track(std::uint32_t id, std::vector<Event>& out) {
    for (std::size_t i = 0; i < m_tracked.size(); ++i) {
        if (m_tracked[i] == id) {
            out.push_back({.name = "TRACKED_ACHIEVEMENT_UPDATE", .args = {static_cast<double>(id)}});
            return true;
        }
        if (i + 1 == kMaxTracked) {
            return false;
        }
    }
    m_tracked.push_back(id);
    out.push_back({.name = "TRACKED_ACHIEVEMENT_UPDATE", .args = {static_cast<double>(id)}});
    return true;
}

// orig: 0x005B24D0
void AchievementState::untrack(std::uint32_t id, std::vector<Event>& out) {
    if (std::erase(m_tracked, id) != 0) {
        out.push_back({.name = "TRACKED_ACHIEVEMENT_UPDATE", .args = {static_cast<double>(id)}});
    }
}

// orig: 0x005B3840 (0x00766F70 per id; 0x00766F00 converts the old format)
void AchievementState::loadTracked(std::string_view value, std::vector<Event>& out) {
    const auto digit = [](char c) { return static_cast<int>(c) - kDigit0; };
    std::vector<std::uint32_t> ids;
    if (value.size() >= 2 && value[0] == kTrackedHeader[0] && value[1] == kTrackedHeader[1]) {
        for (std::size_t i = 2; i + 3 <= value.size(); i += 3) {
            const int id = (digit(value[i]) * kBase + digit(value[i + 1])) * kBase + digit(value[i + 2]);
            ids.push_back(static_cast<std::uint32_t>(id));
        }
    } else {
        // The old format is rewritten through the writer (0x00766720), which drops what it cannot hold.
        std::size_t written = kTrackedHeader.size();
        for (std::size_t i = 0; i + 3 <= value.size(); i += 3) {
            const int id = (digit(value[i]) * kOldBase + digit(value[i + 1])) * kOldBase + digit(value[i + 2]);
            if (std::cmp_less(id, kMaxTrackedId) && written < kTrackedCap) {
                ids.push_back(static_cast<std::uint32_t>(id));
                written += 3;
            }
        }
    }
    for (const std::uint32_t id : ids) {
        if (id == 0) {
            break; // 0x00766F70's 0 is also its "no more"
        }
        track(id, out);
    }
}

// orig: 0x005B1FA0 -> 0x00766720
std::string AchievementState::trackedValue() const {
    std::string value(std::begin(kTrackedHeader), std::end(kTrackedHeader));
    for (const std::uint32_t id : m_tracked) {
        if (id >= kMaxTrackedId || value.size() >= kTrackedCap) {
            continue;
        }
        const auto n = static_cast<int>(id);
        value += static_cast<char>(n / (kBase * kBase) + kDigit0);
        value += static_cast<char>(n % (kBase * kBase) / kBase + kDigit0);
        value += static_cast<char>(n % kBase + kDigit0);
    }
    return value;
}

} // namespace ow::ui
