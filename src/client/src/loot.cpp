// Session: right-click interactions and the loot window. Layouts and the client's behaviour:
// docs/protocol/loot.md; the packets themselves: ow/net/loot.hpp.

#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/net/opcodes.hpp"

#include <algorithm>
#include <array>

namespace ow::client {

namespace opcode = net::opcode;

void Session::addLootHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    using namespace opcode;
    handlers.emplace(SMSG_LOOT_RESPONSE, &Session::onLootResponse);
    handlers.emplace(SMSG_LOOT_RELEASE_RESPONSE, &Session::onLootReleaseResponse);
    handlers.emplace(SMSG_LOOT_REMOVED, &Session::onLootRemoved);
    handlers.emplace(SMSG_LOOT_MONEY_NOTIFY, &Session::onLootMoneyNotify);
    handlers.emplace(SMSG_LOOT_CLEAR_MONEY, &Session::onLootClearMoney);
    handlers.emplace(SMSG_LOOT_SLOT_CHANGED, &Session::onLootSlotChanged);
    handlers.emplace(SMSG_LOOT_ITEM_NOTIFY, &Session::onLootLogOnly); // read and ignored by 0x006CED80 too
    handlers.emplace(SMSG_LOOT_START_ROLL, &Session::onLootStartRoll);
    handlers.emplace(SMSG_LOOT_ROLL, &Session::onLootRoll);
    handlers.emplace(SMSG_LOOT_ROLL_WON, &Session::onLootRollWon);
    handlers.emplace(SMSG_LOOT_ALL_PASSED, &Session::onLootAllPassed);
    handlers.emplace(SMSG_LOOT_MASTER_LIST, &Session::onLootMasterList);
    handlers.emplace(SMSG_LOOT_LIST, &Session::onLootList);
}

bool Session::interact(std::uint64_t guid, Interaction what, bool autoLoot) {
    switch (what) {
    case Interaction::Loot:
        // orig: 0x006DAD90 / 0x006DAC40 - nothing at all while we move, turn or fall (MovementFlags & 0xC010FF).
        if ((moverMovementFlags() & kNoLootWhileFlags) != 0) {
            log::debug("session: no loot of {:#x} while moving", guid);
            return false;
        }
        // LootFrame_Close(1,0,0) first (any open window is released), then CMSG_LOOT, then the guid goes to
        // player +0x18E0.
        closeLoot();
        send(opcode::CMSG_LOOT, net::buildLoot(guid));
        m_lootGuid = guid;
        m_autoLoot = autoLoot;
        log::debug("session: loot {:#x}{}", guid, autoLoot ? " (auto-loot)" : "");
        return true;
    case Interaction::Gossip: send(opcode::CMSG_GOSSIP_HELLO, net::buildGossipHello(guid)); return true;
    case Interaction::QuestGiver: send(opcode::CMSG_QUESTGIVER_HELLO, net::buildQuestGiverHello(guid)); return true;
    // orig: 0x0070F680's success branch - the type handler sends 0xB1, then the use is reported with 0x481.
    case Interaction::UseGameObject:
        send(opcode::CMSG_GAMEOBJ_USE, net::buildGameObjUse(guid));
        send(opcode::CMSG_GAMEOBJ_REPORT_USE, net::buildGameObjUse(guid));
        return true;
    // orig: 0x006DAF60 - with an item on the cursor the client sells it instead (CMSG_SELL_ITEM); the cursor is
    // the UI's, so a right-click with one only lists the goods here.
    case Interaction::Vendor: listInventory(guid); return true;
    case Interaction::Trainer: trainerList(guid); return true;
    case Interaction::SpellClick: spellClick(guid); return true;
    case Interaction::None:
    case Interaction::Skin:
    case Interaction::OtherNpc:
    case Interaction::Attack: break; // not packets of this file (Skin, OtherNpc: later tasks; Attack: attack())
    }
    return false;
}

std::uint32_t Session::moverMovementFlags() const { return MovementSender::movementInfo(m_moverState, now()).flags; }

// orig: 0x00588EB0 - the loot object still exists and the window has money or an item left.
bool Session::lootLeft() const {
    if (!m_lootWindow || m_objects.find(m_lootWindow->guid) == nullptr) {
        return false;
    }
    return m_lootWindow->money != 0 ||
           std::ranges::any_of(m_lootWindow->slots, [](const auto& s) { return s.has_value(); });
}

