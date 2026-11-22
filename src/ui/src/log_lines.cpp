/// @file log_lines.cpp
/// The chat lines of the session's logs (T-0281; docs/protocol/logs.md "What the client prints").
#include "ow/ui/log_lines.hpp"

#include "lua_helpers.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/chat.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::ui {

namespace uf = net::uf;

namespace {

constexpr auto kXpGain = static_cast<std::uint8_t>(net::ChatType::CombatXpGain);
constexpr auto kLoot = static_cast<std::uint8_t>(net::ChatType::Loot);
constexpr std::uint32_t kPlayerFlagNoXpGain = 0x02000000; // PLAYER_FLAGS bit 25, tested by 0x006E2E90 case 0x1F8
constexpr std::uint8_t kRecruitAFriendState = 6;          // 0x0050B300 takes Exhaustion row 6 for a RaF kill
constexpr float kRecruitAFriendQuestShare = 0.6666667f;   // 0x009FC830

// The rest states' line keys (orig: 0x00AC7FB4, by rest state; 0 has none, 3 an empty string).
constexpr std::array<std::string_view, 7> kExhaustionKeys = {
    "",
    "COMBATLOG_XPGAIN_EXHAUSTION1",
    "COMBATLOG_XPGAIN_EXHAUSTION2",
    "",
    "COMBATLOG_XPGAIN_EXHAUSTION4",
    "COMBATLOG_XPGAIN_EXHAUSTION5",
    "COMBATLOG_XPGAIN_EXHAUSTION1",
};

ChatLineView formatted(std::uint8_t type, std::string key, std::vector<std::string> args) {
    ChatLineView line;
    line.origin = ChatLineView::Origin::Formatted;
    line.type = type;
    line.notice = std::move(key);
    line.noticeArgs = std::move(args);
    return line;
}

// What %d prints of a client int.
std::string number(std::int64_t value) { return std::format("{}", static_cast<std::int32_t>(value)); }

// orig: 0x0088B9C0 (CVTTSD2SI): truncated toward zero; 0x80000000 for what does not fit (a rate of 0 gives inf).
std::int32_t truncated(double value) {
    if (!std::isfinite(value) || value >= 2147483648.0 || value <= -2147483649.0) {
        return std::numeric_limits<std::int32_t>::min();
    }
    return static_cast<std::int32_t>(value);
}

// orig: the "%s%d" at 0x009F9894 with "+" for a value that is not negative.
std::string signedNumber(std::int64_t value) {
    const auto v = static_cast<std::int32_t>(value);
    return v < 0 ? std::format("{}", v) : std::format("+{}", v);
}

// The xp without the group's bonus or the raid's penalty, and the line's suffix for the difference (orig: in
// 0x0050B1D0 and 0x0050B300: trunc(xp / rate); more than that is a group's bonus, less a raid's penalty).
struct GroupPart {
    std::int32_t alone = 0;
    std::string_view suffix; // "", "_GROUP" or "_RAID"
    std::int64_t difference = 0;
};
GroupPart groupPart(std::uint32_t xp, float rate) {
    GroupPart part;
    part.alone = truncated(static_cast<double>(xp) / static_cast<double>(rate));
    const auto x = static_cast<std::int32_t>(xp);
    if (part.alone != x) {
        part.suffix = x > part.alone ? "_GROUP" : "_RAID";
        // abs(x - alone) in the client's 32-bit arithmetic (the subtraction wraps).
        const auto d = static_cast<std::uint32_t>(x) - static_cast<std::uint32_t>(part.alone);
        part.difference = static_cast<std::int32_t>(d) < 0 ? 0U - d : d;
    }
    return part;
}

std::string victimName(const GameWorld& world, const object::Object& victim) { return std::string(world.name(victim)); }

// orig: 0x0050B1D0: the line without a rest bonus, named when the victim is a unit.
ChatLineView plainLine(const GameWorld& world, const object::Object* victim, std::uint32_t total, float rate) {
    const GroupPart part = groupPart(total, rate);
    std::vector<std::string> args;
    std::string key;
    if (victim != nullptr && object::isUnit(*victim)) {
        key = std::format("COMBATLOG_XPGAIN_FIRSTPERSON{}", part.suffix);
        args.push_back(victimName(world, *victim));
    } else {
        key = std::format("COMBATLOG_XPGAIN_FIRSTPERSON_UNNAMED{}", part.suffix);
    }
    args.push_back(number(total));
    if (!part.suffix.empty()) {
        args.push_back(number(part.difference));
    }
    return formatted(kXpGain, std::move(key), std::move(args));
}

// Exhaustion.dbc's row for a rest state: its factor and name.
struct RestState {
    float factor = 0.0f;
    std::string name;
};
std::optional<RestState> restState(const GameWorld& world, std::uint32_t id) {
    const db::Database* db = world.database();
    if (db == nullptr) {
        return std::nullopt;
    }
    const auto table = db->table<db::schema::Exhaustion>();
    const auto row = table ? table->get().find(id) : std::nullopt;
    if (!row) {
        return std::nullopt;
    }
    return RestState{
        .factor = row->getFloat(db::schema::Exhaustion::kFactor),
        .name = std::string(row->getLocString(db::schema::Exhaustion::kName)),
    };
}

} // namespace

