/// @file game_ui.cpp

#include "ow/app/game_ui.hpp"
#include "ow/app/combat_log.hpp"
#include "ow/app/hud.hpp"
#include "ow/app/online_helpers.hpp"
#include "ow/app/reputation_events.hpp"
#include "ow/app/spell_bar.hpp"
#include "ow/app/spell_rules.hpp"
#include "ow/app/targeting.hpp"
#include "ow/app/tracking.hpp"
#include "ow/app/ui_input.hpp"
#include "ow/client/interact.hpp"
#include "ow/client/session.hpp"
#include "ow/core/cvar.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/resources.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/net/pet.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/skills.hpp"
#include "ow/sound/sound_system.hpp"
#include "ow/ui/emotes.hpp"
#include "ow/ui/game_error_sounds.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/layout.hpp"
#include "ow/ui/log_lines.hpp"
#include "ow/ui/quest_log.hpp"
#include "ow/ui/widget.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <ctime>
#include <expected>
#include <format>
#include <iterator>
#include <ranges>
#include <span>
#include <utility>

namespace ow::app {

namespace {

constexpr float kUiHeight = 768.0f; // the client's UI is 768 units high at any window size

// The item object behind an entry, for an on-use enchantment (the item's descriptor holds the enchant ids).
const object::Object* usedItemObject(const client::Session& session, std::uint32_t entry) {
    auto place = findItem(session.objects(), session.playerGuid(), entry, false);
    if (!place) {
        place = findItem(session.objects(), session.playerGuid(), entry, true);
    }
    return place ? session.objects().find(place->guid) : nullptr;
}

// The commands the bindings run for now: the action bars' (T-0328), opening the chat edit box (T-0329), the
// movement keys and the game menu (T-0341: Escape's TOGGLEGAMEMENU also stops a cast, drops a spell's targeting and
// clears the target, in FrameXML's ToggleGameMenu), the bags (T-0472: B, F8-F12 and Shift-B toggle FrameXML's
// ContainerFrames), the quest log (T-0473: L, FrameXML's ToggleFrame(QuestLogFrame)), and every other window toggle
// Bindings.xml has (T-0615: C, P, N, O, H, Y, M, U, Shift-I, ...; each is one FrameXML Toggle* call, which the client
// runs like any other binding). The rest (targeting, the camera, the debug toggles) still go to the HUD.
bool isActionCommand(std::string_view command) {
    for (const std::string_view prefix :
         {"ACTIONBUTTON", "MULTIACTIONBAR", "BONUSACTIONBUTTON", "SHAPESHIFTBUTTON", "ACTIONPAGE"}) {
        if (command.starts_with(prefix)) {
            return true;
        }
    }
    static constexpr auto kCommands = std::to_array<std::string_view>({
        "NEXTACTIONPAGE", "PREVIOUSACTIONPAGE", "OPENCHAT",       "OPENCHATSLASH", "REPLY",      "REPLY2",
        "MOVEFORWARD",    "MOVEBACKWARD",       "TURNLEFT",       "TURNRIGHT",     "STRAFELEFT", "STRAFERIGHT",
        "JUMP",           "SITORSTAND",         "TOGGLEAUTORUN",  "PITCHUP",       "PITCHDOWN",  "TOGGLERUN",
        "TOGGLEGAMEMENU", "TOGGLEBACKPACK",     "TOGGLEBAG1",     "TOGGLEBAG2",    "TOGGLEBAG3", "TOGGLEBAG4",
        "OPENALLBAGS",    "TOGGLEKEYRING",      "TOGGLEQUESTLOG",
    });
    // The windows (Bindings.xml: ToggleCharacter, ToggleSpellBook, ToggleTalentFrame, ToggleFriendsFrame, ...).
    static constexpr auto kWindows = std::to_array<std::string_view>({
        "TOGGLECHARACTER0",       "TOGGLECHARACTER1",     "TOGGLECHARACTER2",  "TOGGLECHARACTER3",
        "TOGGLECHARACTER4",       "TOGGLECURRENCY",       "TOGGLESPELLBOOK",   "TOGGLEPETBOOK",
        "TOGGLEINSCRIPTION",      "TOGGLETALENTS",        "TOGGLEACHIEVEMENT", "TOGGLESTATISTICS",
        "TOGGLESOCIAL",           "TOGGLEFRIENDSTAB",     "TOGGLEWHOTAB",      "TOGGLEGUILDTAB",
        "TOGGLECHATTAB",          "TOGGLERAIDTAB",        "TOGGLELFGPARENT",   "TOGGLELFRPARENT",
        "TOGGLEWORLDMAP",         "TOGGLEWORLDMAPSIZE",   "TOGGLEMINIMAP",     "TOGGLEBATTLEFIELDMINIMAP",
        "TOGGLEWORLDSTATESCORES", "TOGGLECHANNELPULLOUT",
    });
    return std::ranges::contains(kCommands, command) || std::ranges::contains(kWindows, command);
}

// A key as the bindings name it (bindings.hpp): ALT-, CTRL-, SHIFT-, then the key's name; empty for a key the
// client has no name for (a modifier alone). orig: the key names of the client's KEY_* table.
std::string bindingKeyName(const SDL_KeyboardEvent& key) {
    std::string name;
    switch (key.key) {
    case SDLK_UP: name = "UP"; break;
    case SDLK_DOWN: name = "DOWN"; break;
    case SDLK_LEFT: name = "LEFT"; break;
    case SDLK_RIGHT: name = "RIGHT"; break;
    case SDLK_SPACE: name = "SPACE"; break;
    case SDLK_TAB: name = "TAB"; break;
    case SDLK_RETURN: name = "ENTER"; break;
    case SDLK_ESCAPE: name = "ESCAPE"; break;
    case SDLK_BACKSPACE: name = "BACKSPACE"; break;
    case SDLK_PAGEUP: name = "PAGEUP"; break;
    case SDLK_PAGEDOWN: name = "PAGEDOWN"; break;
    case SDLK_HOME: name = "HOME"; break;
    case SDLK_END: name = "END"; break;
    case SDLK_INSERT: name = "INSERT"; break;
    case SDLK_DELETE: name = "DELETE"; break;
    default:
        if (key.key >= SDLK_F1 && key.key <= SDLK_F12) {
            name = std::format("F{}", key.key - SDLK_F1 + 1);
        } else if (key.key >= SDLK_KP_1 && key.key <= SDLK_KP_9) {
            name = std::format("NUMPAD{}", key.key - SDLK_KP_1 + 1);
        } else if (key.key == SDLK_KP_0) {
            name = "NUMPAD0";
        } else if (key.key > 0x20 && key.key < 0x7F) {
            name = core::toUpperAscii(static_cast<char>(key.key));
        }
    }
    if (name.empty()) {
        return name;
    }
    const std::string_view shift = (key.mod & SDL_KMOD_SHIFT) != 0 ? "SHIFT-" : "";
    const std::string_view ctrl = (key.mod & SDL_KMOD_CTRL) != 0 ? "CTRL-" : "";
    const std::string_view alt = (key.mod & SDL_KMOD_ALT) != 0 ? "ALT-" : "";
    return std::format("{}{}{}{}", alt, ctrl, shift, name);
}

// Fires the companion lists' events (defined below).
void fireCompanionEvents(ui::FrameScript& script, ui::GameWorld& world, ui::ChatState& chat,
                         core::FunctionRef<std::string(std::string_view)> globalText);

// MailInfo.cpp's loader (0x00572210) keeps Stationery.dbc's ItemIDs from startup; entering the world asks
// the item cache for all of them (0x00571530). Feed them to the session before setGameUiInWorld().
void provideStationeryItems(client::Session& session, const db::Database* db) {
    if (db == nullptr) {
        return;
    }
    const auto table = db->table<db::schema::Stationery>();
    if (!table) {
        log::warn("game ui: no stationery items: {}", table.error());
        return;
    }
    std::vector<std::uint32_t> items;
    items.reserve(table->get().size());
    for (const auto row : table->get()) {
        items.push_back(row.getUInt32(db::schema::Stationery::kItemId));
    }
    session.setStationeryItems(items);
}

} // namespace

HudWorld::HudWorld(client::Session& session, Hud& hud, const db::Database* db)
    : m_session(&session), m_hud(&hud), m_db(db),
      m_combatLogEpoch(static_cast<double>(
          std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
              .count())),
      m_combatLogClock(session.now()) {
    if (db != nullptr) {
        if (const auto table = db->table<db::schema::SpellItemEnchantment>()) {
            m_enchantments = &table->get();
        }
    }
    // Spell.dbc for the session's channel and delay handlers (their record lookup, 0x004CFD20).
    session.setSpellShowLookup([&hud](std::uint32_t spellId) -> std::optional<client::SpellShowFlags> {
        const SpellInfo* info = hud.spellBar().book().find(spellId);
        if (info == nullptr) {
            return std::nullopt;
        }
        return client::SpellShowFlags{
            .attributes = info->attributes[0],
            .attributesEx3 = info->attributes[3],
            .attributesEx4 = info->attributes[4],
        };
    });
    // The quest givers' reaction tests (Session::setUnitReactionLookup) and SkillLine.dbc's categories for 0x006DA4A0.
    session.setUnitReactionLookup([&hud, &session](const object::Object& unit, const object::Object& other) {
        hud.syncForcedReactions(session);
        return hud.reaction(unit, other, session);
    });
    session.setSkillCategoryLookup([db](std::uint32_t skillLine) -> std::optional<std::uint32_t> {
        const auto lines = db != nullptr ? db->table<db::schema::SkillLine>() : std::unexpected(std::string());
        const auto row = lines ? lines->get().find(skillLine) : std::nullopt;
        return row ? std::optional(row->getUInt32(db::schema::SkillLine::kCategory)) : std::nullopt;
    });
    session.setReputationBaseLookup(
        [db](std::uint32_t index, std::uint8_t race, std::uint8_t cls) -> std::optional<std::int32_t> {
            return db != nullptr ? reputationBase(*db, index, race, cls) : std::nullopt;
        });
    provideStationeryItems(session, db);
    if (db != nullptr) {
        if (const auto table = db->table<db::schema::ItemDisplayInfo>()) {
            m_itemDisplays = &table->get();
        } else {
            log::warn("game ui: no item icons: {}", table.error());
        }
        if (const auto table = db->table<db::schema::Languages>()) {
            m_languages = &table->get();
        } else {
            log::warn("game ui: no language names: {}", table.error());
        }
        if (const auto table = db->table<db::schema::ChrRaces>()) {
            m_races = &table->get();
        } else {
            log::warn("game ui: no race languages: {}", table.error());
        }
    }
}

const object::ObjectManager& HudWorld::objects() const { return m_session->objects(); }
std::uint64_t HudWorld::player() const { return m_session->playerGuid(); }
std::uint64_t HudWorld::target() const { return m_hud->target(); }
std::uint64_t HudWorld::mouseover() const { return m_hud->mouseOver(); }

ui::ZoneTexts HudWorld::zoneTexts() const {
    const auto& init = m_session->worldStateInfo().init;
    if (init == std::nullopt || m_db == nullptr) {
        return {};
    }
    // orig: 0x006D7BB0 -> 0x0078F020 re-resolves the area under the player every tenth frame; the ids from
    // SMSG_INIT_WORLD_STATES are only what we have until that first sample (T-0542).
    return ui::resolveZoneTexts(*m_db, init->zone, m_areaUnderPlayer.value_or(init->area), m_hud->zoneKey());
}

std::optional<std::pair<int, int>> HudWorld::gameTime() const {
    const auto& time = m_session->worldStateInfo().gameTime;
    if (time == std::nullopt) {
        return std::nullopt;
    }
    const auto elapsed = std::chrono::duration<double>(m_session->clockNow() - m_session->worldStateInfo().gameTimeAt);
    const auto now = net::advanceGameTime(time->date, time->speed, elapsed);
    return std::pair{static_cast<int>(now.hour), static_cast<int>(now.minute)};
}

std::string_view HudWorld::name(const object::Object& unit) const { return Hud::nameOf(unit, *m_session); }

// orig: CGUnit_C_GetDisplayName @ 0x0072A000: a pet's name is the answer to CMSG_PET_NAME_QUERY keyed by
// UNIT_FIELD_PETNUMBER (the cache at 0x0067EA30), not the creature cache's name.
std::string_view HudWorld::petName() const {
    const auto& pet = m_session->pet();
    if (!pet || pet->pet == 0) {
        return {};
    }
    const auto* petObject = m_session->objects().find(pet->pet);
    if (petObject == nullptr) {
        return {};
    }
    const auto* name = m_session->petName(petObject->u32(net::uf::UNIT_FIELD_PETNUMBER), pet->pet);
    return name != nullptr && name->found ? std::string_view(name->name) : std::string_view{};
}
int HudWorld::reaction(const object::Object& unit, const object::Object& other) const {
    return m_hud->reaction(unit, other, *m_session);
}
bool HudWorld::canAttack(const object::Object& unit, const object::Object& other) const {
    // CGUnit_C::CanAttack is asked from either side: name colours ask whether the other unit can
    // attack us (0x00521BF0), and UnitCanAttack passes both tokens through unchanged (0x0060D730).
    return ow::app::canAttack(m_hud->factions(), unit, other, *m_session);
}
const net::CreatureName* HudWorld::creature(const object::Object& unit) const {
    if (unit.type() != net::ObjectTypeId::Unit) {
        return nullptr;
    }
    const auto* record = m_session->creatureName(unit.u32(net::uf::OBJECT_FIELD_ENTRY), unit.guid());
    return record != nullptr && record->found ? record : nullptr;
}

std::optional<ui::GameWorld::Loot> HudWorld::loot() const {
    const auto& window = m_session->lootWindow();
    if (!window) {
        return std::nullopt;
    }
    return Loot{.guid = window->guid, .type = window->type, .money = window->money, .slots = window->slots};
}
bool HudWorld::autoLoot() const { return m_session->autoLoot(); }
const net::ItemStats* HudWorld::item(std::uint32_t entry) const { return m_session->itemStats(entry); }
std::string HudWorld::itemIcon(std::uint32_t displayId) const {
    const auto row = m_itemDisplays != nullptr ? m_itemDisplays->find(displayId) : std::nullopt;
    return row ? std::string(row->getString(db::schema::ItemDisplayInfo::kInventoryIcon0)) : std::string();
}
// orig: 0x00706D70 - a random property's name, or a random suffix's for a negative id. The DBC's localised
// name begins at byte +4 (the client's loaded record holds the resolved string at +0x1C).
std::string_view HudWorld::itemRandomSuffix(std::uint32_t propertyId, std::uint32_t suffixId) const {
    if (m_db == nullptr) {
        return {};
    }
    if (propertyId != 0) {
        if (const auto table = m_db->table<db::schema::ItemRandomProperties>()) {
            if (const auto row = table->get().find(propertyId)) {
                return row->getLocString(db::schema::ItemRandomProperties::kName);
            }
        }
    }
    if (suffixId != 0) {
        if (const auto table = m_db->table<db::schema::ItemRandomSuffix>()) {
            if (const auto row = table->get().find(suffixId)) {
                return row->getLocString(db::schema::ItemRandomSuffix::kName);
            }
        }
    }
    return {};
}
bool HudWorld::lootMoney() { return m_session->lootMoney(); }
bool HudWorld::lootItem(std::uint8_t slot) { return m_session->lootItem(slot); }
void HudWorld::closeLoot() { m_session->closeLoot(); }
std::optional<ui::GameWorld::LootRollView> HudWorld::lootRoll(std::int32_t id) const {
    const client::PendingLootRoll* roll = m_session->lootRolls().byId(id);
    if (roll == nullptr) {
        return std::nullopt;
    }
    return LootRollView{
        .itemId = roll->item.itemId,
        .randomPropertyId = roll->item.randomPropertyId,
        .randomSuffix = roll->item.randomSuffix,
        .count = roll->count,
        .voteMask = roll->voteMask,
        .msLeft = static_cast<std::int32_t>(roll->expiresAt - m_session->now()),
    };
}
ui::GameWorld::RollAnswer HudWorld::rollOnLoot(std::int32_t id, std::int32_t type, bool confirmed) {
    switch (m_session->rollOnLoot(id, type, confirmed)) {
    case client::LootRolls::Answer::Sent: return RollAnswer::Sent;
    case client::LootRolls::Answer::ConfirmBind: return RollAnswer::ConfirmBind;
    case client::LootRolls::Answer::ConfirmDisenchant: return RollAnswer::ConfirmDisenchant;
    case client::LootRolls::Answer::None: break;
    }
    return RollAnswer::None;
}
std::uint64_t HudWorld::masterLootCandidate(std::size_t index) const {
    const auto& candidates = m_session->masterLootCandidates();
    return index < candidates.size() ? candidates.at(index) : 0;
}
std::string_view HudWorld::masterLootCandidateName(std::size_t index) {
    return m_session->masterLootCandidateName(index);
}
bool HudWorld::giveMasterLoot(std::uint8_t slot, std::uint64_t target) {
    return m_session->giveMasterLoot(slot, target);
}
std::vector<ui::GameWorld::LootRollEventView> HudWorld::takeLootRollEvents() {
    std::vector<LootRollEventView> out;
    for (const auto& e : m_session->takeLootRollEvents()) {
        out.push_back(
            {.start = e.kind == client::LootRollEvent::Kind::Start, .id = e.id, .countdownMs = e.countdownMs});
    }
    return out;
}
std::vector<ui::LootRollNoticeView> HudWorld::takeLootRollNotices() {
    std::vector<ui::LootRollNoticeView> out;
    for (const auto& n : m_session->takeLootRollNotices()) {
        ui::LootRollNoticeView view;
        switch (n.kind) {
        case client::LootRollNotice::Kind::Roll: view.kind = ui::LootRollNoticeView::Kind::Roll; break;
        case client::LootRollNotice::Kind::Won: view.kind = ui::LootRollNoticeView::Kind::Won; break;
        case client::LootRollNotice::Kind::AllPassed: view.kind = ui::LootRollNoticeView::Kind::AllPassed; break;
        }
        view.itemId = n.item.itemId;
        view.randomPropertyId = n.item.randomPropertyId;
        view.randomSuffix = n.item.randomSuffix;
        view.player = n.player;
        view.number = n.number;
        view.type = n.type;
        view.autoPass = n.autoPass;
        out.push_back(view);
    }
    return out;
}
void HudWorld::inviteToGroup(std::string_view name, std::uint32_t flags) { m_session->inviteToGroup(name, flags); }
void HudWorld::acceptGroup(std::uint32_t flags) { m_session->acceptGroup(flags); }
std::span<const net::PartyMember> HudWorld::partyMembers() const { return m_session->partyMembers(); }
// The colour branch (0x00521BF0) also asks g_partyOldMemberCount != 0, so our own guid only counts in a group.
bool HudWorld::isGroupMember(std::uint64_t guid) const {
    return m_session->partyCount() != 0 && m_session->isGroupMember(guid);
}
bool HudWorld::partyIsRaid() const { return m_session->partyIsRaid(); }
std::uint64_t HudWorld::partyLeader() const { return m_session->partyLeader(); }
std::uint8_t HudWorld::partyLootMethod() const { return m_session->partyLootMethod(); }
std::uint64_t HudWorld::partyLootMaster() const { return m_session->partyLootMaster(); }
std::uint8_t HudWorld::partyLootThreshold() const { return m_session->partyLootThreshold(); }
std::vector<net::GroupEvent> HudWorld::takeGroupEvents() { return m_session->takeGroupEvents(); }
std::vector<std::uint64_t> HudWorld::takeGroupTargetClears() { return m_session->takeGroupTargetClears(); }
bool HudWorld::takeMasterLootListUpdated() { return m_session->takeMasterLootListUpdated(); }
std::optional<ui::GameWorld::LootListView> HudWorld::lootList(std::uint64_t unit) const {
    const auto list = m_session->lootList(unit);
    if (!list) {
        return std::nullopt;
    }
    return LootListView{.masterLooter = list->masterLooter, .looter = list->looter};
}
void HudWorld::requestLogout(bool quit) { m_session->requestLogout(quit); }
void HudWorld::forceLogout() { m_session->forceLogout(); }
void HudWorld::cancelLogout() { m_session->cancelLogout(); }

std::vector<ui::GameWorld::LogoutEvent> HudWorld::takeLogoutEvents() {
    std::vector<LogoutEvent> out;
    for (const auto e : m_session->takeLogoutEvents()) {
        switch (e) {
        case client::Session::LogoutEvent::Camping: out.push_back(LogoutEvent::Camping); break;
        case client::Session::LogoutEvent::Quitting: out.push_back(LogoutEvent::Quitting); break;
        case client::Session::LogoutEvent::Failed: out.push_back(LogoutEvent::Failed); break;
        case client::Session::LogoutEvent::Cancelled: out.push_back(LogoutEvent::Cancelled); break;
        }
    }
    return out;
}
std::vector<ui::GameWorld::GmEvent> HudWorld::takeGmEvents() {
    std::vector<GmEvent> out;
    for (auto& e : m_session->takeGmEvents()) {
        using From = client::Session::GmEvent::Kind;
        using To = GmEvent::Kind;
        To kind = To::UpdateTicket;
        switch (e.kind) {
        case From::Error: kind = To::Error; break;
        case From::UpdateTicket: kind = To::UpdateTicket; break;
        case From::UpdateGmStatus: kind = To::UpdateGmStatus; break;
        case From::SurveyDisplay: kind = To::SurveyDisplay; break;
        case From::ResponseReceived: kind = To::ResponseReceived; break;
        }
        out.push_back({
            .kind = kind,
            .error = std::move(e.error),
            .ticket = std::move(e.ticket),
            .status = e.status,
            .text = std::move(e.text),
            .response = std::move(e.response),
        });
    }
    return out;
}
std::uint32_t HudWorld::gmTicketId() const { return m_session->gmTicketId(); }
std::uint32_t HudWorld::gmResponseId() const { return m_session->gmResponseId(); }
void HudWorld::requestGmTicket() { m_session->requestGmTicket(); }
std::vector<net::AchievementPacket> HudWorld::takeAchievementPackets() { return m_session->takeAchievementPackets(); }
void HudWorld::queryInspectAchievements(std::uint64_t guid) { m_session->queryInspectAchievements(guid); }
// The player's position (vtable +0x2C in 0x005AC8F0 and 0x005ACF30): where the hud last put us.
void HudWorld::createGmTicket(std::string_view text, bool needResponse, bool needMoreHelp,
                              std::span<const net::TicketChatLine> lines) {
    m_session->createGmTicket(m_hud->selfPosition().value_or(net::Vec3{}), text, needResponse, needMoreHelp, lines);
}
void HudWorld::updateGmTicketText(std::string_view text) { m_session->updateGmTicketText(text); }
void HudWorld::deleteGmTicket() { m_session->deleteGmTicket(); }
void HudWorld::resolveGmResponse() { m_session->resolveGmResponse(); }
void HudWorld::requestGmStatus() { m_session->requestGmStatus(); }
void HudWorld::reportGmLag(std::int32_t type) {
    m_session->reportGmLag(type, m_hud->selfPosition().value_or(net::Vec3{}));
}
std::uint32_t HudWorld::stuckSpell() const {
    return app::stuckSpell(m_session->spells().known(), m_hud->spellBar().book());
}
std::vector<std::optional<net::GossipMessage>> HudWorld::takeGossip() { return m_session->takeGossip(); }
ui::GameWorld::NpcTextLookup HudWorld::npcText(std::uint32_t id, std::uint64_t npc) {
    const auto found = m_session->npcText(id, npc);
    return {.answered = found.answered, .text = found.text};
}
void HudWorld::selectGossipOption(std::uint64_t npc, std::uint32_t menuId, std::uint32_t optionId,
                                  const std::optional<std::string>& code) {
    m_session->selectGossipOption(npc, menuId, optionId, code);
}
void HudWorld::questGiverQueryQuest(std::uint64_t npc, std::uint32_t quest) {
    m_session->questGiverQueryQuest(npc, quest);
}
void HudWorld::questGiverStatusMultipleQuery() { m_session->questGiverStatusMultipleQuery(); }
void HudWorld::questGiverCompleteQuest(std::uint64_t npc, std::uint32_t quest) {
    m_session->questGiverCompleteQuest(npc, quest);
}
// orig: 0x0051FDE0. A creature must still be one we may talk to (0x00729530: an NPC without the no-interact flag,
// both at least neutral or one that allows enemies) and within its combat reach + 4 yards of us. What we skip: a
// player (the client keeps a trade-like window open at any distance unless it is not us and 0x00729B30 says no)
// and a game object (0x0071F8B0 / 0x0070BA30) only need to exist here.
bool HudWorld::npcInteractionHolds(std::uint64_t npc) const {
    const auto* o = m_session->objects().find(npc);
    if (o == nullptr) {
        return false;
    }
    const auto* self = m_session->objects().find(m_session->playerGuid());
    if (self == nullptr || o->type() != net::ObjectTypeId::Unit) {
        return true; // the client does not check without the player (0x004038F0) or for a non-creature
    }
    const bool talkable = reaction(*o, *self) >= 3 && reaction(*self, *o) >= 3;
    if (!client::canInteractAsNpc(*o, talkable)) {
        return false;
    }
    const auto at = m_hud->selfPosition().value_or(self->estimatedPosition(m_session->now()));
    const auto p = o->estimatedPosition(m_session->now());
    const float dx = p.x - at.x;
    const float dy = p.y - at.y;
    const float dz = p.z - at.z;
    const float range = client::npcInteractRange(*o);
    return (dx * dx) + (dy * dy) + (dz * dz) <= range * range;
}
std::vector<net::QuestGiverPacket> HudWorld::takeQuestGiver() { return m_session->takeQuestGiver(); }
std::vector<net::QuestUpdate> HudWorld::takeQuestUpdates() { return m_session->takeQuestUpdates(); }
ui::GameWorld::QuestLookup HudWorld::quest(std::uint32_t id) {
    const auto found = m_session->quest(id);
    return {.answered = found.answered, .record = found.record};
}
void HudWorld::questGiverAcceptQuest(std::uint64_t guid, std::uint32_t quest, std::uint32_t autoAccept) {
    m_session->questGiverAcceptQuest(guid, quest, autoAccept);
}
void HudWorld::questGiverRequestReward(std::uint64_t npc, std::uint32_t quest) {
    m_session->questGiverRequestReward(npc, quest);
}
void HudWorld::questGiverChooseReward(std::uint64_t npc, std::uint32_t quest, std::uint32_t choice) {
    m_session->questGiverChooseReward(npc, quest, choice);
}
void HudWorld::questLogRemoveQuest(std::uint8_t slot) { m_session->questLogRemoveQuest(slot); }
void HudWorld::questGiverHello(std::uint64_t npc) { m_session->questGiverHello(npc); }
void HudWorld::gossipHello(std::uint64_t npc) { m_session->gossipHello(npc); }
std::vector<net::MerchantPacket> HudWorld::takeMerchant() { return m_session->takeMerchant(); }
void HudWorld::listInventory(std::uint64_t vendor) { m_session->listInventory(vendor); }
void HudWorld::buyItem(std::uint64_t vendor, std::uint32_t item, std::uint32_t slot, std::uint32_t count) {
    m_session->buyItem(vendor, item, slot, count);
}
void HudWorld::sellItem(std::uint64_t vendor, std::uint64_t item, std::uint32_t count) {
    m_session->sellItem(vendor, item, count);
}
void HudWorld::buybackItem(std::uint64_t vendor, std::uint32_t slot) { m_session->buybackItem(vendor, slot); }
void HudWorld::repairItem(std::uint64_t vendor, std::uint64_t item, bool guildBank) {
    m_session->repairItem(vendor, item, guildBank);
}
std::vector<net::TrainerPacket> HudWorld::takeTrainer() { return m_session->takeTrainer(); }
void HudWorld::trainerList(std::uint64_t trainer) { m_session->trainerList(trainer); }
std::uint64_t HudWorld::trainerAsked() const { return m_session->trainerAsked(); }
std::uint32_t HudWorld::trainerAsks() const { return m_session->trainerAsks(); }
void HudWorld::trainerBuySpell(std::uint64_t trainer, std::uint32_t spell) {
    m_session->trainerBuySpell(trainer, spell);
}

namespace {

std::pair<std::uint8_t, std::uint8_t> raceAndClass(const client::Session& session) {
    const auto* self = session.objects().find(session.playerGuid());
    if (self == nullptr) {
        return {0, 0};
    }
    return {self->byte(net::uf::UNIT_FIELD_BYTES_0, 0), self->byte(net::uf::UNIT_FIELD_BYTES_0, 1)};
}

} // namespace

// orig: Player_KnowsSpell 0x007260E0, Player_KnowsHigherRank 0x00726160 (the ranks above through SkillLineAbility's
// SupercededBySpell).
bool HudWorld::knowsSpell(std::uint32_t spell, bool orHigherRank) const {
    if (m_session->spells().knows(spell)) {
        return true;
    }
    if (!orHigherRank) {
        return false;
    }
    const auto [race, cls] = raceAndClass(*m_session);
    const auto& book = m_hud->spellBar().book();
    constexpr int kMaxRanks = 32; // a rank chain longer than any in the data: a loop in it stops here
    std::uint32_t rank = spell;
    for (int i = 0; i < kMaxRanks; ++i) {
        rank = book.nextRank(rank, race, cls);
        if (rank == 0) {
            return false;
        }
        if (m_session->spells().knows(rank)) {
            return true;
        }
    }
    return false;
}

std::uint32_t HudWorld::spellSkillLine(std::uint32_t spell) const {
    const auto [race, cls] = raceAndClass(*m_session);
    return m_hud->spellBar().book().skillLine(spell, race, cls);
}
// orig: 0x005DB060. Only a spell whose first effect is TRADE_SKILL (47), of a skill line with CanLink (0x005DA5F0
// through SkillLineAbility_Find for the player's race and class) and a recipe list. The rank and maximum are the
// player's slot's value and maximum with the permanent bonus (0x0051A250, 0x00594710); without the skill the client
// reads slot -1, the fields before PLAYER_SKILL_INFO, where this says 0. A recipe's bit (six to a character of
// the base64 alphabet, the lowest first) is set when the player knows it and the race and class masks allow them
// (0x00810320: a mask of 0 allows all). The client gives up when the bits do not fit its 0x100 buffer, and cuts
// the name to fit it.
std::string HudWorld::tradeLink(std::uint32_t spell) const {
    const auto* self = m_session->objects().find(m_session->playerGuid());
    const auto& book = m_hud->spellBar().book();
    const SpellInfo* info = book.find(spell);
    if (self == nullptr || info == nullptr || info->effect[0] != 47) {
        return {};
    }
    const std::uint32_t skill = spellSkillLine(spell);
    const auto recipes = book.linkRecipes(skill);
    if (recipes.empty()) {
        return {};
    }
    const auto slot = object::skillSlot(*self, skill);
    std::string link =
        std::format("|cffffd000|Htrade:{}:{}:{}:{:X}:", spell, slot ? object::skillValue(*self, *slot) : 0,
                    slot ? object::skillMax(*self, *slot) : 0, m_session->playerGuid());
    constexpr std::size_t kBuffer = 0x100;
    if (link.size() + 1 + ((recipes.size() + 5) / 6) >= kBuffer) {
        return {};
    }
    constexpr std::string_view kBase64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto [race, cls] = raceAndClass(*m_session);
    const auto allows = [](std::uint32_t mask, std::uint8_t id) {
        return mask == 0 || (mask & (1u << ((id - 1u) & 31u))) != 0;
    };
    unsigned bits = 0;
    unsigned count = 0;
    for (const auto& recipe : recipes) {
        if (m_session->spells().knows(recipe.spell) && allows(recipe.raceMask, race) && allows(recipe.classMask, cls)) {
            bits |= 1u << count;
        }
        if (++count == 6) {
            link += kBase64[bits];
            bits = 0;
            count = 0;
        }
    }
    if (count != 0) {
        link += kBase64[bits];
    }
    link += std::format("|h[{}]|h|r", info->name);
    if (link.size() >= kBuffer) {
        link.resize(kBuffer - 1);
    }
    return link;
}
// orig: 0x00754D00 with flag 8 also counts the bank; the bags are what openwow reads (the bank is not kept yet).
std::uint32_t HudWorld::itemCount(std::uint32_t entry) const {
    return carriedCount(m_session->objects(), m_session->playerGuid(), entry);
}
const net::GuildInfo* HudWorld::guild(std::uint32_t id) const { return m_session->guildInfo(id); }
std::optional<std::uint32_t> HudWorld::factionGroup(std::uint32_t id) const {
    const auto* t = m_hud->factions().find(id);
    return t != nullptr ? std::optional(t->factionGroup) : std::nullopt;
}

std::optional<std::int32_t> HudWorld::predictedPower(std::uint64_t unit, int type) const {
    if (!m_session->predictedPowerEnabled()) {
        return std::nullopt;
    }
    // Only player/pet use predicted values (orig 0x007234D0 behavior for local units).
    const auto player = m_session->playerGuid();
    bool isPlayerOrPet = (unit == player);
    if (!isPlayerOrPet) {
        if (const auto* p = m_session->objects().find(player)) {
            isPlayerOrPet = p->u64(net::uf::UNIT_FIELD_SUMMON) == unit;
        }
    }
    if (!isPlayerOrPet) {
        return std::nullopt;
    }
    return m_session->predictedUnitPower(unit, type);
}

bool HudWorld::predictedPowerEnabled() const { return m_session->predictedPowerEnabled(); }

void HudWorld::syncPredictedPowerCVar(const core::CVarRegistry& cvars) {
    m_session->setPredictedPowerEnabled(cvars.getBool("predictedPower").value_or(true));
}

// The reputation frame's view of the session's standings. The original rebuilds it at 0x005D2BC0 and on
// 0x005D1880; we rebuild it once at the start of each world-event frame (T-0498). A standing packet raises
// the session's version, so the flag it sets here must be read after that explicit call, not before it.
void HudWorld::syncReputation() {
    if (!m_reputationLoaded) {
        if (m_db != nullptr) {
            m_reputation.load(*m_db);
        }
        m_reputationLoaded = true;
    }
    const auto* self = m_session->objects().find(m_session->playerGuid());
    const std::uint8_t race = self != nullptr ? self->byte(net::uf::UNIT_FIELD_BYTES_0, 0) : std::uint8_t{0};
    const std::uint8_t cls = self != nullptr ? self->byte(net::uf::UNIT_FIELD_BYTES_0, 1) : std::uint8_t{0};
    const auto watched = self != nullptr
                             ? static_cast<std::int32_t>(self->u32(net::uf::PLAYER_FIELD_WATCHED_FACTION_INDEX))
                             : std::int32_t{-1};
    // GetWatchedFactionInfo used to read the field here; the field can change without a standing packet, so
    // refresh it on every sync rather than only inside rebuild().
    m_reputation.setWatchedIndex(watched);
    if (m_reputationVersion == m_session->reputationVersion() && m_reputation.loaded()) {
        return;
    }
    m_reputationVersion = m_session->reputationVersion();
    m_reputation.rebuild(m_session->loginState().factionStandings, race, cls, watched);
    m_factionUpdate = true;
}

int HudWorld::numFactions() const { return m_reputation.numFactions(); }
std::optional<ui::FactionInfo> HudWorld::factionInfo(int index) const { return m_reputation.info(index); }
std::optional<ui::FactionInfo> HudWorld::factionInfoById(std::uint32_t id) const { return m_reputation.infoById(id); }
std::optional<ui::WatchedFactionInfo> HudWorld::watchedFactionInfo() const { return m_reputation.watchedInfo(); }
bool HudWorld::factionInactive(int index) const { return m_reputation.inactiveAt(index); }
int HudWorld::selectedFaction() const { return m_reputation.selectedIndex(); }
ui::ReputationRewardRows HudWorld::reputationRewardRows(std::span<const ui::QuestRewardReputation> rewards,
                                                        std::uint32_t mask) const {
    return m_reputation.rewardRows(rewards, mask);
}
void HudWorld::selectFaction(int index) {
    syncReputation();
    const auto id = m_reputation.factionIdAt(index);
    m_reputation.selectFaction(id.value_or(0));
}
void HudWorld::setWatchedFactionIndex(int index) {
    syncReputation();
    m_session->setWatchedFaction(
        index >= 1 && index <= m_reputation.numFactions() ? m_reputation.reputationIndexAt(index).value_or(-1) : -1);
}
void HudWorld::toggleFactionAtWar(int index) {
    syncReputation();
    // 0x005D0A10 and 0x005D1C10 refuse every visible row but the first, even other headers.
    if (index != 1) {
        return;
    }
    const auto repIndex = m_reputation.reputationIndexAt(index);
    const auto info = m_reputation.info(index);
    if (!repIndex || !info) {
        return;
    }
    m_session->setFactionAtWar(static_cast<std::uint32_t>(*repIndex), !info->atWarWith);
}
void HudWorld::setFactionInactive(int index, bool inactive) {
    syncReputation();
    if (index != 1) {
        return;
    }
    const auto repIndex = m_reputation.reputationIndexAt(index);
    if (repIndex) {
        m_session->setFactionInactive(static_cast<std::uint32_t>(*repIndex), inactive);
    }
}
void HudWorld::collapseFactionHeader(int index) {
    syncReputation();
    const auto id = m_reputation.factionIdAt(index);
    if (id && m_reputation.headerAt(index)) {
        m_reputation.setCollapsed(*id, true);
        m_factionUpdate = true;
    } else {
        m_reputation.setAllCollapsed(true);
        m_factionUpdate = true;
    }
}
void HudWorld::expandFactionHeader(int index) {
    syncReputation();
    const auto id = m_reputation.factionIdAt(index);
    if (id && m_reputation.headerAt(index)) {
        m_reputation.setCollapsed(*id, false);
        m_factionUpdate = true;
    } else {
        m_reputation.setAllCollapsed(false);
        m_factionUpdate = true;
    }
}
void HudWorld::collapseAllFactionHeaders() {
    syncReputation();
    m_reputation.setAllCollapsed(true);
    m_factionUpdate = true;
}
void HudWorld::expandAllFactionHeaders() {
    syncReputation();
    m_reputation.setAllCollapsed(false);
    m_factionUpdate = true;
}
bool HudWorld::takeFactionUpdate() {
    const bool update = m_factionUpdate;
    m_factionUpdate = false;
    return update;
}

// The known spells' tracking list (0x0057F170's spell half) follows SMSG_INITIAL_SPELLS and the later learn/remove
// packets, so rebuild it once a frame from the generation the session bumps on those packets, like syncAuraLists.
// A query only reads the result (T-0571).
void HudWorld::syncTracking() {
    const auto& known = m_session->spells().known();
    const std::uint64_t gen = m_session->spells().knownGeneration();
    if (m_trackingBuilt && gen == m_trackingKnownGeneration) {
        return;
    }
    m_trackingKnownGeneration = gen;
    m_trackingBuilt = true;
    m_tracking.rebuild(m_hud->spellBar().book(), known, m_session->character().race);
}

int HudWorld::numTrackingTypes() const { return m_tracking.count(); }

std::optional<ui::GameWorld::TrackingInfoView> HudWorld::trackingInfo(int index) const {
    return m_tracking.info(index, m_hud->spellBar().book());
}

void HudWorld::setTracking(int index) {
    syncTracking();
    const auto beforeSpell = m_tracking.selectedSpellId;
    const auto beforeStatic = m_tracking.selectedStatic;
    m_tracking.set(index);
    if (m_tracking.selectedSpellId == beforeSpell && m_tracking.selectedStatic == beforeStatic) {
        return;
    }
    // orig: 0x0057F380: selecting a tracking spell casts it (CastSpellAsPlayer); selecting a static record
    // turns off the active tracking spell and stores DAT_00BEBA64; 0 clears both.
    if (m_tracking.selectedSpellId) {
        if (beforeSpell && *beforeSpell != *m_tracking.selectedSpellId) {
            m_hud->spellBar().turnSpellOff(*m_session, *beforeSpell, -1, false);
        }
        m_hud->castSpellNow(*m_session, *m_tracking.selectedSpellId);
    } else if (beforeSpell) {
        m_hud->spellBar().turnSpellOff(*m_session, *beforeSpell, -1, false);
    }
    m_trackingUpdate = true;
}

std::string HudWorld::trackingTexture() const { return m_tracking.texture(m_hud->spellBar().book()); }

std::optional<ui::GameWorld::TrackingSelection> HudWorld::trackingSelection() const { return m_tracking.selection(); }

bool HudWorld::takeTrackingUpdate() {
    const bool update = m_trackingUpdate;
    m_trackingUpdate = false;
    return update;
}

std::vector<ui::FactionStandingEventView> HudWorld::takeFactionStandingEvents() {
    std::vector<ui::FactionStandingEventView> out;
    for (const auto& packet : m_session->takeFactionStandingNotices()) {
        ui::FactionStandingEventView view;
        view.referBonus = packet.referBonus;
        view.showIncrease = packet.showIncrease;
        view.questLogUpdate = packet.questLogUpdate;
        view.rankEffect = packet.rankEffect;
        view.tutorialTrigger = packet.tutorialTrigger;
        for (const auto& change : packet.changes) {
            view.changes.push_back({
                .reputationIndex = change.index,
                .factionId = m_reputation.factionIdForIndex(static_cast<int>(change.index)).value_or(0),
                .delta = change.delta,
                .oldRank = change.oldRank,
                .newRank = change.newRank,
                .message = change.message,
                .generic = change.generic,
                .rankMessage = change.rankMessage,
                .rankUp = change.rankUp,
            });
        }
        out.push_back(std::move(view));
    }
    return out;
}

std::string_view HudWorld::creatureName(std::uint32_t entry) const {
    const auto* found = m_session->creatureName(entry, 0);
    return found != nullptr ? std::string_view(found->name) : std::string_view{};
}
std::string_view HudWorld::gameObjectName(std::uint32_t entry) const {
    const auto* found = m_session->gameObjectStats(entry, 0);
    return found != nullptr && found->found ? std::string_view(found->names[0]) : std::string_view{};
}
// The quest timers and watches count in time() seconds; the client corrects the timers by the server's clock
// (SMSG_QUERY_TIME_RESPONSE, 0x005DFF40), which we take to be ours.
std::int64_t HudWorld::unixTime() const { return static_cast<std::int64_t>(std::time(nullptr)); }
void HudWorld::swapInvItem(std::uint8_t dstSlot, std::uint8_t srcSlot) { m_session->swapInvItem(dstSlot, srcSlot); }
void HudWorld::swapItem(std::uint8_t dstBag, std::uint8_t dstSlot, std::uint8_t srcBag, std::uint8_t srcSlot) {
    m_session->swapItem(dstBag, dstSlot, srcBag, srcSlot);
}
void HudWorld::autoEquipItem(std::uint8_t bag, std::uint8_t slot) { m_session->autoEquipItem(bag, slot); }
void HudWorld::setAmmo(std::uint32_t entry) { m_session->setAmmo(entry); }
void HudWorld::unlearnSkill(std::uint32_t skill) { m_session->unlearnSkill(skill); }
void HudWorld::buySkillStep(std::uint32_t skill) { m_session->buySkillStep(skill); }
void HudWorld::buySkillRanks(std::span<const std::pair<std::uint32_t, std::uint32_t>> ups) {
    m_session->buySkillRanks(ups);
}
// The refusal 0x006DC3F0 gives is worked out here, where the player's skills and proficiencies are at hand; the
// bar applies it at Item_Use's place for it.
void HudWorld::useItem(std::uint64_t item, std::uint8_t bag, std::uint8_t slot) {
    const auto* object = m_session->objects().find(item);
    const auto* stats =
        object != nullptr ? m_session->cachedItemStats(object->u32(net::uf::OBJECT_FIELD_ENTRY)) : nullptr;
    m_hud->spellBar().pressItem({.bag = bag, .slot = slot, .guid = item},
                                stats != nullptr ? ui::itemUseError(*this, *stats) : std::string_view());
}
ui::SpellCooldown HudWorld::itemCooldown(std::uint32_t entry) const {
    const auto* stats = m_session->cachedItemStats(entry);
    if (stats == nullptr) {
        return {};
    }
    const auto spell = useSpell(*stats, usedItemObject(*m_session, entry), m_enchantments);
    const auto [start, duration] = m_hud->spellBar().cooldownWindow(*m_session, spell, entry);
    if (duration == 0) {
        return {};
    }
    return {.start = seconds(start), .duration = duration / 1000.0, .enabled = true};
}
std::uint32_t HudWorld::cooldownChanges() const { return m_session->spells().cooldownChanges(); }
std::uint32_t HudWorld::proficiency(std::uint8_t itemClass) const {
    const auto& known = m_session->loginState().proficiencies;
    const auto it = known.find(itemClass);
    return it != known.end() ? it->second : 0;
}
const net::ItemStats* HudWorld::cachedItem(std::uint32_t entry) const { return m_session->cachedItemStats(entry); }

// orig: 0x00517740's localized item class and subclass names, used by [equipped]/[worn] (T-0509).
std::string_view HudWorld::itemClassName(std::uint32_t itemClass) const {
    if (m_db == nullptr) {
        return {};
    }
    const auto classes = m_db->table<db::schema::ItemClass>();
    if (!classes) {
        return {};
    }
    const auto row = classes->get().find(itemClass);
    return row ? row->getLocString(db::schema::ItemClass::kName) : std::string_view{};
}
std::string_view HudWorld::itemSubClassName(std::uint32_t itemClass, std::uint32_t subClass) const {
    if (m_db == nullptr) {
        return {};
    }
    const auto subclasses = m_db->table<db::schema::ItemSubClass>();
    if (!subclasses) {
        return {};
    }
    for (const auto& row : subclasses->get()) {
        if (row.getUInt32(db::schema::ItemSubClass::kClassId) == itemClass &&
            row.getUInt32(db::schema::ItemSubClass::kSubClassId) == subClass) {
            return row.getLocString(db::schema::ItemSubClass::kName);
        }
    }
    return {};
}

void HudWorld::autoStoreBagItem(std::uint8_t srcBag, std::uint8_t srcSlot, std::uint8_t dstBag) {
    m_session->autoStoreBagItem(srcBag, srcSlot, dstBag);
}

// GetTime's clock (steady_clock, game_api.cpp) from the session's (ms since its start, Session::now).
double HudWorld::seconds(std::uint32_t clockMs) const {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const auto behind = static_cast<std::int32_t>(m_session->now() - clockMs);
    return now - behind / 1000.0;
}

// orig: 0x0074E290: whole Unix seconds when the combat log started (here: when the world UI is made) plus the
// client clock's milliseconds since (unsigned, as the client's wrap-around fix-up).
double HudWorld::combatLogTime(std::uint32_t clockMs) const {
    return m_combatLogEpoch + static_cast<double>(clockMs - m_combatLogClock) / 1000.0;
}

std::optional<ui::SpellView> HudWorld::spell(std::uint32_t id) const {
    const SpellInfo* info = m_hud->spellBar().book().find(id);
    if (info == nullptr) {
        return std::nullopt;
    }
    return ui::SpellView{
        .id = id,
        .name = info->name,
        .rank = info->rank,
        .icon = info->icon,
        .activeIcon = info->activeIcon,
        .cost = info->manaCost, // the base cost; ManaCostPercentage and the modifiers are not applied here yet
        .powerType = info->powerType,
        .castTime = static_cast<std::uint32_t>(std::max(info->castTime, 0)),
        .minRange = info->minRange,
        .maxRange = info->maxRange,
        .attributes = info->attributes[0],
        .passive = info->passive,
        .attack = info->attack,
        .autoShot = (info->attributes[0] & kAttr0Ranged) != 0 && (info->attributes[2] & kAttr2AutoRepeat) != 0,
        .tradeSkill = (info->attributes[0] & kAttr0TradeSkill) != 0,
        .channelNamed = (info->attributes[1] & kAttr1ChannelNamed) != 0,
        .reagents = std::ranges::any_of(std::views::iota(std::size_t{0}, info->reagents.size()),
                                        [info](std::size_t i) {
                                            return info->reagents[i] != 0 &&
                                                   static_cast<std::int32_t>(info->reagentCounts[i]) > 0;
                                        }),
        .companion = info->companion ? std::optional(companionType(*info)) : std::nullopt,
        .creature = info->miscValue[0],
        .activeIconId = info->activeIconId,
    };
}

const ui::SpellBook* HudWorld::spellBook() const { return &m_hud->spellBar().spellBook(*m_session); }
ui::ShapeshiftFormState HudWorld::shapeshiftFormState(std::size_t index) const {
    return m_hud->spellBar().formState(index);
}

std::uint32_t HudWorld::action(std::size_t slot) const {
    // PetInfo_UpdateActionBar 0x005D4AD0 -> FUN_005AB800 0x005AB800 writes twelve 0x10-type words at the
    // action table +0x78 when the pet bar (including a vehicle's) is up; the 2026-11-17 Stampy capture shows
    // ACTIONBAR_SLOT_CHANGED 121..132 and HasAction(121) 1 even though SMSG_ACTION_BUTTONS has those slots empty.
    if (slot >= net::kPetBarFirst && slot < net::kPetBarFirst + net::kSlotsPerBar && m_session->vehicleSeat()) {
        return net::petBarAction(slot - net::kPetBarFirst);
    }
    const auto& bar = m_session->spells().actionBar();
    return slot < bar.size() ? bar[slot] : 0;
}

std::uint32_t HudWorld::petActionWord(std::size_t index) const {
    const auto& pet = m_session->pet();
    return pet && index < pet->actions.size() && net::isPetSpellAction(pet->actions[index]) ? pet->actions[index] : 0;
}

ui::ActionState HudWorld::actionState(std::size_t slot) const {
    const std::uint32_t value = action(slot);
    if (value == 0) {
        return {};
    }
    if (net::isEquipmentSetAction(value)) {
        // orig: 0x005A9E20's set branch: usable while the manager is on and no use is pending (0x005AD6B0) and the
        // set is kept; then full control (g_hasFullControl, or the player flag 0x100000). Not done: the set's locked
        // items (0x005AD940, 0x005AE040: the item lock is not kept, T-0368) and the control test (always had).
        const std::uint32_t index = net::equipmentSetIndex(value);
        const bool kept = std::ranges::contains(m_session->equipmentSets(), index, &net::EquipmentSetRecord::index);
        ui::ActionState state;
        state.usable = m_equipmentManager && !m_session->equipmentSetUsePending() && kept;
        return state;
    }
    const SpellBar& bar = m_hud->spellBar();
    const SpellBar::SlotState& s = bar.slotState(slot);
    ui::ActionState state{
        .usable = !s.unusable || *s.unusable == net::cast_result::NoPower,
        .noMana = s.unusable && *s.unusable == net::cast_result::NoPower,
        .inRange = s.inRange,
        .count = s.itemCount.value_or(0),
    };
    if (net::actionType(value) == net::action_type::Spell) {
        const std::uint32_t spellId = net::actionId(value);
        const ui::SpellCooldown cd = spellCooldown(spellId);
        state.cooldownStart = cd.start;
        state.cooldownDuration = cd.duration;
        const SpellInfo* info = bar.book().find(spellId);
        state.attack = info != nullptr && info->attack;
        // orig: 0x005AA240: the spell we are casting, or the attack spell while the swing is on.
        const auto* casting = m_session->spells().castOf(m_session->playerGuid());
        state.current =
            (casting != nullptr && casting->spellId == spellId) || (state.attack && m_hud->attackTarget() != 0);
    } else if (net::actionType(value) == net::action_type::Item) {
        // An item's cooldown is its use spell's, matched with the item (GetActionCooldown -> 0x00807980).
        const std::uint32_t entry = net::actionId(value);
        if (const auto* stats = m_session->cachedItemStats(entry)) {
            const auto [start, duration] = m_hud->spellBar().cooldownWindow(*m_session, useSpell(*stats), entry);
            if (duration != 0) {
                state.cooldownStart = seconds(start);
                state.cooldownDuration = duration / 1000.0;
            }
        }
    }
    return state;
}

ui::SpellCooldown HudWorld::spellCooldown(std::uint32_t spellId) const {
    const auto [start, duration] = m_hud->spellBar().cooldownWindow(*m_session, spellId);
    if (duration == 0) {
        return {};
    }
    return {.start = seconds(start), .duration = duration / 1000.0, .enabled = true};
}

// orig: Script_GetPetActionCooldown @ 0x005D5280: the slot's spell on the pet list (index 1) through
// Spell_C_SpellCooldownLeft @ 0x00809000, reported in GetTime seconds with the list's "not on event" flag.
// The original gates on the kind only (0x005D5280's `uVar5 == 1 || uVar5 - 8 < 10`), not on a non-zero id: an
// empty spell slot (0x01000000) still reads as enabled even with no cooldown (T-0512 live parity).
ui::SpellCooldown HudWorld::petActionCooldown(std::size_t index) const {
    const auto& pet = m_session->pet();
    if (!pet || index >= pet->actions.size() || !net::petActionKindIsSpell(net::petActionKind(pet->actions[index]))) {
        return {.enabled = false};
    }
    const auto [start, duration, enabled] =
        m_hud->spellBar().petCooldownWindow(*m_session, net::petActionId(pet->actions[index]));
    if (duration == 0) { // no cooldown running: the original still reports the slot as enabled
        return {.enabled = true};
    }
    return {.start = seconds(start), .duration = duration / 1000.0, .enabled = enabled};
}

// orig: the tables at 0x00A1A8C0 (commands: WAIT, FOLLOW, ATTACK, DISMISS) and "PASSIVE" + 0x20 * id (modes).
std::optional<ui::PetActionView> HudWorld::petAction(std::size_t index) const {
    static constexpr auto kCommands = std::to_array<std::string_view>({"WAIT", "FOLLOW", "ATTACK", "DISMISS"});
    static constexpr auto kModes = std::to_array<std::string_view>({"PASSIVE", "DEFENSIVE", "AGGRESSIVE"});
    const auto& pet = m_session->pet();
    if (!pet || index >= pet->actions.size()) {
        return std::nullopt;
    }
    const auto action = pet->actions[index];
    const auto id = net::petActionId(action);
    ui::PetActionView result;
    switch (net::petActionKind(action)) {
    case 1:
    case 8:
    case 9:
    case 10:
    case 11:
    case 12:
    case 13:
    case 14:
    case 15:
    case 16:
    case 17: {
        if (id == 0) {
            return std::nullopt;
        }
        const auto* info = m_hud->spellBar().book().find(id);
        if (info == nullptr) {
            return std::nullopt;
        }
        result.name = info->name;
        result.subtext = info->rank;
        result.texture = info->icon;
        result.autoCastAllowed = net::petAutoCastAllowed(action);
        result.autoCastEnabled = net::petAutoCastEnabled(action);
        return result;
    }
    case net::pet_action::Reaction:
        if (id >= kModes.size()) {
            return std::nullopt;
        }
        result.name = "PET_MODE_" + std::string(kModes[id]);
        result.texture = "PET_" + std::string(kModes[id]) + "_TEXTURE";
        result.token = true;
        result.active = pet->reactState() == id;
        return result;
    case net::pet_action::Command:
        if (id >= kCommands.size()) {
            return std::nullopt;
        }
        result.name = "PET_ACTION_" + std::string(kCommands[id]);
        result.texture = "PET_" + std::string(kCommands[id]) + "_TEXTURE";
        result.token = true;
        result.attack = id == net::pet_action::kCommandAttack;
        if (result.attack) {
            const auto* petObject = m_session->objects().find(pet->pet);
            result.active = petObject != nullptr && petObject->u64(net::uf::UNIT_FIELD_TARGET) != 0;
        } else {
            result.active = pet->commandState() == id;
        }
        return result;
    default: return std::nullopt;
    }
}

// orig: FUN_005D3E80: the pet's CHARMEDBY/SUMMONEDBY must be us, and the possession check must pass.
bool HudWorld::petActionsUsable() const {
    const auto& pet = m_session->pet();
    if (!pet || pet->pet == 0) {
        return false;
    }
    const auto* petObject = m_session->objects().find(pet->pet);
    if (petObject == nullptr) {
        return false;
    }
    std::uint64_t owner = petObject->u64(net::uf::UNIT_FIELD_CHARMEDBY);
    if (owner == 0) {
        owner = petObject->u64(net::uf::UNIT_FIELD_SUMMONEDBY);
    }
    return owner == m_session->playerGuid();
}

// orig: FUN_005D3FD0: commands and empty slots answer with the pet's usability, spells also need Spell_C_CanCast.
// The spell branch is chosen by the kind alone (0x005D3FD0's `(bVar2 != 1) && (bVar2 < 8 || 0x11 < bVar2)`), so an
// empty spell slot (0x01000000) looks up spell 0, finds nothing, and is not usable (T-0512 live parity).
bool HudWorld::petActionSlotUsable(std::size_t index) const {
    const auto& pet = m_session->pet();
    if (!pet || !petActionsUsable()) {
        return false;
    }
    if (index >= pet->actions.size()) {
        return false;
    }
    const auto action = pet->actions[index];
    if (!net::petActionKindIsSpell(net::petActionKind(action))) {
        return true;
    }
    const auto* info = m_hud->spellBar().book().find(net::petActionId(action));
    const auto* petObject = m_session->objects().find(pet->pet);
    if (info == nullptr || petObject == nullptr) {
        return false;
    }
    const auto caster = unitState(*petObject);
    return !checkUsable(*info, caster, nullptr) && !checkCast(*info, caster);
}

// orig: Script_PetHasActionBar @ 0x005D3720: PetInfo has a pet and the possession bit is clear.
bool HudWorld::petHasActionBar() const {
    const auto& pet = m_session->pet();
    return pet.has_value() && pet->pet != 0;
}

int HudWorld::actionPage() const { return m_hud->spellBar().page(); }
int HudWorld::bonusBarOffset() const { return m_hud->spellBar().bonusOffset(); }
// orig: 0x005EFA40 (+0xA30 Swimming) and 0x005EFAA0 (the mover +0x44 Flying): both read our local mover.
std::uint32_t HudWorld::movementFlags() const { return m_session->moverFlags(); }
std::uint32_t HudWorld::autoRepeatSpell() const { return m_session->autoRepeat(); }
std::uint32_t HudWorld::autoRangedPending() const { return m_session->autoRangedPending(); }

std::span<const net::EquipmentSetRecord> HudWorld::equipmentSets() const { return m_session->equipmentSets(); }
bool HudWorld::equipmentSetsReceived() const { return m_session->equipmentSetsReceived(); }
bool HudWorld::equipmentSetUsePending() const { return m_session->equipmentSetUsePending(); }

namespace {
ui::EquipmentSetSave toUi(client::Session::EquipmentSetSave save) {
    switch (save) {
    case client::Session::EquipmentSetSave::Sent: return ui::EquipmentSetSave::Sent;
    case client::Session::EquipmentSetSave::Held: return ui::EquipmentSetSave::Held;
    case client::Session::EquipmentSetSave::Refused: break;
    }
    return ui::EquipmentSetSave::Refused;
}
} // namespace

ui::EquipmentSetSave HudWorld::saveEquipmentSet(std::string_view name, std::string_view icon,
                                                const std::array<std::uint64_t, net::kEquipmentSetSlots>& items) {
    return toUi(m_session->saveEquipmentSet(name, icon, items));
}
std::optional<ui::EquipmentSetSave>
HudWorld::renameEquipmentSet(std::string_view oldName, std::string_view newName,
                             const std::array<std::uint64_t, net::kEquipmentSetSlots>& items) {
    const auto save = m_session->renameEquipmentSet(oldName, newName, items);
    return save ? std::optional(toUi(*save)) : std::nullopt;
}
bool HudWorld::deleteEquipmentSet(std::string_view name) { return m_session->deleteEquipmentSet(name); }
void HudWorld::useEquipmentSet(std::uint32_t index,
                               const std::array<net::EquipmentSetUseSlot, net::kEquipmentSetSlots>& slots) {
    m_session->useEquipmentSet(index, slots);
}
std::span<const std::uint32_t> HudWorld::companions(ui::CompanionType type) const { return m_companions.list(type); }

std::vector<ui::CompanionEvent> HudWorld::takeCompanionEvents() {
    m_companions.update(m_hud->spellBar().book(), *m_session);
    return m_companions.takeEvents();
}

// orig: Spell_C_IsSpellOn 0x00802CB0 for the player: the companion's ways, and a toggled spell's positive aura.
bool HudWorld::spellOn(std::uint32_t spellId) const {
    const Spellbook& book = m_hud->spellBar().book();
    const SpellInfo* info = book.find(spellId);
    if (info == nullptr) {
        return false;
    }
    if (companionOn(*info, book, *m_session)) {
        return true;
    }
    const auto* auras = m_session->spells().aurasOf(m_session->playerGuid());
    return auras != nullptr &&
           app::spellOn(*info, std::views::values(*auras) | std::views::transform(&client::Aura::slot));
}

namespace {

// The Vehicle/VehicleSeat.dbc facts the vehicle Lua functions read (orig: Script_GetUnitVehicleSeatRecord
// 0x00613600 and FUN_00757470 0x00757470). The kit's passenger words at +0x18..+0x34 are the DBC's seat-id
// columns: UnitVehicleSeatCount counts those that are nonzero (they are seat ids, not occupancy flags).
struct VehicleKit {
    std::uint32_t flags = 0;
    std::array<std::uint32_t, ui::GameWorld::VehicleSeatState::kMaxSeats> ids{};
    std::array<std::uint32_t, ui::GameWorld::VehicleSeatState::kMaxSeats> seatFlags{};
    std::array<std::uint32_t, ui::GameWorld::VehicleSeatState::kMaxSeats> seatFlags2{};
    std::array<std::uint8_t, ui::GameWorld::VehicleSeatState::kMaxSeats> skins{};
    std::uint8_t count = 0;
};

[[nodiscard]] VehicleKit vehicleKit(const db::Database* db, std::uint32_t vehicleId) {
    VehicleKit out;
    if (db == nullptr || vehicleId == 0) {
        return out;
    }
    const auto vehicles = db->table<db::schema::Vehicle>();
    const auto seats = db->table<db::schema::VehicleSeat>();
    if (!vehicles || !seats) {
        return out;
    }
    const auto vehicle = vehicles->get().find(vehicleId);
    if (!vehicle) {
        return out;
    }
    out.flags = vehicle->getUInt32(db::schema::Vehicle::kFlags);
    for (std::size_t i = 0; i < out.ids.size(); ++i) {
        const auto seatId = vehicle->getUInt32(db::schema::Vehicle::kSeatId + (4U * static_cast<std::uint32_t>(i)));
        if (seatId == 0) {
            continue;
        }
        const auto record = seats->get().find(seatId);
        if (!record) {
            continue;
        }
        out.ids[i] = seatId;
        out.seatFlags[i] = record->getUInt32(db::schema::VehicleSeat::kFlags);
        out.seatFlags2[i] = record->getUInt32(db::schema::VehicleSeat::kEjectable);
        out.skins[i] = static_cast<std::uint8_t>(record->getUInt32(db::schema::VehicleSeat::kSkin));
        ++out.count;
    }
    return out;
}

// FUN_005D62A0's second choice: an Effect[0..2] of 28 (APPLY_AURA) with a SpellMechanic whose +4 is 3.
[[nodiscard]] bool hasPossessMechanic(const db::DbcStore<db::schema::SpellMechanic>& mechanics,
                                      const db::RecordView& spell) {
    for (std::uint32_t i = 0; i < 3; ++i) {
        if (spell.getUInt32(db::schema::Spell::kEffect0 + (4U * i)) != 28) {
            continue;
        }
        const auto id = spell.getUInt32(db::schema::Spell::kEffectMechanic0 + (4U * i));
        const auto mechanic = mechanics.find(id);
        if (mechanic && mechanic->getUInt32(db::schema::SpellMechanic::kState) == 3) {
            return true;
        }
    }
    return false;
}

struct PossessSpell {
    bool found = false;
    bool ride = false; // apply aura 0xEC: this is the vehicle ride, which hides the possess bar
};

} // namespace

std::uint64_t HudWorld::activeMover() const { return m_session->activeMover(); }

void HudWorld::exitVehicle(std::uint32_t seatFlags) { m_session->exitVehicle(seatFlags); }

// orig: 0x00613600 - the unit's vehicle (vtable +0x40), its kit's seat by the unit's seat byte (+0x7D2), the
// VehicleSeat.dbc record. Script_UnitVehicleSeatCount/Info are also called with the "vehicle" token, so both our
// player and its vehicle answer from the same known seat. "seated" is true as soon as the seat is ours (the
// client's passenger state 3 arrives with the enter animation).
std::optional<ui::GameWorld::VehicleSeatState> HudWorld::vehicleSeat(std::uint64_t unit) const {
    const auto& seat = m_session->vehicleSeat();
    if (!seat || (unit != m_session->playerGuid() && unit != seat->vehicle)) {
        return std::nullopt;
    }
    const auto vehicleId = m_session->vehicleIdOf(seat->vehicle);
    const auto kit = vehicleKit(m_db, vehicleId);
    const auto index = seat->seat < kit.ids.size() ? seat->seat : 0U;
    VehicleSeatState state{
        .vehicle = seat->vehicle,
        .vehicleId = vehicleId,
        .vehicleFlags = kit.flags,
        .seatId = kit.ids[index],
        .seatFlags = kit.seatFlags[index],
        .seatFlags2 = kit.seatFlags2[index],
        .skin = kit.skins[index],
        .seatIndex = static_cast<std::uint8_t>(index),
        .seatCount = kit.count,
        .kitSeatFlags = kit.seatFlags,
        .kitSeatFlags2 = kit.seatFlags2,
        .name = std::string(playerName(m_session->playerGuid())),
        .seated = true,
        .controlling = m_session->controls(seat->vehicle),
    };
    return state;
}

// Script_IsPossessBarVisible 0x005A8820 over the possess spell FUN_005D62A0 0x005D62A0 picks: the first player
// aura (skipping negative ones) whose Spell.dbc EffectApplyAuraName[0..2] is 2, 0x80, 6 or 0xEC while driving, or
// whose Effect[0..2] is 28 with a SpellMechanic whose +4 is 3. The bar is hidden when that spell has 0xEC - the
// vehicle ride's aura shows the vehicle bar (bonus bar 5) in its place.
bool HudWorld::possessBarVisible() const {
    if (m_db == nullptr) {
        return false;
    }
    const auto* auras = m_session->spells().aurasOf(m_session->playerGuid());
    const auto spells = m_db->table<db::schema::Spell>();
    if (auras == nullptr || !spells) {
        return false;
    }
    const auto mechanics = m_db->table<db::schema::SpellMechanic>();
    const auto mover = m_session->activeMover();
    const bool driving = mover != 0 && mover != m_session->playerGuid();
    for (const auto& [slot, aura] : *auras) {
        (void)slot;
        if (aura.slot.spellId == 0 || (aura.slot.flags & net::aura_flag::Negative) != 0) {
            continue;
        }
        const auto spell = spells->get().find(aura.slot.spellId);
        if (!spell) {
            continue;
        }
        PossessSpell match;
        for (std::uint32_t i = 0; i < 3; ++i) {
            const auto apply = spell->getUInt32(db::schema::Spell::kEffectApplyAuraName0 + (4U * i));
            if (apply == 2 || apply == 0x80 || apply == 6) {
                match.found = true;
            } else if (apply == 0xEC && driving) {
                match.found = true;
                match.ride = true;
            }
        }
        if (!match.found && mechanics && hasPossessMechanic(mechanics->get(), *spell)) {
            match.found = true;
        }
        if (match.found) {
            return !match.ride;
        }
    }
    return false;
}

// The session's raw transitions, in packet order, become the client's events. FUN_00749FB0 0x00749FB0 signals
// the four state changes and FUN_0074AD70 0x0074AD70 also signals VEHICLE_PASSENGERS_CHANGED; FUN_00747F40
// 0x00747F40 signals VEHICLE_UPDATE. The 2026-11-17 capture put the latter two around the bonus-bar signal, so
// each event says which side of ActionWatch's UPDATE_BONUS_ACTIONBAR the app fires it on. The seat is snapshotted
// at the transition: EXITED arrives after the session has cleared m_seat.
std::vector<ui::GameWorld::VehicleEvent> HudWorld::takeVehicleEvents() {
    std::vector<VehicleEvent> events;
    for (const auto& t : m_session->takeVehicleTransitions()) {
        const auto kit = vehicleKit(m_db, m_session->vehicleIdOf(t.vehicle));
        const auto index = t.seat < kit.ids.size() ? t.seat : 0U;
        const VehicleSeatState seat{
            .vehicle = t.vehicle,
            .vehicleFlags = kit.flags,
            .seatId = kit.ids[index],
            .seatFlags = kit.seatFlags[index],
            .seatFlags2 = kit.seatFlags2[index],
            .skin = kit.skins[index],
            .seatIndex = static_cast<std::uint8_t>(index),
            .seatCount = kit.count,
            .kitSeatFlags = kit.seatFlags,
            .kitSeatFlags2 = kit.seatFlags2,
            .name = {},
            .seated = true,
        };
        using Transition = client::Session::VehicleTransition;
        using Phase = VehicleEvent::Phase;
        switch (t.kind) {
        case Transition::Entering:
            events.push_back({
                .kind = VehicleEvent::Kind::Entering,
                .phase = Phase::BeforeActions,
                .args = vehicleEventArgs(VehicleEvent::Kind::Entering, seat),
            });
            break;
        case Transition::Entered:
            events.push_back({
                .kind = VehicleEvent::Kind::PassengersChanged,
                .phase = Phase::BeforeActions,
                .args = {},
            });
            events.push_back({
                .kind = VehicleEvent::Kind::VehicleUpdate,
                .phase = Phase::AfterActions,
                .args = {},
            });
            events.push_back({
                .kind = VehicleEvent::Kind::Entered,
                .phase = Phase::AfterActions,
                .args = vehicleEventArgs(VehicleEvent::Kind::Entered, seat),
            });
            break;
        case Transition::Exiting:
            events.push_back({
                .kind = VehicleEvent::Kind::Exiting,
                .phase = Phase::BeforeActions,
                .args = vehicleEventArgs(VehicleEvent::Kind::Exiting, seat),
            });
            break;
        case Transition::Exited:
            events.push_back({
                .kind = VehicleEvent::Kind::Exited,
                .phase = Phase::BeforeActions,
                .args = vehicleEventArgs(VehicleEvent::Kind::Exited, seat),
            });
            break;
        }
    }
    return events;
}

// orig: 0x00802F80 and 0x0053DE60 -> 0x00726CE0, in SpellBar so the action bar's toggled spells use the same path.
void HudWorld::turnSpellOff(std::uint32_t spellId, int slot, bool tainted) {
    m_hud->spellBar().turnSpellOff(*m_session, spellId, slot, tainted);
}

void HudWorld::cancelShapeshiftForm(bool tainted) { m_hud->spellBar().cancelShapeshiftForm(*m_session, tainted); }

std::vector<ui::EquipmentSwapResult> HudWorld::takeEquipmentSwapResults() {
    std::vector<ui::EquipmentSwapResult> out;
    for (auto& r : m_session->takeEquipmentSwapResults()) {
        out.push_back({.result = r.result, .name = std::move(r.name)});
    }
    return out;
}

// orig: the list 0x00BEAE20 (0x00566240): each set sorted by name, ignoring case (qsort with 0x00564A80, 0x0076E780).
std::optional<ui::MacroView> HudWorld::macro(std::uint32_t id) const {
    constexpr std::size_t kPerSet = 36;
    const auto& sets = m_session->macros();
    for (std::size_t s = 0; s < sets.size(); ++s) {
        const auto it = std::ranges::find(sets[s], id, &client::Macro::id);
        if (it == sets[s].end()) {
            continue;
        }
        const auto before = std::ranges::count_if(
            sets[s], [&](const client::Macro& m) { return std::is_lt(core::icompare(m.name, it->name)); });
        return ui::MacroView{
            .name = it->name,
            .icon = it->icon,
            .index = (s * kPerSet) + static_cast<std::size_t>(before),
            .body = it->body,
        };
    }
    return std::nullopt;
}
void HudWorld::setActionPage(int page) { m_hud->spellBar().setPage(page); }
void HudWorld::useAction(std::size_t slot) { m_hud->spellBar().pressAction(slot); }
void HudWorld::castSpell(std::uint32_t spellId) { m_hud->castSpellNow(*m_session, spellId); }
bool HudWorld::stopCasting() { return SpellBar::cancel(*m_session); }
bool HudWorld::stopTargeting() { return m_hud->spellBar().stopTargeting(); }
// orig: 0x006125A0: +0x9C0 > 0 (the mount display) and not +0xA30 0x10000000 (a dismount a vehicle holds back, not
// modelled).
bool HudWorld::mounted() const {
    const auto* self = m_session->objects().find(m_session->playerGuid());
    return self != nullptr && static_cast<std::int32_t>(m_session->mountDisplay(*self)) > 0;
}

// orig: 0x0051D170: the player unless its vtable +0x128 says no (not identified), then 0x007412E0: not on a taxi
// (UNIT_FLAG 0x100000), CMSG_CANCEL_MOUNT_AURA and the mount off at once.
void HudWorld::dismount() {
    const auto* self = m_session->objects().find(m_session->playerGuid());
    if (self == nullptr || (self->u32(net::uf::UNIT_FIELD_FLAGS) & net::unit_flag::TaxiFlight) != 0) {
        return;
    }
    m_session->cancelMountAura();
}

std::uint32_t HudWorld::enchantTimeLeft(std::uint64_t item, std::uint32_t slot) const {
    return m_session->enchantTimeLeft(item, slot);
}
bool HudWorld::spellTargeting() const { return m_hud->spellBar().targeting(); }
bool HudWorld::spellCanTargetItem() const { return m_hud->spellBar().targetingItem(); }
void HudWorld::spellTargetItem(std::uint64_t item) { m_hud->spellBar().pressItemTarget(item, ItemClick::Click); }
void HudWorld::replaceEnchant() {
    if (const auto item = m_hud->spellBar().enchantItem(); item != 0) {
        m_hud->spellBar().pressItemTarget(item, ItemClick::Replace);
    }
}
void HudWorld::confirmItemTarget() {
    if (const auto item = m_hud->spellBar().enchantItem(); item != 0) {
        m_hud->spellBar().pressItemTarget(item, ItemClick::Confirmed);
    }
}
void HudWorld::castSpellEnchant() { m_hud->spellBar().pressSpellEnchant(); }
std::optional<ui::GameWorld::ItemPrompt> HudWorld::takeItemPrompt() {
    auto r = m_hud->spellBar().takeItemPrompt();
    return r ? std::optional(ItemPrompt{.event = std::move(r->event), .args = std::move(r->args)}) : std::nullopt;
}
bool HudWorld::clearTarget() { return m_hud->clearTarget(*m_session); }
void HudWorld::setTarget(std::uint64_t guid) { m_hud->setTarget(*m_session, guid); }
void HudWorld::targetNearest(int mode, bool reverse) { m_hud->tab(*m_session, reverse, mode); }
void HudWorld::targetLastTarget() { m_hud->targetLastTarget(*m_session); }
void HudWorld::targetLastEnemy() { m_hud->targetLastEnemy(*m_session); }
void HudWorld::targetLastFriend() { m_hud->targetLastFriend(*m_session); }
void HudWorld::clearTargetGuid(std::uint64_t guid) { (void)m_hud->clearTarget(*m_session, guid); }
void HudWorld::followUnit(std::string_view text, std::optional<std::uint64_t> token) {
    m_hud->follow(*m_session, text, token);
}
std::vector<ui::FollowEvent> HudWorld::takeFollowEvents() { return m_hud->takeFollowEvents(); }
void HudWorld::requestStandState(std::uint8_t state) { m_session->requestStandState(state); }
void HudWorld::playEmoteChain(std::uint64_t unit, std::span<const net::QuestEmote> pairs) {
    m_session->askEmoteChain(unit, {pairs.begin(), pairs.end()});
}

void HudWorld::toggleSheath() { m_session->askSelfSheath(client::SelfSheath::Toggle); }
void HudWorld::setAction(std::size_t slot, std::uint32_t value) {
    if (slot < net::kActionButtons) {
        m_session->setActionButton(static_cast<std::uint8_t>(slot), value);
    }
}

HudWorld::~HudWorld() {
    m_session->setSpellShowLookup({});
    m_session->setUnitReactionLookup({});
    m_session->setSkillCategoryLookup({});
    m_session->setReputationBaseLookup({});
}

std::optional<ui::UnitCastView> HudWorld::cast(std::uint64_t caster) const {
    const auto* c = m_session->spells().castOf(caster);
    if (c == nullptr) {
        return std::nullopt;
    }
    return ui::UnitCastView{
        .spellId = c->spellId,
        .start = seconds(c->start),
        .end = seconds(c->start + c->duration),
        .castId = c->castCount,
    };
}

// orig: 0x00612090 answers only while the clock is before the channel's end.
std::optional<ui::UnitCastView> HudWorld::channel(std::uint64_t caster) const {
    const auto* c = m_session->spells().channelOf(caster);
    if (c == nullptr || !c->running(m_session->now())) {
        return std::nullopt;
    }
    return ui::UnitCastView{.spellId = c->spellId, .start = seconds(c->start), .end = seconds(c->end), .castId = 0};
}

// The cast lifecycle's combat-log entries (T-0523): SMSG_SPELL_START posts SPELL_CAST_START for a spell with a cast
// time (0x00806700 -> 0x00751920), SMSG_SPELL_GO SPELL_CAST_SUCCESS for one without (0x0080E1B0 -> 0x007519E0), both
// only without cast flag 0x1 (pending) and for a caster we have, and not for a spell the log hides (0x0074D3F0); the
// GO also not for an OPEN_LOCK spell (effect 33, 0x0074D3D0). Our refused casts post SPELL_CAST_FAILED with the
// refusal's text (Spell_C_CancelCast -> 0x00751AD0: only Attributes 0x180 clear and a named spell). Not done: the GO's
// other condition, bit 0x80000000 of a value not identified (0x0080EC5F), which also lets a pending cast post.
std::vector<ui::CombatLogEntry> HudWorld::takeCastLogEntries() {
    constexpr std::uint32_t kEffectOpenLock = 33;
    std::vector<ui::CombatLogEntry> out;
    const Spellbook& book = m_hud->spellBar().book();
    for (const auto& e : m_session->spellEvents()) {
        using K = client::SpellEvent::Kind;
        if ((e.kind != K::Start && e.kind != K::Go) || (e.castFlags & net::cast_flag::Pending) != 0) {
            continue;
        }
        const SpellInfo* info = book.find(e.spellId);
        if (info == nullptr || hiddenFromCombatLog(*info) || m_session->objects().find(e.caster) == nullptr) {
            continue;
        }
        if (e.kind == K::Start && hasCastTime(*info)) {
            out.push_back(
                spellCastEntry(*this, ui::kSpellCastStart, *info, e.caster, 0, std::nullopt, combatLogTime(e.at)));
        } else if (e.kind == K::Go && !hasCastTime(*info) && !std::ranges::contains(info->effect, kEffectOpenLock)) {
            out.push_back(spellCastEntry(*this, ui::kSpellCastSuccess, *info, e.caster, e.target, std::nullopt,
                                         combatLogTime(e.at)));
        }
    }
    for (const auto& failure : m_hud->spellBar().takeCastFailures()) {
        const SpellInfo* info = book.find(failure.spellId);
        if (info == nullptr || (info->attributes[0] & kAttr0Hidden) != 0 || info->name.empty() ||
            failure.text.empty()) {
            continue;
        }
        out.push_back(spellCastEntry(*this, ui::kSpellCastFailed, *info, m_session->playerGuid(), 0, failure.text,
                                     combatLogTime(m_session->now())));
    }
    return out;
}

std::span<const ui::CastEvent> HudWorld::castEvents() const {
    m_castEvents.clear();
    for (const auto& e : m_session->spellEvents()) {
        using K = client::SpellEvent::Kind;
        ui::CastEvent::Kind kind = ui::CastEvent::Kind::Ended;
        switch (e.kind) {
        case K::Start: kind = ui::CastEvent::Kind::Start; break;
        case K::Go: kind = ui::CastEvent::Kind::Go; break;
        case K::Failed:
        case K::Interrupted: break;
        case K::ChannelStart: kind = ui::CastEvent::Kind::ChannelStart; break;
        case K::ChannelUpdate: kind = ui::CastEvent::Kind::ChannelUpdate; break;
        case K::ChannelStop: kind = ui::CastEvent::Kind::ChannelStop; break;
        case K::Delayed: kind = ui::CastEvent::Kind::Delayed; break;
        }
        m_castEvents.push_back({
            .kind = kind,
            .caster = e.caster,
            .spellId = e.spellId,
            .castId = e.castCount,
            .result = e.result,
            .endedCast = e.endedCast,
            .castTime = e.castTime,
        });
    }
    return m_castEvents;
}

// --- chat (T-0329) -------------------------------------------------------------------------------------------

// UnitAura's answer (orig: 0x006147C0, the branch for a unit that is in the world). Not done: the other branch, a
// group member out of sight, answered from SMSG_PARTY_MEMBER_STATS (0x00513C30/0x00513CB0) - there is no group yet.
// orig: 0x00566AC0's walk over the unit's aura slots (CGUnit_C_AuraSpellAt, the slot flags through 0x00565510).
bool HudWorld::hasAuraSpell(std::uint64_t unit, std::uint32_t spellId) const {
    const auto* slots = m_session->spells().aurasOf(unit);
    return slots != nullptr &&
           std::ranges::any_of(*slots, [&](const auto& entry) { return entry.second.slot.spellId == spellId; });
}

bool HudWorld::hasCancelableAura(std::uint64_t unit, std::uint32_t spellId) const {
    const auto* slots = m_session->spells().aurasOf(unit);
    return slots != nullptr && std::ranges::any_of(*slots, [&](const auto& entry) {
               return entry.second.slot.spellId == spellId && (entry.second.slot.flags & net::aura_flag::Positive) != 0;
           });
}

// orig: 0x007246A0 walks the player's aura slots (once its aura-type set has 291) and reads each aura's Spell.dbc
// record's three effects.
float HudWorld::questXpRate() const {
    constexpr std::uint32_t kModXpQuestPct = 291;
    float rate = 1.0f;
    const auto* slots = m_session->spells().aurasOf(player());
    if (slots == nullptr || m_db == nullptr) {
        return rate;
    }
    const auto spells = m_db->table<db::schema::Spell>();
    if (!spells) {
        return rate;
    }
    for (const auto& entry : *slots) {
        const auto row = spells->get().find(entry.second.slot.spellId);
        for (std::size_t e = 0; row && e < 3; ++e) {
            if (row->getUInt32(db::schema::Spell::kEffectApplyAuraName0 + (e * 4)) == kModXpQuestPct) {
                rate += static_cast<float>(row->getInt32(db::schema::Spell::kEffectBasePoints0 + (e * 4)) + 1) * 0.01f;
            }
        }
    }
    return rate;
}

// The known spells' dispels, summons and steal mask (0x0072C9B0's lists) follow SMSG_INITIAL_SPELLS and the later
// learn/remove packets, so rebuild them once a frame from the generation the session bumps on those packets.
// A query only reads the result (T-0536).
void HudWorld::syncAuraLists() {
    const auto& spells = m_session->spells();
    const std::uint64_t generation = spells.knownGeneration();
    if (m_auraListsBuilt && m_auraListsGeneration == generation) {
        return;
    }
    m_auraListsGeneration = generation;
    const Spellbook& book = m_hud->spellBar().book();
    m_auraLists = playerAuraLists(spells.known(), [&book](std::uint32_t id) { return book.find(id); }, m_db);
    m_auraListsBuilt = true;
}

std::optional<ui::AuraView> HudWorld::aura(const object::Object& unit, const ui::AuraQuery& query) const {
    const auto& spells = m_session->spells();
    const auto* slots = spells.aurasOf(unit.guid());
    auto* order = spells.auraOrder(unit.guid());
    if (slots == nullptr || order == nullptr) {
        return std::nullopt;
    }
    const Spellbook& book = m_hud->spellBar().book();
    const auto spell = [&](std::uint32_t id) { return book.find(id); };
    const auto known = [&](std::uint32_t id) { return spells.knows(id); };
    const auto& pet = m_session->pet();
    const AuraContext ctx{
        .spell = spell,
        .known = known,
        .petSpells = pet ? std::span<const std::uint32_t>(pet->spells) : std::span<const std::uint32_t>{},
        .objects = &objects(),
        .player = player(),
        .pet = pet ? pet->pet : 0,
        .lists = &m_auraLists,
    };
    const auto* self = objects().find(player());
    // A unit with an aura of type 295 shows its auras to friends only (orig: bit 295 of the aura-type set
    // CGUnit_C+0xF20, which 0x00727E70 fills from the applied effects; no 3.3.5a spell has the type). The client's
    // IsFriendlyTo also takes a creature flag (0x04000000) for friendly; we go by the reaction alone.
    constexpr std::uint32_t kAuraHideFromOthers = 295;
    const bool hides = std::ranges::any_of(*slots, [&](const auto& entry) {
        const SpellInfo* info = book.find(entry.second.slot.spellId);
        for (std::size_t e = 0; info != nullptr && e < info->auraName.size(); ++e) {
            if ((entry.second.slot.flags & (1u << e)) != 0 && info->auraName[e] == kAuraHideFromOthers) {
                return true;
            }
        }
        return false;
    });
    if (hides && self != nullptr && reaction(unit, *self) < 4) {
        return std::nullopt;
    }
    const client::Aura* found = findAura(*order, *slots, query, ctx);
    const SpellInfo* info = found != nullptr ? book.find(found->slot.spellId) : nullptr;
    if (info == nullptr) {
        return std::nullopt;
    }
    ui::AuraView view;
    view.spellId = info->id;
    view.slot = found->slot.slot;
    view.cancelable = (found->slot.flags & net::aura_flag::Positive) != 0;
    view.name = info->name;
    view.rank = info->rank;
    view.icon = info->icon;
    view.count = found->slot.stack;
    view.caster = found->slot.caster;
    view.stealable = self != nullptr && canAttack(*self, unit) && auraStealable(ctx, *found);
    view.consolidate = (info->attributes[7] & kAttr7Consolidate) != 0;
    // The debuff type: SpellDispelType's internal name for the types an immunity can cover (Magic, Curse,
    // Disease, Poison; Enrage is one too and has no name: the empty string).
    using D = db::schema::SpellDispelType;
    if (const auto types = m_db != nullptr && info->dispel != 0 ? m_db->table<D>() : std::unexpected(std::string{})) {
        if (const auto row = types->get().find(info->dispel); row && row->getUInt32(D::kImmunityPossible) != 0) {
            view.debuffType = std::string(row->getString(D::kInternalName));
        }
    }
    // The slot keeps the full duration and the clock it ends at (the receipt's plus what was left; 1 for a sum of
    // 0, orig 0x00716510); an aura without a duration answers 0, 0.
    if (static_cast<std::int32_t>(found->slot.duration) > 0) {
        const std::uint32_t ends = found->at + found->slot.remaining;
        view.duration = found->slot.duration / 1000.0;
        view.expiration = seconds(ends != 0 ? ends : 1);
    }
    return view;
}

std::optional<std::uint16_t> HudWorld::partyMemberStatus(std::uint64_t guid) const {
    const net::PartyMemberStats* stats = m_session->partyMemberStats(guid);
    return stats != nullptr ? std::optional(stats->status) : std::nullopt;
}

std::optional<ui::AuraView> HudWorld::partyAura(std::uint64_t guid, const ui::AuraQuery& query) const {
    // 0x006147C0's group-member branch: a unit we cannot see (or one with UNIT_FIELD_FLAGS 0x10000) answers
    // from the member's stats record instead of its aura slots.
    const net::PartyMemberStats* stats = m_session->partyMemberStats(guid);
    if (stats == nullptr) {
        return std::nullopt;
    }
    const auto& spells = m_session->spells();
    const Spellbook& book = m_hud->spellBar().book();
    const auto spell = [&](std::uint32_t id) { return book.find(id); };
    const auto known = [&](std::uint32_t id) { return spells.knows(id); };
    const auto& pet = m_session->pet();
    const AuraContext ctx{
        .spell = spell,
        .known = known,
        .petSpells = pet ? std::span<const std::uint32_t>(pet->spells) : std::span<const std::uint32_t>{},
        .objects = &objects(),
        .player = player(),
        .pet = pet ? pet->pet : 0,
        .lists = &m_auraLists,
    };
    const int index = findPartyAura(stats->auraSpells, stats->auraFlags, query, ctx);
    if (index < 0) {
        return std::nullopt;
    }
    const std::uint32_t spellId = stats->auraSpells[static_cast<std::size_t>(index)];
    const std::uint8_t flags = stats->auraFlags[static_cast<std::size_t>(index)];
    const SpellInfo* info = book.find(spellId);
    if (info == nullptr) {
        return std::nullopt;
    }
    client::Aura aura;
    aura.slot = {.slot = static_cast<std::uint8_t>(index), .spellId = spellId, .flags = flags};
    ui::AuraView view;
    view.spellId = info->id;
    view.slot = aura.slot.slot;
    view.cancelable = (flags & net::aura_flag::Positive) != 0;
    view.name = info->name;
    view.rank = info->rank;
    view.icon = info->icon;
    // The member record has no stack, duration, end clock or caster: the client answers 1, 0, 0, nil.
    view.count = 1;
    view.stealable = auraStealable(ctx, aura);
    view.consolidate = (info->attributes[7] & kAttr7Consolidate) != 0;
    return view;
}

std::span<const std::uint64_t> HudWorld::auraUpdates() const { return m_session->auraUpdates(); }

std::vector<ui::ItemPushEffects> HudWorld::takeItemPushEffects() {
    resolveItemPushes();
    return std::exchange(m_itemPushEffects, {});
}
bool HudWorld::takeItemPushBagRefresh() { return std::exchange(m_itemPushBagRefresh, false); }
bool HudWorld::triggerTutorial(std::uint8_t index, bool showTutorials) {
    return m_session->triggerTutorial(index, showTutorials);
}
void HudWorld::confirmTutorial(std::uint8_t index) { m_session->confirmTutorial(index); }
bool HudWorld::tutorialSet(std::uint8_t index) const {
    const auto& flags = m_session->loginState().tutorialFlags;
    return (flags[index / 32] & (1U << (index % 32))) != 0;
}

std::vector<ui::EnchantmentLogView> HudWorld::takeEnchantmentLogs() {
    std::vector<ui::EnchantmentLogView> out;
    for (const auto& event : m_session->takeEnchantmentLogs()) {
        out.push_back({
            .target = event.log.target,
            .caster = event.log.caster,
            .itemEntry = event.log.itemEntry,
            .enchantSpell = event.log.enchantSpell,
            .at = event.at,
        });
    }
    return out;
}

std::vector<ui::ChatLineView> HudWorld::takeChatLines() {
    std::vector<ui::ChatLineView> out = std::exchange(m_postedLines, {});
    for (auto& line : m_session->takeChatLines()) {
        using O = client::Session::ChatLine::Origin;
        using V = ui::ChatLineView::Origin;
        V origin = V::Chat;
        switch (line.origin) {
        case O::Chat: origin = V::Chat; break;
        case O::Motd: origin = V::Motd; break;
        case O::Notification: origin = V::Notification; break;
        case O::ChatError: origin = V::ChatError; break;
        case O::ChannelNotice: origin = V::ChannelNotice; break;
        case O::HudOnly: continue;
        }
        std::optional<ui::ChatChannelView> channel;
        if (line.channel) {
            channel = ui::ChatChannelView{
                .number = line.channel->number,
                .name = line.channel->name,
                .zoneId = line.channel->zoneId,
                .instance = line.channel->instance,
                .active = line.channel->active,
            };
        }
        out.push_back({
            .origin = origin,
            .type = static_cast<std::uint8_t>(line.type),
            .language = line.language,
            .sender = line.sender,
            .receiver = line.receiver,
            .senderName = std::move(line.senderName),
            .receiverName = std::move(line.receiverName),
            .channelName = std::move(line.channelName),
            .text = std::move(line.text),
            .chatTag = line.chatTag,
            .achievementId = line.achievementId,
            .notice = std::move(line.notice),
            .noticeArg = std::move(line.noticeArg),
            .noticeArgs = {},
            .errorInChat = line.errorInChat,
            .infoMessage = line.infoMessage,
            .channel = std::move(channel),
        });
    }
    // SMSG_TEXT_EMOTE: the server sends ids and a name; the client fills EmotesTextData.dbc's format
    // string with them (0x00503660) and fires CHAT_MSG_TEXT_EMOTE with the same 13 chat arguments.
    for (const auto& emote : m_session->takeTextEmotes()) {
        if (m_db == nullptr) {
            continue;
        }
        const auto line = ui::textEmoteLine(*m_db, *this, emote.sender, emote.emoteId, emote.targetName);
        if (!line) {
            continue;
        }
        out.push_back({
            .origin = ui::ChatLineView::Origin::Chat,
            .type = static_cast<std::uint8_t>(net::ChatType::TextEmote),
            .language = emote.emoteNum,
            .sender = emote.sender,
            .receiver = 0,
            .senderName = line->senderName,
            .receiverName = {},
            .channelName = {},
            .text = line->text,
            .chatTag = 0,
            .achievementId = 0,
            .notice = {},
            .noticeArg = {},
            .noticeArgs = {},
            .errorInChat = true,
            .infoMessage = false,
            .channel = std::nullopt,
        });
    }
    // The logs' lines (T-0281): experience, discovered areas and items received.
    for (const auto& gain : m_session->takeXpEvents()) {
        auto lines = gain.kind == client::XpEvent::Kind::Exploration
                         ? ui::explorationLines(*this, gain.area, gain.amount)
                         : ui::xpGainLines(*this, {
                                                      .victim = gain.victim,
                                                      .total = gain.amount,
                                                      .base = gain.base,
                                                      .groupRate = gain.groupRate,
                                                      .type = gain.type,
                                                      .recruitAFriend = gain.recruitAFriend,
                                                  });
        std::ranges::move(lines, std::back_inserter(out));
    }
    // Item pushes were resolved before this frame's events (takeItemPushEffects), so their lines are already in
    // m_postedLines above, ahead of the lines other APIs posted while the events were dispatched.
    return out;
}

void HudWorld::resolveItemPushes() {
    // A push waits for its item's record as the client's callback 0x00512B60; one the server lacks is dropped.
    auto pushes = std::exchange(m_waitingPushes, {});
    std::ranges::move(m_session->takeItemPushes(), std::back_inserter(pushes));
    for (const auto& push : pushes) {
        if (const auto lines = ui::itemPushLines(*this, push)) {
            // The record is here: stage the line and the effects of 0x00523900 (ITEM_PUSH, tutorials, sound and
            // the quest objective notification) before the frame's events so GameUi can put them in client order.
            std::ranges::move(*lines, std::back_inserter(m_postedLines));
            m_itemPushEffects.push_back(ui::itemPushEffects(*this, push));
            // A stacked create arrives as two update-object rounds (slot, then stack count). The original's second
            // round fires BAG_UPDATE 0/-2/-4 after the push's chat line; ours polls the fields once a frame, so
            // replay the round we coalesced away (T-0519).
            if (!lines->empty() && push.player == m_session->playerGuid() && push.count > 1) {
                m_itemPushBagRefresh = true;
            }
        } else if (m_session->itemQueryPending(push.itemEntry)) {
            m_waitingPushes.push_back(push);
        }
    }
}

std::vector<ui::ChatChannelView> HudWorld::chatChannels() const {
    std::vector<ui::ChatChannelView> out;
    for (const auto& c : m_session->chatChannels()) {
        out.push_back(
            {.number = c.number, .name = c.name, .zoneId = c.zoneId, .instance = c.instance, .active = c.active});
    }
    return out;
}
std::string_view HudWorld::playerName(std::uint64_t guid) const {
    const auto* name = m_session->playerName(guid);
    return name != nullptr ? std::string_view(name->name) : std::string_view{};
}
std::string HudWorld::languageName(std::uint32_t id) const {
    const auto row = m_languages != nullptr ? m_languages->find(id) : std::nullopt;
    return row ? std::string(row->getLocString(db::schema::Languages::kName)) : std::string();
}
// orig: 0x006D5E70, ChrRaces.dbc's BaseLanguage for the player's race.
std::uint32_t HudWorld::defaultLanguage() const {
    const auto* self = m_session->objects().find(m_session->playerGuid());
    if (self == nullptr || m_races == nullptr) {
        return 0;
    }
    const auto race = self->byte(net::uf::UNIT_FIELD_BYTES_0, 0);
    const auto row = m_races->find(race);
    return row ? row->getUInt32(db::schema::ChrRaces::kBaseLanguage) : 0;
}
// The client counts the Languages.dbc rows the player has the skill for (orig: 0x00500760 through 0x006E0640); we
// answer the race's own language only, which is what a character starts with.
std::vector<std::uint32_t> HudWorld::languages() const {
    const std::uint32_t own = defaultLanguage();
    return own != 0 ? std::vector<std::uint32_t>{own} : std::vector<std::uint32_t>{};
}
void HudWorld::sendChat(std::uint8_t type, std::uint32_t language, std::string_view target, std::string_view text) {
    m_session->sendChat(type, language, std::string(target), std::string(text));
}
// orig: CGPlayer_C_DoTextEmote 0x006DD9E0 (planTextEmote): the emote's checks, then for one that goes out the weapons
// put away, the stand state asked for or the animation played, and CMSG_TEXT_EMOTE.
void HudWorld::doEmote(std::uint32_t emoteId, std::optional<std::uint64_t> target) {
    const auto* self = m_session->objects().find(m_session->playerGuid());
    if (self == nullptr || m_db == nullptr) {
        return;
    }
    std::optional<EmoteRow> row;
    if (const auto texts = m_db->table<db::schema::EmotesText>()) {
        if (const auto text = texts->get().find(emoteId)) {
            row = emoteRow(*m_db, text->getUInt32(db::schema::EmotesText::kTextEmote));
        }
    }
    using namespace net::uf;
    const auto plan = planTextEmote(
        row,
        {
            .unitFlags = self->u32(UNIT_FIELD_FLAGS),
            .standState = self->byte(UNIT_FIELD_BYTES_1, 0),
            .moveFlags = m_session->selfMovementFlags(),
            .splineFlags = m_session->onServerSpline() ? std::optional(m_session->serverSplineFlags()) : std::nullopt,
            .locallyControlled = m_session->controls(self->guid()),
        });
    if (plan.runningError) {
        postChatLine(ui::uiErrorLine("ERR_NOEMOTEWHILERUNNING")); // GameError_Show(0x14C)
        return;
    }
    if (!plan.send) {
        log::debug("text emote {}: refused ({})", emoteId, row ? "its flags or our state" : "no Emotes row");
        return;
    }
    m_session->askSelfSheath(client::SelfSheath::PutAway);
    if (plan.standState) {
        m_session->requestStandState(*plan.standState);
    } else if (plan.playAnimation && row) {
        m_session->askSelfEmoteAnimation(row->animation);
    }
    // The target is the player: 0 (the client never sends its own guid).
    const auto to = target.value_or(0) == self->guid() ? 0 : target.value_or(0);
    m_session->sendTextEmote(emoteId, emoteNum(emoteId, *self), to);
}

// orig: 0x004CEB70(text emote, race, sex): the EmotesTextSound kit for the unit's race and sex (UNIT_FIELD_BYTES_0
// bytes 0 and 2; not modelled: a morphed display's race and sex, 0x0071A490/0x0071A470), and a file of it picked as
// SoundInterface2_PickKitFile picks one to play; -1 without a kit or a file.
std::uint32_t HudWorld::emoteNum(std::uint32_t textEmoteId, const object::Object& self) {
    constexpr std::uint32_t kNone = 0xFFFFFFFF;
    const auto sounds = m_db->table<db::schema::EmotesTextSound>();
    if (!sounds) {
        return kNone;
    }
    using S = db::schema::EmotesTextSound;
    const auto race = self.byte(net::uf::UNIT_FIELD_BYTES_0, 0);
    const auto sex = self.byte(net::uf::UNIT_FIELD_BYTES_0, 2);
    std::uint32_t soundId = 0;
    for (const auto& r : sounds->get()) {
        if (r.getUInt32(S::kEmotesTextId) == textEmoteId && r.getUInt32(S::kRaceId) == race &&
            r.getUInt32(S::kSexId) == sex) {
            soundId = r.getUInt32(S::kSoundId);
            break;
        }
    }
    if (soundId == 0) {
        return kNone;
    }
    if (!m_emoteSounds) {
        m_emoteSounds = std::make_unique<sound::SoundKits>(*m_db);
    }
    auto* kit = m_emoteSounds->find(soundId);
    if (kit == nullptr || kit->files.empty()) {
        return kNone;
    }
    const auto file = sound::pickKitFile(*kit, m_emoteSoundRandom);
    return file ? static_cast<std::uint32_t>(*file) : kNone;
}
bool HudWorld::joinChannel(std::string_view name, std::string_view password) {
    return m_session->joinChannel(std::string(name), std::string(password));
}
void HudWorld::leaveChannel(std::string_view name) { m_session->leaveChannel(std::string(name)); }

// --- tooltips (T-0333) ------------------------------------------------------------------------------------------

// The spell rules the casting uses, for the player now: cost (rage and runic power shown in tens: 0x007FDE00's
// divisor), the spell's own hostile range (measured: Fireball's "35 yd range", no combat reach added), cast time, and
// the longer of its recovery and its category's.
std::optional<ui::SpellNumbers> HudWorld::spellNumbers(std::uint32_t id) const {
    SpellBar& bar = m_hud->spellBar();
    const SpellInfo* info = bar.book().find(id);
    if (info == nullptr) {
        return std::nullopt;
    }
    UnitState me = bar.caster(*m_session);
    const auto divisor = static_cast<std::int32_t>(ui::powerDivisor(info->powerType));
    // The tooltip's range asks with no target and without the caster's reach (measured: "35 yd range", and a ranged
    // spell's 5 yard minimum), its cast time without a ranged attack's extra half second ("Instant cast").
    me.combatReach = 0.0f;
    const RangeLimits range = spellRange(*info, me, CastTarget{});
    SpellInfo unranged = *info;
    unranged.attributes[0] &= ~kAttr0Ranged;
    // GetSpellInfo's range (orig: 0x00540A30 -> Spell_C_GetRangeFor 0x00801650 without a target): the spell's own
    // kind's half, no reach (measured: Auto Shot 5..35 with a 1.5 yard combat reach); none for a melee range.
    constexpr std::uint32_t kRangeMelee = 1;
    CastTarget ownKind;
    ownKind.friendly = spellKind(*info) == 1;
    const RangeLimits own = (info->rangeFlags & kRangeMelee) != 0 ? RangeLimits{} : spellRange(*info, me, ownKind);
    return ui::SpellNumbers{
        .powerType = info->powerType,
        .cost = powerCost(*info, me) / divisor,
        .costPerSecond = powerCostPerSecond(*info, me) / divisor,
        .minRange = range.min,
        .maxRange = range.max,
        .castMs = static_cast<std::int32_t>(castTime(unranged, me)),
        .cooldownMs = static_cast<std::int32_t>(std::max(recovery(*info, me), categoryRecovery(*info, me))),
        .infoCastMs = info->passive ? 0 : signedCastTime(*info, me),
        .infoMinRange = own.min,
        .infoMaxRange = own.max,
    };
}

std::optional<bool> HudWorld::spellInRange(std::uint32_t spell, std::uint64_t unit) const {
    return m_hud->spellBar().inRange(*m_session, spell, m_hud->spellTargetFor(*m_session, unit));
}

// T-0494: the minimap's own GetMouseOver (orig: CGMinimapFrame 0x0057C720). The client asks
// GameTooltip:SetOwner(Minimap, "ANCHOR_CURSOR") - param_2 8 in 0x0061EA00's anchor table at 0x0061EB40 -
// then adds one line per hit in the gold of 0x00AD2D2C (0xFFFFD200). We only have names for the party class
// blips we draw; the other blip arrays are not fed by the client's POI/tracking records yet, so they stay silent.
void GameUi::updateMinimapTooltip() {
    ui::Interface& iface = *m_ui;
    ui::FrameScript& script = iface.script();
    ui::Frame* tip = iface.registry().findFrame("GameTooltip");
    ui::Frame* minimap = iface.registry().findFrame("Minimap");
    if (tip == nullptr || minimap == nullptr) {
        return;
    }
    const ui::FrameScript::Environment& env = script.environment();
    const MinimapView* view = m_minimap.view();
    // In screen units, as the mouse is: the frame's own rect is in its scale (UI scale 0.9 put the hover off the map,
    // T-0516).
    const std::optional<ui::UiRect> rect = ui::LayoutPass(iface.screen()).screenRect(*minimap);
    const float width = rect ? rect->right - rect->left : 0.0f;
    const bool onMap = view != nullptr && rect && width > 0.0f && minimap->shown() && env.mouseX >= rect->left &&
                       env.mouseX < rect->right && env.mouseY >= rect->top - width && env.mouseY < rect->top;
    // The tooltip follows the blips the draw pass placed; read the same CVar at update time (T-0426).
    const bool rotate = iface.cvars().getBool("rotateMinimap").value_or(false);
    const auto hit = onMap && !view->blips.empty()
                         ? ui::minimapBlipAt({(env.mouseX - rect->left) / width, (rect->top - env.mouseY) / width},
                                             {view->position.x, view->position.y}, ui::minimapRadius(env.minimap.zoom),
                                             view->blips, ui::kMinimapRingFrom, view->facing, rotate)
                         : std::nullopt;
    // An unowned tooltip (or one another frame owns) is none of this frame's business: the client's frame
    // leave/hide 0x0048F620 only clears the tooltip it owns.
    if (tip->tooltip.owner != minimap && !hit) {
        return;
    }
    if (!hit || view->blips[*hit].name.empty()) {
        script.setTooltipOwner(*tip, nullptr, "ANCHOR_NONE", 0.0f, 0.0f);
        return;
    }
    script.setTooltipOwner(*tip, minimap, "ANCHOR_CURSOR", 0.0f, 0.0f);
    constexpr glm::vec4 kGold{1.0f, 210.0f / 255.0f, 0.0f, 1.0f};
    script.addTooltipLine(*tip, view->blips[*hit].name, {}, kGold, kGold, false);
    script.showTooltip(*tip);
}

// The player's numbers the description formulas read: level, sex, home zone, attack powers, armor, and the worn main
// hand's damage and speed from the item cache.
ui::SpellTextContext HudWorld::spellTextContext() const {
    ui::SpellTextContext c;
    const auto* me = m_session->objects().find(m_session->playerGuid());
    if (me == nullptr) {
        return c;
    }
    c.level = static_cast<int>(me->u32(net::uf::UNIT_FIELD_LEVEL));
    c.female = me->byte(net::uf::UNIT_FIELD_BYTES_0, 2) == 1;
    c.attackPower = static_cast<double>(me->u32(net::uf::UNIT_FIELD_ATTACK_POWER));
    c.rangedAttackPower = static_cast<double>(me->u32(net::uf::UNIT_FIELD_RANGED_ATTACK_POWER));
    c.armor = static_cast<double>(me->u32(net::uf::UNIT_FIELD_RESISTANCES));
    if (const auto& bind = m_session->loginState().bindPoint; bind && m_db != nullptr) {
        if (const auto areas = m_db->table<db::schema::AreaTable>()) {
            if (const auto row = areas->get().find(bind->area)) {
                c.home = std::string(row->getLocString(db::schema::AreaTable::kAreaName));
            }
        }
    }
    const auto weapon = me->u32(static_cast<std::uint16_t>(net::uf::PLAYER_VISIBLE_ITEM_1_ENTRYID + 2 * 15));
    if (const auto* stats = weapon != 0 ? m_session->itemStats(weapon) : nullptr) {
        c.weaponMin = stats->damage[0].min;
        c.weaponMax = stats->damage[0].max;
        c.weaponSpeed = stats->delay / 1000.0;
    }
    return c;
}

bool HudWorld::wearsItemFor(std::int32_t itemClass, std::uint32_t subClassMask) const {
    const auto* me = m_session->objects().find(m_session->playerGuid());
    if (me == nullptr) {
        return false;
    }
    for (std::size_t slot = 0; slot < 19; ++slot) {
        const auto entry = me->u32(static_cast<std::uint16_t>(net::uf::PLAYER_VISIBLE_ITEM_1_ENTRYID + 2 * slot));
        const auto* stats = entry != 0 ? m_session->itemStats(entry) : nullptr;
        if (stats != nullptr && std::cmp_equal(stats->itemClass, itemClass) && stats->subClass < 32 &&
            (subClassMask & (1u << stats->subClass)) != 0) {
            return true;
        }
    }
    return false;
}

void HudWorld::sendItemTextQuery(std::uint64_t item) { m_session->queryItemText(item); }

std::vector<ui::EventArg> HudWorld::itemLocation(std::uint64_t guid) const { return ui::itemEventArgs(*this, guid); }

void HudWorld::confirmBindOnUse() { m_hud->spellBar().confirmBindOnUse(*m_session, nullptr); }
void HudWorld::cancelBindOnUse() { m_hud->spellBar().cancelBindOnUse(); }
void HudWorld::activateBanker(std::uint64_t guid) { m_session->activateBanker(guid); }

std::uint32_t HudWorld::itemEntryOf(std::uint64_t guid) const {
    const auto* object = m_session->objects().find(guid);
    return object != nullptr ? object->u32(net::uf::OBJECT_FIELD_ENTRY) : 0;
}

void HudWorld::syncPacketState() {
    for (const std::uint64_t banker : m_session->takeBankers()) {
        setBanker(banker);
    }
    for (const auto& text : m_session->takeItemTexts()) {
        receiveItemText(text.item, text.text, text.more);
    }
    for (const std::uint64_t guid : m_session->takeItemUnlocks()) {
        unlockItem(guid);
    }
    for (const auto& event : m_hud->spellBar().takeUiEvents()) {
        queueGenericEvent(event);
    }
}

std::expected<std::unique_ptr<GameUi>, std::string>
GameUi::create(SDL_Window* window, const gx::Device& device, vk::Format colorFormat, const vfs::FileSystem& fs,
               core::CVarRegistry& cvars, const net::CharacterInfo& character, ui::GameWorld* world,
               core::FunctionRef<void()> loadVariables, ui::AddOnFiles addOnFiles) {
    int pixelWidth = 0;
    int pixelHeight = 0;
    SDL_GetWindowSizeInPixels(window, &pixelWidth, &pixelHeight);
    if (pixelWidth <= 0 || pixelHeight <= 0) {
        return std::unexpected("game ui: the window has no size");
    }
    auto draw = ui::Draw2d::create(device, colorFormat);
    if (!draw) {
        return std::unexpected(draw.error());
    }
    const auto height = static_cast<float>(pixelHeight);
    auto interface = ui::Interface::create(fs, {
                                                   .game = true,
                                                   .screenWidth = kUiHeight * static_cast<float>(pixelWidth) / height,
                                                   .screenHeight = kUiHeight,
                                                   .pixelHeight = height,
                                                   .cvars = &cvars,
                                                   .addOnFiles = std::move(addOnFiles),
                                               });
    if (!interface) {
        return std::unexpected(interface.error());
    }
    connectClipboard((*interface)->script());
    // "player" answers with the character we entered the world with until its object exists (T-0327).
    auto& selected = (*interface)->script().environment().character;
    selected.name = character.name;
    selected.race = character.race;
    selected.classId = character.cls;
    selected.sex = character.gender;
    selected.level = character.level;
    ui::LoadLog loadLog;
    if (!(*interface)->load("Interface\\FrameXML\\FrameXML.toc", loadLog)) {
        return std::unexpected("game ui: cannot load Interface\\FrameXML\\FrameXML.toc");
    }
    const bool bindsKeys = (*interface)->loadBindings();
    if (!bindsKeys) {
        log::warn("game ui: no Interface\\FrameXML\\Bindings.xml: the keys stay with the HUD and WASD");
    }
    if (loadLog.problemCount() != 0) {
        log::warn("game ui: {} problem(s) loading FrameXML (FrameXML.log):\n{}", loadLog.problemCount(),
                  loadLog.text());
    }
    auto gameUi =
        std::make_unique<GameUi>(Token{}, window, device, colorFormat, fs, std::move(*draw), std::move(*interface));
    gameUi->m_bindsKeys = bindsKeys;
    gameUi->setWorld(world); // PLAYER_ENTERING_WORLD's handlers read the units (PlayerFrame's bars)
    gameUi->m_target = world != nullptr ? world->target() : 0;
    // orig: SMSG_INITIAL_SPELLS (0x006E7F50) fills and sorts the companion lists before 0x00528010's
    // PLAYER_ENTERING_WORLD, so PetPaperDollFrame's PET_BAR_UPDATE counts them for the Pets tab.
    if (world != nullptr) {
        world->syncAuraLists(); // PLAYER_ENTERING_WORLD's handlers may ask for auras (T-0536)
        world->syncTracking();  // and GetNumTrackingTypes, before enterWorld loads the minimap (T-0571)
        auto& script = gameUi->m_ui->script();
        fireCompanionEvents(script, *world, script.environment().chat,
                            [&script](std::string_view key) { return script.globalText(key); });
    }
    loadVariables();
    // orig: 0x00518BF0 -> 0x005128D0 -> 0x005B3840, after the character config: the tracked achievements.
    if (const core::CVar* tracked = gameUi->m_ui->cvars().find("trackedAchievements")) {
        auto& script = gameUi->m_ui->script();
        std::vector<ui::AchievementState::Event> events;
        script.environment().achievements.loadTracked(tracked->value(), events);
        for (const auto& e : events) {
            script.fireEvent(e.name, std::span<const ui::EventArg>(e.args));
        }
    }
    gameUi->m_ui->enterWorld();
    // Every font the font strings ask for, then the atlas once (Draw2d builds it a single time).
    if (auto fonts = gameUi->m_renderer.prepareFonts(gameUi->m_ui->registry(), gameUi->m_ui->pixelsPerUnit()); !fonts) {
        return std::unexpected(fonts.error());
    }
    gx::Uploader uploader(device);
    if (auto built = gameUi->m_draw->build(uploader); !built) {
        return std::unexpected(built.error());
    }
    gameUi->m_pixels = {
        .width = static_cast<std::uint32_t>(pixelWidth),
        .height = static_cast<std::uint32_t>(pixelHeight),
    };
    log::info("game ui: {} frames, {} to draw", gameUi->m_ui->registry().frames().size(),
              gameUi->m_ui->layout().items().size());
    return gameUi;
}

void GameUi::setMinimapView(const MinimapView* view) {
    auto& minimap = m_ui->script().environment().minimap;
    const bool indoors = view != nullptr && view->indoors;
    if (indoors != minimap.indoors) {
        minimap.indoors = indoors;
        m_ui->script().fireEvent("MINIMAP_UPDATE_ZOOM");
    }
    m_minimap.setView(view);
}

int GameUi::minimapInsideZoom() const { return m_ui->script().environment().minimap.insideZoom; }

GameUi::GameUi(Token /*token*/, SDL_Window* window, const gx::Device& device, vk::Format colorFormat,
               const vfs::FileSystem& fs, std::unique_ptr<ui::Draw2d> draw, std::unique_ptr<ui::Interface> ui)
    : m_window(window), m_device(&device), m_draw(std::move(draw)), m_images(device, fs, *m_draw),
      m_minimap(device, fs, *m_draw), m_models(device, colorFormat, fs), m_ui(std::move(ui)),
      m_renderer(*m_draw, m_ui->fonts(), m_ui->reader(), [this](std::string_view path) { return m_images.get(path); }),
      m_screen(m_ui->screen()), m_input(m_ui->script(), m_screen) {
    auto& minimap = m_ui->script().environment().minimap;
    // The zoom outdoors is the minimapZoom CVar's at world load (orig: 0x007F6730 -> 0x00AF4E4C).
    if (const auto zoom = m_ui->cvars().getInt("minimapZoom")) {
        minimap.zoom = ui::minimapZoomLevel(*zoom);
    }
    if (const auto zoom = m_ui->cvars().getInt("minimapInsideZoom")) {
        minimap.insideZoom = ui::minimapZoomLevel(*zoom);
    }
    if (const auto texture = m_ui->cvars().getString("minimapPlayerTexture");
        texture.has_value() && !texture->empty()) {
        minimap.playerTexture = *texture;
    }
    m_renderer.setMinimapPainter([this, &minimap](const ui::DrawItem& item, const ui::Rect& pixels) {
        // rotateMinimap is read by the client at draw time (0x00BD093C+0x30), so a console toggle takes effect
        // without reloading the world.
        const bool rotate = m_ui->cvars().getBool("rotateMinimap").value_or(false);
        m_minimap.paint(item, pixels, minimap.zoom, minimap.mask, minimap.playerTexture, m_minimap.facing(), rotate,
                        m_images);
    });
    m_renderer.setModelPainter([this](const ui::DrawItem& item, const ui::Rect& pixels) {
        m_models.paint(*item.model, pixels, *m_draw, m_ui->script().environment().world, item.alpha);
    });
    m_renderer.setPortraitPainter([this](const ui::DrawItem& item, const ui::Rect& pixels) {
        m_models.paintPortrait(*item.portrait, pixels, *m_draw, m_ui->script().environment().world);
    });
}

void GameUi::saveCharacterState() {
    if (m_ui) {
        m_ui->cvars().set("trackedAchievements", m_ui->script().environment().achievements.trackedValue());
    }
}

GameUi::~GameUi() {
    // orig: CGGameUI_Shutdown 0x00528F00, at logout and at quit: the add-ons' saved variables and AddOns.txt.
    if (m_ui) {
        m_ui->saveAddOns();
    }
    if (m_textInput) {
        SDL_StopTextInput(m_window);
    }
    if (m_draw) {
        m_draw->release(*m_device);
    }
}

// The client's CSimpleTop hands each event to the frames registered for its kind, top strata first, until
// one takes it (key down 0x004943C0, key up 0x00494490, mouse motion 0x004945A0); WorldFrame registers for
// keys, the mouse and the wheel at strata WORLD (CGWorldFrame 0x004FABD0: EnableEvent 1, 2, 3), the lowest,
// so it gets what nothing above took. A key's release goes to whoever took its press (CSimpleTop + 0x80, a
// frame per key). While the world holds a button (the camera drag) the frames get no motion (the capture
// flag, CSimpleTop + 0xD0C).
bool GameUi::dispatch(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION: return m_worldButtons == 0 && feedUi(m_input, m_window, m_screen, event);
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        const SDL_MouseButtonFlags mask = SDL_BUTTON_MASK(event.button.button);
        if (m_worldButtons == 0 && feedUi(m_input, m_window, m_screen, event)) {
            m_uiButtons |= mask;
            return true;
        }
        m_worldButtons |= mask;
        return false;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        const SDL_MouseButtonFlags mask = SDL_BUTTON_MASK(event.button.button);
        if ((m_uiButtons & mask) != 0) {
            m_uiButtons &= ~mask;
            feedUi(m_input, m_window, m_screen, event);
            return true;
        }
        m_worldButtons &= ~mask;
        return false;
    }
    case SDL_EVENT_KEY_DOWN:
        if (event.key.repeat && (m_uiKeys.test(event.key.scancode) || m_boundKeys.contains(event.key.scancode))) {
            if (m_uiKeys.test(event.key.scancode)) {
                feedUi(m_input, m_window, m_screen, event); // a held key's repeat stays with the frame
            }
            return true;
        }
        if (feedUi(m_input, m_window, m_screen, event)) {
            m_uiKeys.set(event.key.scancode);
            return true;
        }
        // What no frame took goes to the bindings (the WorldFrame's key handler); the up goes to the same key
        // name, whatever the modifiers are by then.
        // The key runs the first of its names with fewer modifiers that is bound (SHIFT-W moves as W does), and its
        // up runs the same name (orig: 0x00563150 keeps the name it ran).
        if (const auto name = m_ui->bindings().resolve(bindingKeyName(event.key));
            name && m_ui->runBinding(*name, true, isActionCommand)) {
            m_boundKeys.insert_or_assign(event.key.scancode, *name);
            return true;
        }
        return false;
    case SDL_EVENT_KEY_UP:
        if (m_uiKeys.test(event.key.scancode)) {
            m_uiKeys.reset(event.key.scancode);
            feedUi(m_input, m_window, m_screen, event);
            return true;
        }
        if (const auto it = m_boundKeys.find(event.key.scancode); it != m_boundKeys.end()) {
            m_ui->runBinding(it->second, false, isActionCommand);
            m_boundKeys.erase(it);
            return true;
        }
        return false;
    case SDL_EVENT_TEXT_INPUT: return feedUi(m_input, m_window, m_screen, event);
    default: return false; // the wheel too: no frame takes it yet (OnMouseWheel)
    }
}

