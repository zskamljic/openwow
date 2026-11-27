/// @file quest_log.cpp
/// The client's QuestLog.cpp (T-0335; docs/re/quests.md "The quest log").

#include "ow/ui/quest_log.hpp"

#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/quest_text.hpp"
#include "ow/ui/reputation_state.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>

namespace ow::ui {

namespace {

namespace uf = net::uf;

constexpr std::uint32_t kStateComplete = 0x1; // PLAYER_QUEST_LOG_x_2: the server says done (exploration, events)
constexpr std::uint32_t kStateFailed = 0x2;
constexpr std::uint32_t kFlagsServerCompletes = 0x6; // flags whose quests only the state bit completes
constexpr std::uint32_t kFlagAutoComplete = 0x10000; // 0x006DF370 hands it in itself once done

QuestLog::Event event(std::string name, std::vector<EventArg> args = {}) {
    return {.name = std::move(name), .args = std::move(args)};
}

const object::Object* playerOf(const GameWorld& world) { return world.objects().find(world.player()); }

std::array<std::uint32_t, 5> slotOf(const object::Object& player, std::size_t slot) {
    std::array<std::uint32_t, 5> out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = player.u32(static_cast<std::uint16_t>(uf::PLAYER_QUEST_LOG_1_1 + slot * 5 + i));
    }
    return out;
}

/// The objective counts: four u16 in PLAYER_QUEST_LOG_x_3 and _x_4 (the client reads them at +8).
std::uint32_t counter(const std::array<std::uint32_t, 5>& fields, std::size_t i) {
    const std::uint32_t word = fields[2 + i / 2];
    return (i % 2 == 0) ? (word & 0xFFFF) : (word >> 16);
}

std::string number(std::int64_t v) { return std::to_string(v); }

QuestLog::Objective objectiveOf(std::string type, bool finished) {
    QuestLog::Objective o;
    o.type = std::move(type);
    o.finished = finished;
    return o;
}

} // namespace

namespace {

/// 0x005E0EA0's second half: the money it needs, each count against its need, each item carried, the players slain.
bool objectivesMet(const GameWorld& world, const net::QuestRecord& q, const std::array<std::uint32_t, 5>& fields) {
    if (q.money < 0) {
        const auto* player = playerOf(world);
        const std::uint32_t money = player != nullptr ? player->u32(uf::PLAYER_FIELD_COINAGE) : 0;
        if (std::cmp_less(money, -static_cast<std::int64_t>(q.money))) {
            return false;
        }
    }
    for (std::size_t i = 0; i < 4; ++i) {
        if (q.requiredNpcOrGo[i] != 0 && counter(fields, i) < q.requiredNpcOrGoCount[i]) {
            return false;
        }
    }
    for (std::size_t i = 0; i < 6; ++i) {
        if (q.requiredItems[i] != 0 &&
            std::cmp_less(world.itemCount(q.requiredItems[i]), static_cast<std::int32_t>(q.requiredItemCounts[i]))) {
            return false;
        }
    }
    return static_cast<std::int32_t>(q.playersSlain) <= static_cast<std::int32_t>(counter(fields, 0));
}

} // namespace

std::uint32_t QuestLog::questAt(int index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= m_entries.size() || m_entries[index].header) {
        return 0;
    }
    return static_cast<std::uint32_t>(m_entries[index].id);
}

