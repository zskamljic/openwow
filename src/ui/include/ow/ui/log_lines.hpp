#pragma once
/// @file log_lines.hpp
/// The chat lines the client prints for the session's logs (T-0281; docs/protocol/logs.md): experience gained
/// (SMSG_LOG_XPGAIN), a discovered area (SMSG_EXPLORATION_EXPERIENCE) and an item received (SMSG_ITEM_PUSH_RESULT).
/// Each becomes ChatLineViews the chat events then fire (CHAT_MSG_COMBAT_XP_GAIN, CHAT_MSG_LOOT, CHAT_MSG_SYSTEM,
/// UI_INFO_MESSAGE).

#include "ow/net/logs.hpp"
#include "ow/ui/game_world.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace ow::ui {

/// SMSG_LOG_XPGAIN as the handler reads it (orig: NetClient_HandleLogXpGain 0x0050C720).
struct XpGainView {
    std::uint64_t victim = 0; ///< 0 for quest and other non-kill xp
    std::uint32_t total = 0;  ///< the xp given, bonuses included
    std::uint32_t base = 0;   ///< type 0 only: the xp before the rest bonus (the group's bonus in)
    float groupRate = 1.0f;   ///< type 0 only: the group rate applied (1 alone)
    std::uint8_t type = 0;    ///< 0 a kill, 1 anything else
    bool recruitAFriend = false;
};

/// The experience line (orig: 0x0050C720 -> 0x0050B300, 0x0050B1D0, 0x0050B660): "You lose %d experience." when the
/// victim is the player; for a kill with a rest state whose factor is not 0 or 1 the COMBATLOG_XPGAIN_EXHAUSTIONn
/// line with the bonus and Exhaustion.dbc's name; a recruit-a-friend quest's COMBATLOG_XPGAIN_QUEST; else
/// COMBATLOG_XPGAIN_FIRSTPERSON(_UNNAMED)(_GROUP/_RAID). Empty for a kill while the player is not there.
[[nodiscard]] std::vector<ChatLineView> xpGainLines(const GameWorld& world, const XpGainView& gain);

/// A discovered area (orig: 0x006E2E90 case 0x1F8): game error ERR_ZONE_EXPLORED (an info message) with
/// AreaTable.dbc's name, then ERR_ZONE_EXPLORED_XP (a SYSTEM line) for xp > 0 unless the player has
/// PLAYER_FLAGS_NO_XP_GAIN. Nothing for an area without a row. The zone sound after it is not played (no sound).
[[nodiscard]] std::vector<ChatLineView> explorationLines(const GameWorld& world, std::uint32_t area, std::uint32_t xp);

/// An item received (orig: 0x006E2E90 case 0x166 -> 0x00523900): ours as LOOT_ITEM(_PUSHED/_CREATED)_SELF(_MULTIPLE),
/// a party member's as LOOT_ITEM/CREATED_ITEM(_MULTIPLE) with their name, as CHAT_MSG_LOOT, when showInChat.
/// nullopt while the item's record is not cached: the client asks for it and prints the line when it comes (the
/// callback 0x00512B60); call again then. Empty for a player that is not there. ITEM_PUSH, the tutorials and the
/// quest objective update are returned by `itemPushEffects` instead.
[[nodiscard]] std::optional<std::vector<ChatLineView>> itemPushLines(const GameWorld& world,
                                                                     const net::ItemPushResult& push);

/// The non-chat effects of an item received (orig: 0x00523900 -> 0x00530840 and 0x004D0090): ITEM_PUSH's bag
/// number and icon path, the tutorial indices the client flags, and the display id of the item sound (which
/// openwow does not play). Call only when `world.item(entry)` has the record — the client waits for it too.
/// Tutorial 10 and 11 need `*(player + 0xD0 + 0xC0) > 1`, for which openwow has no state; they are omitted.
[[nodiscard]] ItemPushEffects itemPushEffects(const GameWorld& world, const net::ItemPushResult& push);

/// The CHAT_MSG_LOOT line of a roll (orig: 0x006FA840 for SMSG_LOOT_ROLL, 0x006FB700 for SMSG_LOOT_ROLL_WON, 0x006FB470
/// for SMSG_LOOT_ALL_PASSED): the LOOT_ROLL_* text for whose roll (ours or another's), its type and whether it has a
/// number yet. With showLootSpam off a roll prints only our own automatic pass and a win its _NO_SPAM_ text (none for
/// a type other than need, greed or disenchant). Empty while the item's record is not cached.
[[nodiscard]] std::vector<ChatLineView> lootRollLines(const GameWorld& world, const LootRollNoticeView& notice,
                                                      bool showLootSpam);

} // namespace ow::ui