bool Session::lootMoney() {
    // orig: LootSlot (0x00589140) with the money row: only while there is money left.
    if (!m_lootWindow || m_lootWindow->money == 0) {
        return false;
    }
    // The client marks the money taken at once (DAT_00BFA8D0 = -1) and closes an emptied window.
    m_lootWindow->money = 0;
    send(opcode::CMSG_LOOT_MONEY, net::buildLootMoney());
    if (!lootLeft()) {
        closeLoot();
    }
    return true;
}

bool Session::lootItem(std::uint8_t slot) {
    if (!m_lootWindow || slot >= net::kMaxLootSlots) {
        return false;
    }
    const auto& row = m_lootWindow->slots[slot];
    if (!row) {
        return false;
    }
    // orig: 0x00589140 - roll (1) and locked (3) items show an error, master loot (2) opens the
    // candidate list; the rest is asked for, and the row goes only when SMSG_LOOT_REMOVED says so.
    constexpr std::uint8_t kRoll = 1;
    constexpr std::uint8_t kMasterLoot = 2;
    constexpr std::uint8_t kLocked = 3;
    const std::uint8_t type = row->slotType;
    if (type == kRoll || type == kMasterLoot || type == kLocked) {
        log::debug("session: loot slot {} is not ours to take (slot type {})", slot, type);
        return false;
    }
    send(opcode::CMSG_AUTOSTORE_LOOT_ITEM, net::buildAutostoreLootItem(slot));
    return true;
}

void Session::closeLoot() {
    // orig: LootFrame_Close 0x00523640 with "send" set: the release goes out for the window's guid, the
    // window empties; player +0x18E0 stays until SMSG_LOOT_RELEASE_RESPONSE.
    if (!m_lootWindow) {
        return;
    }
    send(opcode::CMSG_LOOT_RELEASE, net::buildLootRelease(m_lootWindow->guid));
    m_lootWindow.reset();
}

void Session::onLootResponse(const net::WorldPacket& p, std::uint32_t) {
    auto response = net::parseLootResponse(p.payload);
    if (!response) {
        parseError(p, "loot response", response.error());
        return;
    }
    // orig: 0x006D53B0. The answer is ours when it is for the guid we asked for, or - with nothing asked
    // - for a loot a spell opens (pickpocketing, fishing, disenchanting, skinning, prospecting, milling).
    const bool expected =
        m_lootGuid != 0 ? m_lootGuid == response->guid : net::lootKind::opensWithoutRequest(response->type);
    if (!expected) {
        // Not ours: a real loot is released; +0x18E0 is cleared either way.
        if (response->type != net::lootKind::kNone) {
            send(opcode::CMSG_LOOT_RELEASE, net::buildLootRelease(response->guid));
        }
        m_lootGuid = 0;
        return;
    }
    if (response->type == net::lootKind::kNone) {
        // Our loot refused. The client shows a game error for the byte; for 0xA, 0xC..0xE and 0x10 it returns
        // straight after the message and leaves +0x18E0 set, for the rest it clears it.
        const std::uint8_t error = response->error.value_or(0);
        log::debug("session: loot of {:#x} refused (error {})", response->guid, error);
        constexpr std::array kKeepsRequest{
            std::uint8_t{0xA}, std::uint8_t{0xC}, std::uint8_t{0xD}, std::uint8_t{0xE}, std::uint8_t{0x10},
        };
        if (!std::ranges::contains(kKeepsRequest, error)) {
            m_lootGuid = 0;
        }
        return;
    }
    if (m_objects.find(response->guid) == nullptr) {
        // The client shows error 0x8C and releases it, leaving +0x18E0 as it is.
        send(opcode::CMSG_LOOT_RELEASE, net::buildLootRelease(response->guid));
        return;
    }
    m_lootGuid = response->guid;
    LootWindow window{.guid = response->guid, .type = response->type, .money = response->money};
    for (const auto& item : response->items) {
        // The client writes row `slot` of its 18-row table without a bounds check; a larger slot would
        // overwrite whatever follows it, so we drop that item.
        if (item.slot >= net::kMaxLootSlots) {
            log::warn("session: loot response for {:#x} has slot {}, past the 18 rows", response->guid, item.slot);
            continue;
        }
        window.slots[item.slot] = item;
    }
    // Not done: the client auto-loots here when the player's auto-loot flag (+0x18E8) is set.
    m_lootWindow = window;
    log::debug("session: loot window {:#x}: {} copper, {} items", window.guid, window.money, response->items.size());
    // The client closes the window at once when we are moving by then (MovementFlags & 0xC000FF; falling is fine).
    if ((moverMovementFlags() & kLootClosesWhileFlags) != 0) {
        closeLoot();
    }
}

