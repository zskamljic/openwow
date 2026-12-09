/// @file achievement_api.cpp
/// The achievement functions (T-0618): the client's table 0x00ACFC70 (AchievementInfo.cpp) over
/// AchievementState. docs/re/achievements.md "Lua".

#include "lua_helpers.hpp"
#include "money_text.hpp"

#include "ow/core/cvar.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/achievement_state.hpp"
#include "ow/ui/frame_script.hpp"
#include "ow/ui/quest_text.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace ow::ui {

namespace {

using lua::owner;
namespace af = achievementFlag;
namespace cf = criteriaFlag;
namespace uf = net::uf;

constexpr std::uint32_t kSecondsPerDay = 86400; // 0x15180
constexpr int kLatest = 5;                      // the GetLatest* functions push at most five

AchievementState& stateOf(lua_State* L) { return owner(L).environment().achievements; }
const AchievementCatalog& catalogOf(lua_State* L) { return stateOf(L).catalog(); }

/// lua_tonumber, truncated (Math_TruncateToInt); the functions that do not test lua_isnumber first read nil as 0.
int numberArg(lua_State* L, int arg) {
    const double value = lua_tonumber(L, arg);
    if (std::isnan(value)) {
        return 0;
    }
    return static_cast<int>(std::clamp(value, static_cast<double>(std::numeric_limits<int>::min()),
                                       static_cast<double>(std::numeric_limits<int>::max())));
}

/// A text through QuestTextParser_Parse (0x00579590) for the active player, as every string these functions push.
std::string expand(lua_State* L, std::string_view text) {
    return expandQuestText(text, questTextSubject(owner(L).environment()));
}

/// 0x006D6E90 for the unit `guid`: its race's faction template group, 0 Horde (0x4), 1 Alliance (0x2), else -1;
/// nullopt without the unit's object (then the functions skip the faction test).
std::optional<int> teamOf(lua_State* L, std::uint64_t guid) {
    const GameWorld* world = lua::worldOf(L);
    const object::Object* unit = world != nullptr && guid != 0 ? world->objects().find(guid) : nullptr;
    if (unit == nullptr) {
        return std::nullopt;
    }
    const int race = unit->byte(uf::UNIT_FIELD_BYTES_0, 0);
    for (const auto& r : owner(L).environment().races) {
        if (r.id != race) {
            continue;
        }
        if (r.factionGroup == "Horde") {
            return 0;
        }
        return r.factionGroup == "Alliance" ? 1 : -1;
    }
    return -1;
}
std::uint64_t self(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    return world != nullptr ? world->player() : 0;
}
bool factionAllows(const AchievementRecord& r, std::optional<int> team) {
    return !team || r.faction == -1 || r.faction == *team;
}

/// 0x005B37C0: a row whose previous is `id` is in the player's completed list.
bool hasCompletedSuccessor(const AchievementState& s, std::int32_t id) {
    return std::ranges::any_of(s.catalog().achievements(), [&s, id](const AchievementRecord& r) {
        return r.previous == id && s.player().findCompleted(static_cast<std::uint32_t>(r.id)) != nullptr;
    });
}

/// The client's test: the quantity sign-extended to 64 bits, compared unsigned (a negative one is never reached).
bool atLeast(std::uint64_t counter, std::int32_t quantity) {
    // NOLINTNEXTLINE(modernize-use-integer-sign-comparison) the client compares the sign-extended value unsigned
    return counter >= static_cast<std::uint64_t>(static_cast<std::int64_t>(quantity));
}

// ---- the quantity string (0x005B0EA0) --------------------------------------------------------------------------

/// The globals' "%d" codes filled in turn (the client's VsnprintfBuf with the global as the format).
std::string formatGlobal(lua_State* L, const std::string& name, std::initializer_list<std::int64_t> values) {
    std::string text = owner(L).globalText(name);
    std::size_t at = 0;
    for (const std::int64_t v : values) {
        at = text.find("%d", at);
        if (at == std::string::npos) {
            break;
        }
        const std::string digits = std::to_string(v);
        text.replace(at, 2, digits);
        at += digits.size();
    }
    return text;
}

/// Money as text: with the colorblindMode cvar 0x007E7EE0 ("%d%s" with the *_AMOUNT_SYMBOL globals), else
/// 0x007E7E10 (the *_AMOUNT_TEXTURE globals with the amount and two zeros); the parts joined by a space.
std::string moneyString(lua_State* L, std::int32_t copper) {
    const core::CVar* blind =
        owner(L).environment().cvars != nullptr ? owner(L).environment().cvars->find("colorblindMode") : nullptr;
    const bool symbols = blind != nullptr && blind->getInt() != 0;
    const auto part = [L, symbols](const char* global, std::int64_t amount) {
        if (symbols) {
            return std::format("{}{}", amount, owner(L).globalText(std::string(global) + "_SYMBOL"));
        }
        return formatGlobal(L, std::string(global) + "_TEXTURE", {amount, 0, 0});
    };
    if (copper == 0) {
        return part("COPPER_AMOUNT", 0);
    }
    return moneyText(copper, " ", part);
}

struct Quantity {
    std::uint64_t sum = 0;
    std::uint64_t max = 0;
    std::int32_t maxCriteria = -1;
    std::uint64_t count = 0;
    std::uint64_t counter = 0;                 ///< the node's (or the last matched node's) counter
    const AchievementProgress* node = nullptr; ///< its +8 and +0x4C are read
    std::uint32_t achievementFlags = 0;
    std::uint32_t criteriaFlags = 0;
    bool completed = false;
    const AchievementRecord* achievement = nullptr;
    const AchievementCriteriaRecord* criteria = nullptr;
    std::int32_t required = 0; ///< replaces the criterion's quantity after " / " when set
};

// NOLINTBEGIN(readability-function-cognitive-complexity) one branch per case of 0x005B0EA0, in its order
/// 0x005B0EA0: the text and the value it shows (the caller pushes the value as the quantity).
std::pair<std::string, std::uint64_t> quantityText(lua_State* L, const Quantity& q) {
    const auto& s = stateOf(L);
    const bool statistic = (q.achievementFlags & af::kStatistic) != 0;
    const auto zero = [statistic] { return std::string(statistic ? "--" : "0"); };
    const auto days = [&] -> std::uint32_t {
        return static_cast<std::uint32_t>(s.now() - q.node->updated) / kSecondsPerDay;
    };
    std::string text;
    std::uint64_t value = 0;
    if ((q.achievementFlags & af::kSum) != 0) {
        value = q.sum;
        long double average = 0.0L;
        if (q.node != nullptr && (q.achievementFlags & af::kAverage) != 0) {
            if (const std::uint32_t d = days(); d != 0) {
                average = static_cast<long double>(q.sum) / d;
                value = static_cast<std::uint64_t>(static_cast<std::int64_t>(average)); // _ftol2
            }
        }
        if ((q.criteriaFlags & cf::kMoney) != 0) {
            text = moneyString(L, static_cast<std::int32_t>(value));
        } else if (average != 0.0L) {
            text = std::format("{:.2f}", static_cast<double>(average));
        } else {
            text = value != 0 ? std::to_string(static_cast<std::int64_t>(value)) : zero();
        }
    } else if ((q.achievementFlags & af::kMax) != 0) {
        value = q.max;
        if (const auto* c = catalogOf(L).criteria(q.maxCriteria)) {
            text = statistic ? std::format("{} ({})", static_cast<std::int64_t>(value), c->description)
                             : std::to_string(static_cast<std::int64_t>(value));
        } else {
            text = value != 0 ? std::to_string(static_cast<std::int64_t>(value)) : zero();
        }
    } else if ((q.achievementFlags & af::kCount) != 0) {
        value = q.count;
        text = value != 0 ? std::to_string(static_cast<std::int64_t>(value)) : zero();
    } else if (q.counter == 0) {
        if (!q.completed || q.achievement == nullptr || q.achievement->requiredCount != 0) {
            if ((q.criteriaFlags & cf::kMoney) != 0 && (q.criteriaFlags & cf::kBar) != 0) {
                text = moneyString(L, 0);
            } else {
                text = zero();
            }
        } else {
            value =
                q.criteria != nullptr ? static_cast<std::uint64_t>(static_cast<std::int64_t>(q.criteria->quantity)) : 0;
            if (value == 0) {
                text = zero();
            } else if ((q.criteriaFlags & cf::kMoney) != 0) {
                text = moneyString(L, static_cast<std::int32_t>(value));
            } else {
                text = std::to_string(static_cast<std::int64_t>(value));
            }
        }
    } else {
        value = q.counter;
        if (q.criteria != nullptr && !statistic && atLeast(value, q.criteria->quantity)) {
            value = static_cast<std::uint64_t>(static_cast<std::int64_t>(q.criteria->quantity));
        }
        float average = 0.0F;
        if ((q.achievementFlags & af::kAverage) != 0 && q.node != nullptr) {
            if (const std::uint32_t d = days(); d != 0) {
                average = static_cast<float>(static_cast<long double>(value) / d);
                value = static_cast<std::uint64_t>(static_cast<std::int64_t>(average));
            }
        }
        // The node's own criterion decides a date or money (0x005B113A reads node +8).
        const auto* own = q.node != nullptr ? catalogOf(L).criteria(static_cast<std::int32_t>(q.node->id)) : nullptr;
        if (own != nullptr && (own->flags & cf::kDate) != 0) {
            const auto date = net::unpackAchievementDate(static_cast<std::uint32_t>(value)); // 0x0076CAE0
            text = std::format("{:02}/{:02}/{}", static_cast<std::int8_t>(date.month() + 1),
                               static_cast<std::int8_t>(date.day() + 1), static_cast<std::int16_t>(date.year() + 2000));
        } else if (own != nullptr && (own->flags & cf::kMoney) != 0) {
            text = moneyString(L, static_cast<std::int32_t>(value));
        } else if (!statistic) {
            text = std::to_string(static_cast<std::int64_t>(value));
        } else if (average != 0.0F) {
            text = std::format("{:.2f}", static_cast<double>(average));
        } else {
            text = value != 0 ? std::to_string(static_cast<std::int64_t>(value)) : "--";
        }
    }
    if ((q.criteriaFlags & cf::kBar) != 0 && q.criteria != nullptr) {
        const std::int32_t required = q.required != 0 ? q.required : q.criteria->quantity;
        const std::string of =
            (q.criteriaFlags & cf::kMoney) != 0 ? moneyString(L, required) : std::to_string(required);
        text = std::format("{} / {}", text, of);
    }
    return {std::move(text), value};
}
// NOLINTEND(readability-function-cognitive-complexity)

/// The sum, the largest and the completed count over an achievement's criteria (GetAchievementCriteriaInfo's and
/// GetStatistic's loops): `flagsOf` is the achievement whose flags choose (the one asked about), `book` the unit's.
struct Totals {
    std::uint64_t sum = 0, max = 0, count = 0;
    std::int32_t maxCriteria = -1;
    bool tie = false;
};
Totals totalsOf(const std::vector<const AchievementCriteriaRecord*>& list, std::uint32_t flags,
                const AchievementBook& book, const AchievementProgress** last, const AchievementProgress** earliest) {
    Totals t;
    for (const auto* c : list) {
        const AchievementProgress* p = book.findProgress(static_cast<std::uint32_t>(c->id));
        if (p == nullptr) {
            continue;
        }
        if ((flags & af::kSum) != 0) {
            t.sum += p->counter;
        }
        if ((flags & af::kMax) != 0) {
            if (p->counter > t.max) {
                t.maxCriteria = c->id;
                t.tie = false;
                t.max = p->counter;
            } else if (p->counter == t.max) {
                t.tie = true;
            }
        }
        if ((flags & af::kCount) != 0 && atLeast(p->counter, c->quantity)) {
            ++t.count;
        }
        if (last != nullptr) {
            *last = p;
        }
        if (earliest != nullptr && (*earliest == nullptr || p->updated < (*earliest)->updated)) {
            *earliest = p;
        }
    }
    return t;
}

void pushDate(lua_State* L, const net::AchievementDate& d) {
    lua_pushnumber(L, d.month() + 1);
    lua_pushnumber(L, d.day() + 1);
    lua_pushnumber(L, d.year());
}

// ---- categories --------------------------------------------------------------------------------------------

/// GetCategoryList (0x005B1390) and GetStatisticsCategoryList (0x005B14B0): a table of category ids (the first
/// argument when it is a table, else a new one), file order.
int categoryList(lua_State* L, bool statistics) {
    if (lua_type(L, 1) != LUA_TTABLE) {
        lua_createtable(L, 0, 0);
    }
    const auto& catalog = catalogOf(L);
    int index = 1;
    for (const auto& c : catalog.categories()) {
        const bool under = catalog.underStatistics(c);
        if (statistics ? under : (c.id != kStatisticsCategory && !under)) {
            lua_checkstack(L, 2);
            lua_pushnumber(L, index++);
            lua_pushnumber(L, c.id);
            lua_rawset(L, -3);
        }
    }
    return 1;
}
int getCategoryList(lua_State* L) { return categoryList(L, false); }
int getStatisticsCategoryList(lua_State* L) { return categoryList(L, true); }

// GetCategoryInfo(categoryID) (orig: 0x005B15C0): name, parent (-1 when it is Statistics), 0.
int getCategoryInfo(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetCategoryInfo(categoryID)");
    }
    const auto* c = catalogOf(L).category(numberArg(L, 1));
    if (c == nullptr) {
        return 0;
    }
    lua_pushstring(L, c->name.c_str());
    lua_pushnumber(L, c->parent == kStatisticsCategory ? -1 : c->parent);
    lua_pushnumber(L, 0);
    return 3;
}