namespace {

std::optional<ChatLineView> xpGainLine(const GameWorld& world, const XpGainView& gain) {
    const auto& objects = world.objects();
    // orig: 0x0050C720: experience "from" ourselves is a loss.
    if (gain.victim == world.player()) {
        std::vector<std::string> args{number(-static_cast<std::int64_t>(gain.total))};
        return formatted(kXpGain, "COMBATLOG_XPLOSS_FIRSTPERSON_UNNAMED", std::move(args));
    }
    const object::Object* victim = gain.victim != 0 ? objects.find(gain.victim) : nullptr;
    const object::Object* self = objects.find(world.player());
    // The "XP: %d" text over the player (0x007191A0) is not drawn.
    if (victim == nullptr || gain.type != 0) {
        if (gain.recruitAFriend && (gain.type == 1 || gain.type == 6)) {
            const auto bonus = std::lrint(static_cast<double>(gain.total) * kRecruitAFriendQuestShare);
            const auto row = restState(world, kRecruitAFriendState);
            std::vector<std::string> args{number(gain.total), signedNumber(bonus)};
            args.push_back(row ? row->name : std::string{});
            return formatted(kXpGain, "COMBATLOG_XPGAIN_QUEST", std::move(args));
        }
        return plainLine(world, victim, gain.total, gain.groupRate);
    }
    if (self == nullptr) {
        return std::nullopt;
    }
    const std::uint32_t state =
        gain.recruitAFriend ? kRecruitAFriendState : (self->u32(uf::PLAYER_BYTES_2) >> 24U) & 0xFFU;
    const auto row = restState(world, state);
    // A state of factor 0 or 1 (normal) has no bonus to show. 0x0050B300 stops the client for a state past 6.
    if (!row || row->factor == 0.0f || row->factor == 1.0f || state >= kExhaustionKeys.size()) {
        return plainLine(world, victim, gain.total, gain.groupRate);
    }
    const GroupPart part = groupPart(gain.base, gain.groupRate);
    std::vector<std::string> args{victimName(world, *victim), number(gain.total)};
    args.push_back(signedNumber(static_cast<std::int64_t>(gain.total) - gain.base));
    args.push_back(row->name);
    if (!part.suffix.empty()) {
        args.push_back(number(part.difference));
    }
    return formatted(kXpGain, std::format("{}{}", kExhaustionKeys[state], part.suffix), std::move(args));
}

} // namespace

std::vector<ChatLineView> xpGainLines(const GameWorld& world, const XpGainView& gain) {
    std::vector<ChatLineView> out;
    if (auto line = xpGainLine(world, gain)) {
        out.push_back(std::move(*line));
    }
    return out;
}

std::vector<ChatLineView> explorationLines(const GameWorld& world, std::uint32_t area, std::uint32_t xp) {
    const db::Database* db = world.database();
    if (db == nullptr) {
        return {};
    }
    const auto areas = db->table<db::schema::AreaTable>();
    const auto row = areas ? areas->get().find(area) : std::nullopt;
    if (!row) {
        return {};
    }
    std::string name(row->getLocString(db::schema::AreaTable::kAreaName));
    std::vector<ChatLineView> out;
    ChatLineView explored; // error 0x14D: kind 1, UI_INFO_MESSAGE
    explored.origin = ChatLineView::Origin::ChatError;
    explored.notice = "ERR_ZONE_EXPLORED";
    explored.noticeArgs = {name};
    explored.errorInChat = false;
    explored.infoMessage = true;
    out.push_back(std::move(explored));
    if (static_cast<std::int32_t>(xp) > 0) {
        const object::Object* self = world.objects().find(world.player());
        if (self == nullptr) {
            return out;
        }
        if ((self->u32(uf::PLAYER_FLAGS) & kPlayerFlagNoXpGain) == 0) {
            ChatLineView gained; // error 0x14E: kind 0, a SYSTEM line
            gained.origin = ChatLineView::Origin::ChatError;
            gained.notice = "ERR_ZONE_EXPLORED_XP";
            gained.noticeArgs = {std::move(name), number(xp)};
            out.push_back(std::move(gained));
        }
    }
    return out;
}