void Session::onLootReleaseResponse(const net::WorldPacket& p, std::uint32_t) {
    auto release = net::parseLootReleaseResponse(p.payload);
    if (!release) {
        parseError(p, "loot release response", release.error());
        return;
    }
    log::debug("session: loot release response for {:#x} (closed {})", release->guid, release->closed);
    // orig: 0x006D59E0 - only a non-zero flag for the guid we loot closes it (without another release).
    if (release->closed == 0 || release->guid != m_lootGuid) {
        return;
    }
    m_lootGuid = 0;
    m_lootWindow.reset();
}

void Session::onLootRemoved(const net::WorldPacket& p, std::uint32_t) {
    auto slot = net::parseLootRemoved(p.payload);
    if (!slot) {
        parseError(p, "loot removed", slot.error());
        return;
    }
    // orig: 0x006D5860 - cleared only while the loot object exists; the slot is not bounds-checked there.
    if (!m_lootWindow || m_objects.find(m_lootGuid) == nullptr) {
        return;
    }
    if (*slot >= net::kMaxLootSlots) {
        log::warn("session: loot removed for slot {}, past the 18 rows", *slot);
        return;
    }
    m_lootWindow->slots[*slot].reset();
}

void Session::onLootMoneyNotify(const net::WorldPacket& p, std::uint32_t) {
    auto notify = net::parseLootMoneyNotify(p.payload);
    if (!notify) {
        parseError(p, "loot money notify", notify.error());
        return;
    }
    if (notify->amount == 0) {
        return; // 0x006CECA0 prints nothing for no money
    }
    m_lootMoneyNotices.push_back(*notify);
}

void Session::onLootClearMoney(const net::WorldPacket&, std::uint32_t) {
    // orig: 0x00589100 - the money row goes, and a window with nothing left closes (sending the release).
    if (!m_lootWindow || m_lootWindow->money == 0) {
        return;
    }
    m_lootWindow->money = 0;
    if (!lootLeft()) {
        closeLoot();
    }
}

void Session::onLootSlotChanged(const net::WorldPacket& p, std::uint32_t) {
    auto changed = net::parseLootSlotChanged(p.payload);
    if (!changed) {
        parseError(p, "loot slot changed", changed.error());
        return;
    }
    // orig: 0x006D58D0 - only for the loot we have open (and whose object exists); the slot type stays.
    if (!m_lootWindow || changed->guid != m_lootGuid || m_objects.find(m_lootGuid) == nullptr) {
        return;
    }
    if (!changed->item) {
        parseError(p, "loot slot changed", "truncated item");
        return;
    }
    if (changed->slot >= net::kMaxLootSlots) {
        log::warn("session: loot slot changed for slot {}, past the 18 rows", changed->slot);
        return;
    }
    auto& row = m_lootWindow->slots[changed->slot];
    const std::uint8_t slotType = row ? row->slotType : 0;
    row = *changed->item;
    row->slotType = slotType;
}

void Session::onLootLogOnly(const net::WorldPacket& p, std::uint32_t) {
    if (auto notify = net::parseLootItemNotify(p.payload); !notify) {
        parseError(p, "loot item notify", notify.error());
    }
}

// --- group loot ----------------------------------------------------------------------------------------------

void Session::onLootStartRoll(const net::WorldPacket& p, std::uint32_t now) {
    auto start = net::parseLootStartRoll(p.payload);
    if (!start) {
        parseError(p, "loot start roll", start.error());
        return;
    }
    // orig: 0x006FB2C0 - a roll for another map is skipped.
    if (start->map != m_mapId) {
        log::debug("session: loot roll for map {} while on {}: skipped", start->map, m_mapId);
        return;
    }
    const std::int32_t id = m_lootRolls.start(*start, now);
    log::debug("session: loot roll {} for item {} of {:#x} slot {} ({} ms, votes {:#x})", id, start->item.itemId,
               start->item.lootGuid, start->item.slot, start->countdownMs, start->voteMask);
    itemStats(start->item.itemId); // the window waits for the record (pumpLootRolls)
    pumpLootRolls();
}

void Session::onLootRoll(const net::WorldPacket& p, std::uint32_t) {
    auto roll = net::parseLootRoll(p.payload);
    if (!roll) {
        parseError(p, "loot roll", roll.error());
        return;
    }
    // orig: 0x006FAE40 - only a chat line, once the item and the roller's name are cached; the list is untouched.
    m_lootRollResults.push_back({
        .notice =
            {
                .kind = LootRollNotice::Kind::Roll,
                .item = roll->item,
                .player = roll->roller,
                .number = static_cast<std::int8_t>(roll->rollNumber),
                .type = roll->rollType,
                .autoPass = roll->autoPass,
            },
        .roll = std::nullopt,
        .ends = false,
    });
    itemStats(roll->item.itemId);
    playerName(roll->roller);
    pumpLootRolls();
}

