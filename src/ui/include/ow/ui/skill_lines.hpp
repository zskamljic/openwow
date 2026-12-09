#pragma once
/// @file skill_lines.hpp
/// The skill frame's list (orig: SkillInfo.cpp, docs/re/skills.md): the player's skill lines grouped under
/// SkillLineCategory headers, which headers are collapsed, which line is selected, and the skill points a player
/// has put on lines but not sent yet (AddSkillUp .. AcceptSkillUps). The client keeps it in globals at
/// 0x00C22AE8..0x00C22B18 and rebuilds it when a skill's value or temporary bonus changes; this class is the same
/// state, kept in the UI environment and synced once a frame from the player's fields.

#include "ow/db/dbc.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace ow::db {
class Database;
}
namespace ow::object {
class Object;
}

namespace ow::ui {

class GameWorld;

/// The DBC rows the skill list reads, indexed once per database.
class SkillTables {
public:
    explicit SkillTables(const db::Database& db);

    [[nodiscard]] const db::Database& database() const { return *m_db; }
    /// SkillRaceClassInfo_Find (orig: 0x00810ED0): the skill's first row, in record order, whose race mask (+8) and
    /// class mask (+0xC) are 0 or hold the bit of `race` / `cls`.
    [[nodiscard]] std::optional<db::RecordView> raceClassInfo(std::uint8_t race, std::uint8_t cls,
                                                              std::uint32_t skill) const;
    /// The step cost (orig: 0x00810460): SkillTiers row SRCI+0x18's cost[step]; 0 without the row or past step 15.
    [[nodiscard]] std::int32_t stepCost(const db::RecordView& info, std::uint32_t step) const;
    /// The cost of raising the skill to `rank` (orig: 0x00810F50): the SkillCostsData rows of the skill's
    /// SkillLine.SkillCostsID, the (rank-1)th's cost[SRCI+0x1C]; 0 without them or past their count.
    [[nodiscard]] std::int32_t rankCost(const db::RecordView& info, std::int32_t rank) const;

private:
    const db::Database* m_db;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> m_infoRows; ///< skill -> SRCI record indices
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> m_costRows; ///< SkillCostsID -> record indices
};

class SkillLines {
public:
    /// One line (orig: SkillLineInfo, 0x14 bytes): a header has skill 0.
    struct Line {
        std::uint32_t skill = 0;     ///< +0: SkillLine.dbc id, 0 for a category header
        std::uint32_t category = 0;  ///< +4: SkillLineCategory.dbc id
        bool visible = true;         ///< +8: its header is expanded (headers are always visible)
        bool unlearned = false;      ///< +0xC: the skill's value was 0 when the list was built
        std::int32_t pendingUps = 0; ///< +0x10: AddSkillUp's points not yet sent
    };

    /// The list's fields changed since the last call (the value and temporary bonus of each of the 128 slots, the
    /// fields whose callbacks rebuild it: 0x006DA4A0, 0x006D1BC0); rebuilds it then. True: fire
    /// SKILL_LINES_CHANGED.
    bool sync(const GameWorld& world);
    /// 0x005CD9B0: build the list from the player's skill slots, every header expanded, no points pending.
    void rebuild(const object::Object& player, const SkillTables& tables);

    [[nodiscard]] int numVisible() const { return m_numVisible; }
    [[nodiscard]] int size() const { return static_cast<int>(m_lines.size()); }
    /// The zero-based line `index` (the client reads past the visible count too); null past the list.
    [[nodiscard]] const Line* line(int index) const;
    /// Line `index`'s header is expanded (orig: 0x005CD710); false for a line past the list.
    [[nodiscard]] bool expanded(int index) const;

    /// Collapse or expand line `index`'s header (orig: 0x005CD760 / 0x005CD7C0), every header for a negative index
    /// (the scripts' index 0). False when nothing was done (no SKILL_LINES_CHANGED).
    bool setExpanded(int index, bool expanded, const SkillTables& tables);

    /// SetSelectedSkill / GetSelectedSkill (orig: 0x005CD860, 0x005CD360): the selection is a skill id; a header or
    /// a line past the list selects none. selected() is the zero-based visible line of that skill, else -1.
    void select(int index);
    [[nodiscard]] int selected() const;

    /// AddSkillUp / RemoveSkillUp (orig: 0x005CDBF0, 0x005CDD20). True when the points changed.
    bool addSkillUp(int index, const object::Object& player, const SkillTables& tables);
    bool removeSkillUp(int index, const object::Object& player, const SkillTables& tables);
    /// AcceptSkillUps (orig: 0x005CE5D0): with a pending cost, the (skill, points) pairs of the visible lines that
    /// have points (possibly none: the client still sends the packet), and every line's points cleared; nullopt
    /// without a pending cost.
    [[nodiscard]] std::optional<std::vector<std::pair<std::uint32_t, std::uint32_t>>> takeSkillUps();
    /// CancelSkillUps (orig: 0x005CD820): every line's points and the pending cost cleared.
    void cancelSkillUps();
    [[nodiscard]] std::int32_t pendingCost() const { return m_pendingCost; }

    /// The tables of `db`, built on first use; null without a database.
    [[nodiscard]] const SkillTables* tables(const db::Database* db);

private:
    struct Category {
        std::uint32_t id = 0;
        bool collapsed = false; ///< +4
    };
    void refresh(const SkillTables& tables); // 0x005CD5E0
    void updateVisibility();
    void sortLines(const db::Database& db);
    [[nodiscard]] int compareLines(const Line& a, const Line& b, const db::Database& db) const; // 0x005CD4A0
    [[nodiscard]] std::optional<std::size_t> categoryOf(int index) const;

    std::vector<Line> m_lines;
    std::vector<Category> m_categories;
    int m_numVisible = 0;
    std::uint32_t m_expandedMask = 0xFFFFFFFFu; ///< 0x00C22AF8: a bit per category position, set = expanded
    std::uint32_t m_selected = 0;               ///< 0x00C22AF4: a skill id
    std::int32_t m_pendingCost = 0;             ///< 0x00C22B00

    // sync's view of the fields: each slot's value and temporary bonus, and the player it read them from.
    std::array<std::uint32_t, 256> m_fields{};
    std::uint64_t m_player = 0;
    std::optional<SkillTables> m_tables;
};

/// The player's slot of `skill` (orig: CGPlayer_C_FindSkillSlot) and its fields, as SkillInfo.cpp reads them.
struct SkillSlotValues {
    std::int32_t value = 0, max = 0; ///< with the permanent bonus (0x0051A250, 0x00594710)
    std::int32_t step = 0;           ///< 0x00594760
    std::int32_t temporary = 0;      ///< 0x005CD920: the temporary bonus, a signed short
};
[[nodiscard]] SkillSlotValues skillSlotValues(const object::Object& player, std::uint32_t skill);

} // namespace ow::ui