// NOLINTBEGIN(readability-function-cognitive-complexity) 0x005B38E0's per-row tests, in its order
// GetCategoryNumAchievements(categoryID[, includeAll]) (orig: 0x005B38E0): the shown entries and the completed
// ones. -1 is every non-statistic, -2 every statistic; a chain counts once (its first uncompleted entry) unless
// includeAll; Feats of Strength's total is its completed count plus the comparison unit's.
int getCategoryNumAchievements(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetCategoryNumAchievements(categoryID)");
    }
    const int category = numberArg(L, 1);
    const auto& s = stateOf(L);
    const auto team = teamOf(L, self(L));
    int shown = 0;
    int completed = 0;
    int theirsOnly = 0;
    std::int32_t last = 0; // the last uncompleted entry counted, so its successor is skipped
    for (const auto& r : s.catalog().achievements()) {
        bool summary = false;
        bool includeAll = false;
        if ((category == -1 && (r.flags & af::kStatistic) == 0) ||
            (category == -2 && (r.flags & af::kStatistic) != 0)) {
            summary = includeAll = true;
        } else {
            includeAll = lua_type(L, 2) == LUA_TBOOLEAN && lua_toboolean(L, 2) == 1;
        }
        if ((r.category != category && !summary) || (r.flags & af::kHidden) != 0) {
            continue;
        }
        const auto* mine = s.player().findCompleted(static_cast<std::uint32_t>(r.id));
        const auto* theirs = s.comparison().findCompleted(static_cast<std::uint32_t>(r.id));
        if (!factionAllows(r, team) && theirs == nullptr) {
            continue;
        }
        if ((r.category == kFeatsOfStrengthCategory || (r.flags & af::kHiddenUntilEarned) != 0) && mine == nullptr &&
            theirs == nullptr) {
            continue;
        }
        if (last == 0 || last != r.previous) {
            if (mine == nullptr) {
                if (theirs == nullptr) {
                    last = r.id;
                    ++shown;
                } else {
                    ++theirsOnly;
                }
            } else if (!hasCompletedSuccessor(s, r.id) || includeAll) {
                ++completed;
                ++shown;
            }
        } else {
            last = r.id;
            if (includeAll) {
                ++shown;
            } else if (theirs != nullptr) {
                ++theirsOnly;
            }
        }
    }
    if (category == kFeatsOfStrengthCategory) {
        shown = completed;
    }
    lua_pushnumber(L, shown + theirsOnly);
    lua_pushnumber(L, completed);
    return 2;
}
// NOLINTEND(readability-function-cognitive-complexity)