// orig: 0x006DC770 - a decided roll frees its item in the loot we have open: the table row's slot type becomes 0.
// The client stops with a fatal error for a slot past the 18 rows; it is skipped here.
void Session::rollDecided(std::uint64_t lootGuid, std::uint32_t slot) {
    if (lootGuid != m_lootGuid || !m_lootWindow || slot >= net::kMaxLootSlots) {
        return;
    }
    if (auto& row = m_lootWindow->slots[slot]) {
        row->slotType = 0;
    }
}

void Session::onLootRollWon(const net::WorldPacket& p, std::uint32_t) {
    auto won = net::parseLootRollWon(p.payload);
    if (!won) {
        parseError(p, "loot roll won", won.error());
        return;
    }
    // orig: 0x006FBB10 - the record for (guid, slot), or a stand-in; it ends once the item and the winner's name
    // are cached.
    m_lootRollResults.push_back({
        .notice =
            {
                .kind = LootRollNotice::Kind::Won,
                .item = won->item,
                .player = won->winner,
                .number = static_cast<std::int8_t>(won->rollNumber),
                .type = won->rollType,
                .autoPass = false,
            },
        .roll = m_lootRolls.find(won->item.lootGuid, won->item.slot),
        .ends = true,
    });
    itemStats(won->item.itemId);
    playerName(won->winner);
    rollDecided(won->item.lootGuid, won->item.slot);
    pumpLootRolls();
}

void Session::onLootAllPassed(const net::WorldPacket& p, std::uint32_t) {
    auto passed = net::parseLootAllPassed(p.payload);
    if (!passed) {
        parseError(p, "loot all passed", passed.error());
        return;
    }
    // orig: 0x006FB600 - as ROLL_WON, waiting for the item only.
    m_lootRollResults.push_back({
        .notice = {.kind = LootRollNotice::Kind::AllPassed, .item = *passed},
        .roll = m_lootRolls.find(passed->lootGuid, passed->slot),
        .ends = true,
    });
    itemStats(passed->itemId);
    rollDecided(passed->lootGuid, passed->slot);
    pumpLootRolls();
}

Session::CacheAnswer Session::lootRollCaches(const LootRollNotice& notice) {
    const std::uint32_t item = notice.item.itemId;
    if (itemQueryPending(item)) {
        return CacheAnswer::Pending;
    }
    if (cachedItemStats(item) == nullptr) {
        return CacheAnswer::Missing;
    }
    if (notice.player == 0) {
        return CacheAnswer::Found;
    }
    const auto it = m_playerNames.find(notice.player);
    if (it == m_playerNames.end()) {
        playerName(notice.player);
        return CacheAnswer::Pending;
    }
    if (!it->second) {
        return CacheAnswer::Pending;
    }
    return it->second->found ? CacheAnswer::Found : CacheAnswer::Missing;
}

void Session::pumpLootRolls() {
    // The item cache's answers for rolls waiting to be shown (the callback 0x006FB1F0).
    std::vector<std::pair<std::int32_t, bool>> answered;
    for (const auto& roll : m_lootRolls.rolls()) {
        if (!roll.cached && !itemQueryPending(roll.item.itemId)) {
            answered.emplace_back(roll.id, cachedItemStats(roll.item.itemId) != nullptr);
        }
    }
    for (const auto& [id, found] : answered) {
        m_lootRolls.itemCached(id, found);
    }
    // Results in arrival order, each once its item and player are cached (0x006FAD80 / 0x006FACD0, 0x006FBA60 /
    // 0x006FB9B0, 0x006FB560). A cache without the record drops the result without a line or an ending.
    std::erase_if(m_lootRollResults, [&](const LootRollResult& r) {
        const CacheAnswer answer = lootRollCaches(r.notice);
        if (answer != CacheAnswer::Found) {
            return answer == CacheAnswer::Missing;
        }
        m_lootRollNotices.push_back(r.notice);
        if (r.ends) {
            m_lootRolls.finish(r.roll);
        }
        return true;
    });
    // GetMasterLootCandidate's names (the callback 0x00588150 fires UPDATE_MASTER_LOOT_LIST for each that arrives).
    std::erase_if(m_candidateNamesAsked, [&](std::uint64_t guid) {
        const auto it = m_playerNames.find(guid);
        if (it == m_playerNames.end() || !it->second) {
            return false;
        }
        m_masterLootListUpdated = m_masterLootListUpdated || it->second->found;
        return true;
    });
}

