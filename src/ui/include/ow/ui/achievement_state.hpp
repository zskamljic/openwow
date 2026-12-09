#pragma once
/// @file achievement_state.hpp
/// The client's achievement state (AchievementInfo.cpp; docs/re/achievements.md, T-0618): Achievement.dbc,
/// Achievement_Category.dbc and Achievement_Criteria.dbc as the client keeps them, the player's and the comparison
/// unit's completed achievements and criteria progress, and the tracked achievements. The packets come from the
/// session in arrival order (GameWorld::takeAchievementPackets); the Lua functions are achievement_api.cpp.

#include "ow/net/achievement.hpp"
#include "ow/ui/item_state.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ow::db {
class Database;
}

namespace ow::ui {

class GameWorld;

/// Achievement.dbc's row as the client keeps it (0x38 bytes; the strings in the client's locale).
struct AchievementRecord {
    std::int32_t id = 0;
    std::int32_t faction = -1; ///< -1 both, 0 Horde, 1 Alliance
    std::int32_t map = -1;
    std::int32_t previous = 0;       ///< +0xC
    std::string name;                ///< +0x10
    std::string description;         ///< +0x14
    std::int32_t category = 0;       ///< +0x18
    std::int32_t points = 0;         ///< +0x1C
    std::int32_t order = 0;          ///< +0x20
    std::uint32_t flags = 0;         ///< +0x24
    std::string icon;                ///< +0x28 as SpellIcon.dbc's texture; empty without a row
    std::string reward;              ///< +0x2C
    std::int32_t requiredCount = 0;  ///< +0x30
    std::int32_t sharesCriteria = 0; ///< +0x34
};

/// Achievement_Category.dbc's row (0x10 bytes).
struct AchievementCategoryRecord {
    std::int32_t id = 0;
    std::int32_t parent = -1;
    std::string name;
    std::int32_t order = 0;
};

/// Achievement_Criteria.dbc's row (0x3C bytes); the fields the client's UI code reads.
struct AchievementCriteriaRecord {
    std::int32_t id = 0;
    std::int32_t achievement = 0; ///< +4
    std::int32_t type = 0;        ///< +8
    std::int32_t asset = 0;       ///< +0xC
    std::int32_t quantity = 0;    ///< +0x10
    std::string description;      ///< +0x24
    std::uint32_t flags = 0;      ///< +0x28
    std::int32_t timerTime = 0;   ///< +0x34
};

/// Achievement flags and criteria flags the client tests (docs/re/achievements.md "Data").
namespace achievementFlag {
inline constexpr std::uint32_t kStatistic = 0x1;
inline constexpr std::uint32_t kHidden = 0x2;
inline constexpr std::uint32_t kNoVisual = 0x4;
inline constexpr std::uint32_t kSum = 0x8;
inline constexpr std::uint32_t kMax = 0x10;
inline constexpr std::uint32_t kCount = 0x20;
inline constexpr std::uint32_t kAverage = 0x40;
inline constexpr std::uint32_t kBar = 0x80;
inline constexpr std::uint32_t kMaxUnique = 0x400;
inline constexpr std::uint32_t kHiddenUntilEarned = 0x800;
inline constexpr std::uint32_t kNoCriteriaProgress = kMax | kCount | kBar; // 0xB0
} // namespace achievementFlag
namespace criteriaFlag {
inline constexpr std::uint32_t kBar = 0x1;
inline constexpr std::uint32_t kHidden = 0x2;
inline constexpr std::uint32_t kDate = 0x10;
inline constexpr std::uint32_t kMoney = 0x20;
} // namespace criteriaFlag

inline constexpr std::int32_t kStatisticsCategory = 1;
inline constexpr std::int32_t kFeatsOfStrengthCategory = 81;

/// The three tables (orig: the globals 0x00AD3064.., 0x00AD30AC.., 0x00AD3088..) in file order, and each
/// achievement's criteria (orig: the hash 0x00C207C0 that 0x005B6DF0 fills at world entry).
class AchievementCatalog {
public:
    AchievementCatalog() = default;
    AchievementCatalog(std::vector<AchievementRecord> achievements, std::vector<AchievementCategoryRecord> categories,
                       std::vector<AchievementCriteriaRecord> criteria);
    /// From the database (enUS strings, as every other table the UI reads); a table that does not load is empty.
    [[nodiscard]] static AchievementCatalog load(const db::Database& db);

    [[nodiscard]] std::span<const AchievementRecord> achievements() const { return m_achievements; }
    [[nodiscard]] std::span<const AchievementCategoryRecord> categories() const { return m_categories; }
    [[nodiscard]] const AchievementRecord* achievement(std::int32_t id) const;
    [[nodiscard]] const AchievementCategoryRecord* category(std::int32_t id) const;
    [[nodiscard]] const AchievementCriteriaRecord* criteria(std::int32_t id) const;

    /// The criteria the Lua functions walk for `id` (0x005B6DF0's lists: Achievement_Criteria rows with that
    /// achievement and a type below 0x7C, in file order), or those of the achievement it shares criteria with
    /// (+0x34). Null when `id`, or the one it shares with, is no achievement (the hash has no entry).
    [[nodiscard]] const std::vector<const AchievementCriteriaRecord*>* criteriaListOf(std::int32_t id) const;