// GetComparisonCategoryNumAchievements(categoryID) (orig: 0x005B3B30): the comparison unit's completed entries in
// the category (one with a successor the player completed only for -1/-2), its faction by the comparison unit.
int getComparisonCategoryNumAchievements(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetComparisonCategoryNumAchievements(categoryID)");
    }
    const int category = numberArg(L, 1);
    const auto& s = stateOf(L);
    const auto team = teamOf(L, s.comparisonUnit());
    int count = 0;
    for (const auto& r : s.catalog().achievements()) {
        const bool summary =
            (category == -1 && (r.flags & af::kStatistic) == 0) || (category == -2 && (r.flags & af::kStatistic) != 0);
        if ((r.category != category && !summary) || (r.flags & af::kHidden) != 0 || !factionAllows(r, team)) {
            continue;
        }
        if (s.comparison().findCompleted(static_cast<std::uint32_t>(r.id)) != nullptr &&
            (!hasCompletedSuccessor(s, r.id) || summary)) {
            ++count;
        }
    }
    lua_pushnumber(L, count);
    return 1;
}

// ---- one achievement -------------------------------------------------------------------------------------------

/// GetAchievementInfo's answer for `id` (0x005B4561): nothing for a hidden one or an unearned 0x800 one.
int pushAchievementInfo(lua_State* L, std::int32_t id) {
    const auto& s = stateOf(L);
    const AchievementRecord* r = id >= 0 ? s.catalog().achievement(id) : nullptr;
    if (r == nullptr || (r->flags & af::kHidden) != 0) {
        return 0;
    }
    const auto* done = s.player().findCompleted(static_cast<std::uint32_t>(id));
    if ((r->flags & af::kHiddenUntilEarned) != 0 && done == nullptr) {
        return 0;
    }
    lua_pushnumber(L, id);
    lua::pushString(L, expand(L, r->name));
    lua_pushnumber(L, r->points);
    lua::pushBoolean(L, done != nullptr);
    if (done != nullptr) {
        pushDate(L, done->date);
    } else {
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnil(L);
    }
    lua::pushString(L, expand(L, r->description));
    lua_pushnumber(L, r->flags);
    lua_pushstring(L, r->icon.c_str());
    lua::pushString(L, expand(L, r->reward));
    return 11;
}

