#pragma once
/// @file trainer_frame.hpp
/// The client's trainer state (ClassTrainerFrame.cpp; T-0336, docs/re/merchant.md "Trainers"): the trainer
/// (0x00C0E490) and its type (0x00C0E498), the services and one header row per group (0x00C0E4BC, 0x38 bytes each),
/// the groups (0x00C0E4CC: a skill line, or for a profession trainer step / learn / passive), the skill-line filter
/// (0x00C0E4AC), the expanded groups (0x00C0E4B0), the selection (0x00C0E49C) and the greeting (0x00C0DC90), as the
/// load-on-demand Blizzard_TrainerUI reads them through GetTrainerServiceInfo and friends. Its events are
/// TRAINER_SHOW, TRAINER_UPDATE and TRAINER_CLOSED. The service-type filter is the cvar serviceTypeFilter (bit 0
/// available, 1 unavailable, 2 used), which the caller passes in.

#include "ow/core/function_ref.hpp"
#include "ow/net/merchant.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/quest_text.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ow::ui {

class GossipFrame;

class TrainerFrame {
public:
    struct Event {
        std::string name;
        std::vector<EventArg> args;
    };
    /// A row: a service, or a group's header (spell -1).
    struct Row {
        std::int32_t spell = 0;  ///< +0; -1 for a header
        std::uint32_t group = 0; ///< +4: the group's key
        net::TrainerService service;
        bool visible = false; ///< +0x34: passes the filters (the visible rows sort first)
    };
    /// A group (0x28 bytes): its key, its services by state, and the filter's view of it.
    struct Group {
        std::uint32_t key = 0;
        std::array<int, 6> counts{}; ///< +4: services by state
        bool shown = false;          ///< +0x1C: a service passes the type filter and the skill-line filter has it
        bool collapsed = false;      ///< +0x20
        bool profession = false;     ///< +0x24: every service has the profession values (sorts last)
    };
    /// The tradeskill groups' keys (0x00596450): skill steps, learned recipes, passives.
    static constexpr std::uint32_t kStepGroup = 1, kLearnGroup = 2, kPassiveGroup = 3;
    static constexpr std::uint32_t kTradeskillType = 2;
    /// The service-type filter's bits (serviceTypeFilter) and the states.
    static constexpr std::uint8_t kAvailable = 0, kUnavailable = 1, kUsed = 2;

    /// Once a frame: the asks and the packets the session got, the state refresh when what it reads changed
    /// (0x00596B00), and the window's checks (0x0051FDE0). `who` fills the greeting's codes; `typeFilter` is the
    /// serviceTypeFilter cvar. Returns the events, in order.
    using Subject = core::FunctionRef<QuestTextSubject()>;
    std::vector<Event> sync(GameWorld& world, GossipFrame& gossip, Subject who, std::uint32_t typeFilter);

    [[nodiscard]] std::uint64_t trainer() const { return m_trainer; }
    [[nodiscard]] std::uint32_t type() const { return m_type; }
    [[nodiscard]] const std::string& greeting() const { return m_greeting; }
    /// Every row (0x00C0E4A0 of them): the visible ones first.
    [[nodiscard]] const std::vector<Row>& rows() const { return m_rows; }
    /// The row at `index` (0-based), null past the rows.
    [[nodiscard]] const Row* row(int index) const;
    /// GetNumTrainerServices (0x00C0E4A8): the visible rows.
    [[nodiscard]] int visibleCount() const { return m_visible; }
    [[nodiscard]] const std::vector<Group>& groups() const { return m_groups; }
    /// The group a header row stands for (0x005942B0); nullopt for a service or past the rows.
    [[nodiscard]] std::optional<int> headerGroup(int index) const;
    [[nodiscard]] std::uint32_t skillLineFilter() const { return m_skillLineFilter; }
    [[nodiscard]] std::uint32_t expanded() const { return m_expanded; }

    /// The selected row's index (0x00594170): nullopt for none.
    [[nodiscard]] std::optional<int> selection() const;
    /// SelectTrainerService (0x005943A0): the row's spell, 0 for none or a header.
    void select(int index);
    /// BuyTrainerService (0x00594DA0): CMSG_TRAINER_BUY_SPELL for an available service.
    void buy(GameWorld& world, int index) const;

    /// The filters change (0x00594BA0 then TRAINER_UPDATE): a new skill-line filter, expanded set or type filter.
    std::vector<Event> setSkillLineFilter(const GameWorld& world, std::uint32_t mask, std::uint32_t typeFilter);
    std::vector<Event> setExpanded(const GameWorld& world, std::uint32_t mask, std::uint32_t typeFilter);
    std::vector<Event> refilter(const GameWorld& world, std::uint32_t typeFilter);

    /// CloseTrainer (0x00594370 -> 0x005940E0 with 0): TRAINER_CLOSED, the "npc" unit released.
    std::vector<Event> close(GameWorld& world);

private:
    void onList(GameWorld& world, GossipFrame& gossip, const net::TrainerList& list, Subject who,
                std::uint32_t typeFilter, std::vector<Event>& events);
    /// 0x005940E0: a new trainer (or none), the "npc" unit set or released.
    void setTrainer(GameWorld& world, GossipFrame& gossip, std::uint64_t guid, std::uint32_t type,
                    std::vector<Event>& events);
    /// 0x00596450's grouping: the service's group key (0 drops it).
    [[nodiscard]] std::uint32_t groupKey(const GameWorld& world, std::uint32_t spell) const;
    void sortGroups(const GameWorld& world);
    void filter(const GameWorld& world, std::uint32_t typeFilter);
    void sortRows(const GameWorld& world);
    [[nodiscard]] bool rowVisible(const Row& r, std::uint32_t typeFilter) const;
    /// 0x00596B00: each service's state from what the player knows, its skills and level.
    void refreshStates(const GameWorld& world);
    void recount();
    /// What 0x00596B00's callers watch: the spells known, the money, the skills, the level.
    [[nodiscard]] static std::uint64_t playerSignature(const GameWorld& world);

    std::uint64_t m_trainer = 0;
    std::uint32_t m_type = 0;
    std::string m_greeting;
    std::vector<Row> m_rows;
    std::vector<Group> m_groups;
    int m_visible = 0;
    std::uint32_t m_skillLineFilter = 0xFFFFFFFF;
    std::uint32_t m_expanded = 0xFFFFFFFF;
    std::int32_t m_selection = 0;
    std::uint32_t m_asks = 0;      ///< the session's trainerAsks() last seen
    std::uint64_t m_signature = 0; ///< playerSignature() last seen
    std::uint64_t m_held = 0;
};

} // namespace ow::ui
