#pragma once
/// @file quest_log.hpp
/// The client's quest log (QuestLog.cpp; T-0335, docs/re/quests.md): the list QuestLogFrame and WatchFrame read,
/// built from the player's PLAYER_QUEST_LOG fields and the questcache (0x005E6940): the quests under their zone (or
/// sort) headers, the headers' collapse bits, the selection, the watched quests and the objectives' text. Its
/// events are QUEST_LOG_UPDATE (deferred and once a frame, 0x006143F0), QUEST_ACCEPTED and QUEST_WATCH_UPDATE.
///
/// sync() runs once a frame: the slot watcher (0x006DF370), the quest updates (SMSG_QUESTUPDATE_*, 0x006D8030), the
/// questcache's answers (0x005DE8F0) and the watches that ran out (0x005DFEF0).

#include "ow/ui/game_world.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ow::ui {

class QuestLog {
public:
    struct Event {
        std::string name;
        std::vector<EventArg> args;
    };
    /// A row of the list (0x00C237B0, 0x10 bytes): a quest in a log slot, or a header (its zone or minus its sort).
    struct Entry {
        std::int32_t id = 0;   ///< +0x0: the quest id, or the header's zoneOrSort
        std::int32_t slot = 0; ///< +0x4: the quest's PLAYER_QUEST_LOG slot
        bool header = false;   ///< +0x8
        bool failed = false;   ///< +0xC: its timer ran out here (0x005E57E0) or SMSG_QUESTUPDATE_FAILEDTIMER
    };
    /// A watched quest (0x00C23680, 0xC bytes): until `expires` (time(), 0: for good).
    struct Watch {
        std::uint32_t quest = 0;
        std::int64_t expires = 0;
    };
    /// One objective as GetQuestLogLeaderBoard answers it (0x005E1460).
    /// `key` is the GlobalStrings format ("QUEST_MONSTERS_KILLED") its `args` fill; without one, `text` is the
    /// text (with the QuestTextParser codes still in when `expand`).
    struct Objective {
        std::string text;
        std::string key;
        std::vector<std::string> args;
        std::string type; ///< "monster", "object", "item", "event", "player", "log"
        bool finished = false;
        bool expand = false;
    };
    static constexpr std::size_t kSlots = 25;
    static constexpr std::size_t kMaxEntries = 50;
    static constexpr std::size_t kMaxWatches = 25;

    std::vector<Event> sync(GameWorld& world);

    [[nodiscard]] const std::vector<Entry>& entries() const { return m_entries; }
    /// GetNumQuestLogEntries' first value (0x00C23AE4): the rows not hidden under a collapsed header.
    [[nodiscard]] std::size_t shown() const { return m_shown; }
    /// The quest (not header) at `index` (0-based), else 0 (0x005DEC40).
    [[nodiscard]] std::uint32_t questAt(int index) const;
    /// The 0-based row of `quest`, else -1 (0x005DEEB0 minus one).
    [[nodiscard]] int indexOf(std::uint32_t quest) const;
    /// The record of the quest at `index`; asking the cache, a later answer fires QUEST_LOG_UPDATE (0x005DE930).
    const net::QuestRecord* record(GameWorld& world, std::uint32_t quest);
    /// The player's five slot fields for the row at `index`; null without a player or for a header.
    [[nodiscard]] std::optional<std::array<std::uint32_t, 5>> slotFields(const GameWorld& world, int index) const;
    /// 0x005E0EA0: whether the quest at `index` is done; `strict` refuses a quest with nothing to do.
    bool isComplete(GameWorld& world, int index, bool strict);
    /// 0x005E10B0: a quest with nothing to do but come back (no kills, no items but its own source item, no money).
    bool nothingToDo(GameWorld& world, int index);
    /// What the givers' lists show as complete (0x0058BCB0): isComplete(strict) or nothingToDo.
    bool readyToHandIn(GameWorld& world, std::uint32_t quest) {
        const int i = indexOf(quest);
        return isComplete(world, i, true) || nothingToDo(world, i);
    }
    /// The row's failed flag (0x005DEE30) or its slot's state bit 2.
    [[nodiscard]] bool isFailed(const GameWorld& world, int index) const;
    /// 0x005DEE60: the quest is in the log and its row is failed.
    [[nodiscard]] bool isQuestFailed(std::uint32_t quest) const;
    /// The header slot (0x00C23618) of the row at `index`, else -1 (0x005DEAE0).
    int headerIndex(GameWorld& world, int index);
    /// Whether the header slot `h` is collapsed: its bit clear (bit set is expanded).
    [[nodiscard]] bool collapsed(int h) const { return h >= 0 && h < 32 && (m_expanded & (1u << h)) == 0; }
    /// The header's text: AreaTable's name, QuestSort's for a negative id, "Missing header! (quest designers)".
    [[nodiscard]] static std::string headerTitle(const GameWorld& world, std::int32_t id);

    /// SelectQuestLogEntry (0x005DFFA0): a quest row's id becomes the selection; anything else clears it.
    void select(int index);
    [[nodiscard]] std::uint32_t selection() const { return m_selection; }
    /// GetQuestLogSelection's row (0x005DEBD0), -1 for none.
    [[nodiscard]] int selectedIndex() const;
    /// SetAbandonQuest / AbandonQuest (0x005E0CC0).
    void setAbandon() { m_abandon = m_selection; }
    [[nodiscard]] std::uint32_t abandonQuest() const { return m_abandon; }
    void abandon(GameWorld& world);
    /// Expand/CollapseQuestHeader (0x005E0C00): a header row, or every header for any other index.
    void setCollapsed(GameWorld& world, int index, bool collapse);