// NOLINTBEGIN(readability-function-cognitive-complexity) 0x005B3FC0's four walks, each with its tests in order
/// GetAchievementInfo(category, index)'s walk (0x005B3FC0): the completed ones (by both, by the player, by the
/// comparison unit), then the rest of Achievement.dbc; the id at `index`, or nothing.
std::optional<std::int32_t> achievementAt(lua_State* L, int category, int index) {
    const auto& s = stateOf(L);
    const auto& catalog = s.catalog();
    int n = index;
    // One completed entry (0x005B4036's and its two sibling loops' test).
    const auto step = [&](std::uint32_t id) {
        const AchievementRecord* r = catalog.achievement(static_cast<std::int32_t>(id));
        if (r == nullptr) {
            return false; // the client reads the row without a test for -1 (a crash) and skips it for -2
        }
        const bool statistic = (r->flags & af::kStatistic) != 0;
        if ((category == -1 && !statistic) || (category == -2 && statistic)) {
            if ((r->flags & af::kHidden) == 0) {
                --n;
            }
            return n == 0;
        }
        if (r->category == category && !hasCompletedSuccessor(s, r->id)) {
            return --n == 0;
        }
        return false;
    };
    const auto& mine = s.player().completed;
    const auto& theirs = s.comparison().completed;
    for (const auto& e : mine) {
        if (s.comparison().findCompleted(e.id) != nullptr && step(e.id)) {
            return static_cast<std::int32_t>(e.id);
        }
    }
    if (n >= 1) {
        for (const auto& e : mine) {
            if (s.comparison().findCompleted(e.id) == nullptr && step(e.id)) {
                return static_cast<std::int32_t>(e.id);
            }
        }
    }
    if (n >= 1) {
        for (const auto& e : theirs) {
            if (s.player().findCompleted(e.id) == nullptr && step(e.id)) {
                return static_cast<std::int32_t>(e.id);
            }
        }
    }
    // 0x005B40D8: the rest, file order.
    if (category == kFeatsOfStrengthCategory) {
        return std::nullopt;
    }
    const auto team = teamOf(L, self(L));
    std::int32_t last = 0;
    for (const auto& r : catalog.achievements()) {
        if (!factionAllows(r, team)) {
            continue;
        }
        const bool statistic = (r.flags & af::kStatistic) != 0;
        const bool fos = r.category == kFeatsOfStrengthCategory;
        const bool earned = s.player().findCompleted(static_cast<std::uint32_t>(r.id)) != nullptr;
        const bool theirsEarned = s.comparison().findCompleted(static_cast<std::uint32_t>(r.id)) != nullptr;
        if (category == -1 && !statistic && !fos) {
            if (earned || theirsEarned || (r.flags & af::kHiddenUntilEarned) != 0) {
                continue;
            }
            if ((r.flags & af::kHidden) == 0) {
                --n;
            }
            if (n == 0) {
                return r.id;
            }
            continue;
        }
        if (category == -2 && statistic && !fos) {
            if ((r.flags & af::kHiddenUntilEarned) != 0) {
                continue;
            }
            if ((r.flags & af::kHidden) == 0) {
                --n;
            }
            if (n == 0) {
                return r.id;
            }
            continue;
        }
        if (r.category != category) {
            continue;
        }
        if (last == 0 || last != r.previous) {
            if (!earned && !theirsEarned && (r.flags & af::kHiddenUntilEarned) == 0) {
                --n;
                last = r.id;
                if (n == 0) {
                    return r.id;
                }
            }
        } else {
            last = r.id;
        }
    }
    return std::nullopt;
}
// NOLINTEND(readability-function-cognitive-complexity)

// GetAchievementInfo(achievementID) / (categoryID, index) (orig: 0x005B3FC0): id, name, points, completed, month,
// day, year, description, flags, icon, reward text.
int getAchievementInfo(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetAchievementInfo(achievementID)");
    }
    if (lua_isnumber(L, 2) == 0) {
        return pushAchievementInfo(L, numberArg(L, 1));
    }
    const auto id = achievementAt(L, numberArg(L, 1), numberArg(L, 2));
    return id ? pushAchievementInfo(L, *id) : 0;
}

// GetAchievementNumRewards(achievementID) (orig: 0x005B1970): 1, nil for a hidden or missing one.
int getAchievementNumRewards(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetAchievementNumRewards(achievementID)");
    }
    const auto* r = catalogOf(L).achievement(numberArg(L, 1));
    if (r == nullptr || (r->flags & af::kHidden) != 0) {
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, 1);
    }
    return 1;
}