int QuestLog::indexOf(std::uint32_t quest) const {
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        if (!m_entries[i].header && std::cmp_equal(m_entries[i].id, quest)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const net::QuestRecord* QuestLog::record(GameWorld& world, std::uint32_t quest) {
    const auto lookup = world.quest(quest);
    if (!lookup.answered && std::ranges::find(m_waiting, quest) == m_waiting.end()) {
        m_waiting.push_back(quest); // 0x005DE930: its answer fires QUEST_LOG_UPDATE
    }
    return lookup.record;
}

std::optional<std::array<std::uint32_t, 5>> QuestLog::slotFields(const GameWorld& world, int index) const {
    const auto* player = playerOf(world);
    if (player == nullptr || index < 0 || static_cast<std::size_t>(index) >= m_entries.size() ||
        m_entries[index].header) {
        return std::nullopt;
    }
    const auto slot = m_entries[index].slot;
    if (slot < 0 || std::cmp_greater_equal(slot, kSlots)) {
        return std::nullopt;
    }
    return slotOf(*player, static_cast<std::size_t>(slot));
}

// orig: 0x005E0EA0
bool QuestLog::isComplete(GameWorld& world, int index, bool strict) {
    const auto fields = slotFields(world, index);
    if (!fields) {
        return false;
    }
    const auto* q = record(world, questAt(index));
    if (q == nullptr || ((*fields)[1] & kStateFailed) != 0 || m_entries[index].failed) {
        return false;
    }
    const std::uint32_t serverCompletes = q->flags & kFlagsServerCompletes;
    if (serverCompletes == 0 && q->repObjectiveFaction == 0 && q->repObjectiveFaction2 == 0 && q->money == 0) {
        const bool any = std::ranges::any_of(q->requiredNpcOrGo, [](std::int32_t v) { return v != 0; }) ||
                         std::ranges::any_of(q->requiredItems, [](std::uint32_t v) { return v != 0; });
        if (strict && !any && q->playersSlain == 0) {
            return false;
        }
    }
    if (serverCompletes != 0 && ((*fields)[1] & kStateComplete) == 0) {
        return false;
    }
    // 0x005E0EA0 asks Reputation_GetStanding (0x005D05B0) for both reputation slots. The second slot's
    // comparison is reversed: it wants the standing to be no greater than its value.
    const auto standingOf = [&world](std::uint32_t faction) -> std::optional<std::int32_t> {
        if (faction == 0) {
            return std::nullopt;
        }
        const auto info = world.factionInfoById(faction);
        return info ? std::optional<std::int32_t>(info->barValue) : std::nullopt;
    };
    if (q->repObjectiveFaction != 0) {
        const auto standing = standingOf(q->repObjectiveFaction);
        if (!standing || q->repObjectiveValue > *standing) {
            return false;
        }
    }
    if (q->repObjectiveFaction2 != 0) {
        const auto standing = standingOf(q->repObjectiveFaction2);
        if (!standing || *standing > q->repObjectiveValue2) {
            return false;
        }
    }
    return objectivesMet(world, *q, *fields);
}

// orig: 0x005E10B0
bool QuestLog::nothingToDo(GameWorld& world, int index) {
    const auto fields = slotFields(world, index);
    if (!fields) {
        return false;
    }
    const auto* q = record(world, questAt(index));
    if (q == nullptr || ((*fields)[1] & kStateFailed) != 0 || m_entries[index].failed) {
        return false;
    }
    if (std::ranges::any_of(q->requiredNpcOrGo, [](std::int32_t v) { return v != 0; })) {
        return false;
    }
    for (std::size_t i = 0; i < 6; ++i) {
        if (q->requiredItems[i] != 0 && (q->requiredItems[i] != q->sourceItem || q->requiredItemCounts[i] > 1)) {
            return false;
        }
    }
    return q->playersSlain == 0 && (q->flags & kFlagsServerCompletes) == 0 && q->repObjectiveFaction == 0 &&
           q->repObjectiveFaction2 == 0 && q->money >= 0;
}

bool QuestLog::isFailed(const GameWorld& world, int index) const {
    const auto fields = slotFields(world, index);
    return fields && (((*fields)[1] & kStateFailed) != 0 || m_entries[index].failed);
}

bool QuestLog::isQuestFailed(std::uint32_t quest) const {
    const int i = indexOf(quest);
    return i >= 0 && m_entries[i].failed;
}

// orig: 0x005DEAE0
int QuestLog::headerIndex(GameWorld& world, int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= m_entries.size()) {
        return -1;
    }
    std::int32_t id = m_entries[index].id;
    if (!m_entries[index].header) {
        const auto lookup = world.quest(static_cast<std::uint32_t>(id));
        if (lookup.record == nullptr) {
            return -1;
        }
        id = lookup.record->zoneOrSort;
    }
    const auto it = std::ranges::find(m_headers, id);
    return it == m_headers.end() ? -1 : static_cast<int>(it - m_headers.begin());
}

// orig: 0x005E0000's header half
std::string QuestLog::headerTitle(const GameWorld& world, std::int32_t id) {
    if (id == 0) {
        return "Missing header! (quest designers)";
    }
    const db::Database* db = world.database();
    if (db == nullptr) {
        return {};
    }
    if (id < 0) {
        const auto sorts = db->table<db::schema::QuestSort>();
        const auto row = sorts ? sorts->get().find(static_cast<std::uint32_t>(-id)) : std::nullopt;
        return row ? std::string(row->getLocString(db::schema::QuestSort::kSortName)) : std::string{};
    }
    const auto areas = db->table<db::schema::AreaTable>();
    const auto row = areas ? areas->get().find(static_cast<std::uint32_t>(id)) : std::nullopt;
    return row ? std::string(row->getLocString(db::schema::AreaTable::kAreaName)) : std::string{};
}

// orig: 0x005DFFA0 (a selection that changes also clears the map's quest blob, 0x007F4930: no world map yet)
void QuestLog::select(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= m_entries.size()) {
        m_selection = 0;
    } else if (!m_entries[index].header) {
        m_selection = static_cast<std::uint32_t>(m_entries[index].id);
    }
}

int QuestLog::selectedIndex() const { return m_selection == 0 ? -1 : indexOf(m_selection); }