bool GameUi::handle(const SDL_Event& event) {
    const bool taken = dispatch(event);
    // OPENCHAT's binding opens the chat edit box on a key event: SDL must be told before the rest of this
    // poll loop's keys arrive, or the first characters are typed with text input off (T-0394). At the frame
    // rates of the nested-X recipe that gap lasted long enough to lose most of a line.
    syncTextInput();
    return taken;
}

void GameUi::syncTextInput() {
    const bool wantText = m_ui->script().focus() != nullptr;
    if (wantText == m_textInput) {
        return;
    }
    m_textInput = wantText;
    if (wantText) {
        SDL_StartTextInput(m_window);
    } else {
        SDL_StopTextInput(m_window);
    }
}

bool GameUi::clickAt(float x, float y) {
    return scriptedClick(
        m_window, x, y, [this](const SDL_Event& e) { return handle(e); },
        [this] { update(0.0f); }); // the hover follows the motion before the press, as a frame in between would
}

void GameUi::hoverAt(float x, float y) {
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(m_window, &width, &height);
    SDL_Event e{};
    e.motion.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.x = x * static_cast<float>(width);
    e.motion.y = y * static_cast<float>(height);
    handle(e);
}

bool GameUi::typeText(const std::string& text) {
    // SDL only produces text events while text input is active; a scripted type() models that gate, so a
    // focus change that has not reached SDL yet loses the text just as a real keystroke would (T-0394).
    return SDL_TextInputActive(m_window) && m_ui->script().focus() != nullptr &&
           scriptedText(text, [this](const SDL_Event& e) { return handle(e); });
}