// GetAchievementReward(achievementID, rewardIndex) (orig: 0x005B1A00): the points (the index is read, not used).
int getAchievementReward(lua_State* L) {
    if (lua_isnumber(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: GetAchievementNumRewards(achievementID, rewardIndex)");
    }
    const auto* r = catalogOf(L).achievement(numberArg(L, 1));
    if (r == nullptr || (r->flags & af::kHidden) != 0) {
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, r->points);
    }
    return 1;
}

// GetAchievementNumCriteria(achievementID) (orig: 0x005B5530): the visible criteria, plus one for an achievement
// with flags 0xB0 (as the client counts it); 0 for a hidden one, nothing without the row.
int getAchievementNumCriteria(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetAchievementNumCriteria(achievementID)");
    }
    const auto& catalog = catalogOf(L);
    const int id = numberArg(L, 1);
    const auto* r = catalog.achievement(id);
    if (r == nullptr) {
        return 0;
    }
    int count = 0;
    if (const auto* list = catalog.criteriaListOf(id); list != nullptr && (r->flags & af::kHidden) == 0) {
        count = (r->flags & af::kNoCriteriaProgress) != 0 ? 1 : 0;
        for (const auto* c : *list) {
            if ((c->flags & cf::kHidden) == 0) {
                ++count;
            }
        }
    }
    lua_pushnumber(L, count);
    return 1;
}

// NOLINTBEGIN(readability-function-cognitive-complexity) 0x005B58B0's steps, in its order
// GetAchievementCriteriaInfo(achievementID, index) / (criteriaID) (orig: 0x005B58B0): description, type, completed,
// quantity, required, character name, flags, asset, quantity string, criteria id.
int getAchievementCriteriaInfo(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetAchievementCrieriaInfo(achievementID, criteriaIndex)");
    }
    const auto& s = stateOf(L);
    const auto& catalog = s.catalog();
    std::int32_t achievementId = -1;
    std::int32_t criteriaId = 0;
    bool noProgress = false; // local_5: an achievement with flags 0xB0 shows no per-criterion progress
    if (lua_isnumber(L, 2) != 0) {
        achievementId = numberArg(L, 1);
        int index = numberArg(L, 2);
        const auto* r = catalog.achievement(achievementId);
        const auto* list = catalog.criteriaListOf(achievementId);
        if (r == nullptr || list == nullptr) {
            return 0;
        }
        const bool all = (r->flags & af::kNoCriteriaProgress) != 0;
        bool found = false;
        for (const auto* c : *list) {
            if ((c->flags & cf::kHidden) == 0 || all) {
                noProgress = noProgress || all;
                if (--index == 0) {
                    criteriaId = c->id;
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            return 0;
        }
    } else {
        criteriaId = numberArg(L, 1);
    }
    const auto* crit = criteriaId >= 0 ? catalog.criteria(criteriaId) : nullptr;
    if (crit == nullptr) {
        return 0;
    }
    if (achievementId == -1) {
        achievementId = crit->achievement;
    }
    const auto* ach = catalog.achievement(achievementId);
    if (ach == nullptr || (ach->flags & af::kHidden) != 0) {
        return 0;
    }
    const AchievementProgress* node = s.player().findProgress(static_cast<std::uint32_t>(criteriaId));
    const bool completed = s.player().findCompleted(static_cast<std::uint32_t>(achievementId)) != nullptr;
    Totals t;
    if (const auto* list = catalog.criteriaListOf(achievementId)) {
        t = totalsOf(*list, ach->flags, s.player(), nullptr, nullptr);
        if (t.tie && (ach->flags & af::kMaxUnique) != 0) {
            t.maxCriteria = 0;
        }
    }
    std::uint32_t critFlags = crit->flags;
    std::int32_t required = 0;
    if ((ach->flags & af::kBar) != 0) {
        critFlags |= cf::kBar;
        if (completed && (ach->flags & af::kSum) != 0) {
            t.sum = static_cast<std::uint64_t>(static_cast<std::int64_t>(crit->quantity));
        }
        if ((ach->flags & af::kCount) != 0) {
            required = ach->requiredCount;
        }
    }
    const auto [text, value] = quantityText(L, {
                                                   .sum = t.sum,
                                                   .max = t.max,
                                                   .maxCriteria = t.maxCriteria,
                                                   .count = t.count,
                                                   .counter = node != nullptr ? node->counter : 0,
                                                   .node = node,
                                                   .achievementFlags = ach->flags,
                                                   .criteriaFlags = critFlags,
                                                   .completed = completed,
                                                   .achievement = ach,
                                                   .criteria = crit,
                                                   .required = required,
                                               });
    const std::int32_t needed = required != 0 ? required : crit->quantity;
    const bool byCount = !completed || ach->requiredCount != 0;
    lua_pushstring(L, crit->description.c_str());
    lua_pushnumber(L, crit->type);
    if (node == nullptr || noProgress) {
        lua::pushBoolean(L, !byCount);
        lua_pushnumber(L, byCount ? static_cast<std::int32_t>(value) : needed);
        lua_pushnumber(L, needed);
        lua_pushnil(L);
    } else {
        lua::pushBoolean(L, !byCount || atLeast(node->counter, crit->quantity));
        lua_pushnumber(L, static_cast<std::int32_t>(value));
        lua_pushnumber(L, needed);
        // 0x0067D770 without a callback: the cached name or nil (ours asks the server the first time).
        const GameWorld* world = lua::worldOf(L);
        const std::string_view name = world != nullptr ? world->playerName(node->player) : std::string_view{};
        if (node->player == 0 || name.empty()) {
            lua_pushnil(L);
        } else {
            lua::pushString(L, name);
        }
    }
    lua_pushnumber(L, critFlags);
    lua_pushnumber(L, crit->asset);
    lua::pushString(L, text);
    lua_pushnumber(L, criteriaId);
    return 10;
}
// NOLINTEND(readability-function-cognitive-complexity)

// GetAchievementCategory(achievementID) (orig: 0x005B18E0): its category; nothing for 0 or a hidden one.
int getAchievementCategory(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetAchievementCategory(achievementID)");
    }
    const auto* r = catalogOf(L).achievement(numberArg(L, 1));
    if (r == nullptr || r->category == 0 || (r->flags & af::kHidden) != 0) {
        return 0;
    }
    lua_pushnumber(L, r->category);
    return 1;
}