// orig: 0x005E0CC0 -> 0x006D4F80
void QuestLog::abandon(GameWorld& world) {
    if (m_abandon == 0 || playerOf(world) == nullptr) {
        return;
    }
    if (const int i = indexOf(m_abandon); i >= 0) {
        world.questLogRemoveQuest(static_cast<std::uint8_t>(m_entries[i].slot));
    }
}

// orig: 0x005E0C00
void QuestLog::setCollapsed(GameWorld& world, int index, bool collapse) {
    if (index >= 0 && static_cast<std::size_t>(index) < m_entries.size() && m_entries[index].header) {
        const auto it = std::ranges::find(m_headers, m_entries[index].id);
        if (it == m_headers.end()) {
            return;
        }
        const std::uint32_t bit = 1u << (it - m_headers.begin());
        m_expanded = collapse ? (m_expanded & ~bit) : (m_expanded | bit);
    } else {
        m_expanded = collapse ? 0 : ~0u;
    }
    sortRows(world);
    requestUpdate();
}

// orig: 0x005E64D0
void QuestLog::addWatch(GameWorld& world, std::uint32_t quest, int seconds) {
    if (indexOf(quest) < 0) {
        return;
    }
    const std::int64_t now = world.unixTime();
    if (const auto it = std::ranges::find(m_watches, quest, &Watch::quest); it != m_watches.end()) {
        if (it->expires > 0) {
            it->expires = seconds != 0 ? now + seconds : 0;
        }
        return;
    }
    if (m_watches.size() < kMaxWatches) {
        m_watches.push_back({.quest = quest, .expires = seconds != 0 ? now + seconds : 0});
        // 0x005E5C10 sorts them by the watchFrameSort-like cvar (0x00BD0A40): openwow keeps them in watch order.
    }
}

// orig: 0x005DEA60
void QuestLog::removeWatch(std::uint32_t quest) {
    std::erase_if(m_watches, [&](const Watch& w) { return w.quest == quest; });
}

// orig: 0x005DEF60
void QuestLog::shiftWatch(int from, int to) {
    const auto n = static_cast<int>(m_watches.size());
    if (from == to || from < 0 || to < 0 || from >= n || to >= n) {
        return;
    }
    const Watch moved = m_watches[from];
    m_watches.erase(m_watches.begin() + from);
    m_watches.insert(m_watches.begin() + to, moved);
}

// orig: 0x005E1300
int QuestLog::objectiveCount(GameWorld& world, std::uint32_t quest) {
    const auto* q = record(world, quest);
    if (q != nullptr) {
        int n = q->endText.empty() ? 0 : 1;
        n += static_cast<int>(std::ranges::count_if(q->requiredNpcOrGo, [](std::int32_t v) { return v != 0; }));
        for (std::size_t i = 0; i < 6; ++i) {
            const auto item = static_cast<std::int32_t>(q->requiredItems[i]);
            if (item > 0 && (q->requiredItems[i] != q->sourceItem || q->requiredItemCounts[i] > 1)) {
                ++n;
            }
        }
        n += q->repObjectiveFaction != 0 ? 1 : 0;
        n += q->playersSlain != 0 ? 1 : 0;
        if (n != 0) {
            return n;
        }
    }
    return isComplete(world, indexOf(quest), true) ? 1 : 0;
}

// orig: 0x005E1460 with GetQuestLogLeaderBoard's context (use the slot's counts, skip empty rows, show progress)
// A creature's or game object's objective name; " " (0x009E1050) while the cache has none, whose answer fires
// QUEST_LOG_UPDATE (0x005DE9E0 / 0x005DEA10).
std::string QuestLog::objectName(const GameWorld& world, std::int32_t id) {
    const auto entry = static_cast<std::uint32_t>(id) & 0x7FFFFFFF;
    std::string name(id < 0 ? world.gameObjectName(entry) : world.creatureName(entry));
    if (name.empty()) {
        name = " ";
        if (std::ranges::find(m_waitingNames, id) == m_waitingNames.end()) {
            m_waitingNames.push_back(id);
        }
    }
    return name;
}

// The creature and game object objectives; `p` counts the objectives passed.
std::optional<QuestLog::Objective> QuestLog::killObjective(const GameWorld& world, const net::QuestRecord& q,
                                                           const std::array<std::uint32_t, 5>& fields, int n, int& p) {
    for (std::size_t i = 0; i < 4 && p < n; ++i) {
        const std::int32_t id = q.requiredNpcOrGo[i];
        if (id == 0 || ++p != n) {
            continue;
        }
        const std::uint32_t have = counter(fields, i);
        const std::uint32_t need = q.requiredNpcOrGoCount[i];
        Objective o = objectiveOf(id < 0 ? "object" : "monster", need <= have);
        const bool ownText = !q.objectiveTexts[i].empty();
        o.key = ownText || id < 0 ? "QUEST_OBJECTS_FOUND" : "QUEST_MONSTERS_KILLED";
        o.args = {ownText ? q.objectiveTexts[i] : objectName(world, id), number(have), number(need)};
        return o;
    }
    return std::nullopt;
}

