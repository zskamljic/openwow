#pragma once
/// @file reputation_state.hpp
/// The reputation frame's state: the visible faction rows, headers, collapse and selection.
///
/// The original keeps four tables (0x00C23370 headers, 0x00C23488 raw rows, 0x00C23474 raw count,
/// 0x00C23478 visible count). 0x005D2BC0 fills them from Faction.dbc and SMSG_INITIALIZE_FACTIONS;
/// 0x005D1880 counts/sorts them and fires UPDATE_FACTION. This class is the same state in our terms,
/// so FrameXML's GetFactionInfo and friends can read it without the client's addresses.

#include "ow/core/function_ref.hpp"
#include "ow/db/database.hpp"
#include "ow/net/login_state.hpp"
#include "ow/ui/game_world.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ow::ui {

/// The Faction.dbc fields the reputation frame reads. `reputationIndex` is -1 when the faction has no
/// standing; the four masks and bases choose the character's base standing (0x005D2BC0).
struct FactionDefinition {
    std::uint32_t id = 0;
    std::int32_t reputationIndex = -1;
    std::uint32_t parent = 0;
    std::array<float, 2> parentMods{};        // row +0x4C, +0x50: [0] as a child, [1] towards the parent
    std::array<std::int32_t, 2> parentCaps{}; // row +0x54, +0x58: rank indices, same order
    std::array<std::uint32_t, 4> flags{};     // row +0x38, one u32 per race/class pair
    std::array<std::uint32_t, 4> raceMasks{}, classMasks{};
    std::array<std::int32_t, 4> bases{};
    std::string name, description;
};

/// The client's special header ids: -1 is "FACTION_INACTIVE", 0 is "FACTION_OTHER"
/// (0x005D0DA0 and 0x005CFE70).
inline constexpr std::uint32_t kInactiveHeader = 0xFFFFFFFFu, kOtherHeader = 0u;

/// The GlobalStrings-keyed lines of a standing packet (0x0050B8C0 and 0x0050BA10), in the order the original
/// prints them. `name` resolves a Faction.dbc id; an empty answer gives the client's empty name.
[[nodiscard]] std::vector<ChatLineView>
factionStandingLines(const FactionStandingEventView& packet, core::FunctionRef<std::string(std::uint32_t)> name,
                     core::FunctionRef<std::string(std::string_view)> globalText);

class ReputationState {
public:
    /// Faction.dbc, loaded once; an empty database leaves no rows (as the client with no data).
    void load(const db::Database& db);
    [[nodiscard]] bool loaded() const { return !m_definitions.empty(); }
    /// 0x005D0600 / 0x00A2D2FC: the rank (0..7) a standing belongs to. QuestLog's reputation objective
    /// (0x005E1460) labels the required standing with this, and 0x005E0EA0 compares raw standings.
    [[nodiscard]] static int rankForStanding(std::int32_t standing);

    /// Rebuild the raw and visible rows from the standings, as 0x005D2BC0 then 0x005D1880 do.
    /// `watchedIndex` is PLAYER_FIELD_WATCHED_FACTION_INDEX, the reputation index the player watches.
    void rebuild(std::span<const net::FactionStanding> standings, std::uint8_t race, std::uint8_t cls,
                 std::int32_t watchedIndex);
    /// A watched-faction update does not rebuild the rows, only the answer GetWatchedFactionInfo gives.
    void setWatchedIndex(std::int32_t watchedIndex) { m_watchedIndex = watchedIndex; }

    [[nodiscard]] int numFactions() const { return static_cast<int>(m_visible.size()); }
    [[nodiscard]] std::optional<FactionInfo> info(int index) const;
    [[nodiscard]] std::optional<FactionInfo> infoById(std::uint32_t id) const;
    [[nodiscard]] std::optional<WatchedFactionInfo> watchedInfo() const;

    [[nodiscard]] std::optional<std::uint32_t> factionIdAt(int index) const;
    [[nodiscard]] std::optional<std::uint32_t> factionIdForIndex(int index) const;
    [[nodiscard]] std::optional<int> reputationIndexAt(int index) const;
    [[nodiscard]] bool headerAt(int index) const;
    [[nodiscard]] bool inactiveAt(int index) const;

    /// The visible index of the selected Faction.dbc id plus one, or 0 when it is not shown
    /// (GetSelectedFaction, 0x005D0820).
    [[nodiscard]] int selectedIndex() const;
    void selectFaction(std::uint32_t id) { m_selected = id; }

    /// 0x005D1D20: collapsing a header and its children hides its rows; expanding shows them.
    void setCollapsed(std::uint32_t headerId, bool collapsed);
    void setAllCollapsed(bool collapsed);

    /// QuestFrame_SetReputationRows (0x0058D050): each reward's QuestFactionReward amount x 100 (or its override)
    /// through 0x0058C790's rank caps and spillover. `mask` bit i (0x00ACF160) keeps reward i's spillover out.
    [[nodiscard]] ReputationRewardRows rewardRows(std::span<const QuestRewardReputation> rewards,
                                                  std::uint32_t mask) const;

private:
    struct Header {
        std::uint32_t id = 0, parent = 0;
        std::string name;
        bool collapsed = false;
    };
    struct Row {
        std::int32_t reputationIndex = -1;
        std::uint32_t factionId = 0, parent = 0;
        std::size_t header = 0;
        bool isHeader = false, hasRep = false, visible = false;
    };

    [[nodiscard]] const FactionDefinition* definition(std::uint32_t id) const;
    [[nodiscard]] const FactionDefinition* definitionForIndex(std::int32_t index) const;
    [[nodiscard]] std::int32_t total(const FactionDefinition* def, std::int32_t standing) const;
    [[nodiscard]] int rankOf(const FactionDefinition* def, std::int32_t standing) const;
    [[nodiscard]] FactionInfo makeInfo(const Row& row) const;
    [[nodiscard]] static bool applicable(const FactionDefinition& def, std::uint8_t race, std::uint8_t cls);
    void addHeader(std::uint32_t id);
    [[nodiscard]] bool hiddenByParent(std::size_t header) const;
    void sortHeaders();
    void sortRows();
    void applyVisibility();
    void refreshVisible();
    [[nodiscard]] std::int32_t current(const FactionDefinition& def) const;
    void addRewardRow(ReputationRewardRows& out, std::uint32_t faction, std::int32_t amount, std::int32_t capUp,
                      std::int32_t capDown, std::uint32_t from, bool noSpill) const;

    std::vector<FactionDefinition> m_definitions; // by id, ascending
    std::unordered_map<std::uint32_t, std::size_t> m_byId;
    // Faction id -> its children's m_definitions indices, in row order (0x005D2BC0 fills 0x00C2349C).
    std::unordered_map<std::uint32_t, std::vector<std::size_t>> m_children;
    // QuestFactionReward.dbc: id -> the ten amounts.
    std::unordered_map<std::uint32_t, std::array<std::int32_t, 10>> m_questRewards;
    std::array<const FactionDefinition*, net::kFactionCount> m_byIndex{};
    std::vector<net::FactionStanding> m_standings;
    std::uint8_t m_race = 0, m_cls = 0;
    std::int32_t m_watchedIndex = -1;
    std::vector<Header> m_headers;
    std::unordered_map<std::uint32_t, std::size_t> m_headerById;
    std::vector<Row> m_raw, m_visible;
    std::uint32_t m_selected = 0;
};

} // namespace ow::ui