// GetPreviousAchievement(achievementID) (orig: 0x005B1690): the chain's previous entry, nothing for none.
int getPreviousAchievement(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetPreviousAchievement(achievementID)");
    }
    const auto* r = catalogOf(L).achievement(numberArg(L, 1));
    if (r == nullptr || r->previous == 0) {
        return 0;
    }
    lua_pushnumber(L, r->previous);
    return 1;
}

// GetNextAchievement(achievementID) (orig: 0x005B3EF0): the first row whose previous is it, and true when the
// player completed that one.
int getNextAchievement(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetNextAchievement(achievementID)");
    }
    const int id = numberArg(L, 1);
    const auto& s = stateOf(L);
    for (const auto& r : s.catalog().achievements()) {
        if (r.previous == id) {
            lua_pushnumber(L, r.id);
            if (s.player().findCompleted(static_cast<std::uint32_t>(r.id)) != nullptr) {
                lua::pushBoolean(L, true);
                return 2;
            }
            return 1;
        }
    }
    return 0;
}

// GetAchievementLink(achievementID) (orig: 0x005B6110 -> 0x0061BFF0).
int getAchievementLink(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetAchievementLink(achievementID)");
    }
    const int id = numberArg(L, 1);
    const auto& s = stateOf(L);
    const auto& catalog = s.catalog();
    const auto* r = catalog.achievement(id);
    if (r == nullptr) {
        return 0;
    }
    // Bit n of the masks: the n-th visible criterion has its quantity (the player's progress).
    std::array<std::uint32_t, 4> masks{};
    const auto* shared = r->sharesCriteria != 0 ? catalog.achievement(r->sharesCriteria) : r;
    if (const auto* list = catalog.criteriaListOf(id)) {
        std::size_t n = 0;
        for (const auto* c : *list) {
            if ((c->flags & cf::kHidden) != 0) {
                continue;
            }
            const auto* p = s.player().findProgress(static_cast<std::uint32_t>(c->id));
            if (p != nullptr && atLeast(p->counter, c->quantity) && n < 128) {
                masks.at(n / 32) |= 1U << (n % 32);
            }
            ++n;
        }
    }
    const auto* done = s.player().findCompleted(static_cast<std::uint32_t>(id));
    net::AchievementDate date;
    if (done != nullptr) {
        date = done->date;
        if (shared == nullptr || shared->requiredCount == 0) {
            masks.fill(0xFFFFFFFFU);
        }
    }
    const std::uint64_t guid = self(L);
    const std::string link = std::format("|cffffff00|Hachievement:{}:{:016X}:{}:{}:{}:{}:{}:{}:{}:{}|h[{}]|h|r", id,
                                         guid, done != nullptr ? 1 : 0, date.month() + 1, date.day() + 1, date.year(),
                                         masks[0], masks[1], masks[2], masks[3], expand(L, r->name));
    lua::pushString(L, link);
    return 1;
}

// GetAchievementInfoFromCriteria(criteriaID) (orig: 0x005B1720): id, name, points, description, flags, icon, reward.
int getAchievementInfoFromCriteria(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetAchievementInfoFromCriteria(criteriaID)");
    }
    const auto& catalog = catalogOf(L);
    const auto* c = catalog.criteria(numberArg(L, 1));
    const auto* r = c != nullptr ? catalog.achievement(c->achievement) : nullptr;
    if (r == nullptr) {
        return 0;
    }
    lua_pushnumber(L, r->id);
    lua::pushString(L, expand(L, r->name));
    lua_pushnumber(L, r->points);
    lua::pushString(L, expand(L, r->description));
    lua_pushnumber(L, r->flags);
    lua_pushstring(L, r->icon.c_str());
    lua::pushString(L, expand(L, r->reward));
    return 7;
}

// ---- totals and the latest -----------------------------------------------------------------------------------

// GetNumCompletedAchievements (0x005B3CA0) / GetNumComparisonCompletedAchievements (0x005B3DC0): the non-statistic
// achievements shown and completed (hidden ones and Feats of Strength left out; 0x800 ones only when completed).
int numCompleted(lua_State* L, bool comparison) {
    const auto& s = stateOf(L);
    const AchievementBook& book = comparison ? s.comparison() : s.player();
    const auto team = teamOf(L, comparison ? s.comparisonUnit() : self(L));
    int total = 0;
    int done = 0;
    for (const auto& r : s.catalog().achievements()) {
        if (!s.catalog().isAchievement(r.id) || (r.flags & af::kHidden) != 0 || !factionAllows(r, team)) {
            continue;
        }
        const bool earned = book.findCompleted(static_cast<std::uint32_t>(r.id)) != nullptr;
        if (r.category == kFeatsOfStrengthCategory || (!earned && (r.flags & af::kHiddenUntilEarned) != 0)) {
            continue;
        }
        done += earned ? 1 : 0;
        ++total;
    }
    lua_pushnumber(L, total);
    lua_pushnumber(L, done);
    return 2;
}
int getNumCompletedAchievements(lua_State* L) { return numCompleted(L, false); }
int getNumComparisonCompletedAchievements(lua_State* L) { return numCompleted(L, true); }