    [[nodiscard]] const std::vector<Watch>& watches() const { return m_watches; }
    /// AddQuestWatch (0x005E64D0): `seconds` > 0 watches for that long (an existing timed watch is renewed).
    void addWatch(GameWorld& world, std::uint32_t quest, int seconds);
    /// RemoveQuestWatch (0x005DEA60).
    void removeWatch(std::uint32_t quest);
    /// ShiftQuestWatches (0x005DEF60) moves a watch from one place to another.
    void shiftWatch(int from, int to);

    /// GetNumQuestLeaderBoards (0x005E1300) for `quest` (0: the selection).
    int objectiveCount(GameWorld& world, std::uint32_t quest);
    /// GetQuestLogLeaderBoard (0x005E1460): objective `n` (0-based) of `quest` (0: the selection).
    std::optional<Objective> objective(GameWorld& world, std::uint32_t quest, int n);

    /// The deferred QUEST_LOG_UPDATE (0x00615020 0x125): fired once by the next sync.
    void requestUpdate() { m_updatePending = true; }

private:
    /// 0x005E6940: the list from the player's slots, its headers and their collapse bits, the order.
    void rebuild(GameWorld& world);
    /// 0x005E0B80: sort the rows (0x005E08F0) and count the shown ones.
    void sortRows(GameWorld& world);
    void onSlotChanged(GameWorld& world, std::size_t slot, const std::array<std::uint32_t, 5>& old,
                       std::vector<Event>& events);
    void onUpdate(GameWorld& world, const net::QuestUpdate& update, std::vector<Event>& events);
    void announceAccepted(GameWorld& world, std::uint32_t quest, std::vector<Event>& events) const;
    std::string objectName(const GameWorld& world, std::int32_t id);
    std::optional<Objective> killObjective(const GameWorld& world, const net::QuestRecord& q,
                                           const std::array<std::uint32_t, 5>& fields, int n, int& p);
    void watchSlots(GameWorld& world, const object::Object& player, std::vector<Event>& events);
    void pollCaches(GameWorld& world, std::vector<Event>& events);
    /// 0x005DFDC0 and the collapse bits: the headers by name, each keeping its bit, a new one expanded.
    void sortHeaders(const GameWorld& world, const std::vector<std::int32_t>& old);

    std::vector<Entry> m_entries;
    std::vector<std::int32_t> m_headers; ///< 0x00C23618: the headers' zoneOrSort, sorted by name
    std::uint32_t m_expanded = 0;        ///< the collapse cvar (0x00BD0A34 +0x30): a set bit is an expanded header
    std::size_t m_shown = 0;
    std::uint32_t m_selection = 0;        ///< 0x00C23AD8
    std::uint32_t m_abandon = 0;          ///< 0x00C23ADC
    std::vector<Watch> m_watches;         ///< 0x00C23680
    int m_pendingRecords = 0;             ///< 0x00C23AF4: slots whose record the cache did not have at the rebuild
    bool m_updatePending = false;         ///< a deferred QUEST_LOG_UPDATE
    std::vector<std::uint32_t> m_waiting; ///< records asked for by the Lua functions (their answer: QUEST_LOG_UPDATE)
    std::vector<std::int32_t> m_waitingNames;  ///< creatures (and minus game objects) whose name an objective waits for
    std::vector<std::uint32_t> m_waitingItems; ///< items whose record an objective waits for (0x005DEA40's answer)
    std::vector<std::uint32_t> m_announce;     ///< accepted quests waiting for their record (0x006DF2B0)
    std::uint64_t m_player = 0;
    std::array<std::array<std::uint32_t, 5>, kSlots> m_slots{}; ///< the slot fields as last seen
};

/// What an item push tells the quest log (orig: 0x006E2E90 case 0x166 -> 0x006D7DE0 -> 0x006D7C30). The client
/// takes the first non-failed log quest that needs the item and has not got enough of it yet, and returns.
struct QuestItemPushUpdate {
    std::uint32_t quest = 0;   ///< the quest id, for a self-complete request
    int index = -1;            ///< the 0-based row; QUEST_WATCH_UPDATE's argument is index + 1
    ChatLineView line;         ///< ERR_QUEST_ADD_ITEM_SII, shown as UI_ERROR_MESSAGE
    bool autoComplete = false; ///< QuestFlags 0x10000: hand the quest in once its slots say it is done
};

/// Find that quest and build its message. An unanswered questcache record is asked for (0x006D7D70 retries on
/// the answer); `nullopt` then or when no quest needs the item. Never for another player's push.
[[nodiscard]] std::optional<QuestItemPushUpdate> questItemPushUpdate(GameWorld& world, const ItemPushEffects& push,
                                                                     QuestLog& log);

/// A quest's experience before the rate (orig: 0x005E0420): QuestXP.dbc's row for the quest's level (the player's
/// for -1), column `xpId`, scaled by the level gap - a tenth for each level the quest is below the player past five
/// (two per level, never under one tenth) - and rounded to 5, 10, 25 or 50 by size. 0 without the row or column.
[[nodiscard]] int questRewardXp(const db::Database& db, std::int32_t questLevel, std::uint32_t xpId,
                                std::int32_t playerLevel);

} // namespace ow::ui