namespace {

// An objective item's name; " " (0x009E1050) while the cache has none, the item then put in `waiting`: the cache's
// answer fires QUEST_LOG_UPDATE (0x005DEA40, GetQuestLogLeaderBoard's item callback).
std::string itemName(const GameWorld& world, std::uint32_t item, std::vector<std::uint32_t>& waiting) {
    if (const auto* stats = world.item(item)) {
        return stats->name;
    }
    if (std::ranges::find(waiting, item) == waiting.end()) {
        waiting.push_back(item);
    }
    return " ";
}

/// The item objectives (an item that is the quest's own source item, needed fewer than twice, is skipped).
std::optional<QuestLog::Objective> itemObjective(const GameWorld& world, const net::QuestRecord& q, int n, int& p,
                                                 std::vector<std::uint32_t>& waiting) {
    for (std::size_t i = 0; i < 6 && p < n; ++i) {
        const auto item = static_cast<std::int32_t>(q.requiredItems[i]);
        if (item < 1 || (q.requiredItems[i] == q.sourceItem && q.requiredItemCounts[i] < 2) || ++p != n) {
            continue;
        }
        const auto need = static_cast<std::int32_t>(q.requiredItemCounts[i]);
        const auto have = std::min<std::int64_t>(world.itemCount(q.requiredItems[i]), need);
        QuestLog::Objective o = objectiveOf("item", need <= have);
        o.key = "QUEST_ITEMS_NEEDED";
        o.args = {itemName(world, q.requiredItems[i], waiting), number(have), number(need)};
        return o;
    }
    return std::nullopt;
}

/// The source items a quest not yet complete still needs.
std::optional<QuestLog::Objective> sourceObjective(const GameWorld& world, const net::QuestRecord& q, int n, int& p,
                                                   std::vector<std::uint32_t>& waiting) {
    for (std::size_t i = 0; i < 4 && p < n; ++i) {
        if (static_cast<std::int32_t>(q.requiredSourceItems[i]) < 1 || ++p != n) {
            continue;
        }
        const auto have = world.itemCount(q.requiredSourceItems[i]);
        QuestLog::Objective o = objectiveOf("item", have > 0);
        o.key = "QUEST_INTERMEDIATE_ITEMS_NEEDED";
        o.args = {itemName(world, q.requiredSourceItems[i], waiting), number(have)};
        return o;
    }
    return std::nullopt;
}

} // namespace

// orig: 0x005E1460 with GetQuestLogLeaderBoard's context (use the slot's counts, skip empty rows, show progress)
std::optional<QuestLog::Objective> QuestLog::objective(GameWorld& world, std::uint32_t quest, int n) {
    if (playerOf(world) == nullptr) {
        return std::nullopt;
    }
    if (quest == 0) {
        quest = m_selection;
    }
    int row = indexOf(quest);
    if (row < 0) {
        row = selectedIndex(); // the client falls back to the selection's slot
    }
    const auto* q = static_cast<std::int32_t>(quest) > 0 ? record(world, quest) : nullptr;
    const auto fields = slotFields(world, row);
    if (q == nullptr || !fields) {
        return std::nullopt;
    }
    int p = -1;
    if (!q->endText.empty()) {
        p = 0;
        if (n == 0) {
            Objective o = objectiveOf("event", ((*fields)[1] & kStateComplete) != 0);
            o.text = q->endText;
            return o;
        }
    }
    if (auto o = killObjective(world, *q, *fields, n, p)) {
        return o;
    }
    if (auto o = itemObjective(world, *q, n, p, m_waitingItems)) {
        return o;
    }
    const bool complete = isComplete(world, row, true);
    if (!complete) {
        if (auto o = sourceObjective(world, *q, n, p, m_waitingItems)) {
            return o;
        }
    }
    if (q->playersSlain != 0) {
        const std::uint32_t have = counter(*fields, 0);
        Objective o = objectiveOf("player", q->playersSlain <= have);
        o.key = "QUEST_PLAYERS_KILLED";
        o.args = {number(have), number(q->playersSlain)};
        return o;
    }
    // 0x005E1460: QUEST_FACTION_NEEDED with the faction name, the current standing label and the
    // required standing's label. The Lua layer resolves the two FACTION_STANDING_LABEL keys.
    if (q->repObjectiveFaction != 0) {
        const auto info = world.factionInfoById(q->repObjectiveFaction);
        const int currentRank = info ? info->standingID - 1 : ReputationState::rankForStanding(0);
        const int requiredRank = ReputationState::rankForStanding(q->repObjectiveValue);
        const std::int32_t standing = info ? info->barValue : 0;
        Objective o = objectiveOf("reputation", q->repObjectiveValue <= standing);
        o.key = "QUEST_FACTION_NEEDED";
        o.args = {
            info ? info->name : std::string{},
            std::string("FACTION_STANDING_LABEL") + std::to_string(currentRank + 1),
            std::string("FACTION_STANDING_LABEL") + std::to_string(requiredRank + 1),
        };
        return o;
    }
    if (complete) {
        Objective o = objectiveOf("log", true);
        o.text = q->objectives; // QuestTextParser'd by the caller (it knows the player)
        o.expand = true;
        return o;
    }
    return std::nullopt;
}

