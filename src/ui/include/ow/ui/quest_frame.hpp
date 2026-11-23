#pragma once
/// @file quest_frame.hpp
/// The client's quest dialog (QuestFrame.cpp; T-0335, docs/re/quests.md "The dialog"): the giver (0x00C0D648), the
/// dialog's kind (0x00C0D658: greeting, detail, progress, reward), its texts, its quest lists and item rows, as
/// FrameXML's QuestFrame reads them through GetTitleText, GetNumQuestChoices and friends. Its events are
/// QUEST_GREETING, QUEST_DETAIL, QUEST_PROGRESS, QUEST_COMPLETE and QUEST_FINISHED.
///
/// The giver is the "npc" unit while the dialog is open: opening it releases the unit from the gossip (one
/// GOSSIP_CLOSED, 0x0051FCE0 -> 0x00512E60), and a gossip that takes the unit closes the dialog.

#include "ow/core/function_ref.hpp"
#include "ow/net/quest.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/quest_text.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::ui {

class GossipFrame;
class QuestLog;

class QuestFrame {
public:
    struct Event {
        std::string name;
        std::vector<EventArg> args;
    };
    enum class Dialog : std::uint8_t { Greeting = 0, Detail = 1, Progress = 2, Reward = 3 };
    /// A quest of the greeting's lists (0x00C05AE8 available, 0x00C01868 active; rows of 0x214).
    struct ListQuest {
        std::uint32_t id = 0;
        std::int32_t level = 0;
        std::uint32_t flags = 0;
        bool handIn = false; ///< +0x20C: an available quest with icon 0, which SelectAvailableQuest hands in
        bool repeatable = false;
        std::string title;
    };
    /// An item row (0x00C01740 + 0x24 each): an empty one counts 1.
    struct Item {
        std::uint32_t item = 0, displayId = 0, count = 1;
    };
    struct Rows {
        Item reward, choice, required;
    };
    using Subject = core::FunctionRef<QuestTextSubject()>;
    using GlobalText = std::function<std::string(std::string_view)>;

    /// Once a frame: the giver's packets (QUEST_COMPLETE's messages wait for the quest's record), the reach check
    /// (0x0051FDE0) and a gossip that took the "npc" unit. Returns the events, in order.
    std::vector<Event> sync(GameWorld& world, GossipFrame& gossip, QuestLog& log, Subject who, const GlobalText& text);

    [[nodiscard]] std::uint64_t npc() const { return m_npc; }
    [[nodiscard]] Dialog dialog() const { return m_dialog; }
    [[nodiscard]] std::uint32_t quest() const { return m_quest; }
    [[nodiscard]] const std::string& title() const { return m_title; }
    [[nodiscard]] const std::string& greeting() const { return m_greeting; }
    [[nodiscard]] const std::string& questText() const { return m_questText; }
    [[nodiscard]] const std::string& objectives() const { return m_objectives; }
    [[nodiscard]] const std::string& progressText() const { return m_progressText; }
    [[nodiscard]] const std::string& rewardText() const { return m_rewardText; }
    [[nodiscard]] const std::vector<ListQuest>& available() const { return m_available; }
    [[nodiscard]] const std::vector<ListQuest>& active() const { return m_active; }
    [[nodiscard]] const std::array<Rows, 6>& rows() const { return m_rows; }
    /// The row of `type` ("reward", "choice", "required"; 0x0058BBC0), null for another word or past six.
    [[nodiscard]] const Item* row(std::string_view type, std::size_t index) const;
    /// GetNumQuestRewards / Choices / Items: rows until the first empty one (reward and choice by item, required by
    /// display id, as 0x0058C190 .. 0x0058C250 read).
    [[nodiscard]] int rewardCount() const;
    [[nodiscard]] int choiceCount() const;
    [[nodiscard]] int requiredCount() const;
    [[nodiscard]] const net::QuestRewards& rewards() const { return m_rewards; }
    [[nodiscard]] std::uint32_t rewardMoney() const { return m_rewardMoney; }
    [[nodiscard]] std::uint32_t rewardXp() const { return m_rewardXp; }
    [[nodiscard]] std::uint32_t moneyToGet() const { return m_moneyToGet; }
    [[nodiscard]] std::uint32_t suggestedPlayers() const { return m_suggested; }
    [[nodiscard]] std::uint32_t flags() const { return m_flags; }
    /// IsQuestCompletable (0x0058CBB0): the server said so and we carry every required item.
    [[nodiscard]] bool completable(const GameWorld& world) const;