// GetLatestCompletedAchievements (0x005B1C20) / GetLatestCompletedComparisonAchievements (0x005B1CF0): up to five
// completed non-statistics, newest first.
int latestCompleted(lua_State* L, const AchievementBook& book) {
    int pushed = 0;
    for (const auto& e : book.completed) {
        if (pushed >= kLatest) {
            break;
        }
        if (catalogOf(L).isAchievement(static_cast<std::int32_t>(e.id))) {
            lua_pushnumber(L, e.id);
            ++pushed;
        }
    }
    return pushed;
}
int getLatestCompletedAchievements(lua_State* L) { return latestCompleted(L, stateOf(L).player()); }
int getLatestCompletedComparisonAchievements(lua_State* L) { return latestCompleted(L, stateOf(L).comparison()); }

// GetLatestUpdatedStats (0x005B1C90) / GetLatestUpdatedComparisonStats (0x005B1D60): up to five criterion ids.
int latestStats(lua_State* L, const AchievementBook& book) {
    int pushed = 0;
    for (const auto& p : book.latestStats) {
        if (pushed >= kLatest) {
            break;
        }
        lua_pushnumber(L, p.id);
        ++pushed;
    }
    return pushed;
}
int getLatestUpdatedStats(lua_State* L) { return latestStats(L, stateOf(L).player()); }
int getLatestUpdatedComparisonStats(lua_State* L) { return latestStats(L, stateOf(L).comparison()); }

// GetTotalAchievementPoints (0x005B1DC0) / GetComparisonAchievementPoints (0x005B1E40): the completed points.
int points(lua_State* L, const AchievementBook& book) {
    int sum = 0;
    for (const auto& e : book.completed) {
        if (const auto* r = catalogOf(L).achievement(static_cast<std::int32_t>(e.id))) {
            sum += r->points;
        }
    }
    lua_pushnumber(L, sum);
    return 1;
}
int getTotalAchievementPoints(lua_State* L) { return points(L, stateOf(L).player()); }
int getComparisonAchievementPoints(lua_State* L) { return points(L, stateOf(L).comparison()); }

// GetStatistic(achievementID) (0x005B5620) / GetComparisonStatistic (0x005B5E70): the formatted value.
int statistic(lua_State* L, bool comparison, const char* usage) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "{}", usage);
    }
    const auto& s = stateOf(L);
    const auto& catalog = s.catalog();
    const int id = numberArg(L, 1);
    const auto* ach = catalog.achievement(id);
    if (ach == nullptr) {
        return 0;
    }
    const AchievementBook& book = comparison ? s.comparison() : s.player();
    const AchievementProgress* last = nullptr;
    const AchievementProgress* earliest = nullptr;
    Totals t;
    if (const auto* list = catalog.criteriaListOf(id)) {
        t = totalsOf(*list, ach->flags, book, &last, &earliest);
        // The tie test reads the flags of the achievement whose criteria these are (the shared one).
        const auto* shared = ach->sharesCriteria != 0 ? catalog.achievement(ach->sharesCriteria) : ach;
        if (t.tie && shared != nullptr && (shared->flags & af::kMaxUnique) != 0) {
            t.maxCriteria = 0;
        }
    }
    const auto* lastCrit = last != nullptr ? catalog.criteria(static_cast<std::int32_t>(last->id)) : nullptr;
    const auto [text, value] = quantityText(
        L, {
               .sum = t.sum,
               .max = t.max,
               .maxCriteria = t.maxCriteria,
               .count = t.count,
               .counter = last != nullptr ? last->counter : 0,
               .node = earliest,
               .achievementFlags = ach->flags,
               .criteriaFlags = lastCrit != nullptr ? lastCrit->flags : 0,
               .completed = false,
               .achievement = ach,
               .criteria = earliest != nullptr ? catalog.criteria(static_cast<std::int32_t>(earliest->id)) : nullptr,
               .required = 0,
           });
    (void)value;
    lua::pushString(L, text);
    return 1;
}
int getStatistic(lua_State* L) { return statistic(L, false, "Usage: GetStatistic(achievementID)"); }
int getComparisonStatistic(lua_State* L) { return statistic(L, true, "Usage: GetComparisonStatistic(achievementID)"); }

// ---- the comparison unit -----------------------------------------------------------------------------------

// SetAchievementComparisonUnit(unit) (orig: 0x005B1AB0): 1 after asking the server for the unit's achievements;
// nothing for text that names no unit.
int setAchievementComparisonUnit(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: AddAchievementComparisonUnit(unitToken)");
    }
    GameWorld* world = lua::worldOf(L);
    const std::uint64_t guid = world != nullptr ? resolveUnit(*world, lua_tostring(L, 1)).guid : 0;
    if (guid == 0) {
        return 0;
    }
    stateOf(L).setComparisonUnit(guid);
    lua_pushnumber(L, 1);
    world->queryInspectAchievements(guid);
    return 1;
}

// ClearAchievementComparisonUnit() (orig: 0x005B4760 -> 0x005B2FB0): frees the comparison lists, keeps the unit.
int clearAchievementComparisonUnit(lua_State* L) {
    stateOf(L).clearComparison();
    return 0;
}

// GetAchievementComparisonInfo(achievementID) (orig: 0x005B4770): true, month, day, year and the flags when the
// comparison unit completed it.
int getAchievementComparisonInfo(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetAchievementComparisonInfo(achievementID)");
    }
    const auto& s = stateOf(L);
    const int id = numberArg(L, 1);
    if (s.comparisonUnit() == 0) {
        return 0;
    }
    const auto* done = s.comparison().findCompleted(static_cast<std::uint32_t>(id));
    const auto* r = s.catalog().achievement(id);
    if (done == nullptr || r == nullptr) {
        return 0;
    }
    lua::pushBoolean(L, true);
    pushDate(L, done->date);
    lua_pushnumber(L, r->flags);
    return 5;
}