std::vector<QuestLog::Event> QuestLog::sync(GameWorld& world) {
    std::vector<Event> events;
    const auto* player = playerOf(world);
    if (player == nullptr) {
        return events;
    }
    watchSlots(world, *player, events);
    for (const auto& update : world.takeQuestUpdates()) {
        onUpdate(world, update, events);
    }
    pollCaches(world, events);
    // 0x005DFEF0 (from CGGameUI_UpdateTimers): watches whose time ran out.
    const std::int64_t now = world.unixTime();
    const auto expired = std::erase_if(m_watches, [&](const Watch& w) { return w.expires > 0 && w.expires <= now; });
    if (expired != 0) {
        requestUpdate();
    }
    if (m_updatePending) {
        m_updatePending = false;
        events.push_back(event("QUEST_LOG_UPDATE"));
    }
    return events;
}

// 0x006DF370 for each slot whose quest id changed. A new active player: the client's watchers start from its values
// (0x006E5960), and the log is rebuilt.
void QuestLog::watchSlots(GameWorld& world, const object::Object& player, std::vector<Event>& events) {
    if (player.guid() != m_player) {
        m_player = player.guid();
        for (std::size_t s = 0; s < kSlots; ++s) {
            m_slots[s] = slotOf(player, s);
        }
        m_pendingRecords = 0;
        rebuild(world);
    }
    for (std::size_t s = 0; s < kSlots; ++s) {
        const auto now = slotOf(player, s);
        const auto old = m_slots[s];
        m_slots[s] = now;
        if (now[0] != old[0]) {
            onSlotChanged(world, s, old, events);
        }
    }
}

// The cache answers the log waits for: the records of the last rebuild (0x005DE8F0, the last one rebuilds), the
// records and names the Lua functions asked for (0x005DE930, 0x005DE9E0: QUEST_LOG_UPDATE), the accepted quests.
void QuestLog::pollCaches(GameWorld& world, std::vector<Event>& events) {
    if (m_pendingRecords > 0 && std::ranges::none_of(m_slots, [&](const auto& slot) {
            return static_cast<std::int32_t>(slot[0]) > 0 && world.quest(slot[0]).record == nullptr;
        })) {
        m_pendingRecords = 0;
        rebuild(world);
    }
    std::erase_if(m_waiting, [&](std::uint32_t id) {
        const auto lookup = world.quest(id);
        if (lookup.answered && lookup.record == nullptr) {
            log::warn("quest log: Invalid quest log entry ({})", id);
        } else if (lookup.answered) {
            requestUpdate();
        }
        return lookup.answered;
    });
    std::erase_if(m_waitingNames, [&](std::int32_t id) {
        const auto entry = static_cast<std::uint32_t>(id) & 0x7FFFFFFF;
        const bool known = !(id < 0 ? world.gameObjectName(entry) : world.creatureName(entry)).empty();
        if (known) {
            requestUpdate();
        }
        return known;
    });
    std::erase_if(m_waitingItems, [&](std::uint32_t item) {
        const bool known = world.item(item) != nullptr;
        if (known) {
            requestUpdate();
        }
        return known;
    });
    std::erase_if(m_announce, [&](std::uint32_t id) {
        const auto lookup = world.quest(id);
        if (lookup.answered && lookup.record != nullptr) {
            announceAccepted(world, id, events);
        }
        return lookup.answered;
    });
}

// orig: 0x006DF370 (its status query to the givers, 0x006D50C0, is Session's: it watches the field)
void QuestLog::onSlotChanged(GameWorld& world, std::size_t slot, const std::array<std::uint32_t, 5>& old,
                             std::vector<Event>& events) {
    rebuild(world);
    const std::array<std::uint32_t, 5>& now = m_slots[slot];
    const std::uint32_t id = now[0];
    if (id != 0 && (id != old[0] || ((now[1] & kStateFailed) == 0 && (old[1] & kStateFailed) != 0))) {
        const auto lookup = world.quest(id);
        if (lookup.record != nullptr) {
            announceAccepted(world, id, events);
        } else if (std::ranges::find(m_announce, id) == m_announce.end()) {
            m_announce.push_back(id); // 0x006DF2B0 when it comes
        }
    }
    if (const auto* q = world.quest(id).record; q != nullptr && (q->flags & kFlagAutoComplete) != 0) {
        if (const int i = indexOf(id); i >= 0 && isComplete(world, i, true)) {
            world.questGiverCompleteQuest(world.player(), id);
        }
    }
}

