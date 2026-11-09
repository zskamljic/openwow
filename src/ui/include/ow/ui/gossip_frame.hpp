#pragma once
/// @file gossip_frame.hpp
/// The client's gossip state (GossipInfo.cpp; T-0334, docs/re/gossip.md): the NPC we talk to (0x00C016F0), the
/// menu id (0x00C016F8), the 32 options (0x00C00BF0), the 32 quests (0x00BFC968) and the text (0x00C00EF0), as
/// FrameXML's GossipFrame reads them through GetGossipText, GetGossipOptions and friends. Its events are
/// GOSSIP_SHOW, GOSSIP_CONFIRM, GOSSIP_CONFIRM_CANCEL, GOSSIP_ENTER_CODE and GOSSIP_CLOSED.
///
/// The session hands the packets over (GameWorld::takeGossip); sync() runs them through the client's handlers
/// once a frame, waits for the menu's text in the npccache, and closes the conversation the way the client's
/// per-frame check does.

#include "ow/core/function_ref.hpp"
#include "ow/net/gossip.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/quest_text.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ow::ui {

class GossipFrame {
public:
    struct Event {
        std::string name;
        std::vector<EventArg> args;
    };
    /// A float in [0, 1) for the text pick; the client's is CRandom (0x0047E130 on 0x00B2FA30).
    using Random = std::function<float()>;

    explicit GossipFrame(Random random = {});

    /// Once a frame: the packets the session got, the text the npccache answered, and the conversation's
    /// checks (0x0051FDE0, 0x0071A0B0). `who` gives the player for the text's codes (asked only when a text is
    /// shown). Returns the events, in order.
    using Subject = core::FunctionRef<QuestTextSubject()>;
    std::vector<Event> sync(GameWorld& world, Subject who);

    /// The NPC we talk to (0x00C016F0); 0 for none.
    [[nodiscard]] std::uint64_t npc() const { return m_npc; }
    /// GetGossipText (orig: 0x0058A900): the last shown text (it outlives the conversation, as the buffer does).
    [[nodiscard]] const std::string& text() const { return m_text; }
    /// The option rows; a row without a value is empty (the client's id -1).
    [[nodiscard]] const std::array<std::optional<net::GossipOption>, net::kMaxGossipOptions>& options() const {
        return m_options;
    }
    /// GetNumGossipOptions (orig: 0x0058A920): the count the menu said (clamped to 32).
    [[nodiscard]] int optionCount() const { return m_optionCount; }
    /// The quests in the menu, available (icon not 3 or 4; orig 0x0058A660) or active (3 or 4; 0x0058A750),
    /// up to the first quest id 0.
    [[nodiscard]] std::vector<const net::GossipQuest*> quests(bool active) const;

    /// SelectGossipOption(index, text, confirmed) (orig: 0x0058AF10), index 0-based.
    std::vector<Event> selectOption(GameWorld& world, int index, const std::string& code, bool confirmed);
    /// SelectGossipAvailableQuest / SelectGossipActiveQuest (orig: 0x0058B070 / 0x0058B120), index 0-based.
    void selectQuest(GameWorld& world, int index, bool active) const;
    /// CloseGossip, SMSG_GOSSIP_COMPLETE (orig: 0x0058A550 with 0).
    std::vector<Event> close(GameWorld& world);
    /// Another window took the "npc" unit (0x0051FCE0 -> 0x00512E60 -> SetGossipNpc(0) with g_npcGuid already
    /// cleared): GOSSIP_CLOSED once, the unit left to the new window.
    std::vector<Event> released();

private:
    void step(GameWorld& world, Subject who, std::vector<Event>& events);
    void onMessage(GameWorld& world, net::GossipMessage menu, std::vector<Event>& events);
    void setNpc(std::uint64_t guid, std::vector<Event>& events);
    void clearMenu();
    /// 0x0058AC30: the text from the npccache; GOSSIP_SHOW, or waiting, or closing for a missing text.
    void show(GameWorld& world, Subject who, std::vector<Event>& events);

    Random m_random;
    std::uint64_t m_npc = 0;
    std::uint32_t m_menuId = 0;
    std::uint32_t m_textId = 0;
    bool m_textPending = false; ///< 0x00C00BE8: the text is not in the cache yet; selecting is refused
    bool m_showPending = false; ///< a menu came and its GOSSIP_SHOW is still to go out
    int m_optionCount = 0;
    std::array<std::optional<net::GossipOption>, net::kMaxGossipOptions> m_options{};
    std::vector<net::GossipQuest> m_quests;
    std::string m_text;
    std::uint64_t m_held = 0;     ///< the "npc" unit the gossip set, to release when it closes
    std::uint32_t m_npcFlags = 0; ///< the NPC's UNIT_NPC_FLAGS last frame (0x0071A0B0 compares old and new)
};

} // namespace ow::ui