// ---- tracking ----------------------------------------------------------------------------------------------

// GetTrackedAchievements() (orig: 0x005B2040): the ids, oldest first.
int getTrackedAchievements(lua_State* L) {
    const auto& tracked = stateOf(L).tracked();
    lua_checkstack(L, static_cast<int>(tracked.size()));
    for (const std::uint32_t id : tracked) {
        lua_pushnumber(L, id);
    }
    return static_cast<int>(tracked.size());
}

// AddTrackedAchievement(achievementID) (orig: 0x005B4870 -> 0x005B23E0).
int addTrackedAchievement(lua_State* L) {
    const int id = numberArg(L, 1);
    if (id == 0 || catalogOf(L).achievement(id) == nullptr) {
        return lua::raise(L, "Usage: AddTrackedAchievement(achievementID)");
    }
    std::vector<AchievementState::Event> events;
    stateOf(L).track(static_cast<std::uint32_t>(id), events);
    for (const auto& e : events) {
        owner(L).fireEvent(e.name, e.args);
    }
    return 0;
}

// RemoveTrackedAchievement(achievementID) (orig: 0x005B48D0 -> 0x005B24D0).
int removeTrackedAchievement(lua_State* L) {
    const int id = numberArg(L, 1);
    if (id == 0) {
        return lua::raise(L, "Usage: RemoveTrackedAchievement(achievementID)");
    }
    std::vector<AchievementState::Event> events;
    stateOf(L).untrack(static_cast<std::uint32_t>(id), events);
    for (const auto& e : events) {
        owner(L).fireEvent(e.name, e.args);
    }
    return 0;
}

// IsTrackedAchievement(achievementID) (orig: 0x005B2090).
int isTrackedAchievement(lua_State* L) {
    const int id = numberArg(L, 1);
    lua::pushBoolean(L, id != 0 && stateOf(L).isTracked(static_cast<std::uint32_t>(id)));
    return 1;
}

// GetNumTrackedAchievements() (orig: 0x005B2120).
int getNumTrackedAchievements(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(stateOf(L).tracked().size()));
    return 1;
}

// CanShowAchievementUI() (orig: 0x005B0CE0): g_canShowAchievementUI.
int canShowAchievementUI(lua_State* L) {
    lua::pushBoolean(L, stateOf(L).canShowUI());
    return 1;
}

// HasCompletedAnyAchievement() (orig: 0x005B1EC0).
int hasCompletedAnyAchievement(lua_State* L) {
    lua::pushBoolean(L, !stateOf(L).player().completed.empty());
    return 1;
}

// The table 0x00ACFC70, in its order.
constexpr auto kAchievementGlobals = std::to_array<luaL_Reg>({
    {.name = "GetCategoryList", .func = getCategoryList},
    {.name = "GetStatisticsCategoryList", .func = getStatisticsCategoryList},
    {.name = "GetCategoryInfo", .func = getCategoryInfo},
    {.name = "GetCategoryNumAchievements", .func = getCategoryNumAchievements},
    {.name = "GetComparisonCategoryNumAchievements", .func = getComparisonCategoryNumAchievements},
    {.name = "GetAchievementInfo", .func = getAchievementInfo},
    {.name = "GetAchievementNumRewards", .func = getAchievementNumRewards},
    {.name = "GetAchievementReward", .func = getAchievementReward},
    {.name = "GetAchievementNumCriteria", .func = getAchievementNumCriteria},
    {.name = "GetAchievementCriteriaInfo", .func = getAchievementCriteriaInfo},
    {.name = "SetAchievementComparisonUnit", .func = setAchievementComparisonUnit},
    {.name = "ClearAchievementComparisonUnit", .func = clearAchievementComparisonUnit},
    {.name = "GetAchievementComparisonInfo", .func = getAchievementComparisonInfo},
    {.name = "GetPreviousAchievement", .func = getPreviousAchievement},
    {.name = "GetNextAchievement", .func = getNextAchievement},
    {.name = "GetAchievementCategory", .func = getAchievementCategory},
    {.name = "GetAchievementLink", .func = getAchievementLink},
    {.name = "GetNumCompletedAchievements", .func = getNumCompletedAchievements},
    {.name = "GetNumComparisonCompletedAchievements", .func = getNumComparisonCompletedAchievements},
    {.name = "GetLatestCompletedAchievements", .func = getLatestCompletedAchievements},
    {.name = "GetLatestUpdatedStats", .func = getLatestUpdatedStats},
    {.name = "GetLatestCompletedComparisonAchievements", .func = getLatestCompletedComparisonAchievements},
    {.name = "GetLatestUpdatedComparisonStats", .func = getLatestUpdatedComparisonStats},
    {.name = "GetTotalAchievementPoints", .func = getTotalAchievementPoints},
    {.name = "GetAchievementInfoFromCriteria", .func = getAchievementInfoFromCriteria},
    {.name = "GetStatistic", .func = getStatistic},
    {.name = "GetComparisonStatistic", .func = getComparisonStatistic},
    {.name = "GetComparisonAchievementPoints", .func = getComparisonAchievementPoints},
    {.name = "CanShowAchievementUI", .func = canShowAchievementUI},
    {.name = "GetTrackedAchievements", .func = getTrackedAchievements},
    {.name = "AddTrackedAchievement", .func = addTrackedAchievement},
    {.name = "RemoveTrackedAchievement", .func = removeTrackedAchievement},
    {.name = "IsTrackedAchievement", .func = isTrackedAchievement},
    {.name = "GetNumTrackedAchievements", .func = getNumTrackedAchievements},
    {.name = "HasCompletedAnyAchievement", .func = hasCompletedAnyAchievement},
});

} // namespace

void FrameScript::registerAchievementApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kAchievementGlobals); }

} // namespace ow::ui