    /// 0x005B0D50: the achievement's category exists, is not Statistics and has no Statistics above it.
    [[nodiscard]] bool isAchievement(std::int32_t id) const;
    /// 0x005B0DE0: the criterion's achievement's category is Statistics or has Statistics above it.
    [[nodiscard]] bool isStatisticCriteria(std::int32_t criteriaId) const;
    /// Whether the category's parent chain (from its parent up) reaches Statistics (0x005B14B0's test).
    [[nodiscard]] bool underStatistics(const AchievementCategoryRecord& c) const;

private:
    std::vector<AchievementRecord> m_achievements;
    std::vector<AchievementCategoryRecord> m_categories;
    std::vector<AchievementCriteriaRecord> m_criteria;
    std::unordered_map<std::int32_t, std::size_t> m_achievementById, m_categoryById, m_criteriaById;
    std::unordered_map<std::int32_t, std::vector<const AchievementCriteriaRecord*>> m_criteriaOf;
};

/// A criterion's progress (orig: CLIENT_ACHIEVEMENT_CRITERIA, 0x50 bytes).
struct AchievementProgress {
    std::uint32_t id = 0;      ///< +8
    std::uint64_t counter = 0; ///< +0x10
    std::uint32_t flags = 0;   ///< +0x18
    net::AchievementDate date; ///< +0x1C
    std::uint64_t player = 0;  ///< +0x40
    std::int64_t started = 0;  ///< +0x48: time() at arrival minus the packet's first time
    std::int64_t updated = 0;  ///< +0x4C: time() at arrival minus the second
};

/// A completed achievement (orig: CLIENT_ACHIEVEMENTS, 0x2C bytes).
struct AchievementCompleted {
    std::uint32_t id = 0;      ///< +8
    net::AchievementDate date; ///< +0xC
};

/// One unit's lists: the player's (0x00ACFDA0, 0x00ACFDAC, 0x00ACFDB8) or the comparison unit's (0x00ACFDC4,
/// 0x00ACFDD0, 0x00ACFDDC).
struct AchievementBook {
    std::vector<AchievementProgress> progress;
    std::vector<AchievementProgress> latestStats; ///< newest first
    std::vector<AchievementCompleted> completed;  ///< newest first (0x005B28D0's order)

    [[nodiscard]] const AchievementProgress* findProgress(std::uint32_t criteria) const;
    [[nodiscard]] const AchievementCompleted* findCompleted(std::uint32_t achievement) const;
    void clear() { *this = {}; }
};

class AchievementState {
public:
    struct Event {
        std::string name;
        std::vector<EventArg> args;
    };
    using Clock = std::function<std::int64_t()>;

    /// `clock` is the client's time() (0x0088B821); tests pass their own.
    explicit AchievementState(Clock clock = {});

    void setCatalog(AchievementCatalog catalog);
    [[nodiscard]] const AchievementCatalog& catalog() const { return m_catalog; }

    /// Once per frame in the world: the tables from the world's database the first time, then the session's packets
    /// in order, with the events their handlers fire.
    [[nodiscard]] std::vector<Event> sync(GameWorld& world);
    /// One packet as its handler (docs/re/achievements.md "Packets"); `self` is the active player's guid.
    void apply(const net::AchievementPacket& packet, std::uint64_t self, std::vector<Event>& out);

    /// g_canShowAchievementUI (0x00C1F454): set by the first criteria or all-data packet.
    [[nodiscard]] bool canShowUI() const { return m_canShow; }
    [[nodiscard]] const AchievementBook& player() const { return m_player; }
    [[nodiscard]] const AchievementBook& comparison() const { return m_comparison; }

    /// The comparison unit (0x00C1F458): SetAchievementComparisonUnit sets it, ClearAchievementComparisonUnit only
    /// frees the comparison lists (0x005B2FB0).
    [[nodiscard]] std::uint64_t comparisonUnit() const { return m_comparisonUnit; }
    void setComparisonUnit(std::uint64_t guid) { m_comparisonUnit = guid; }
    void clearComparison() { m_comparison.clear(); }

    /// The tracked achievements (0x00ACFDE8), oldest first.
    [[nodiscard]] const std::vector<std::uint32_t>& tracked() const { return m_tracked; }
    [[nodiscard]] bool isTracked(std::uint32_t id) const;
    /// 0x005B23E0: true (and TRACKED_ACHIEVEMENT_UPDATE) when tracked or added; false with ten tracked.
    bool track(std::uint32_t id, std::vector<Event>& out);
    /// 0x005B24D0: drops every entry of `id`; TRACKED_ACHIEVEMENT_UPDATE when there was one.
    void untrack(std::uint32_t id, std::vector<Event>& out);
    /// The trackedAchievements cvar: read at login (0x005B3840, each token through track()), written at leaving
    /// the world (0x005B1FA0: the ids, space separated).
    void loadTracked(std::string_view value, std::vector<Event>& out);
    [[nodiscard]] std::string trackedValue() const;

    [[nodiscard]] std::int64_t now() const;

private:
    void setProgress(AchievementBook& book, const net::CriteriaProgress& p, std::int64_t now);
    void setCompleted(AchievementBook& book, std::uint32_t id, const net::AchievementDate& date) const;

    Clock m_clock;
    AchievementCatalog m_catalog;
    bool m_catalogLoaded = false;
    bool m_canShow = false;
    AchievementBook m_player, m_comparison;
    std::uint64_t m_comparisonUnit = 0;
    std::vector<std::uint32_t> m_tracked;
};

/// 0x0076C890: every field equal where both are set.
[[nodiscard]] bool sameAchievementDate(const net::AchievementDate& a, const net::AchievementDate& b);
/// 0x0076C7B0: `a` is later than `b` (year, month, day, weekday, hour, minute; fields either side has unset skip).
[[nodiscard]] bool laterAchievementDate(const net::AchievementDate& a, const net::AchievementDate& b);

} // namespace ow::ui
