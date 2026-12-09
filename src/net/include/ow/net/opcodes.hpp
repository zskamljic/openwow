#pragma once

// Every world-protocol opcode the code refers to, in one place (3.3.5a build 12340). Server-to-client
// handlers and their addresses are in docs/protocol/opcodes.md (extracted from Wow.exe); add a
// constant here, not next to the code that uses it.

#include <algorithm>
#include <array>
#include <cstdint>

namespace ow::net::opcode {

// NOLINTBEGIN(readability-identifier-naming) Blizzard's opcode names
inline constexpr std::uint32_t CMSG_CHAR_CREATE = 0x036;
inline constexpr std::uint32_t CMSG_CHAR_ENUM = 0x037;
inline constexpr std::uint32_t SMSG_CHAR_CREATE = 0x03A;
inline constexpr std::uint32_t SMSG_CHAR_ENUM = 0x03B;
inline constexpr std::uint32_t CMSG_PLAYER_LOGIN = 0x03D;
inline constexpr std::uint32_t SMSG_NEW_WORLD = 0x03E;
inline constexpr std::uint32_t SMSG_TRANSFER_PENDING = 0x03F;
inline constexpr std::uint32_t SMSG_CHARACTER_LOGIN_FAILED = 0x041;
inline constexpr std::uint32_t SMSG_LOGIN_SETTIMESPEED = 0x042;
inline constexpr std::uint32_t CMSG_PLAYER_LOGOUT = 0x04A;
inline constexpr std::uint32_t CMSG_LOGOUT_REQUEST = 0x04B;
inline constexpr std::uint32_t SMSG_LOGOUT_RESPONSE = 0x04C;
inline constexpr std::uint32_t SMSG_LOGOUT_COMPLETE = 0x04D;
inline constexpr std::uint32_t CMSG_LOGOUT_CANCEL = 0x04E;
inline constexpr std::uint32_t SMSG_LOGOUT_CANCEL_ACK = 0x04F;
inline constexpr std::uint32_t CMSG_NAME_QUERY = 0x050;
inline constexpr std::uint32_t SMSG_NAME_QUERY_RESPONSE = 0x051;
inline constexpr std::uint32_t CMSG_PET_NAME_QUERY = 0x052;
inline constexpr std::uint32_t SMSG_PET_NAME_QUERY_RESPONSE = 0x053;
inline constexpr std::uint32_t CMSG_GUILD_QUERY = 0x054;
inline constexpr std::uint32_t SMSG_GUILD_QUERY_RESPONSE = 0x055;
inline constexpr std::uint32_t CMSG_ITEM_QUERY_SINGLE = 0x056;
inline constexpr std::uint32_t SMSG_ITEM_QUERY_SINGLE_RESPONSE = 0x058;
inline constexpr std::uint32_t CMSG_QUEST_QUERY = 0x05C;          // u32 quest (the questcache's query)
inline constexpr std::uint32_t SMSG_QUEST_QUERY_RESPONSE = 0x05D; // the questcache record (0x00635230)
inline constexpr std::uint32_t CMSG_GAMEOBJECT_QUERY = 0x05E;
inline constexpr std::uint32_t SMSG_GAMEOBJECT_QUERY_RESPONSE = 0x05F;
inline constexpr std::uint32_t CMSG_CREATURE_QUERY = 0x060;
inline constexpr std::uint32_t SMSG_CREATURE_QUERY_RESPONSE = 0x061;
inline constexpr std::uint32_t CMSG_GROUP_INVITE = 0x06E; // CString name, u32 flags (0x006D4300)
inline constexpr std::uint32_t SMSG_GROUP_INVITE = 0x06F;
inline constexpr std::uint32_t CMSG_GROUP_ACCEPT = 0x072;         // u32 flags (0x006D4450)
inline constexpr std::uint32_t SMSG_GROUP_LIST = 0x07D;           // 0x006D8870 (group.hpp)
inline constexpr std::uint32_t SMSG_PARTY_MEMBER_STATS = 0x07E;   // 0x006CF9B0 (group.hpp)
inline constexpr std::uint32_t SMSG_PARTY_COMMAND_RESULT = 0x07F; // 0x006CBEC0 (group.hpp)
inline constexpr std::uint32_t CMSG_MESSAGECHAT = 0x095;
inline constexpr std::uint32_t SMSG_MESSAGECHAT = 0x096;
inline constexpr std::uint32_t CMSG_JOIN_CHANNEL = 0x097;
inline constexpr std::uint32_t CMSG_LEAVE_CHANNEL = 0x098;
inline constexpr std::uint32_t SMSG_CHANNEL_NOTIFY = 0x099;
inline constexpr std::uint32_t CMSG_CHANNEL_LIST = 0x09A;
inline constexpr std::uint32_t SMSG_CHANNEL_LIST = 0x09B;
inline constexpr std::uint32_t SMSG_UPDATE_OBJECT = 0x0A9;
inline constexpr std::uint32_t SMSG_DESTROY_OBJECT = 0x0AA;
inline constexpr std::uint32_t CMSG_USE_ITEM = 0x0AB;
inline constexpr std::uint32_t CMSG_OPEN_ITEM = 0xAC;       // u8 bag, u8 slot (0x006DCD70)
inline constexpr std::uint32_t CMSG_ITEM_TEXT_QUERY = 0xAD; // u64 item (0x006D5C90)
inline constexpr std::uint32_t CMSG_GAMEOBJ_USE = 0x0B1;    // u64 guid (the per-type use handler, 0x007116C0)
inline constexpr std::uint32_t MSG_MOVE_START_FORWARD = 0x0B5;
inline constexpr std::uint32_t MSG_MOVE_START_BACKWARD = 0x0B6;
inline constexpr std::uint32_t MSG_MOVE_STOP = 0x0B7;
inline constexpr std::uint32_t MSG_MOVE_START_STRAFE_LEFT = 0x0B8;
inline constexpr std::uint32_t MSG_MOVE_START_STRAFE_RIGHT = 0x0B9;
inline constexpr std::uint32_t MSG_MOVE_STOP_STRAFE = 0x0BA;
inline constexpr std::uint32_t MSG_MOVE_JUMP = 0x0BB;
inline constexpr std::uint32_t MSG_MOVE_START_TURN_LEFT = 0x0BC;
inline constexpr std::uint32_t MSG_MOVE_START_TURN_RIGHT = 0x0BD;
inline constexpr std::uint32_t MSG_MOVE_STOP_TURN = 0x0BE;
inline constexpr std::uint32_t MSG_MOVE_START_PITCH_UP = 0x0BF;
inline constexpr std::uint32_t MSG_MOVE_START_PITCH_DOWN = 0x0C0;
inline constexpr std::uint32_t MSG_MOVE_STOP_PITCH = 0x0C1;
inline constexpr std::uint32_t MSG_MOVE_SET_RUN_MODE = 0x0C2;
inline constexpr std::uint32_t MSG_MOVE_SET_WALK_MODE = 0x0C3;
inline constexpr std::uint32_t MSG_MOVE_TELEPORT = 0x0C5;
inline constexpr std::uint32_t MSG_MOVE_TELEPORT_ACK = 0x0C7;
inline constexpr std::uint32_t MSG_MOVE_FALL_LAND = 0x0C9;
inline constexpr std::uint32_t MSG_MOVE_START_SWIM = 0x0CA;
inline constexpr std::uint32_t MSG_MOVE_STOP_SWIM = 0x0CB;
inline constexpr std::uint32_t MSG_MOVE_SET_RUN_SPEED = 0x0CD;
inline constexpr std::uint32_t MSG_MOVE_SET_RUN_BACK_SPEED = 0x0CF;
inline constexpr std::uint32_t MSG_MOVE_SET_WALK_SPEED = 0x0D1;
inline constexpr std::uint32_t MSG_MOVE_SET_SWIM_SPEED = 0x0D3;
inline constexpr std::uint32_t MSG_MOVE_SET_SWIM_BACK_SPEED = 0x0D5;
inline constexpr std::uint32_t MSG_MOVE_SET_TURN_RATE = 0x0D8;
inline constexpr std::uint32_t MSG_MOVE_TOGGLE_COLLISION_CHEAT = 0x0D9;
inline constexpr std::uint32_t MSG_MOVE_SET_FACING = 0x0DA;
inline constexpr std::uint32_t MSG_MOVE_SET_PITCH = 0x0DB;
inline constexpr std::uint32_t MSG_MOVE_WORLDPORT_ACK = 0x0DC;
inline constexpr std::uint32_t SMSG_MONSTER_MOVE = 0x0DD;
// The server imposes a movement state on our own mover; each needs an ack (docs/protocol/movement.md).
inline constexpr std::uint32_t SMSG_MOVE_WATER_WALK = 0x0DE;
inline constexpr std::uint32_t SMSG_MOVE_LAND_WALK = 0x0DF;
inline constexpr std::uint32_t SMSG_FORCE_RUN_SPEED_CHANGE = 0x0E2;
inline constexpr std::uint32_t CMSG_FORCE_RUN_SPEED_CHANGE_ACK = 0x0E3;
inline constexpr std::uint32_t SMSG_FORCE_RUN_BACK_SPEED_CHANGE = 0x0E4;
inline constexpr std::uint32_t CMSG_FORCE_RUN_BACK_SPEED_CHANGE_ACK = 0x0E5;
inline constexpr std::uint32_t SMSG_FORCE_SWIM_SPEED_CHANGE = 0x0E6;
inline constexpr std::uint32_t CMSG_FORCE_SWIM_SPEED_CHANGE_ACK = 0x0E7;
inline constexpr std::uint32_t SMSG_FORCE_MOVE_ROOT = 0x0E8;
inline constexpr std::uint32_t CMSG_FORCE_MOVE_ROOT_ACK = 0x0E9;
inline constexpr std::uint32_t SMSG_FORCE_MOVE_UNROOT = 0x0EA;
inline constexpr std::uint32_t CMSG_FORCE_MOVE_UNROOT_ACK = 0x0EB;
inline constexpr std::uint32_t MSG_MOVE_ROOT = 0x0EC;
inline constexpr std::uint32_t MSG_MOVE_UNROOT = 0x0ED;
inline constexpr std::uint32_t MSG_MOVE_HEARTBEAT = 0x0EE;
inline constexpr std::uint32_t SMSG_MOVE_KNOCK_BACK = 0x0EF;
inline constexpr std::uint32_t CMSG_MOVE_KNOCK_BACK_ACK = 0x0F0;
inline constexpr std::uint32_t MSG_MOVE_KNOCK_BACK = 0x0F1;
inline constexpr std::uint32_t SMSG_MOVE_SET_HOVER = 0x0F4;
inline constexpr std::uint32_t SMSG_MOVE_UNSET_HOVER = 0x0F5;
inline constexpr std::uint32_t CMSG_MOVE_HOVER_ACK = 0x0F6;
inline constexpr std::uint32_t MSG_MOVE_HOVER = 0x0F7;
inline constexpr std::uint32_t SMSG_TRIGGER_CINEMATIC = 0x0FA; // u32 CinematicSequences id
inline constexpr std::uint32_t SMSG_TUTORIAL_FLAGS = 0x0FD;    // 32 bytes of tutorial bits
inline constexpr std::uint32_t CMSG_TUTORIAL = 0x0FE;          // u32 tutorial index (0x00530450)
// u32 stand state (CGPlayer_C_RequestStandState 0x006DCB40)
inline constexpr std::uint32_t CMSG_STANDSTATECHANGE = 0x101;
inline constexpr std::uint32_t SMSG_EMOTE = 0x103;
// CMSG_TEXT_EMOTE 0x104 (0x006DD9E0) and SMSG_TEXT_EMOTE 0x105 (0x00504070), chat.hpp.
inline constexpr std::uint32_t CMSG_TEXT_EMOTE = 0x104;
inline constexpr std::uint32_t SMSG_TEXT_EMOTE = 0x105;
inline constexpr std::uint32_t CMSG_AUTOSTORE_LOOT_ITEM = 0x108; // u8 loot slot (0x006D2C20)
inline constexpr std::uint32_t CMSG_AUTOEQUIP_ITEM = 0x10A;      // u8 bag, u8 slot (inventory.hpp)
inline constexpr std::uint32_t CMSG_AUTOSTORE_BAG_ITEM = 0x10B;  // u8 src bag, src slot, dst bag (0x006DBAE0)
inline constexpr std::uint32_t CMSG_SWAP_ITEM = 0x10C;           // u8 dst bag, dst slot, src bag, src slot (0x006DF890)
inline constexpr std::uint32_t CMSG_SWAP_INV_ITEM = 0x10D;       // u8 dst slot, src slot (0x006DF890)
inline constexpr std::uint32_t SMSG_INVENTORY_CHANGE_FAILURE = 0x112; // 0x006E2E90 (inventory.hpp)
inline constexpr std::uint32_t SMSG_INITIALIZE_FACTIONS = 0x122;      // the 128 faction standings (FUN_005D2E30)
inline constexpr std::uint32_t SMSG_SET_FACTION_STANDING = 0x124;     // reputation changes (0x005D20A0)
inline constexpr std::uint32_t CMSG_SET_FACTION_ATWAR = 0x125;        // u32 reputation index, u8 flags (0x005D0B30)
inline constexpr std::uint32_t SMSG_SET_PROFICIENCY = 0x127;          // u8 item class, u32 subclass mask (FUN_006CDEB0)
inline constexpr std::uint32_t CMSG_SET_ACTION_BUTTON = 0x128;
inline constexpr std::uint32_t SMSG_ACTION_BUTTONS = 0x129;   // 144 action bar slots (FUN_006D8750)
inline constexpr std::uint32_t SMSG_INITIAL_SPELLS = 0x12A;   // known spells + cooldowns at login (FUN_006DF050)
inline constexpr std::uint32_t SMSG_LEARNED_SPELL = 0x12B;    // u32 spell, u16 (0x006E7D60)
inline constexpr std::uint32_t SMSG_SUPERCEDED_SPELL = 0x12C; // u32 old, u32 new (0x006E7E00)
inline constexpr std::uint32_t CMSG_CAST_SPELL = 0x12E;
inline constexpr std::uint32_t CMSG_CANCEL_CAST = 0x12F;
inline constexpr std::uint32_t SMSG_CAST_FAILED = 0x130; // our own cast refused (FUN_00809AF0)
inline constexpr std::uint32_t SMSG_SPELL_START = 0x131;
inline constexpr std::uint32_t SMSG_SPELL_GO = 0x132;
inline constexpr std::uint32_t SMSG_SPELL_FAILURE = 0x133; // anyone's cast interrupted (FUN_00809C70)
inline constexpr std::uint32_t SMSG_SPELL_COOLDOWN = 0x134;
inline constexpr std::uint32_t SMSG_COOLDOWN_EVENT = 0x135;
inline constexpr std::uint32_t CMSG_CANCEL_AURA = 0x136;         // u32 spell (0x00802F80)
inline constexpr std::uint32_t SMSG_EQUIPMENT_SET_SAVED = 0x137; // 0x005AF6C0 (equipment_set.hpp)
inline constexpr std::uint32_t MSG_CHANNEL_START = 0x139;        // a unit began to channel (FUN_00801C90)
inline constexpr std::uint32_t MSG_CHANNEL_UPDATE = 0x13A;       // its channel's time left; 0 ends it (FUN_00801DB0)
inline constexpr std::uint32_t SMSG_AI_REACTION = 0x13C;
inline constexpr std::uint32_t CMSG_SET_SELECTION = 0x13D;
inline constexpr std::uint32_t CMSG_DELETEEQUIPMENT_SET = 0x13E; // 0x005AE260 (equipment_set.hpp)
inline constexpr std::uint32_t CMSG_ATTACKSWING = 0x141;
inline constexpr std::uint32_t CMSG_ATTACKSTOP = 0x142;
inline constexpr std::uint32_t SMSG_ATTACKSTART = 0x143;
inline constexpr std::uint32_t SMSG_ATTACKSTOP = 0x144;
inline constexpr std::uint32_t SMSG_ATTACKSWING_NOTINRANGE = 0x145;
inline constexpr std::uint32_t SMSG_ATTACKSWING_BADFACING = 0x146;
inline constexpr std::uint32_t SMSG_ATTACKSWING_DEADTARGET = 0x148;
inline constexpr std::uint32_t SMSG_ATTACKSWING_CANT_ATTACK = 0x149; // not 0x147 (SMSG_INSTANCE_LOCK_WARNING_QUERY)
inline constexpr std::uint32_t SMSG_ATTACKERSTATEUPDATE = 0x14A;
inline constexpr std::uint32_t SMSG_CANCEL_COMBAT = 0x14E;
inline constexpr std::uint32_t SMSG_SPELLENERGIZELOG = 0x151; // a power gain (FUN_006D3EF0)
inline constexpr std::uint32_t SMSG_BINDPOINTUPDATE = 0x155;  // the hearthstone's bind point (FUN_006CEEC0)
inline constexpr std::uint32_t SMSG_CLIENT_CONTROL_UPDATE =
    0x159;                                                 // packed guid, u8 allow (0x0072D0B0; docs/re/vehicles.md)
inline constexpr std::uint32_t CMSG_REPOP_REQUEST = 0x15A; // "release spirit": one byte
inline constexpr std::uint32_t SMSG_RESURRECT_REQUEST = 0x15B;  // a healer wants us back
inline constexpr std::uint32_t CMSG_RESURRECT_RESPONSE = 0x15C; // our answer: u64 guid + u8
inline constexpr std::uint32_t CMSG_LOOT = 0x15D;               // u64 guid of what we open (0x006DAC40 / 0x006DAD90)
inline constexpr std::uint32_t CMSG_LOOT_MONEY = 0x15E;         // no payload (0x006D4B90)
inline constexpr std::uint32_t CMSG_LOOT_RELEASE = 0x15F;       // u64 guid (LootFrame_Close 0x00523640)
inline constexpr std::uint32_t SMSG_LOOT_RESPONSE = 0x160;      // the dispatcher for all loot packets: 0x006D84F0
inline constexpr std::uint32_t SMSG_LOOT_RELEASE_RESPONSE = 0x161;
inline constexpr std::uint32_t SMSG_LOOT_REMOVED = 0x162;
inline constexpr std::uint32_t SMSG_LOOT_MONEY_NOTIFY = 0x163;
inline constexpr std::uint32_t SMSG_LOOT_ITEM_NOTIFY = 0x164;
inline constexpr std::uint32_t SMSG_LOOT_CLEAR_MONEY = 0x165;
inline constexpr std::uint32_t SMSG_ITEM_PUSH_RESULT = 0x166; // an item into our bags (FUN_006E2E90)
inline constexpr std::uint32_t CMSG_PET_ACTION = 0x175;
inline constexpr std::uint32_t SMSG_PET_SPELLS = 0x179;
inline constexpr std::uint32_t CMSG_GOSSIP_HELLO = 0x17B;             // u64 guid (0x006D1E20)
inline constexpr std::uint32_t CMSG_GOSSIP_SELECT_OPTION = 0x17C;     // guid, u32 menu, u32 option[, code] (0x0058AF10)
inline constexpr std::uint32_t SMSG_GOSSIP_MESSAGE = 0x17D;           // the gossip menu (0x0058B1B0)
inline constexpr std::uint32_t SMSG_GOSSIP_COMPLETE = 0x17E;          // no payload: close it (0x0058A840)
inline constexpr std::uint32_t CMSG_NPC_TEXT_QUERY = 0x17F;           // u32 text id, u64 guid (0x00668C30)
inline constexpr std::uint32_t SMSG_NPC_TEXT_UPDATE = 0x180;          // the npccache record (0x00635210)
inline constexpr std::uint32_t CMSG_QUESTGIVER_STATUS_QUERY = 0x182;  // guid npc
inline constexpr std::uint32_t SMSG_QUESTGIVER_STATUS = 0x183;        // guid npc, u8 status ("!"/"?" over its head)
inline constexpr std::uint32_t CMSG_QUESTGIVER_HELLO = 0x184;         // u64 guid (0x006D1EA0)
inline constexpr std::uint32_t SMSG_QUESTGIVER_QUEST_LIST = 0x185;    // the giver's quests (0x006D0240)
inline constexpr std::uint32_t CMSG_QUESTGIVER_QUERY_QUEST = 0x186;   // guid, u32 quest, u8 1 (0x006D4C10)
inline constexpr std::uint32_t SMSG_QUESTGIVER_QUEST_DETAILS = 0x188; // a quest to take (0x006D0460)
inline constexpr std::uint32_t CMSG_QUESTGIVER_ACCEPT_QUEST = 0x189;  // guid, u32 quest, u32 (0x006D4CA0)
inline constexpr std::uint32_t CMSG_QUESTGIVER_COMPLETE_QUEST = 0x18A; // guid, u32 quest (0x006D4D40)
inline constexpr std::uint32_t SMSG_QUESTGIVER_REQUEST_ITEMS = 0x18B;  // what a hand-in needs (0x006D08F0)
inline constexpr std::uint32_t CMSG_QUESTGIVER_REQUEST_REWARD = 0x18C; // guid, u32 quest (0x006D4DD0)
inline constexpr std::uint32_t SMSG_QUESTGIVER_OFFER_REWARD = 0x18D;   // the rewards to choose from (0x006D0AB0)
inline constexpr std::uint32_t CMSG_QUESTGIVER_CHOOSE_REWARD = 0x18E;  // guid, u32 quest, u32 choice (0x006D4E60)
inline constexpr std::uint32_t SMSG_QUESTGIVER_QUEST_INVALID = 0x18F;  // u32 reason (0x006CD7C0)
inline constexpr std::uint32_t SMSG_QUESTGIVER_QUEST_COMPLETE = 0x191; // u32 quest, 5 x u32 rewards (0x006D1110)
inline constexpr std::uint32_t SMSG_QUESTGIVER_QUEST_FAILED = 0x192;   // u32 quest, u32 reason (0x006CDA70)
inline constexpr std::uint32_t CMSG_QUESTLOG_REMOVE_QUEST = 0x194;     // u8 log slot (0x006D4F80)
inline constexpr std::uint32_t SMSG_QUESTLOG_FULL = 0x195;             // no payload: game error 0xA6
inline constexpr std::uint32_t SMSG_QUESTUPDATE_FAILED = 0x196;        // u32 quest (0x006D8030)
inline constexpr std::uint32_t SMSG_QUESTUPDATE_FAILEDTIMER = 0x197;   // u32 quest
inline constexpr std::uint32_t SMSG_QUESTUPDATE_COMPLETE = 0x198;      // u32 quest
inline constexpr std::uint32_t SMSG_QUESTUPDATE_ADD_KILL = 0x199;
inline constexpr std::uint32_t CMSG_LIST_INVENTORY = 0x19E;        // u64 vendor (0x006DAF60)
inline constexpr std::uint32_t SMSG_LIST_INVENTORY = 0x19F;        // the vendor's goods (0x006D9960)
inline constexpr std::uint32_t CMSG_SELL_ITEM = 0x1A0;             // u64 vendor, u64 item, u32 count (0x006D2D40)
inline constexpr std::uint32_t SMSG_SELL_ITEM = 0x1A1;             // u64 vendor, u64 item, u8 error (0x006D1540)
inline constexpr std::uint32_t CMSG_BUY_ITEM = 0x1A2;              // u64 vendor, u32 item, u32 slot, u32 count, u8
inline constexpr std::uint32_t SMSG_BUY_ITEM = 0x1A4;              // u64 vendor, u32 slot, u32 stock, u32 count
inline constexpr std::uint32_t SMSG_BUY_FAILED = 0x1A5;            // u64 vendor, u32 item, u8 error (0x006CDBA0)
inline constexpr std::uint32_t CMSG_TAXINODE_STATUS_QUERY = 0x1AA; // u64 flight master (0x006D5130)
inline constexpr std::uint32_t SMSG_TAXINODE_STATUS = 0x1AB;       // u64 flight master, u8 known (0x006D5FC0)
inline constexpr std::uint32_t CMSG_TRAINER_LIST = 0x1B0;          // u64 trainer (0x006D1F20)
inline constexpr std::uint32_t SMSG_TRAINER_LIST = 0x1B1;          // the services (0x006D12C0)
inline constexpr std::uint32_t CMSG_TRAINER_BUY_SPELL = 0x1B2;     // u64 trainer, u32 spell (0x00594DA0)
inline constexpr std::uint32_t SMSG_TRAINER_BUY_SUCCEEDED = 0x1B3; // the client registers no handler for it
inline constexpr std::uint32_t SMSG_TRAINER_BUY_FAILED =
    0x1B4; // u64 trainer, u32 spell, u32 reason      // u32 quest, entry, count, needed, guid
inline constexpr std::uint32_t CMSG_BANKER_ACTIVATE = 0x1B7; // u64 banker (the gossip's banker option)
inline constexpr std::uint32_t SMSG_BANKER_ACTIVATE = 0x1B8; // u64 banker (0x0057B8D0 sets g_bankerGuid)
inline constexpr std::uint32_t SMSG_NOTIFICATION = 0x1CB;
inline constexpr std::uint32_t CMSG_PLAYED_TIME = 0x1CC; // u8 show in chat
inline constexpr std::uint32_t SMSG_PLAYED_TIME = 0x1CD;
inline constexpr std::uint32_t SMSG_QUERY_TIME_RESPONSE = 0x1CF;
inline constexpr std::uint32_t SMSG_LOG_XPGAIN = 0x1D0;         // FUN_0050C720
inline constexpr std::uint32_t SMSG_ENCHANTMENTLOG = 0x1D7;     // FUN_00751050
inline constexpr std::uint32_t SMSG_START_MIRROR_TIMER = 0x1D9; // breath/fatigue/feign death bars
inline constexpr std::uint32_t SMSG_PAUSE_MIRROR_TIMER = 0x1DA;
inline constexpr std::uint32_t SMSG_STOP_MIRROR_TIMER = 0x1DB;
inline constexpr std::uint32_t CMSG_PING = 0x1DC;
inline constexpr std::uint32_t SMSG_PONG = 0x1DD;
inline constexpr std::uint32_t SMSG_CLEAR_COOLDOWN = 0x1DE;
inline constexpr std::uint32_t CMSG_SETSHEATHED = 0x1E0;              // u32 state (CGUnit_C_SetSheathState 0x00736D30)
inline constexpr std::uint32_t SMSG_SPELL_DELAYED = 0x1E2;            // a cast pushed back (FUN_00801B80)
inline constexpr std::uint32_t SMSG_ITEM_ENCHANT_TIME_UPDATE = 0x1EB; // guid item, u32 slot, u32 seconds, guid player
inline constexpr std::uint32_t SMSG_AUTH_CHALLENGE = 0x1EC;
inline constexpr std::uint32_t CMSG_AUTH_SESSION = 0x1ED;
inline constexpr std::uint32_t SMSG_AUTH_RESPONSE = 0x1EE;
inline constexpr std::uint32_t CMSG_PET_CAST_SPELL = 0x1F0; // u64 caster + CMSG_CAST_SPELL (0x0080AC90)
inline constexpr std::uint32_t SMSG_COMPRESSED_UPDATE_OBJECT = 0x1F6;
inline constexpr std::uint32_t SMSG_EXPLORATION_EXPERIENCE = 0x1F8;
inline constexpr std::uint32_t SMSG_ENVIRONMENTAL_DAMAGE_LOG = 0x1FC; // FUN_00756800 case
inline constexpr std::uint32_t CMSG_UNLEARN_SKILL = 0x202;            // u32 skill (AbandonSkill 0x005CE2C0)
inline constexpr std::uint32_t SMSG_REMOVED_SPELL = 0x203;            // u32 spell (0x006E7840)
inline constexpr std::uint32_t CMSG_GMTICKET_CREATE = 0x205;          // 0x005AC8F0 (docs/re/help.md)
inline constexpr std::uint32_t SMSG_GMTICKET_CREATE = 0x206;          // u32 result (0x005AD240)
inline constexpr std::uint32_t CMSG_GMTICKET_UPDATETEXT = 0x207;      // cstring (0x005ACB50)
inline constexpr std::uint32_t SMSG_GMTICKET_UPDATETEXT = 0x208;      // u32 result (0x005AD240)
inline constexpr std::uint32_t SMSG_ACCOUNT_DATA_TIMES = 0x209;
inline constexpr std::uint32_t CMSG_REQUEST_ACCOUNT_DATA = 0x20A;
inline constexpr std::uint32_t CMSG_UPDATE_ACCOUNT_DATA = 0x20B;
inline constexpr std::uint32_t SMSG_UPDATE_ACCOUNT_DATA = 0x20C;
inline constexpr std::uint32_t CMSG_GMTICKET_GETTICKET = 0x211; // empty (0x005ACBF0)
inline constexpr std::uint32_t SMSG_GMTICKET_GETTICKET = 0x212; // u32 status, the ticket for 6 (0x005AD240)
inline constexpr std::uint32_t MSG_CORPSE_QUERY = 0x216;
inline constexpr std::uint32_t CMSG_GMTICKET_DELETETICKET = 0x217; // empty (0x005ACC60)
inline constexpr std::uint32_t SMSG_GMTICKET_DELETETICKET = 0x218; // u32 result (0x005AD240)
inline constexpr std::uint32_t SMSG_CHAT_WRONG_FACTION = 0x219;
inline constexpr std::uint32_t CMSG_GMTICKET_SYSTEMSTATUS = 0x21A; // empty (GetGMStatus 0x005AD1C0)
inline constexpr std::uint32_t SMSG_GMTICKET_SYSTEMSTATUS = 0x21B; // u32 status (0x006E2E90)
inline constexpr std::uint32_t CMSG_SKILL_BUY_STEP = 0x21F;        // u32 skill (BuySkillTier 0x005CE6F0)
inline constexpr std::uint32_t CMSG_SKILL_BUY_RANK = 0x220;        // u32 n, n x (u32 skill, u32 points) (0x005CE5D0)
inline constexpr std::uint32_t SMSG_GOSSIP_POI = 0x224;            // a point on the map (0x0058A870)
inline constexpr std::uint32_t SMSG_LOGIN_VERIFY_WORLD = 0x236;
inline constexpr std::uint32_t SMSG_ITEM_TEXT_QUERY_RESPONSE = 0x244; // u8 flag, u64 item, text (0x00635A40)
inline constexpr std::uint32_t SMSG_PERIODICAURALOG = 0x24E;          // damage/heal ticks (FUN_007531F0)
inline constexpr std::uint32_t SMSG_SPELLNONMELEEDAMAGELOG = 0x250;
inline constexpr std::uint32_t SMSG_SET_FLAT_SPELL_MODIFIER = 0x266;
inline constexpr std::uint32_t SMSG_SET_PCT_SPELL_MODIFIER = 0x267;
inline constexpr std::uint32_t CMSG_SET_AMMO = 0x268; // u32 item entry (0x006DFC40)
inline constexpr std::uint32_t SMSG_CORPSE_RECLAIM_DELAY = 0x269;
inline constexpr std::uint32_t CMSG_SET_ACTIVE_MOVER = 0x26A;         // u64 guid (SetActiveMover 0x00729010)
inline constexpr std::uint32_t CMSG_CANCEL_AUTO_REPEAT_SPELL = 0x26D; // empty (0x00807560)
inline constexpr std::uint32_t SMSG_PLAY_OBJECT_SOUND = 0x278;
inline constexpr std::uint32_t CMSG_FAR_SIGHT = 0x27A;                // u8 1/0 (PLAYER_FARSIGHT callback 0x006E2880)
inline constexpr std::uint32_t CMSG_PARTY_MEMBER_STATS_QUERY = 0x27F; // u64 guid (0x0052D410)
inline constexpr std::uint32_t CMSG_BUYBACK_ITEM = 0x290;       // u64 vendor, u32 inventory slot 74..85 (0x005855C0)
inline constexpr std::uint32_t SMSG_CANCEL_AUTO_REPEAT = 0x29C; // packed guid (0x0072D130)
inline constexpr std::uint32_t SMSG_LOOT_ALL_PASSED = 0x29E;
inline constexpr std::uint32_t SMSG_LOOT_ROLL_WON = 0x29F;
inline constexpr std::uint32_t CMSG_LOOT_ROLL = 0x2A0;
inline constexpr std::uint32_t SMSG_LOOT_START_ROLL = 0x2A1;
inline constexpr std::uint32_t SMSG_LOOT_ROLL = 0x2A2;
inline constexpr std::uint32_t CMSG_LOOT_MASTER_GIVE = 0x2A3; // u64 loot guid, u8 slot, u64 target (0x005893A0)
inline constexpr std::uint32_t SMSG_LOOT_MASTER_LIST = 0x2A4;
inline constexpr std::uint32_t SMSG_SET_FORCED_REACTIONS = 0x2A5; // faction -> fixed reaction (FUN_005D15D0)
inline constexpr std::uint32_t SMSG_SPELL_FAILED_OTHER = 0x2A6;
inline constexpr std::uint32_t CMSG_REPAIR_ITEM = 0x2A8; // u64 vendor, u64 item (0: all), u8 from the guild bank
inline constexpr std::uint32_t SMSG_CHAT_PLAYER_NOT_FOUND = 0x2A9;
inline constexpr std::uint32_t SMSG_MONSTER_MOVE_TRANSPORT = 0x2AE;
inline constexpr std::uint32_t MSG_MOVE_FEATHER_FALL = 0x2B0;
inline constexpr std::uint32_t MSG_MOVE_WATER_WALK = 0x2B1;
inline constexpr std::uint32_t SMSG_INIT_WORLD_STATES = 0x2C2;
inline constexpr std::uint32_t SMSG_UPDATE_WORLD_STATE = 0x2C3;
inline constexpr std::uint32_t CMSG_MOVE_SPLINE_DONE = 0x2C9; // our own mover reached a server spline's end
// A rising jump stopped by a ceiling restarts its fall (CMovement_FallMove 0x007612B0, sent by 0x0071F2C0).
inline constexpr std::uint32_t CMSG_MOVE_FALL_RESET = 0x2CA;
inline constexpr std::uint32_t CMSG_MOVE_WATER_WALK_ACK = 0x2D0;
inline constexpr std::uint32_t CMSG_MOVE_NOT_ACTIVE_MOVER = 0x2D1; // packed guid + MovementInfo (0x00729010)
inline constexpr std::uint32_t SMSG_FORCE_WALK_SPEED_CHANGE = 0x2DA;
inline constexpr std::uint32_t CMSG_FORCE_WALK_SPEED_CHANGE_ACK = 0x2DB;
inline constexpr std::uint32_t SMSG_WARDEN_DATA = 0x2E6;
inline constexpr std::uint32_t SMSG_ADDON_INFO = 0x2EF;
inline constexpr std::uint32_t SMSG_PARTY_MEMBER_STATS_FULL = 0x2F2; // 0x006CF9B0 (group.hpp)
inline constexpr std::uint32_t SMSG_WEATHER = 0x2F4;
inline constexpr std::uint32_t SMSG_CHAT_RESTRICTED = 0x2FD;
inline constexpr std::uint32_t SMSG_SPLINE_SET_RUN_SPEED = 0x2FE;
inline constexpr std::uint32_t SMSG_SPLINE_SET_RUN_BACK_SPEED = 0x2FF;
inline constexpr std::uint32_t SMSG_SPLINE_SET_SWIM_SPEED = 0x300;
inline constexpr std::uint32_t SMSG_SPLINE_SET_WALK_SPEED = 0x301;
inline constexpr std::uint32_t SMSG_SPLINE_SET_SWIM_BACK_SPEED = 0x302;
inline constexpr std::uint32_t SMSG_SPLINE_SET_TURN_RATE = 0x303;
// SMSG_SPLINE_MOVE_*: the same state changes as the SMSG_MOVE_* above, but for any unit and
// without an ack - only a packed guid (Unit_ApplySplineMoveFlag 0x00740BA0).
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_UNROOT = 0x304;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_FEATHER_FALL = 0x305;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_NORMAL_FALL = 0x306;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_SET_HOVER = 0x307;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_UNSET_HOVER = 0x308;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_WATER_WALK = 0x309;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_LAND_WALK = 0x30A;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_START_SWIM = 0x30B;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_STOP_SWIM = 0x30C;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_SET_RUN_MODE = 0x30D;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_SET_WALK_MODE = 0x30E;
inline constexpr std::uint32_t SMSG_SET_FACTION_ATWAR = 0x313; // u32 index, u8 flags (0x005D0850)
// u32 faction id or -1 (0x005D0BA0) and u32 index, u8 inactive (0x005D1C10 / 0x005D1EE0).
inline constexpr std::uint32_t CMSG_SET_FACTION_INACTIVE = 0x317;
inline constexpr std::uint32_t CMSG_SET_WATCHED_FACTION = 0x318;
inline constexpr std::uint32_t MSG_MOVE_TIME_SKIPPED = 0x319;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_ROOT = 0x31A;
inline constexpr std::uint32_t MSG_RAID_TARGET_UPDATE = 0x321;       // u8 icon index, 0xFF clears (0x006D8Dxx)
inline constexpr std::uint32_t SMSG_GM_TICKET_STATUS_UPDATE = 0x328; // u32 status (0x005AD240)
inline constexpr std::uint32_t MSG_SET_DUNGEON_DIFFICULTY = 0x329;
inline constexpr std::uint32_t SMSG_CHAT_PLAYER_AMBIGUOUS = 0x32D;
inline constexpr std::uint32_t SMSG_INSTANCE_DIFFICULTY = 0x33B;
inline constexpr std::uint32_t SMSG_MOTD = 0x33D; // u32 count, cstring each (FUN_00551660)
// 0x33E/0x33F: packed guid, u32 counter, nothing else; 0x340 answers with the mover's packed guid, counter,
// MovementInfo and a float (1.0 applied / 0.0 cleared) - orig 0x007307A0 -> 0x006EF150 -> 0x006ED0F0 (T-0465).
inline constexpr std::uint32_t SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY = 0x33E;
inline constexpr std::uint32_t SMSG_MOVE_UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY = 0x33F;
inline constexpr std::uint32_t CMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY_ACK = 0x340;
inline constexpr std::uint32_t MSG_MOVE_START_SWIM_CHEAT = 0x341;
inline constexpr std::uint32_t MSG_MOVE_STOP_SWIM_CHEAT = 0x342;
inline constexpr std::uint32_t SMSG_MOVE_SET_CAN_FLY = 0x343;
inline constexpr std::uint32_t SMSG_MOVE_UNSET_CAN_FLY = 0x344;
inline constexpr std::uint32_t CMSG_MOVE_SET_CAN_FLY_ACK = 0x345;
inline constexpr std::uint32_t CMSG_MOVE_SET_FLY = 0x346;
inline constexpr std::uint32_t MSG_MOVE_UPDATE_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY = 0x34A;
inline constexpr std::uint32_t MSG_MOVE_START_ASCEND = 0x359;
inline constexpr std::uint32_t MSG_MOVE_STOP_ASCEND = 0x35A;
inline constexpr std::uint32_t CMSG_CANCEL_MOUNT_AURA = 0x375; // no body (Dismount, 0x007412E0)
inline constexpr std::uint32_t SMSG_DEATH_RELEASE_LOC = 0x378;
inline constexpr std::uint32_t CMSG_MOVE_CHNG_TRANSPORT = 0x38D; // packed guid + MovementInfo
inline constexpr std::uint32_t SMSG_TIME_SYNC_REQ = 0x390;
inline constexpr std::uint32_t CMSG_TIME_SYNC_RESP = 0x391;
inline constexpr std::uint32_t MSG_MOVE_START_DESCEND = 0x3A7;
inline constexpr std::uint32_t SMSG_DISMOUNT = 0x3AC;
inline constexpr std::uint32_t MSG_MOVE_UPDATE_CAN_FLY = 0x3AD;
inline constexpr std::uint32_t SMSG_GM_MESSAGECHAT = 0x3B3;
inline constexpr std::uint32_t SMSG_FEATURE_SYSTEM_STATUS = 0x3C9; // u8 complaint system, u8 voice chat
inline constexpr std::uint32_t CMSG_SPELLCLICK = 0x3F8;            // u64 guid (0x006D2740 from InteractNpc)
inline constexpr std::uint32_t SMSG_LOOT_LIST = 0x3F9; // u64 creature, packed master looter, packed looter (0x0071CA50)
inline constexpr std::uint32_t CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY = 0x417; // no payload
inline constexpr std::uint32_t SMSG_QUESTGIVER_STATUS_MULTIPLE = 0x418;       // u32 count, (guid, u8) each
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_SET_FLYING = 0x422;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_UNSET_FLYING = 0x423;
inline constexpr std::uint32_t CMSG_ALTER_APPEARANCE = 0x426; // reclaim the corpse (T-0075, not yet)
// Achievements (docs/re/achievements.md; registered by 0x005B6DF0).
inline constexpr std::uint32_t SMSG_ACHIEVEMENT_EARNED = 0x468;           // 0x005B3020
inline constexpr std::uint32_t SMSG_CRITERIA_UPDATE = 0x46A;              // 0x005B3160
inline constexpr std::uint32_t CMSG_QUERY_INSPECT_ACHIEVEMENTS = 0x46B;   // packed guid (0x005B1AB0)
inline constexpr std::uint32_t SMSG_RESPOND_INSPECT_ACHIEVEMENTS = 0x46C; // 0x005B34A0
inline constexpr std::uint32_t CMSG_DISMISS_CONTROLLED_VEHICLE = 0x46D;   // packed guid + MovementInfo (move event)
inline constexpr std::uint32_t SMSG_QUESTUPDATE_ADD_PVP_KILL = 0x46F;     // u32 quest, u32 count (0x006D8030)
inline constexpr std::uint32_t CMSG_REQUEST_VEHICLE_EXIT = 0x476;         // empty (0x0074C7F0)
inline constexpr std::uint32_t SMSG_SET_PHASE_SHIFT = 0x47C;
inline constexpr std::uint32_t SMSG_ALL_ACHIEVEMENT_DATA = 0x47D; // 0x005B32F0
inline constexpr std::uint32_t SMSG_POWER_UPDATE = 0x480;         // mana/rage/energy tick (FUN_007236C0)
// u64 the game object. The client sends it after CMSG_GAMEOBJ_USE on a successful right-click (0x0070F680).
inline constexpr std::uint32_t CMSG_GAMEOBJ_REPORT_USE = 0x481;
inline constexpr std::uint32_t SMSG_HIGHEST_THREAT_UPDATE = 0x482;
inline constexpr std::uint32_t SMSG_THREAT_UPDATE = 0x483;
inline constexpr std::uint32_t SMSG_THREAT_REMOVE = 0x484;
inline constexpr std::uint32_t SMSG_THREAT_CLEAR = 0x485;
inline constexpr std::uint32_t SMSG_CONVERT_RUNE = 0x486;
inline constexpr std::uint32_t SMSG_RESYNC_RUNES = 0x487;
inline constexpr std::uint32_t SMSG_ADD_RUNE_POWER = 0x488;
inline constexpr std::uint32_t CMSG_DISMISS_CRITTER = 0x48D; // u64 the critter (0x00802F80)
inline constexpr std::uint32_t SMSG_PRE_RESURRECT = 0x494;
inline constexpr std::uint32_t SMSG_AURA_UPDATE_ALL = 0x495;
inline constexpr std::uint32_t SMSG_AURA_UPDATE = 0x496;
inline constexpr std::uint32_t SMSG_ON_CANCEL_EXPECTED_RIDE_VEHICLE_AURA = 0x49D; // empty (0x00800510)
inline constexpr std::uint32_t SMSG_CRITERIA_DELETED = 0x49E;                     // u32 criterion (0x005B36F0)
inline constexpr std::uint32_t SMSG_ACHIEVEMENT_DELETED = 0x49F;                  // u32 achievement (0x005B3610)
inline constexpr std::uint32_t SMSG_PLAYER_VEHICLE_DATA = 0x4A7; // packed guid, u32 vehicle id (0x00716DB0)
inline constexpr std::uint32_t SMSG_EQUIPMENT_SET_LIST = 0x4BC;  // 0x005AF490 (equipment_set.hpp)
inline constexpr std::uint32_t CMSG_EQUIPMENT_SET_SAVE = 0x4BD;  // 0x005ADE50
inline constexpr std::uint32_t MSG_MOVE_GRAVITY_CHNG = 0x4D2;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_GRAVITY_DISABLE = 0x4D3;
inline constexpr std::uint32_t SMSG_SPLINE_MOVE_GRAVITY_ENABLE = 0x4D4;
inline constexpr std::uint32_t CMSG_EQUIPMENT_SET_USE = 0x4D5;        // 0x005ADA20
inline constexpr std::uint32_t SMSG_EQUIPMENT_SET_USE_RESULT = 0x4D6; // 0x005AF710
inline constexpr std::uint32_t SMSG_GMRESPONSE_DB_ERROR = 0x4EE;      // empty (0x005AD240)
inline constexpr std::uint32_t SMSG_GMRESPONSE_RECEIVED = 0x4EF;      // ids, text, 4 response parts (0x005AD240)
inline constexpr std::uint32_t CMSG_GMRESPONSE_RESOLVE = 0x4F0;       // empty (0x005ACCE0)
inline constexpr std::uint32_t SMSG_GMRESPONSE_STATUS_UPDATE = 0x4F1; // u8 showSurvey (0x005AD240)
inline constexpr std::uint32_t SMSG_WORLD_STATE_UI_TIMER_UPDATE = 0x4F7;
inline constexpr std::uint32_t SMSG_LOOT_SLOT_CHANGED = 0x4FD;
inline constexpr std::uint32_t CMSG_READY_FOR_ACCOUNT_DATA_TIMES = 0x4FF;
inline constexpr std::uint32_t CMSG_GM_REPORT_LAG = 0x502; // u32 type, u32 map, f32 x, y, z (0x005ACF30)
// packed guid, u32 counter, float collision height (0x007307A0 -> CGUnit_QueueCollisionHeight 0x006EE760).
inline constexpr std::uint32_t SMSG_MOVE_SET_COLLISION_HGT = 0x516;
// The same layout as the other forced-move acks (packed guid, counter, MovementInfo, the new height;
// CGUnit_RunMoveEvents move event 0x3A @ 0x006EF860 -> CGUnit_C_OnMoveEvent).
inline constexpr std::uint32_t CMSG_MOVE_SET_COLLISION_HGT_ACK = 0x517;

// Every opcode the client registers with NetClient_HandleMove @ 0x00741B60: its payload is a
// packed GUID plus a MovementInfo (docs/protocol/movement.md).
inline constexpr std::array kMoveOpcodes{
    MSG_MOVE_START_FORWARD,
    MSG_MOVE_START_BACKWARD,
    MSG_MOVE_STOP,
    MSG_MOVE_START_STRAFE_LEFT,
    MSG_MOVE_START_STRAFE_RIGHT,
    MSG_MOVE_STOP_STRAFE,
    MSG_MOVE_JUMP,
    MSG_MOVE_START_TURN_LEFT,
    MSG_MOVE_START_TURN_RIGHT,
    MSG_MOVE_STOP_TURN,
    MSG_MOVE_START_PITCH_UP,
    MSG_MOVE_START_PITCH_DOWN,
    MSG_MOVE_STOP_PITCH,
    MSG_MOVE_SET_RUN_MODE,
    MSG_MOVE_SET_WALK_MODE,
    MSG_MOVE_TELEPORT,
    MSG_MOVE_FALL_LAND,
    MSG_MOVE_START_SWIM,
    MSG_MOVE_STOP_SWIM,
    MSG_MOVE_TOGGLE_COLLISION_CHEAT,
    MSG_MOVE_SET_FACING,
    MSG_MOVE_SET_PITCH,
    MSG_MOVE_ROOT,
    MSG_MOVE_UNROOT,
    MSG_MOVE_HEARTBEAT,
    MSG_MOVE_KNOCK_BACK,
    MSG_MOVE_HOVER,
    MSG_MOVE_FEATHER_FALL,
    MSG_MOVE_WATER_WALK,
    MSG_MOVE_START_SWIM_CHEAT,
    MSG_MOVE_STOP_SWIM_CHEAT,
    MSG_MOVE_UPDATE_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY,
    MSG_MOVE_START_ASCEND,
    MSG_MOVE_STOP_ASCEND,
    MSG_MOVE_START_DESCEND,
    MSG_MOVE_UPDATE_CAN_FLY,
    MSG_MOVE_GRAVITY_CHNG,
};
// NOLINTEND(readability-identifier-naming)

[[nodiscard]] constexpr bool isMoveOpcode(std::uint32_t op) noexcept { return std::ranges::contains(kMoveOpcodes, op); }

} // namespace ow::net::opcode