// orig: 0x006DF370's middle: "Quest accepted: %s" (0x92; the sounds 0x28, 0x26 for a type-1 quest are not played)
// and QUEST_ACCEPTED with the log index.
void QuestLog::announceAccepted(GameWorld& world, std::uint32_t quest, std::vector<Event>& events) const {
    const auto* q = world.quest(quest).record;
    if (q == nullptr) {
        return;
    }
    ChatLineView line;
    line.origin = ChatLineView::Origin::ChatError;
    line.notice = "ERR_QUEST_ACCEPTED_S";
    line.noticeArg = q->title;
    world.postChatLine(line);
    events.push_back(event("QUEST_ACCEPTED", {static_cast<double>(indexOf(quest) + 1)}));
}

namespace {

/// A game error as 0x006D8030 shows it: kind 0 a SYSTEM line, kind 1 UI_INFO_MESSAGE.
void postError(GameWorld& world, std::string key, std::vector<std::string> args, bool chat) {
    ChatLineView line;
    line.origin = ChatLineView::Origin::ChatError;
    line.notice = std::move(key);
    line.noticeArgs = std::move(args);
    if (line.noticeArgs.empty()) {
        line.noticeArgs.emplace_back();
    }
    line.errorInChat = chat;
    line.infoMessage = !chat;
    world.postChatLine(line);
}

/// Whether the slot holding `quest` says failed (0x006D8030's loop over the 25 slots).
bool slotFailed(const GameWorld& world, std::uint32_t quest) {
    const auto* player = playerOf(world);
    for (std::size_t s = 0; player != nullptr && s < QuestLog::kSlots; ++s) {
        const auto f = slotOf(*player, s);
        if (f[0] == quest) {
            return (f[1] & kStateFailed) != 0;
        }
    }
    return false;
}

/// ADD_KILL's message: the objective's own text, else the creature's or object's cached name (none without it).
bool killMessage(GameWorld& world, const net::QuestRecord* q, const net::QuestUpdate& update) {
    const std::vector<std::string> counts{std::to_string(update.count), std::to_string(update.needed)};
    for (std::size_t i = 0; q != nullptr && i < 4; ++i) {
        if (q->requiredNpcOrGo[i] == update.entry && !q->objectiveTexts[i].empty()) {
            postError(world, "ERR_QUEST_ADD_FOUND_SII", {q->objectiveTexts[i], counts[0], counts[1]}, false);
            return true;
        }
    }
    const bool object = update.entry < 0;
    const auto entry = static_cast<std::uint32_t>(update.entry) & 0x7FFFFFFF;
    const std::string name(object ? world.gameObjectName(entry) : world.creatureName(entry));
    if (name.empty()) {
        return false;
    }
    postError(world, object ? "ERR_QUEST_ADD_FOUND_SII" : "ERR_QUEST_ADD_KILL_SII", {name, counts[0], counts[1]},
              false);
    return true;
}

} // namespace

// orig: 0x006D8030 - nothing for a failed quest.
void QuestLog::onUpdate(GameWorld& world, const net::QuestUpdate& update, std::vector<Event>& events) {
    namespace op = net::opcode;
    const bool failed = isQuestFailed(update.quest) || slotFailed(world, update.quest);
    const auto* q = world.quest(update.quest).record;
    if (q == nullptr) {
        log::warn("quest log: Unknown questID ({}) in QuestUpdate", update.quest);
    }
    const auto watchUpdate = [&] {
        events.push_back(event("QUEST_WATCH_UPDATE", {static_cast<double>(indexOf(update.quest) + 1)}));
    };
    if (update.opcode == op::SMSG_QUESTUPDATE_FAILEDTIMER) {
        // 0x005E5840: the row is failed unless it is complete, and the givers are asked again (0x006D50C0).
        if (const int i = indexOf(update.quest); i >= 0 && !isComplete(world, i, true)) {
            m_entries[static_cast<std::size_t>(i)].failed = true;
            world.questGiverStatusMultipleQuery();
        }
    }
    if (failed) {
        return;
    }
    switch (update.opcode) {
    case op::SMSG_QUESTUPDATE_ADD_PVP_KILL:
        if (q != nullptr) {
            postError(world, "ERR_QUEST_ADD_PLAYER_KILL_SII", {number(update.count), number(q->playersSlain)}, false);
            watchUpdate();
        }
        return;
    case op::SMSG_QUESTUPDATE_FAILEDTIMER:
    case op::SMSG_QUESTUPDATE_FAILED:
        if (q != nullptr) {
            postError(world, "ERR_QUEST_FAILED_S", {q->title}, true);
        }
        return;
    case op::SMSG_QUESTUPDATE_COMPLETE:
        if (q != nullptr && !q->endText.empty()) {
            postError(world, "ERR_QUEST_OBJECTIVE_COMPLETE_S", {q->endText}, false);
            watchUpdate();
        } else if (q != nullptr) {
            postError(world, "ERR_QUEST_UNKNOWN_COMPLETE", {}, false);
        }
        return;
    case op::SMSG_QUESTUPDATE_ADD_KILL:
        if (killMessage(world, q, update)) {
            watchUpdate();
        }
        return;
    default: return;
    }
}