LootRolls::Answer Session::rollOnLoot(std::int32_t id, std::int32_t type, bool confirmed) {
    const PendingLootRoll* roll = m_lootRolls.byId(id);
    if (roll == nullptr) {
        return LootRolls::Answer::None;
    }
    std::optional<LootRolls::ItemFacts> facts;
    if (const net::ItemStats* item = cachedItemStats(roll->item.itemId)) {
        facts = LootRolls::ItemFacts{.bonding = item->bonding, .quality = item->quality};
    }
    const net::RollItem what = roll->item; // the record may move when the answer shows a queued one
    const auto answer = m_lootRolls.roll(id, type, confirmed, facts);
    if (answer == LootRolls::Answer::Sent) {
        send(opcode::CMSG_LOOT_ROLL, net::buildLootRoll(what.lootGuid, what.slot, static_cast<std::uint8_t>(type)));
    }
    return answer;
}

void Session::passAllLootRolls() {
    for (const auto& item : m_lootRolls.passAll()) {
        send(opcode::CMSG_LOOT_ROLL, net::buildLootRoll(item.lootGuid, item.slot, 0));
    }
}

void Session::onLootMasterList(const net::WorldPacket& p, std::uint32_t) {
    auto list = net::parseLootMasterList(p.payload);
    if (!list) {
        parseError(p, "loot master list", list.error());
        return;
    }
    // orig: 0x006FA690 - the table emptied, then outside a raid the n-th guid at entry n. In a raid the client
    // files each by the member's subgroup (5 entries a subgroup); the raid roster is not kept yet, so a raid's
    // list is filed as outside one. The client's n-th write is unchecked; past 40 is dropped here.
    m_masterLootCandidates = {};
    if (list->size() > kMasterLootCandidates) {
        log::warn("session: loot master list of {} players, past the client's 40 entries", list->size());
    }
    for (std::size_t i = 0; i < std::min(list->size(), kMasterLootCandidates); ++i) {
        m_masterLootCandidates.at(i) = (*list)[i];
    }
}

std::string_view Session::masterLootCandidateName(std::size_t index) {
    // orig: 0x00588920 -> 0x006FA770 (nothing past 40) and the name cache.
    if (index >= kMasterLootCandidates || m_masterLootCandidates.at(index) == 0) {
        return {};
    }
    const std::uint64_t guid = m_masterLootCandidates.at(index);
    if (const net::PlayerName* name = playerName(guid)) {
        return name->found ? std::string_view(name->name) : std::string_view{};
    }
    if (!std::ranges::contains(m_candidateNamesAsked, guid)) {
        m_candidateNamesAsked.push_back(guid);
    }
    return {};
}

bool Session::giveMasterLoot(std::uint8_t slot, std::uint64_t target) {
    // orig: 0x005893A0 - an open loot whose table row is the master looter's to give (slot type 2).
    constexpr std::uint8_t kMasterLoot = 2;
    if (!m_lootWindow || slot >= net::kMaxLootSlots) {
        return false;
    }
    const auto& row = m_lootWindow->slots[slot];
    if (!row || row->slotType != kMasterLoot) {
        return false;
    }
    send(opcode::CMSG_LOOT_MASTER_GIVE, net::buildLootMasterGive(m_lootWindow->guid, slot, target));
    return true;
}

void Session::onLootList(const net::WorldPacket& p, std::uint32_t) {
    auto list = net::parseLootList(p.payload);
    if (!list) {
        parseError(p, "loot list", list.error());
        return;
    }
    // orig: 0x0071CA50 - only for a unit we know (ObjectManager_FindByGuid with the unit mask); kept on it.
    const object::Object* unit = m_objects.find(list->creature);
    if (unit == nullptr || (unit->type() != net::ObjectTypeId::Unit && unit->type() != net::ObjectTypeId::Player)) {
        return;
    }
    m_lootLists[list->creature] = *list;
}

std::optional<net::LootList> Session::lootList(std::uint64_t creature) const {
    if (m_objects.find(creature) == nullptr) {
        return std::nullopt;
    }
    const auto it = m_lootLists.find(creature);
    return it != m_lootLists.end() ? std::optional(it->second) : std::nullopt;
}

void Session::inviteToGroup(std::string_view name, std::uint32_t flags) {
    send(opcode::CMSG_GROUP_INVITE, net::buildGroupInvite(name, flags));
}

void Session::acceptGroup(std::uint32_t flags) { send(opcode::CMSG_GROUP_ACCEPT, net::buildGroupAccept(flags)); }

} // namespace ow::client