bool GameUi::pressKey(std::string_view name) {
    return scriptedKey(name, [this](const SDL_Event& e) { return handle(e); });
}

bool GameUi::holdsKey(std::size_t key) const {
    return m_ui->script().focus() != nullptr || (key < m_uiKeys.size() && m_uiKeys.test(key)) ||
           m_boundKeys.contains(static_cast<SDL_Scancode>(key));
}

void GameUi::setWorld(ui::GameWorld* world) {
    m_world = world;
    m_ui->script().environment().world = world;
}

namespace {

// Fires each event with its arguments, in order (logged for the NPC dialogs, as their packets are few).
template <typename Events> void fireAll(ui::FrameScript& script, const Events& events, bool logged = false) {
    for (const auto& e : events) {
        if (logged) {
            log::debug("game ui: {}", e.name);
        }
        script.fireEvent(e.name, std::span<const ui::EventArg>(e.args));
    }
}

// The help frame's (GM tickets, the knowledge base: docs/re/help.md) and the achievements' (docs/re/achievements.md)
// queued packets.
void fireHelpAndAchievementEvents(ui::FrameScript& script, ui::GameWorld& world) {
    auto& env = script.environment();
    fireAll(script, env.help.sync(world));
    fireAll(script, env.achievements.sync(world));
}

// Vehicles (T-0460): the 2026-11-17 capture fired ENTERING and PASSENGERS_CHANGED, then the action events'
// UPDATE_BONUS_ACTIONBAR as the bar became 5, then VEHICLE_UPDATE and ENTERED. Fire the queue's two phases around
// ActionWatch so the bonus-bar signal lands between them.
void fireVehicleEvents(ui::FrameScript& script, ui::GameWorld& world, ui::ActionWatch& actions) {
    const auto events = world.takeVehicleEvents();
    const auto fire = [&script, &events](ui::GameWorld::VehicleEvent::Phase phase) {
        for (const auto& e : events) {
            if (e.phase == phase) {
                script.fireEvent(ui::vehicleEventName(e.kind), std::span<const ui::EventArg>(e.args));
            }
        }
    };
    fire(ui::GameWorld::VehicleEvent::Phase::BeforeActions);
    fireAll(script, actions.poll(world));
    fire(ui::GameWorld::VehicleEvent::Phase::AfterActions);
}

// Companions (T-0435): the lists' events in the client's order; a learned one's line is the error table's kind 0 (a
// SYSTEM line; ERR_LEARN_COMPANION_S's entry at 0x00AC8FC8 plays no sound).
void fireCompanionEvents(ui::FrameScript& script, ui::GameWorld& world, ui::ChatState& chat,
                         core::FunctionRef<std::string(std::string_view)> globalText) {
    for (const auto& e : world.takeCompanionEvents()) {
        switch (e.kind) {
        case ui::CompanionEvent::Kind::Announce: {
            ui::ChatLineView line;
            line.origin = ui::ChatLineView::Origin::ChatError;
            line.notice = "ERR_LEARN_COMPANION_S";
            line.noticeArgs = {e.learnedName};
            line.errorInChat = true;
            fireAll(script, chat.lineEvents(world, line, globalText));
            break;
        }
        case ui::CompanionEvent::Kind::Learned: script.fireEvent("COMPANION_LEARNED"); break;
        case ui::CompanionEvent::Kind::Unlearned: script.fireEvent("COMPANION_UNLEARNED"); break;
        case ui::CompanionEvent::Kind::Update:
            if (e.type) {
                const std::string type = e.type == ui::CompanionType::Critter ? "CRITTER" : "MOUNT";
                script.fireEvent("COMPANION_UPDATE", std::array{ui::EventArg(type)});
            } else {
                script.fireEvent("COMPANION_UPDATE");
            }
            break;
        }
    }
}

// Group loot (T-0338): the roll windows' events and the rolls' chat lines (showLootSpam, 0x00BD0950), then the master
// loot list's names (the callback 0x00588150).
void fireGroupLootEvents(ui::FrameScript& script, ui::GameWorld& world) {
    for (const auto& e : world.takeLootRollEvents()) {
        if (e.start) {
            const std::array args{
                ui::EventArg(static_cast<double>(e.id)),
                ui::EventArg(static_cast<double>(e.countdownMs)),
            };
            script.fireEvent("START_LOOT_ROLL", std::span<const ui::EventArg>(args));
        } else {
            const std::array args{ui::EventArg(static_cast<double>(e.id))};
            script.fireEvent("CANCEL_LOOT_ROLL", std::span<const ui::EventArg>(args));
        }
    }
    const auto* cvars = script.environment().cvars;
    const core::CVar* spam = cvars != nullptr ? cvars->find("showLootSpam") : nullptr;
    for (const auto& notice : world.takeLootRollNotices()) {
        for (const auto& line : ui::lootRollLines(world, notice, spam == nullptr || spam->getInt() != 0)) {
            world.postChatLine(line);
        }
    }
    if (world.takeMasterLootListUpdated()) {
        script.fireEvent("UPDATE_MASTER_LOOT_LIST");
    }
}

// ITEM_PUSH (0x00523900's event 0xF8) is signalled before that function adds its 0x1B chat line, so it belongs
// ahead of the chat pump, not after it (T-0519).
std::vector<app::UiEvent> itemPushSignals(const std::vector<ui::ItemPushEffects>& effects) {
    std::vector<app::UiEvent> out;
    for (const auto& effect : effects) {
        if (const auto event = app::itemPushSignalEvent(effect)) {
            out.push_back(*event);
        }
    }
    return out;
}

// What 0x00523900 does after Chat_AddLine: the tutorials (0x00530840; off sends CMSG_TUTORIAL instead of firing
// TUTORIAL_TRIGGER), the sound (0x004D0090, no backend here) and the quest update (0x006D7DE0 -> 0x006D7C30).
void fireItemPushPostChat(ui::FrameScript& script, ui::GameWorld& world, ui::QuestLog& questLog,
                          const std::vector<ui::ItemPushEffects>& effects) {
    const auto* cvars = script.environment().cvars;
    const core::CVar* show = cvars != nullptr ? cvars->find("showTutorials") : nullptr;
    const bool showTutorials = show == nullptr || show->getInt() != 0;
    for (const auto& push : effects) {
        for (const std::uint8_t index : push.tutorials) {
            if (world.triggerTutorial(index, showTutorials)) {
                script.fireEvent("TUTORIAL_TRIGGER", std::array{ui::EventArg(static_cast<double>(index) + 1.0)});
                world.confirmTutorial(index); // 0x00530840 sets the bit after firing the event
            }
        }
        if (const auto update = ui::questItemPushUpdate(world, push, questLog)) {
            world.postChatLine(update->line);
            script.fireEvent("QUEST_WATCH_UPDATE", std::array{ui::EventArg(static_cast<double>(update->index + 1))});
            // QuestFlags 0x10000 (0x006DF370): hand the completed quest in from the player's own guid.
            if (update->autoComplete && update->index >= 0 && questLog.isComplete(world, update->index, false)) {
                world.questGiverCompleteQuest(world.player(), update->quest);
            }
        }
    }
}

// A watched unit's event is just the token as arg1 (Script_SignalUnitEvent 0x0060BF10).
std::vector<app::UiEvent> unitEvents(const std::vector<ui::UnitEventWatch::Event>& events) {
    std::vector<app::UiEvent> out;
    out.reserve(events.size());
    for (const auto& e : events) {
        out.push_back({.name = e.name, .args = {e.unit}});
    }
    return out;
}

std::vector<app::UiEvent> inventoryEvents(const std::vector<ui::InventoryWatch::Event>& events) {
    std::vector<app::UiEvent> out;
    out.reserve(events.size());
    for (const auto& e : events) {
        out.push_back({.name = e.name, .args = e.args});
    }
    return out;
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity) one branch per client world event, in dispatch order
// Combat log (T-0363, T-0523): the casts' entries, then the session's enchantment packets; 0x0074FF20 appends an entry
// and 0x0074F910 fires the filtered event only when it passes, and the unfiltered one whenever a frame registered it.
void GameUi::postCombatLog(ui::FrameScript& script, ui::FrameScript::Environment& env) {
    const auto post = [&](const ui::CombatLogEntry& entry) {
        const bool visible = env.combatLog.passesFilter(entry);
        env.combatLog.append(entry);
        if (visible) {
            script.fireEvent("COMBAT_LOG_EVENT", std::span<const ui::EventArg>(entry.args));
        }
        script.fireEvent("COMBAT_LOG_EVENT_UNFILTERED", std::span<const ui::EventArg>(entry.args));
    };
    for (const auto& entry : m_world->takeCastLogEntries()) { // T-0523: the casts' entries come first in a frame
        post(entry);
    }
    for (const auto& queued : m_world->takeEnchantmentLogs()) {
        if (!acceptsEnchantmentLog(*m_world, queued.enchantSpell)) {
            continue; // 0x00751050: no SpellItemEnchantment row, or its +0x40 bit 2 is set
        }
        post(enchantmentLogEntry(*m_world, queued, m_world->combatLogTime(queued.at)));
    }
}

std::pair<std::vector<app::UiEvent>, std::vector<app::UiEvent>>
GameUi::fireStandingPartyInventoryEvents(ui::FrameScript& script) {
    auto& env = script.environment();
    const auto globalText = [&script](std::string_view key) { return script.globalText(key); };

    // GameUI_SetTarget (0x00524BF0) and GameUI_ClearTarget (0x005241B0) fire it once the new target is set.
    if (const std::uint64_t target = m_world->target(); target != m_target) {
        m_target = target;
        script.fireEvent("PLAYER_TARGET_CHANGED");
    }
    if (m_world->takeTrackingUpdate()) {
        script.fireEvent("MINIMAP_UPDATE_TRACKING");
    }
    // Standing changes (0x005D20A0): the client prints the two GlobalStrings lines, rebuilds the quest log
    // on a rank change, fires a newly set tutorial bit, then signals UPDATE_FACTION at the handler's end. The
    // chat lines are staged here and drained with the frame's chat; the event follows them there (T-0498).
    const auto nameForFaction = [this](std::uint32_t id) {
        const auto info = m_world->factionInfoById(id);
        return info ? info->name : std::string{};
    };
    for (const auto& packet : m_world->takeFactionStandingEvents()) {
        for (const auto& line : ui::factionStandingLines(packet, nameForFaction, globalText)) {
            m_world->postChatLine(line);
        }
        if (packet.questLogUpdate) {
            env.questLog.requestUpdate();
        }
        if (packet.tutorialTrigger) {
            script.fireEvent("TUTORIAL_TRIGGER", std::array{ui::EventArg(static_cast<double>(0xF + 1))});
        }
        // packet.rankEffect is the rank-up visual (0x006F9260 kind 9); no effect player is wired yet.
    }
    for (const net::GroupEvent event : m_world->takeGroupEvents()) {
        switch (event) {
        case net::GroupEvent::MembersChanged: script.fireEvent("PARTY_MEMBERS_CHANGED"); break;
        case net::GroupEvent::LeaderChanged: script.fireEvent("PARTY_LEADER_CHANGED"); break;
        case net::GroupEvent::LootMethodChanged: script.fireEvent("PARTY_LOOT_METHOD_CHANGED"); break;
        case net::GroupEvent::RolesAssigned: script.fireEvent("PLAYER_ROLES_ASSIGNED"); break;
        case net::GroupEvent::InviteCancel: script.fireEvent("PARTY_INVITE_CANCEL"); break;
        }
    }
    for (const std::uint64_t guid : m_world->takeGroupTargetClears()) {
        m_world->clearTargetGuid(guid);
    }
    const auto watchedUnits = unitEvents(m_unitEvents.poll(*m_world));
    // A successful move shows up as the bag/equipment field changing; that ends the in-flight lock of the item
    // that moved (Player_OnInventorySlotChanged 0x006DEDD0). Other items still in flight stay locked; a refusal's
    // two guids were unlocked in syncPacketState (T-0368).
    const auto watchedInventory = m_inventoryEvents.poll(*m_world);
    if (std::ranges::any_of(watchedInventory, [](const ui::InventoryWatch::Event& e) {
            return e.name == "BAG_UPDATE" || e.name == "PLAYER_EQUIPMENT_CHANGED" ||
                   e.name == "PLAYERBANKSLOTS_CHANGED";
        })) {
        m_world->unlockMovedItems();
    }
    // Returned, not fired: the captured item push puts BAG_UPDATE before the unit event and ITEM_PUSH after it,
    // so fireWorldEvents chooses their order once it knows a push resolved this frame (T-0519).
    return {inventoryEvents(watchedInventory), watchedUnits};
}

namespace {

// orig: GameError_Show 0x005216F0: when the error row's speech id is 0x44, its +8 sound name is resolved as a
// SoundEntries kit (0x004CCAA0) and played as SFX (0x004C74A0 -> 0x004C6A40), before the error text is shown.
// Rows with another speech id play character speech instead (not done).
void playGameErrorSound(const ui::ChatLineView& line, sound::SoundSystem* sound) {
    if (line.origin != ui::ChatLineView::Origin::ChatError || sound == nullptr) {
        return;
    }
    if (const auto name = ui::gameErrorSound(line.notice); !name.empty()) {
        sound->playUiKit(sound->kitId(name));
    }
}

} // namespace

namespace {

// The skill frame's and the currency tab's lists, rebuilt when the fields the client watches change (T-0617).
void fireListEvents(ui::FrameScript& script, const ui::GameWorld& world) {
    auto& env = script.environment();
    if (env.skillLines.sync(world)) {
        script.fireEvent("SKILL_LINES_CHANGED");
    }
    if (env.currencies.sync(world, env.cvars)) {
        script.fireEvent("CURRENCY_DISPLAY_UPDATE");
    }
}

} // namespace

void GameUi::fireWorldEvents() {
    // T-0498: rebuild before draining anything, so a standing packet processed since the last frame is visible
    // to both the standing chat lines and the UPDATE_FACTION flag in this frame.
    m_world->syncReputation();
    m_world->syncAuraLists(); // before this frame's events and Lua can read UnitAura (T-0536)
    m_world->syncTracking();  // likewise for GetNumTrackingTypes/GetTrackingInfo (T-0571)
    auto& script = m_ui->script();
    auto& env = script.environment();
    const auto globalText = [&script](std::string_view key) { return script.globalText(key); };

    postCombatLog(script, env);

    // The bank, item text, unlocks and the bind-on-use question all come from the session and the item code
    // (T-0368); the app moves them into the world once a frame, before the UI drains its events.
    m_world->syncPacketState();
    for (const auto& event : m_world->takeGenericEvents()) {
        script.fireEvent(event);
    }
    fireListEvents(script, *m_world);
    // Resolving here stages the pushes' chat lines in the world, so their ITEM_PUSH can be fired before the chat
    // pump and the coalesced second BAG_UPDATE round can follow it (T-0519).
    const auto pushEffects = m_world->takeItemPushEffects();
    const auto pushes = itemPushSignals(pushEffects);
    auto [inventory, units] = fireStandingPartyInventoryEvents(script);
    if (pushes.empty()) {
        fireAll(script, units);
        fireAll(script, inventory);
    } else {
        // The original's two update-object rounds fire BAG_UPDATE 0/-2/-4, then UNIT_INVENTORY_CHANGED, then
        // 0x00523900's ITEM_PUSH; ours compares the fields once, so add the event the round would have given.
        fireAll(script, app::orderItemPushEvents({
                            .inventory = std::move(inventory),
                            .unit = std::move(units),
                            .push = {},
                            .chat = {},
                            .postChat = {},
                            .refresh = {},
                            .selfPush = true,
                        }));
    }
    fireVehicleEvents(script, *m_world, m_actionEvents);
    fireAll(script, env.loot.sync(*m_world), true);
    fireGroupLootEvents(script, *m_world);
    const auto subject = [&script] { return ui::questTextSubject(script.environment()); };
    fireAll(script, env.gossip.sync(*m_world, subject), true);
    // Quests (T-0335): the dialog's packets, then the log's slots and updates.
    const ui::QuestFrame::GlobalText text = [&script](std::string_view key) { return script.globalText(key); };
    fireAll(script, env.quest.sync(*m_world, env.gossip, env.questLog, subject, text), true);
    fireAll(script, env.questLog.sync(*m_world));
    fireHelpAndAchievementEvents(script, *m_world);
    // Vendors and trainers (T-0336).
    fireAll(script, env.merchant.sync(*m_world, env.gossip), true);
    const core::CVar* filter = env.cvars != nullptr ? env.cvars->find("serviceTypeFilter") : nullptr;
    const auto typeFilter = filter != nullptr ? static_cast<std::uint32_t>(filter->getInt()) : 3U;
    fireAll(script, env.trainer.sync(*m_world, env.gossip, subject, typeFilter), true);
    for (const auto& e : m_world->takeFollowEvents()) {
        if (e.begin) {
            script.fireEvent("AUTOFOLLOW_BEGIN", std::array{ui::EventArg(e.name)});
        } else {
            script.fireEvent("AUTOFOLLOW_END");
        }
    }
    // Equipment sets (T-0434): the manager CVar for the set slots' usability, then each use's answer (orig: 0x005AF710:
    // EQUIPMENT_SWAP_FINISHED with success and the set's name; result 4 also EQUIPMENT_MANAGER_BAGS_FULL).
    const core::CVar* manager = env.cvars != nullptr ? env.cvars->find("equipmentManager") : nullptr;
    m_world->setEquipmentManager(manager != nullptr && manager->getInt() != 0);
    for (const auto& r : m_world->takeEquipmentSwapResults()) {
        std::vector<ui::EventArg> args{ui::EventArg(r.result == 0), ui::kEventNil}; // arg2 is nil without a name
        if (r.name) {
            args[1] = *r.name;
        }
        script.fireEvent("EQUIPMENT_SWAP_FINISHED", args);
        if (r.result == 4) {
            m_world->postChatLine(ui::uiErrorLine("EQUIPMENT_MANAGER_BAGS_FULL"));
        }
    }
    // Chat (T-0329): each line's events, as the client fires them while it reads the packet. 0x00523900 signals
    // ITEM_PUSH immediately before adding its own line, so the push's signal comes ahead of the chat pump.
    fireCompanionEvents(script, *m_world, env.chat, globalText);
    fireAll(script, pushes);
    std::vector<app::UiEvent> chatEvents;
    for (const auto& line : m_world->takeChatLines()) {
        playGameErrorSound(line, env.sound);
        for (auto& event : env.chat.lineEvents(*m_world, line, globalText)) {
            chatEvents.push_back({.name = std::move(event.name), .args = std::move(event.args)});
        }
    }
    // The flag was set by the sync at this frame's start, so a standing change is signalled with its own lines
    // rather than one frame later. 0x005D20A0's 0x16A signal is last, after the chat lines (T-0498).
    fireAll(script, app::orderFactionEvents({
                        .chat = std::move(chatEvents),
                        .update = m_world->takeFactionUpdate(),
                    }));
    fireItemPushPostChat(script, *m_world, env.questLog, pushEffects);
    if (m_world->takeItemPushBagRefresh()) {
        // The second update-object round arrived after SMSG_ITEM_PUSH_RESULT in the original capture; ours saw both
        // rounds in one field comparison, so replay the BAG_UPDATEs its watcher would have given (T-0519).
        fireAll(script, app::playerBagUpdateEvents());
    }
    // An item spell's prompts (orig: 0x005210D0 signals 0x18A REPLACE_ENCHANT with both names, 0x189 BIND_ENCHANT,
    // 0x28D END_BOUND_TRADEABLE "itemenchant"; 0x0080C790 the last with "spellenchant").
    if (auto prompt = m_world->takeItemPrompt()) {
        std::vector<ui::EventArg> args;
        for (auto& a : prompt->args) {
            args.emplace_back(std::move(a));
        }
        script.fireEvent(prompt->event, std::span<const ui::EventArg>(args));
    }
    // Logout and quit (T-0476; orig: 0x006B08B0, 0x006B0900, 0x006B1840): events 0x103/0x104/0x105 and GameError
    // 0x19A (a UI error).
    for (const auto e : m_world->takeLogoutEvents()) {
        switch (e) {
        case ui::GameWorld::LogoutEvent::Camping: script.fireEvent("PLAYER_CAMPING"); break;
        case ui::GameWorld::LogoutEvent::Quitting: script.fireEvent("PLAYER_QUITING"); break;
        case ui::GameWorld::LogoutEvent::Cancelled: script.fireEvent("LOGOUT_CANCEL"); break;
        case ui::GameWorld::LogoutEvent::Failed: m_world->postChatLine(ui::uiErrorLine("ERR_LOGOUT_FAILED")); break;
        }
    }
}
// NOLINTEND(readability-function-cognitive-complexity)

void GameUi::update(float elapsed) {
    if (m_world != nullptr) {
        if (m_world->quitAsked()) {
            m_quit = true;
        }
        if (auto* hw = dynamic_cast<HudWorld*>(m_world)) {
            const auto* cvars = m_ui->script().environment().cvars;
            if (cvars != nullptr) {
                hw->syncPredictedPowerCVar(*cvars);
            }
        }
        fireWorldEvents();
    }
    m_ui->script().update(elapsed);
    m_input.update(elapsed);
    // Text only while an edit box has the focus, so the movement keys are never an input method's.
    // handle() also syncs: a key can open the chat box while events are still being pumped.
    syncTextInput();
    updateMinimapTooltip();
    m_errorLog.drain(m_ui->vm(), "game ui");
}

void GameUi::draw(const gx::FrameContext& frame) {
    if (auto followed = followWindowSize({.width = frame.extent.width, .height = frame.extent.height}, m_pixels, *m_ui,
                                         m_renderer, *m_draw, *m_device, m_screen);
        !followed) {
        log::warn("game ui: {}", followed.error());
    }
    const ui::DrawList& list = m_ui->layout(m_input.hovered());
    m_draw->begin(frame);
    m_renderer.draw(list, m_ui->screen(), m_ui->pixelsPerUnit());
    m_draw->end();
}

} // namespace ow::app