std::optional<std::vector<ChatLineView>> itemPushLines(const GameWorld& world, const net::ItemPushResult& push) {
    const net::ItemStats* item = world.item(push.itemEntry);
    if (item == nullptr) {
        return std::nullopt;
    }
    const object::Object* player = world.objects().find(push.player);
    if (player == nullptr || push.showInChat == 0) {
        return std::vector<ChatLineView>{};
    }
    std::uint32_t level = 0;
    if (const auto* self = world.objects().find(world.player())) {
        level = self->u32(uf::UNIT_FIELD_LEVEL);
    }
    const std::string link = itemLink(*item, push.itemEntry, 0, static_cast<std::int32_t>(push.randomProperty),
                                      static_cast<std::int32_t>(push.suffixFactor), level);
    const bool multiple = static_cast<std::int32_t>(push.count) >= 2;
    std::vector<std::string> args;
    std::string key;
    if (push.player == world.player()) {
        if (push.created != 0) {
            key = "LOOT_ITEM_CREATED_SELF";
        } else {
            key = push.received == 0 ? "LOOT_ITEM_SELF" : "LOOT_ITEM_PUSHED_SELF";
        }
    } else {
        if (push.received != 0 && push.created == 0) {
            return std::vector<ChatLineView>{}; // a party member's item from an NPC is not shown
        }
        key = push.created != 0 ? "CREATED_ITEM" : "LOOT_ITEM";
        args.emplace_back(world.name(*player));
    }
    args.push_back(link);
    if (multiple) {
        key += "_MULTIPLE";
        args.push_back(number(push.count));
    }
    return std::vector<ChatLineView>{formatted(kLoot, std::move(key), std::move(args))};
}

// 0x00A2D288: the item inventory types for which 0x00523900 flags tutorial 0x17 (the first 23 entries are read).
// The table's 24th word is 0x10000 and is never reached by the client's loop.
constexpr std::array<std::uint32_t, 24> kTutorial17Types = {
    0,      1,       2,       4,       8,      0x10,    0x20,     0x40,    0x80, 0x100,   0x200,   0xC00,
    0x3000, 0x18000, 0x10000, 0x20000, 0x4000, 0x18000, 0x780000, 0x40000, 0x10, 0x18000, 0x18000, 0x10000,
};

namespace {

// The tutorial indices 0x00523900 passes to 0x00530840, in the client's order. The 0x2B weapon arm runs even
// when the push is for another player; everything else is behind the player check.
std::vector<std::uint8_t> itemPushTutorials(const GameWorld& world, const net::ItemPushResult& push,
                                            const net::ItemStats& item, bool self) {
    std::vector<std::uint8_t> tutorials;
    const bool weapon = item.itemClass == 2 && item.subClass == 0x13;
    if (!self) {
        if (weapon) {
            tutorials.push_back(0x2B);
        }
        return tutorials;
    }
    tutorials.push_back(7);
    const auto needsAnySpell = item.itemClass != 0 || (item.subClass != 4 && item.subClass != 5);
    if (needsAnySpell) {
        for (const auto& spell : item.spells) {
            if (spell.id != 0 && spell.trigger == 0) {
                tutorials.push_back(8);
                break;
            }
        }
    }
    if (item.inventoryType < kTutorial17Types.size() && world.tutorialSet(0x37)) {
        const auto mask = kTutorial17Types[item.inventoryType];
        for (std::size_t bit = 0; bit < 23; ++bit) {
            if ((mask & (1U << bit)) != 0) {
                tutorials.push_back(0x17);
                break;
            }
        }
    }
    if (item.itemClass == 1) {
        tutorials.push_back(9);
    }
    if (push.bag == 0xFF && static_cast<std::uint32_t>(push.slot - 0x56) < 0x20) {
        tutorials.push_back(0x31); // the keyring
    }
    if (push.itemEntry == 0x1B24) {
        tutorials.push_back(0x1E);
    }
    // 0x00523900 also flags 10 and 11 for a consumable when *(player + 0xD0 + 0xC0) > 1. openwow has no
    // equivalent of that field, so those two are not flagged (docs/protocol/logs.md). Its other 0x2B arm needs
    // inventory type 0xF/0x1A and *(player + 0xD0 + 0x45) != 3, which has no equivalent either.
    if (weapon) {
        tutorials.push_back(0x2B);
    }
    return tutorials;
}

} // namespace