    /// SelectAvailableQuest / SelectActiveQuest (0x0058CC20 / 0x0058CCB0), index 0-based.
    void selectQuest(GameWorld& world, int index, bool active);
    /// AcceptQuest (0x0058CD20), DeclineQuest (0x0058CE00), CompleteQuest (0x0058CF40), CloseQuest (0x0058D350).
    std::vector<Event> accept(GameWorld& world, const GossipFrame& gossip);
    std::vector<Event> decline(GameWorld& world, const GossipFrame& gossip);
    void complete(GameWorld& world);
    std::vector<Event> close(GameWorld& world, const GossipFrame& gossip);
    /// GetQuestReward(choice) (0x0058CFA0), choice 0-based (-1 without one); false for a choice out of range.
    bool getReward(GameWorld& world, int choice);

    /// The reward reputation rows (0x00C01840/0x00C01818, count 0x00C0173C). The dialog's rewards (0x0058DD50) and
    /// ProcessQuestLogRewardFactions (0x005DF8A0) both rebuild them through 0x0058D050; GetNumQuestLogRewardFactions
    /// and GetQuestLogRewardFactionInfo read whichever came last.
    void setReputationRows(const GameWorld& world, std::span<const QuestRewardReputation> rewards, std::uint32_t mask);
    [[nodiscard]] const ReputationRewardRows& reputationRows() const { return m_reputationRows; }

private:
    void onPacket(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestGiverPacket packet,
                  std::vector<Event>& events);
    void handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestList& p, std::vector<Event>& events);
    void handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestDetails& p, std::vector<Event>& events);
    void handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestRequestItems& p,
                std::vector<Event>& events);
    void handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestOfferReward& p,
                std::vector<Event>& events);
    void handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestComplete& p, std::vector<Event>& events);
    void handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestInvalid& p, std::vector<Event>& events);
    void handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestFailed& p, std::vector<Event>& events);
    static void handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestLogFull& p,
                       std::vector<Event>& events);
    struct Givers {
        std::uint64_t npc = 0, informer = 0;
    };
    /// 0x0058C5A0: the giver and the dialog's kind and text; false when the giver is not an item, unit or object.
    bool open(GameWorld& world, GossipFrame& gossip, Subject who, Givers givers, Dialog dialog, const std::string& text,
              std::uint32_t quest, std::uint8_t autoAccept, std::vector<Event>& events);
    /// 0x0058DD50: the rewards; QUEST_DETAIL or QUEST_COMPLETE.
    void setRewards(GameWorld& world, const std::string& title, const net::QuestRewards& rewards, bool flag664,
                    std::uint32_t suggested, std::uint32_t flags, std::vector<Event>& events);
    /// 0x0058CA70: `keep` leaves the giver (a chained quest follows); QUEST_FINISHED otherwise.
    void finish(GameWorld& world, const GossipFrame& gossip, bool keep, std::vector<Event>& events);
    /// 0x006D1110's callback 0x006D0E10: the messages, then the dialog closes unless a quest follows.
    bool completed(GameWorld& world, const GossipFrame& gossip, const net::QuestComplete& done, const GlobalText& text,
                   std::vector<Event>& events);
    static bool failed(GameWorld& world, const QuestLog& log, const net::QuestFailed& f);

    std::uint64_t m_npc = 0, m_informer = 0;
    Dialog m_dialog = Dialog::Greeting;
    std::uint32_t m_quest = 0;
    bool m_completable = false;     ///< 0x00C0D660
    bool m_flag664 = false;         ///< 0x00C0D664: close on cancel (progress), activate accept (detail)
    std::uint8_t m_autoAccept = 0;  ///< 0x00C0D668: sent back with the accept
    std::uint32_t m_chosenItem = 0; ///< 0x00C0D66C: the reward picked, for "Received item"
    bool m_requestOut = false;      ///< 0x00C0D6AC: a button sent something; the next packet clears it
    std::uint32_t m_rewardMoney = 0, m_rewardXp = 0, m_moneyToGet = 0, m_suggested = 0, m_flags = 0;
    net::QuestRewards m_rewards;
    ReputationRewardRows m_reputationRows;
    std::string m_title, m_greeting, m_questText, m_objectives, m_progressText, m_rewardText;
    std::vector<ListQuest> m_available, m_active;
    std::array<Rows, 6> m_rows{};
    std::vector<net::QuestComplete> m_completes; ///< waiting for their record
    std::vector<net::QuestFailed> m_failures;    ///< ditto
};

} // namespace ow::ui