// orig: 0x005E6940
void QuestLog::rebuild(GameWorld& world) {
    if (m_pendingRecords != 0) {
        return;
    }
    const auto* player = playerOf(world);
    if (player == nullptr) {
        return;
    }
    // The old headers with their state: minus the id for an expanded one.
    std::vector<std::int32_t> old;
    old.reserve(m_headers.size());
    for (std::size_t i = 0; i < m_headers.size(); ++i) {
        old.push_back((m_expanded & (1u << i)) != 0 ? -m_headers[i] : m_headers[i]);
    }
    m_entries.clear();
    m_headers.clear();
    const std::int64_t now = world.unixTime();
    for (std::size_t s = 0; s < kSlots; ++s) {
        const auto fields = slotOf(*player, s);
        const auto id = static_cast<std::int32_t>(fields[0]);
        if (id <= 0) {
            continue;
        }
        const auto* q = world.quest(static_cast<std::uint32_t>(id)).record;
        if (q == nullptr) {
            ++m_pendingRecords;
            continue;
        }
        m_entries.push_back({.id = id, .slot = static_cast<std::int32_t>(s)});
        // A timer that ran out (the QUERY_TIME offset at 0x00C23AE8): failed unless complete, and the givers are
        // asked again (0x005E57E0 -> 0x006D50C0) on every rebuild until the server fails the quest.
        if (const auto timer = static_cast<std::int64_t>(fields[4]);
            timer != 0 && (fields[1] & kStateFailed) == 0 && now != 0 && timer - now - 1 < 0) {
            const int i = static_cast<int>(m_entries.size()) - 1;
            if (!isComplete(world, i, true)) {
                m_entries[i].failed = true;
                world.questGiverStatusMultipleQuery();
            }
        }
        if (std::ranges::find(m_headers, q->zoneOrSort) == m_headers.end()) {
            m_headers.push_back(q->zoneOrSort);
            m_entries.push_back({.id = q->zoneOrSort, .header = true});
        }
    }
    if (m_pendingRecords != 0) {
        return; // the client goes on with what it has; the last answer rebuilds (0x005DE8F0)
    }
    sortHeaders(world, old);
    sortRows(world);
    // The watched quests that left the log (0x005DEA60), and the deferred QUEST_LOG_UPDATE.
    std::erase_if(m_watches, [&](const Watch& w) { return indexOf(w.quest) < 0; });
    requestUpdate();
}

void QuestLog::sortHeaders(const GameWorld& world, const std::vector<std::int32_t>& old) {
    std::ranges::stable_sort(m_headers, [&](std::int32_t a, std::int32_t b) {
        if (a == b) {
            return false;
        }
        if (a == 0 || b == 0) {
            return a == 0;
        }
        return compareText(headerTitle(world, a), headerTitle(world, b)) < 0;
    });
    std::uint32_t bits = 0;
    for (std::size_t i = 0; i < m_headers.size() && i < 32; ++i) {
        const std::int32_t id = m_headers[i];
        const auto it = std::ranges::find_if(old, [id](std::int32_t o) { return o == id || o == -id; });
        if (it == old.end() || *it == -id) {
            bits |= 1u << i;
        }
    }
    m_expanded = bits;
}

namespace {

/// What the row order (0x005E08F0) compares of a row.
struct RowKey {
    int header = 0;
    bool isHeader = false;
    bool collapsed = false;
    const net::QuestRecord* q = nullptr;
};

int compareRows(const RowKey& a, const RowKey& b, std::int32_t playerLevel) {
    if (a.collapsed != b.collapsed) {
        return a.collapsed ? 1 : -1; // the quests of collapsed headers go last
    }
    if (a.collapsed) {
        return 0;
    }
    if (a.header != b.header) {
        return a.header < b.header ? -1 : 1;
    }
    if (a.isHeader != b.isHeader) {
        return a.isHeader ? -1 : 1;
    }
    if (a.isHeader || a.q == nullptr || b.q == nullptr) {
        return 0;
    }
    const std::int32_t la = a.q->level == -1 ? playerLevel : a.q->level;
    const std::int32_t lb = b.q->level == -1 ? playerLevel : b.q->level;
    if (la == lb) {
        return compareText(a.q->title, b.q->title);
    }
    return lb <= la ? 1 : -1;
}

} // namespace