ItemPushEffects itemPushEffects(const GameWorld& world, const net::ItemPushResult& push) {
    ItemPushEffects effects;
    effects.push = push;
    const net::ItemStats* item = world.item(push.itemEntry);
    if (item == nullptr) {
        return effects; // the caller waits for the record, as the client's callback 0x00512B60 does
    }
    // The client's directory comes from a table filled at startup (0x00634910(3)); 0x009E4F88 is "\". The
    // item display's icon is a bare name, so the conventional Interface\Icons prefix is used here.
    effects.icon = "Interface\\Icons\\" + world.itemIcon(item->displayId);
    const bool self = push.player == world.player() && world.objects().find(push.player) != nullptr;
    effects.self = self;
    effects.tutorials = itemPushTutorials(world, push, *item, self);
    if (!self) {
        return effects;
    }
    // The bag argument of ITEM_PUSH (0xF8): bag + 1, with bag 0xFF split into the keyring (-2) and backpack (0).
    auto bag = static_cast<std::int32_t>(push.bag);
    if (push.bag == 0xFF) {
        bag = push.slot >= 0x56 && push.slot <= 0x75 ? -3 : -1;
    }
    effects.bag = bag + 1;
    effects.soundDisplayId = item->displayId; // 0x004D0090(1, displayId); openwow has no audio backend
    return effects;
}

namespace {

// The texts by roll type for a choice without a number (2 greed, 3 disenchant; the rest pass) and for a rolled number
// (0 need chosen, 1 need, 2 greed, 3 disenchant).
std::string rollKey(const LootRollNoticeView& n, bool self, bool female, std::vector<std::string>& args,
                    const std::string& name, const std::string& link) {
    const std::string who = self ? "_SELF" : "";
    if (n.number < 0 && (n.type == 2 || n.type == 3)) {
        args = self ? std::vector{link} : std::vector{name, link};
        return n.type == 2 ? "LOOT_ROLL_GREED" + who : "LOOT_ROLL_DISENCHANT" + who;
    }
    if (n.number < 0) {
        args = self ? std::vector{link} : std::vector{name, link};
        if (!n.autoPass) {
            return "LOOT_ROLL_PASSED" + who;
        }
        // The other player's automatic pass names their sex (0x00819D40 with 2 or 3 from the name's +0x144).
        if (self) {
            return "LOOT_ROLL_PASSED_SELF_AUTO";
        }
        return female ? "LOOT_ROLL_PASSED_AUTO_FEMALE" : "LOOT_ROLL_PASSED_AUTO";
    }
    if (n.type == 0) {
        args = self ? std::vector{link} : std::vector{name, link};
        return "LOOT_ROLL_NEED" + who;
    }
    args = {number(n.number), link, name};
    switch (n.type) {
    case 2: return "LOOT_ROLL_ROLLED_GREED";
    case 3: return "LOOT_ROLL_ROLLED_DE";
    default: return "LOOT_ROLL_ROLLED_NEED";
    }
}

std::string_view noSpamSuffix(std::uint8_t type) {
    switch (type) {
    case 1: return "NEED";
    case 2: return "GREED";
    case 3: return "DE";
    default: return {};
    }
}

} // namespace

std::vector<ChatLineView> lootRollLines(const GameWorld& world, const LootRollNoticeView& notice, bool showLootSpam) {
    const net::ItemStats* item = world.item(notice.itemId);
    if (item == nullptr) {
        return {};
    }
    std::uint32_t level = 0;
    if (const auto* self = world.objects().find(world.player())) {
        level = self->u32(uf::UNIT_FIELD_LEVEL);
    }
    const std::string link = itemLink(*item, notice.itemId, 0, static_cast<std::int32_t>(notice.randomPropertyId),
                                      static_cast<std::int32_t>(notice.randomSuffix), level);
    const bool self = notice.player != 0 && notice.player == world.player();
    const std::string name(world.playerName(notice.player));
    std::vector<std::string> args;
    std::string key;
    switch (notice.kind) {
    case LootRollNoticeView::Kind::AllPassed:
        key = "LOOT_ROLL_ALL_PASSED";
        args = {link};
        break;
    case LootRollNoticeView::Kind::Roll: {
        if (!showLootSpam && !(self && notice.autoPass)) {
            return {};
        }
        // The sex is the name cache's in the client; here the unit's while we see it (else male).
        const auto* unit = world.objects().find(notice.player);
        const bool female = unit != nullptr && unit->byte(uf::UNIT_FIELD_BYTES_0, 2) == 1;
        key = rollKey(notice, self, female, args, name, link);
        break;
    }
    case LootRollNoticeView::Kind::Won:
        if (showLootSpam) {
            key = self ? "LOOT_ROLL_YOU_WON" : "LOOT_ROLL_WON";
            args = self ? std::vector{link} : std::vector{name, link};
            break;
        }
        if (noSpamSuffix(notice.type).empty()) {
            return {}; // the client prints its line buffer unwritten here; nothing is printed instead
        }
        key = std::format("LOOT_ROLL_{}WON_NO_SPAM_{}", self ? "YOU_" : "", noSpamSuffix(notice.type));
        args = self ? std::vector{number(notice.number), link} : std::vector{name, number(notice.number), link};
        break;
    }
    return std::vector<ChatLineView>{formatted(kLoot, std::move(key), std::move(args))};
}

} // namespace ow::ui