// orig: 0x005E0B80 with the order 0x005E08F0
void QuestLog::sortRows(GameWorld& world) {
    const auto* self = playerOf(world);
    const std::int32_t playerLevel = self != nullptr ? static_cast<std::int32_t>(self->u32(uf::UNIT_FIELD_LEVEL)) : 0;
    const auto keyOf = [&](const Entry& e) {
        RowKey k;
        k.isHeader = e.header;
        std::int32_t zone = e.id;
        if (!e.header) {
            k.q = world.quest(static_cast<std::uint32_t>(e.id)).record;
            zone = k.q != nullptr ? k.q->zoneOrSort : 0;
        }
        const auto it = std::ranges::find(m_headers, zone);
        k.header = it == m_headers.end() ? 0 : static_cast<int>(it - m_headers.begin());
        k.collapsed = !e.header && collapsed(k.header);
        return k;
    };
    std::ranges::stable_sort(
        m_entries, [&](const Entry& a, const Entry& b) { return compareRows(keyOf(a), keyOf(b), playerLevel) < 0; });
    m_shown = m_entries.size();
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        if (!m_entries[i].header) {
            const int h = headerIndex(world, static_cast<int>(i));
            if (h >= 0 && h < 25 && collapsed(h)) {
                --m_shown;
            }
        }
    }
}

int questRewardXp(const db::Database& db, std::int32_t questLevel, std::uint32_t xpId, std::int32_t playerLevel) {
    constexpr std::uint32_t kColumns = 10; // QuestXP.dbc's Difficulty[10] after its id
    const std::int32_t level = questLevel == -1 ? playerLevel : questLevel;
    const auto table = db.table<db::schema::QuestXP>();
    const auto row = table && level >= 0 ? table->get().find(static_cast<std::uint32_t>(level)) : std::nullopt;
    if (!row || xpId >= kColumns) { // the client reads past the row for a column of 10 or more
        return 0;
    }
    const int gap = ((level - playerLevel) * 2) + 20;
    const int tenths = std::clamp(gap, 1, 10);
    const int xp =
        static_cast<int>(row->getUInt32(db::schema::QuestXP::kDifficulty0 + (xpId * 4))) * tenths / 10;
    if (xp <= 100) {
        return (xp + 2) / 5 * 5;
    }
    if (xp <= 500) {
        return (xp + 5) / 10 * 10;
    }
    if (xp <= 1000) {
        return (xp + 12) / 25 * 25;
    }
    return (xp + 25) / 50 * 50;
}

std::optional<QuestItemPushUpdate> questItemPushUpdate(GameWorld& world, const ItemPushEffects& push, QuestLog& log) {
    if (!push.self) {
        return std::nullopt; // 0x006D7DE0 starts by comparing the packet's guid with the active player's
    }
    for (const auto& entry : log.entries()) {
        if (entry.header || log.isQuestFailed(static_cast<std::uint32_t>(entry.id))) {
            continue;
        }
        const auto quest = static_cast<std::uint32_t>(entry.id);
        const net::QuestRecord* record = log.record(world, quest); // 0x0067DE90; its answer retries via 0x006D7D70
        if (record == nullptr) {
            continue;
        }
        for (std::size_t i = 0; i < record->requiredItems.size(); ++i) {
            if (record->requiredItems[i] != push.push.itemEntry) {
                continue;
            }
            const std::uint32_t required = record->requiredItemCounts[i];
            const std::int64_t before =
                static_cast<std::int64_t>(push.push.countInInventory) - static_cast<std::int64_t>(push.push.count);
            if (std::cmp_greater_equal(before, required)) {
                break; // the player already had enough: no message, and no later required item either
            }
            const net::ItemStats* item = world.item(push.push.itemEntry);
            // 0x00817D10 picks a plural name for counts above one; openwow's query keeps one name, the fallback.
            const std::string name = item != nullptr ? item->name : std::string{};
            QuestItemPushUpdate update;
            update.quest = quest;
            update.index = log.indexOf(quest);
            update.line.origin = ChatLineView::Origin::ChatError;
            update.line.notice = "ERR_QUEST_ADD_ITEM_SII"; // error 0x109: "%s: %d/%d"
            update.line.noticeArgs = {name, number(std::min(push.push.countInInventory, required)), number(required)};
            update.line.errorInChat = false; // error kind 2: UI_ERROR_MESSAGE
            update.autoComplete = (record->flags & kFlagAutoComplete) != 0;
            return update;
        }
    }
    return std::nullopt;
}

} // namespace ow::ui
