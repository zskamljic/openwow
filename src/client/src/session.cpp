#include "ow/client/session.hpp"

#include "ow/client/logon.hpp"
#include "ow/client/stand_state.hpp"
#include "ow/core/bytes.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/net/account_data.hpp"
#include "ow/net/chat.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/stand_state.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp" // net::uf:: the update field ids
#include "ow/net/update_object.hpp"
#include "ow/object/quest_giver.hpp"
#include "ow/object/unit.hpp"

#include <cmath>

#include <algorithm>
#include <array>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace ow::client {

namespace opcode = net::opcode;

namespace {

// A chat line with the fields every one has; the rest are filled in by the caller.
Session::ChatLine chatLine(std::uint64_t sender, net::ChatType type, std::string text, std::uint32_t at,
                           bool notification, Session::ChatLine::Origin origin) {
    Session::ChatLine line;
    line.sender = sender;
    line.type = type;
    line.text = std::move(text);
    line.at = at;
    line.notification = notification;
    line.origin = origin;
    return line;
}

constexpr std::uint32_t kPingIntervalMs = 30'000;

// SMSG_AURA_UPDATE and _ALL share a reader; the opcode says whether the list replaces the unit's auras.
template <bool All> std::expected<net::AuraUpdate, std::string> parseAuraUpdate(std::span<const std::uint8_t> payload) {
    return net::parseAuraUpdate(payload, All);
}

template <class Cache, class Key, class Send>
auto cachedQuery(Cache& cache, Key key, Send send) -> const Cache::mapped_type::value_type* {
    const auto [it, inserted] = cache.try_emplace(key);
    if (inserted) {
        send();
    }
    return it->second && it->second->found ? &*it->second : nullptr;
}

// The client's out-of-range reader frees each object with the same destructor as SMSG_DESTROY_OBJECT
// (ClntObjMgr_ReadOutOfRangeBlock 0x004D7230 / the 0x0AA handler 0x004D7610, docs/protocol/update-object.md),
// so its Session state goes with it too - not just the object.
void outOfRangeGone(Session& session, const net::UpdateBlock& block) {
    for (const auto guid : block.guids) {
        session.objectGone(guid);
    }
}

template <class Cache, class Packet, class Parser, class Key, class Report>
void cacheQueryResponse(Cache& cache, const Packet& packet, Parser parser, Key key, Report report,
                        std::string_view queryName) {
    auto value = parser(packet.payload);
    if (!value) {
        report(packet, queryName, value.error());
        return;
    }
    cache[key(*value)] = std::move(*value);
}

// Which speed a speed-change opcode refers to, as a member pointer rather than an index:
// `speedChange(op)` returns a `float MoveSpeeds::*` or nullopt. The field is then named at the
// call site (`m_vehicleState.speedsOf(guid, playerGuid()).*field`) and a wrong index cannot be written at all.
std::optional<float net::MoveSpeeds::*> speedChange(std::uint32_t op) {
    using namespace opcode;
    switch (op) {
    case SMSG_FORCE_WALK_SPEED_CHANGE:
    case MSG_MOVE_SET_WALK_SPEED:
    case SMSG_SPLINE_SET_WALK_SPEED: return &net::MoveSpeeds::walk;
    case SMSG_FORCE_RUN_SPEED_CHANGE:
    case MSG_MOVE_SET_RUN_SPEED:
    case SMSG_SPLINE_SET_RUN_SPEED: return &net::MoveSpeeds::run;
    case SMSG_FORCE_RUN_BACK_SPEED_CHANGE:
    case MSG_MOVE_SET_RUN_BACK_SPEED:
    case SMSG_SPLINE_SET_RUN_BACK_SPEED: return &net::MoveSpeeds::runBack;
    case SMSG_FORCE_SWIM_SPEED_CHANGE:
    case MSG_MOVE_SET_SWIM_SPEED:
    case SMSG_SPLINE_SET_SWIM_SPEED: return &net::MoveSpeeds::swim;
    case MSG_MOVE_SET_SWIM_BACK_SPEED:
    case SMSG_SPLINE_SET_SWIM_BACK_SPEED: return &net::MoveSpeeds::swimBack;
    case MSG_MOVE_SET_TURN_RATE:
    case SMSG_SPLINE_SET_TURN_RATE: return &net::MoveSpeeds::turnRate;
    default: return std::nullopt;
    }
}

// Whether a speed opcode carries the unit's MovementInfo before the speed: MSG_MOVE_SET_*_SPEED does
// (guid, MovementInfo, speed), SMSG_SPLINE_SET_*_SPEED does not (guid, speed). Named per opcode, so
// a new speed opcode cannot fall into the wrong layout by its number.
bool carriesMovementInfo(std::uint32_t op) {
    using namespace opcode;
    switch (op) {
    case MSG_MOVE_SET_WALK_SPEED:
    case MSG_MOVE_SET_RUN_SPEED:
    case MSG_MOVE_SET_RUN_BACK_SPEED:
    case MSG_MOVE_SET_SWIM_SPEED:
    case MSG_MOVE_SET_SWIM_BACK_SPEED:
    case MSG_MOVE_SET_TURN_RATE: return true;
    default: return false;
    }
}

// The acknowledgement of a forced speed change (only the four the handler table registers).
std::uint32_t speedAckOpcode(std::uint32_t op) {
    using namespace opcode;
    switch (op) {
    case SMSG_FORCE_WALK_SPEED_CHANGE: return CMSG_FORCE_WALK_SPEED_CHANGE_ACK;
    case SMSG_FORCE_RUN_SPEED_CHANGE: return CMSG_FORCE_RUN_SPEED_CHANGE_ACK;
    case SMSG_FORCE_RUN_BACK_SPEED_CHANGE: return CMSG_FORCE_RUN_BACK_SPEED_CHANGE_ACK;
    default: return CMSG_FORCE_SWIM_SPEED_CHANGE_ACK;
    }
}

} // namespace

std::expected<std::unique_ptr<Session>, std::string> Session::login(const LoginOptions& o) {
    auto s = connect(o);
    if (!s) {
        return s;
    }
    std::string name = o.character;
    if (name.empty()) {
        auto list = (*s)->characters();
        if (!list) {
            return std::unexpected(list.error());
        }
        if (list->empty()) {
            return std::unexpected("this account has no characters");
        }
        name = list->front().name;
    }
    if (auto entered = (*s)->enterWorld(name); !entered) {
        return std::unexpected(entered.error());
    }
    return s;
}

std::expected<std::unique_ptr<Session>, std::string> Session::connect(const LoginOptions& o) {
    auto logon = Logon::login(o);
    if (!logon) {
        return std::unexpected(logon.error().message);
    }
    const auto index = logon->defaultRealm(o);
    if (!index) {
        return std::unexpected(index.error());
    }
    return logon->connectTo(*index, o);
}

std::unique_ptr<Session> Session::overTransport(std::unique_ptr<Transport> transport, std::chrono::milliseconds timeout,
                                                Clock clock) {
    // private constructor
    std::unique_ptr<Session> session(new Session(std::move(transport), timeout, std::move(clock)));
    return session;
}

std::expected<std::vector<net::CharacterInfo>, std::string> Session::characters() {
    if (m_thread.joinable()) {
        return std::unexpected("already in the world");
    }
    send(opcode::CMSG_CHAR_ENUM);
    auto packet = receiveUntil(opcode::SMSG_CHAR_ENUM);
    if (!packet) {
        return std::unexpected(std::format("character list: {}", packet.error()));
    }
    return net::parseCharEnum(packet->payload);
}

std::expected<void, std::string> Session::createCharacter(const net::NewCharacter& character) {
    if (m_thread.joinable()) {
        return std::unexpected("already in the world");
    }
    send(opcode::CMSG_CHAR_CREATE, net::buildCharCreate(character));
    auto packet = receiveUntil(opcode::SMSG_CHAR_CREATE);
    if (!packet) {
        return std::unexpected(std::format("character create: {}", packet.error()));
    }
    const std::uint8_t code = packet->payload.empty() ? 0xFF : packet->payload.front();
    if (code != net::kCharCreateSuccess) {
        return std::unexpected(std::format("character create '{}' refused (code {:#x})", character.name, code));
    }
    return {};
}

std::expected<void, std::string> Session::enterWorld(std::string_view name) {
    if (m_thread.joinable()) {
        return std::unexpected("already in the world");
    }
    auto list = characters();
    if (!list) {
        return std::unexpected(list.error());
    }
    const auto chosen =
        std::ranges::find_if(*list, [&](const net::CharacterInfo& c) { return core::iequals(c.name, name); });
    if (chosen == list->end()) {
        return std::unexpected(std::format("no character named '{}'", name));
    }
    return enterWorld(*chosen);
}

std::expected<void, std::string> Session::enterWorld(const net::CharacterInfo& character) {
    if (m_thread.joinable()) {
        return std::unexpected("already in the world");
    }
    m_character = character;
    m_spells.setSelf(m_character.guid);

    core::ByteWriter login;
    login.put(m_character.guid);
    send(opcode::CMSG_PLAYER_LOGIN, login.data());
    // Anything that arrives before the world is verified is handled by the first update().
    std::vector<net::WorldPacket> early;
    auto verify = receiveUntil(opcode::SMSG_LOGIN_VERIFY_WORLD, &early);
    if (!verify) {
        return std::unexpected(std::format("entering the world: {}", verify.error()));
    }
    core::ByteReader r(verify->payload);
    m_mapId = r.getOr<std::uint32_t>(0);
    m_loginPosition = {.x = r.getOr<float>(0), .y = r.getOr<float>(0), .z = r.getOr<float>(0)};
    m_loginOrientation = r.getOr<float>(0);
    if (!r.ok()) {
        return std::unexpected("malformed SMSG_LOGIN_VERIFY_WORLD");
    }
    log::info("session: {} entered map {} at ({:.1f}, {:.1f}, {:.1f})", m_character.name, m_mapId, m_loginPosition.x,
              m_loginPosition.y, m_loginPosition.z);
    m_inbox = std::move(early);
    m_lastPing = now();
    startReceiving();
    return {};
}

std::expected<net::WorldPacket, std::string> Session::receiveUntil(std::uint32_t wanted,
                                                                   std::vector<net::WorldPacket>* others) {
    const auto deadline = std::chrono::steady_clock::now() + m_timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        auto p = m_world->receive();
        if (!p) {
            if (p.error() == net::kReceiveTimedOut && !m_world->broken()) {
                continue;
            }
            return std::unexpected(p.error());
        }
        p->received = now();
        if (p->opcode == wanted) {
            return std::move(*p);
        }
        if (p->opcode == opcode::SMSG_CHARACTER_LOGIN_FAILED) {
            core::ByteReader r(p->payload);
            return std::unexpected(std::format("character login failed (code {:#x})", r.getOr<std::uint8_t>(0)));
        }
        if (others != nullptr) {
            others->push_back(std::move(*p));
        }
    }
    return std::unexpected(std::format("timed out waiting for opcode {:#x}", wanted));
}

Session::~Session() {
    m_stop = true;
    if (m_world) {
        m_world->shutdown();
    }
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

std::uint32_t Session::now() const {
    // Never 0: some servers treat a zero client time as "unset".
    return 1 + static_cast<std::uint32_t>(
                   std::chrono::duration_cast<std::chrono::milliseconds>(m_clock() - m_epoch).count());
}

void Session::startReceiving() {
    m_thread = std::thread([this] { receiveLoop(); });
}

void Session::receiveLoop() {
    while (!m_stop) {
        auto p = m_world->receive();
        if (!p) {
            if (p.error() == net::kReceiveTimedOut && !m_world->broken()) {
                continue;
            }
            std::scoped_lock const lock(m_inboxMutex);
            m_threadError = m_stop ? "closed" : p.error();
            m_disconnected = true;
            return;
        }
        p->received = now();
        std::scoped_lock const lock(m_inboxMutex);
        m_inbox.push_back(std::move(*p));
    }
}

void Session::send(std::uint32_t op, std::span<const std::uint8_t> payload) {
    if (auto r = m_world->send(op, payload); !r) {
        if (!m_disconnected.exchange(true)) {
            log::error("session: send {:#x}: {}", op, r.error());
        }
        return;
    }
    ++m_stats.sent;
}

bool Session::update() {
    {
        std::scoped_lock const lock(m_inboxMutex);
        m_draining.swap(m_inbox);
        if (m_disconnected && m_disconnectReason.empty()) {
            m_disconnectReason = m_threadError;
        }
    }
    // Our rune regeneration rates, for the rune packets and our casts' rune lists among these.
    if (const auto* self = m_objects.find(playerGuid())) {
        RuneState::Regen regen{};
        for (std::size_t i = 0; i < regen.size(); ++i) {
            regen.at(i) = self->f32(static_cast<std::uint16_t>(net::uf::PLAYER_RUNE_REGEN_1 + i));
        }
        m_spells.setRuneRegen(regen);
    }
    for (const auto& p : m_draining) {
        if (m_observer) {
            m_observer(p);
        }
        handle(p);
    }
    m_stats.received += m_draining.size();
    m_draining.clear();
    finishBoarding(now());
    pumpLootRolls(); // the caches may have answered for a roll among these
    m_spellEvents = m_spells.takeEvents();
    m_auraUpdates = m_spells.takeAuraUpdates();
    m_spells.updateRunes(now());
    regenPredictedPower(now());
    checkLifeState(now());
    uploadConfigCaches(now(), false);

    if (const auto t = now(); t - m_lastPing >= kPingIntervalMs) {
        core::ByteWriter w;
        w.put(++m_pingSerial).put(std::uint32_t{0}); // serial, latency (not measured yet)
        send(opcode::CMSG_PING, w.data());
        m_lastPing = t;
    }
    if (m_disconnected && m_disconnectReason.empty()) {
        m_disconnectReason = "send failed";
    }
    return !m_disconnected;
}

void Session::addLoginStateHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    using namespace opcode;
    handlers.emplace(SMSG_SET_PROFICIENCY, &Session::onSetProficiency);
    handlers.emplace(SMSG_INITIALIZE_FACTIONS, &Session::onInitializeFactions);
    handlers.emplace(SMSG_SET_FORCED_REACTIONS, &Session::onSetForcedReactions);
    handlers.emplace(SMSG_SET_FACTION_STANDING, &Session::onSetFactionStanding);
    handlers.emplace(SMSG_SET_FACTION_ATWAR, &Session::onSetFactionAtWar);
    handlers.emplace(SMSG_BINDPOINTUPDATE, &Session::onBindPointUpdate);
    handlers.emplace(SMSG_TUTORIAL_FLAGS, &Session::onTutorialFlags);
    handlers.emplace(SMSG_MOTD, &Session::onMotd);
    handlers.emplace(SMSG_FEATURE_SYSTEM_STATUS, &Session::onFeatureSystemStatus);
    handlers.emplace(SMSG_TRIGGER_CINEMATIC, &Session::onTriggerCinematic);
    handlers.emplace(SMSG_ITEM_ENCHANT_TIME_UPDATE, &Session::onItemEnchantTime);
}

// The item answers that change the inventory's state: a refused move unlocks both guids, the item text is ready,
// and the banker has opened (T-0368).
void Session::addItemStateHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    handlers.emplace(opcode::SMSG_INVENTORY_CHANGE_FAILURE, &Session::onInventoryChangeFailure);
    handlers.emplace(opcode::SMSG_ITEM_TEXT_QUERY_RESPONSE, &Session::onItemTextResponse);
    handlers.emplace(opcode::SMSG_BANKER_ACTIVATE, &Session::onBankerActivate);
}

// The movement states the server imposes on us (root, knockback and the rest; the speeds are separate), and the
// ones it sets on any unit.
void Session::addMovementStateHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    handlers.emplace(opcode::SMSG_FORCE_MOVE_ROOT, &Session::onForcedRoot);
    handlers.emplace(opcode::SMSG_FORCE_MOVE_UNROOT, &Session::onForcedRoot);
    handlers.emplace(opcode::SMSG_MOVE_SET_COLLISION_HGT, &Session::onCollisionHeight);
    handlers.emplace(opcode::SMSG_MOVE_KNOCK_BACK, &Session::onKnockBack);
    for (const auto op : net::kForcedFlagOpcodes) {
        handlers.emplace(op, &Session::onForcedFlagChange);
    }
    for (const auto op : net::kSplineMoveStateOpcodes) {
        handlers.emplace(op, &Session::onSplineMoveState);
    }
    handlers.emplace(opcode::SMSG_DISMOUNT, &Session::onDismount);
}

void Session::addSpellHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    using namespace opcode;
    // The spell packets SpellState takes as they are: parse, then hand over.
    handlers.emplace(SMSG_INITIAL_SPELLS, &Session::onSpellPacket<net::parseInitialSpells, &SpellState::initialSpells>);
    handlers.emplace(SMSG_ACTION_BUTTONS, &Session::onSpellPacket<net::parseActionButtons, &SpellState::actionButtons>);
    handlers.emplace(SMSG_SPELL_START, &Session::onSpellStart);
    handlers.emplace(SMSG_SPELL_GO, &Session::onSpellGo);
    handlers.emplace(SMSG_CAST_FAILED, &Session::onSpellPacket<net::parseCastFailed, &SpellState::castFailed>);
    for (const auto op : {SMSG_SPELL_FAILURE, SMSG_SPELL_FAILED_OTHER}) {
        handlers.emplace(op, &Session::onSpellPacket<net::parseSpellFailure, &SpellState::spellFailure>);
    }
    handlers.emplace(MSG_CHANNEL_START, &Session::onUnitCastPacket<net::parseChannelStart, &SpellState::channelStart>);
    handlers.emplace(MSG_CHANNEL_UPDATE,
                     &Session::onUnitCastPacket<net::parseCastTimeChange, &SpellState::channelUpdate>);
    handlers.emplace(SMSG_SPELL_DELAYED,
                     &Session::onUnitCastPacket<net::parseCastTimeChange, &SpellState::spellDelayed>);
    handlers.emplace(SMSG_SPELL_COOLDOWN, &Session::onSpellPacket<net::parseSpellCooldown, &SpellState::spellCooldown>);
    handlers.emplace(SMSG_COOLDOWN_EVENT, &Session::onSpellPacket<net::parseCooldownEvent, &SpellState::cooldownEvent>);
    handlers.emplace(SMSG_CLEAR_COOLDOWN, &Session::onSpellPacket<net::parseCooldownEvent, &SpellState::clearCooldown>);
    handlers.emplace(SMSG_SPELLNONMELEEDAMAGELOG, &Session::onSpellDamage);
    handlers.emplace(SMSG_PERIODICAURALOG, &Session::onPeriodicLog);
    handlers.emplace(SMSG_AURA_UPDATE, &Session::onSpellPacket<parseAuraUpdate<false>, &SpellState::auraUpdate>);
    handlers.emplace(SMSG_AURA_UPDATE_ALL, &Session::onSpellPacket<parseAuraUpdate<true>, &SpellState::auraUpdate>);
    handlers.emplace(SMSG_RESYNC_RUNES, &Session::onSpellPacket<net::parseResyncRunes, &SpellState::resyncRunes>);
    handlers.emplace(SMSG_CONVERT_RUNE, &Session::onSpellPacket<net::parseConvertRune, &SpellState::convertRune>);
    handlers.emplace(SMSG_ADD_RUNE_POWER, &Session::onSpellPacket<net::parseAddRunePower, &SpellState::addRunePower>);
}

void Session::addGroupHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    using namespace opcode;
    handlers.emplace(SMSG_GROUP_LIST, &Session::onGroupList);
    handlers.emplace(SMSG_PARTY_MEMBER_STATS, &Session::onPartyMemberStats);
    handlers.emplace(SMSG_PARTY_MEMBER_STATS_FULL, &Session::onPartyMemberStats);
    handlers.emplace(SMSG_PARTY_COMMAND_RESULT, &Session::onPartyCommandResult);
}

void Session::addChatHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    addGmTicketHandlers(handlers);    // GM tickets (gm_ticket.cpp); 0x21B shares the chat notices' handler
    addAchievementHandlers(handlers); // achievements (achievement.cpp)
    using namespace opcode;
    handlers.emplace(SMSG_MESSAGECHAT, &Session::onChatMessage);
    handlers.emplace(SMSG_TEXT_EMOTE, &Session::onTextEmote);
    handlers.emplace(SMSG_GM_MESSAGECHAT, &Session::onGmChatMessage);
    handlers.emplace(SMSG_NOTIFICATION, &Session::onNotification);
    // The client's own notices for a chat that did not happen (a whisper nobody wants, a wrong
    // faction, a mute). They are what the client turns into an error box, so they belong in the
    // chat log too: without them a refused whisper looks like nothing at all.
    handlers.emplace(SMSG_CHAT_WRONG_FACTION, &Session::onChatNotice);
    handlers.emplace(SMSG_CHAT_PLAYER_NOT_FOUND, &Session::onChatNotice);
    handlers.emplace(SMSG_CHAT_RESTRICTED, &Session::onChatNotice);
    // Channels: the list we asked for, and the notices about joining and leaving.
    handlers.emplace(SMSG_CHANNEL_LIST, &Session::onChannelList);
    handlers.emplace(SMSG_CHANNEL_NOTIFY, &Session::onChannelNotify);
}

const std::flat_map<std::uint32_t, Session::Handler>& Session::handlers() {
    static const auto table = [] {
        using namespace opcode;
        std::flat_map<std::uint32_t, Handler> t;
        for (const auto op : kMoveOpcodes) {
            t.emplace(op, &Session::onMove);
        }
        t.emplace(SMSG_UPDATE_OBJECT, &Session::onUpdateObject);
        t.emplace(SMSG_COMPRESSED_UPDATE_OBJECT, &Session::onUpdateObject);
        t.emplace(SMSG_MONSTER_MOVE, &Session::onMonsterMove);
        t.emplace(SMSG_MONSTER_MOVE_TRANSPORT, &Session::onMonsterMove);
        t.emplace(SMSG_DESTROY_OBJECT, &Session::onDestroyObject);
        t.emplace(SMSG_TIME_SYNC_REQ, &Session::onTimeSync);
        t.emplace(SMSG_INIT_WORLD_STATES, &Session::onInitWorldStates);
        t.emplace(SMSG_UPDATE_WORLD_STATE, &Session::onUpdateWorldState);
        t.emplace(SMSG_WORLD_STATE_UI_TIMER_UPDATE, &Session::onWorldStateUiTimerUpdate);
        t.emplace(SMSG_WEATHER, &Session::onWeather);
        t.emplace(SMSG_LOGIN_SETTIMESPEED, &Session::onLoginTimeSpeed);
        t.emplace(SMSG_QUERY_TIME_RESPONSE, &Session::onQueryTimeResponse);
        t.emplace(SMSG_PLAYED_TIME, &Session::onPlayedTime);
        t.emplace(SMSG_INSTANCE_DIFFICULTY, &Session::onInstanceDifficulty);
        t.emplace(MSG_SET_DUNGEON_DIFFICULTY, &Session::onDungeonDifficulty);
        t.emplace(SMSG_SET_PHASE_SHIFT, &Session::onPhaseShift);
        addLoginStateHandlers(t);
        t.emplace(SMSG_PLAY_OBJECT_SOUND, &Session::onObjectSound);
        t.emplace(MSG_MOVE_TELEPORT_ACK, &Session::onTeleport);
        t.emplace(SMSG_LOGOUT_RESPONSE, &Session::onLogoutResponse);
        t.emplace(SMSG_LOGOUT_COMPLETE, &Session::onLogoutComplete);
        t.emplace(SMSG_LOGOUT_CANCEL_ACK, &Session::onLogoutCancelAck);
        t.emplace(SMSG_TRANSFER_PENDING, &Session::onTransferPending);
        t.emplace(SMSG_NEW_WORLD, &Session::onNewWorld);
        for (const auto op : {
                 SMSG_FORCE_WALK_SPEED_CHANGE,
                 SMSG_FORCE_RUN_SPEED_CHANGE,
                 SMSG_FORCE_RUN_BACK_SPEED_CHANGE,
                 SMSG_FORCE_SWIM_SPEED_CHANGE,
             }) {
            t.emplace(op, &Session::onForcedSpeedChange);
        }
        t.emplace(SMSG_ACCOUNT_DATA_TIMES, &Session::onAccountDataTimes);
        t.emplace(SMSG_UPDATE_ACCOUNT_DATA, &Session::onUpdateAccountData);
        t.emplace(SMSG_SET_FLAT_SPELL_MODIFIER, &Session::onSpellModifier);
        t.emplace(SMSG_SET_PCT_SPELL_MODIFIER, &Session::onSpellModifier);
        t.emplace(SMSG_PET_SPELLS, &Session::onPetSpells);
        addMovementStateHandlers(t);
        addVehicleHandlers(t);
        addLootHandlers(t);
        addGroupHandlers(t);
        addNpcHandlers(t);
        addQuestHandlers(t);
        addItemStateHandlers(t);
        t.emplace(opcode::SMSG_EQUIPMENT_SET_LIST, &Session::onEquipmentSetList);
        t.emplace(opcode::SMSG_EQUIPMENT_SET_SAVED, &Session::onEquipmentSetSaved);
        t.emplace(opcode::SMSG_EQUIPMENT_SET_USE_RESULT, &Session::onEquipmentSetUseResult);
        for (const auto op : {
                 MSG_MOVE_SET_WALK_SPEED,
                 MSG_MOVE_SET_RUN_SPEED,
                 MSG_MOVE_SET_RUN_BACK_SPEED,
                 MSG_MOVE_SET_SWIM_SPEED,
                 MSG_MOVE_SET_SWIM_BACK_SPEED,
                 MSG_MOVE_SET_TURN_RATE,
                 SMSG_SPLINE_SET_WALK_SPEED,
                 SMSG_SPLINE_SET_RUN_SPEED,
                 SMSG_SPLINE_SET_RUN_BACK_SPEED,
                 SMSG_SPLINE_SET_SWIM_SPEED,
                 SMSG_SPLINE_SET_SWIM_BACK_SPEED,
                 SMSG_SPLINE_SET_TURN_RATE,
             }) {
            t.emplace(op, &Session::onUnitSpeed);
        }
        t.emplace(SMSG_NAME_QUERY_RESPONSE, &Session::onNameQueryResponse);
        t.emplace(SMSG_CREATURE_QUERY_RESPONSE, &Session::onCreatureQueryResponse);
        t.emplace(SMSG_ITEM_QUERY_SINGLE_RESPONSE, &Session::onItemQueryResponse);
        t.emplace(SMSG_GAMEOBJECT_QUERY_RESPONSE, &Session::onGameObjectQueryResponse);
        t.emplace(SMSG_GUILD_QUERY_RESPONSE, &Session::onGuildQueryResponse);
        t.emplace(SMSG_PET_NAME_QUERY_RESPONSE, &Session::onPetNameQueryResponse);
        t.emplace(SMSG_ATTACKSTART, &Session::onAttackStart);
        t.emplace(SMSG_THREAT_UPDATE, &Session::onThreatUpdate);
        t.emplace(SMSG_HIGHEST_THREAT_UPDATE, &Session::onThreatUpdate);
        t.emplace(SMSG_THREAT_CLEAR, &Session::onThreatClear);
        t.emplace(SMSG_THREAT_REMOVE, &Session::onThreatRemove);
        t.emplace(SMSG_AI_REACTION, &Session::onAiReaction);
        t.emplace(SMSG_EMOTE, &Session::onEmote);
        t.emplace(SMSG_ATTACKSTOP, &Session::onAttackStop);
        t.emplace(SMSG_ATTACKERSTATEUPDATE, &Session::onAttackerStateUpdate);
        for (const auto op : {
                 SMSG_ATTACKSWING_NOTINRANGE,
                 SMSG_ATTACKSWING_BADFACING,
                 SMSG_ATTACKSWING_DEADTARGET,
                 SMSG_ATTACKSWING_CANT_ATTACK,
             }) {
            t.emplace(op, &Session::onSwingError);
        }
        t.emplace(SMSG_CANCEL_COMBAT, &Session::onCancelCombat);
        t.emplace(SMSG_CANCEL_AUTO_REPEAT, &Session::onCancelAutoRepeat);
        t.emplace(SMSG_POWER_UPDATE, &Session::onPowerUpdate);
        // The small logs around the character: experience, a discovered area, an item pushed into
        // our bags, an enchantment.
        t.emplace(SMSG_LOG_XPGAIN, &Session::onLogXpGain);
        t.emplace(SMSG_EXPLORATION_EXPERIENCE, &Session::onExplorationExperience);
        t.emplace(SMSG_ITEM_PUSH_RESULT, &Session::onItemPushResult);
        t.emplace(SMSG_ENCHANTMENTLOG, &Session::onEnchantmentLog);
        // The two that feed the damage text next to the swings.
        t.emplace(SMSG_ENVIRONMENTAL_DAMAGE_LOG, &Session::onEnvironmentalDamage);
        t.emplace(SMSG_SPELLENERGIZELOG, &Session::onEnergizeLog);
        t.emplace(SMSG_RESURRECT_REQUEST, &Session::onResurrectRequest);
        t.emplace(SMSG_DEATH_RELEASE_LOC, &Session::onDeathReleaseLocation);
        t.emplace(SMSG_CORPSE_RECLAIM_DELAY, &Session::onCorpseReclaimDelay);
        t.emplace(MSG_CORPSE_QUERY, &Session::onCorpseQuery);
        t.emplace(SMSG_PRE_RESURRECT, &Session::onPreResurrect);
        t.emplace(SMSG_START_MIRROR_TIMER, &Session::onStartMirrorTimer);
        t.emplace(SMSG_PAUSE_MIRROR_TIMER, &Session::onPauseMirrorTimer);
        t.emplace(SMSG_STOP_MIRROR_TIMER, &Session::onStopMirrorTimer);
        addSpellHandlers(t);
        addChatHandlers(t);
        return t;
    }();
    return table;
}

void Session::handle(const net::WorldPacket& p) {
    const auto& table = handlers();
    // The time it arrived, as the client hands its handlers (a packet that waited in the queue, say while
    // the world loaded, still starts a transport's clock or a spline from when it came).
    const std::uint32_t time = p.received != 0 ? p.received : now();
    if (const auto it = table.find(p.opcode); it != table.end()) {
        (this->*it->second)(p, time);
    }
}

void Session::parseError(const net::WorldPacket& p, std::string_view what, std::string_view error) {
    ++m_stats.parseErrors;
    log::warn("session: {} ({:#x}): {}", what, p.opcode, error);
}

void Session::askForCreatedObject(const net::UpdateBlock& block) {
    const auto* object = m_objects.find(block.guid);
    if (object == nullptr) {
        return;
    }
    // An item the server shows us (ours: worn, carried, in the bank) - the original client asks for its record
    // as the object is made, so the spell checks and tooltips have it before anyone looks.
    if (object->type() == net::ObjectTypeId::Item || object->type() == net::ObjectTypeId::Container) {
        itemStats(object->u32(net::uf::OBJECT_FIELD_ENTRY));
        // Item_AddToNameTable (0x0070AA40) once in the world: one of ours a quest needs asks the givers again.
        if (m_gameUiInWorld && ownItem(*object)) {
            questItemChanged(object->u32(net::uf::OBJECT_FIELD_ENTRY));
        }
    }
    // A player, ours too, asks for its name as it is made: CGPlayer_C's post-init (0x006E8280) calls
    // CGUnit_C_GetDisplayName (0x0072A000) right after the unit's (0x0073FCC0), which queries the name cache.
    // The original's capture shows the CMSG_NAME_QUERY in the same frame as the create (T-0373).
    if (object->type() == net::ObjectTypeId::Player) {
        (void)playerName(block.guid);
    }
    // A unit asks for its creature record as it is made: CGUnit_C's constructor (0x0073F660) calls
    // CGUnit_C_ResolveDisplay (0x0072D940), which gets the entry's record from the creature cache
    // (0x0067B6A0) with the callback 0x0072CDE0 that stores it at unit +0x964 - when OBJECT_FIELD_TYPE
    // is 9 (OBJECT|UNIT). The cache sends CMSG_CREATURE_QUERY for the first unit with an entry, and only
    // registers callbacks for later units of that entry, so one query per entry in the create batch
    // (T-0378). A player's OBJECT_FIELD_TYPE has the PLAYER bit, so it does not ask here.
    if (object->u32(net::uf::OBJECT_FIELD_TYPE) == 9) {
        (void)creatureName(object->u32(net::uf::OBJECT_FIELD_ENTRY), block.guid);
    }
    // A gameobject asks for its data fields as it is made: ClntObjMgr_PostInitObject 0x004D63B0 dispatches type 5
    // to CGGameObject_C_PostInit 0x00712F30, which gets OBJECT_FIELD_ENTRY's record from the gameobject cache
    // 0x0067BD40 (also 0x00713130 on activation). The first get for an entry sends CMSG_GAMEOBJECT_QUERY, later
    // ones only add a waiter. MoTransports use its TaxiPath, speed and acceleration; the other types have their
    // own data fields, but ask for the same record (T-0520).
    if (object->type() == net::ObjectTypeId::GameObject) {
        (void)gameObjectStats(object->u32(net::uf::OBJECT_FIELD_ENTRY), block.guid);
    }
    // A quest giver asks for its "!"/"?" as it is made (vtable +0x50: 0x00729F40 for units, 0x007111A0 for
    // game objects -> CMSG_QUESTGIVER_STATUS_QUERY); the captures show one per giver after entering the world.
    // A giver hostile to us has its status cleared instead (requestQuestGiverStatus). A flight master asks for its
    // taxi node there too (CMSG_TAXINODE_STATUS_QUERY, 0x006D5130).
    if (block.guid != playerGuid() &&
        (object::isQuestGiver(*object) ||
         (object::isUnit(*object) && (object->u32(net::uf::UNIT_NPC_FLAGS) & kNpcFlagFlightMaster) != 0))) {
        requestQuestGiverStatus(*object);
    }
}

// orig: CGPlayer_C_ctor 0x006E6B40 asks for our played time when our player is made, not to be shown (0x006E6E27); the
// bound items' trade window reads it (0x006CF440).
void Session::askForPlayedTime(const net::UpdateBlock& created) {
    if (created.guid == playerGuid()) {
        const std::array<std::uint8_t, 1> hidden{0};
        send(opcode::CMSG_PLAYED_TIME, hidden);
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) packet dispatch with predicted-power hooks
void Session::onUpdateObject(const net::WorldPacket& p, std::uint32_t now) {
    auto blocks = net::parseUpdatePacket(p.opcode, p.payload);
    if (!blocks) {
        {
            parseError(p, "update object", blocks.error());
        }
        return;
    }
    for (const auto& b : *blocks) {
        if (b.type == net::UpdateType::OutOfRange) {
            outOfRangeGone(*this, b);
            continue;
        }
        // The field callbacks run as each block is applied, so a later block sees what an earlier one did.
        mountDisplayChanged(b);
        const auto triggers = questGiverTriggers(b);
        m_objects.apply(b, now);
        runQuestGiverTriggers(triggers);
        vehicleBlockApplied(b);
        if (b.type == net::UpdateType::Values || b.type == net::UpdateType::CreateObject ||
            b.type == net::UpdateType::CreateObject2) {
            initPredictedPower(b.guid);
            if (b.type == net::UpdateType::Values) {
                for (const auto& [index, value] : b.values) {
                    if (index >= net::uf::UNIT_FIELD_POWER1 && index <= net::uf::UNIT_FIELD_POWER7) {
                        notePowerFieldChanged(b.guid, static_cast<int>(index - net::uf::UNIT_FIELD_POWER1), value, now);
                    } else if (index >= net::uf::UNIT_FIELD_MAXPOWER1 && index <= net::uf::UNIT_FIELD_MAXPOWER7) {
                        noteMaxPowerFieldChanged(b.guid, static_cast<int>(index - net::uf::UNIT_FIELD_MAXPOWER1), now);
                    } else if (index == net::uf::UNIT_FIELD_BYTES_0) {
                        notePowerTypeChanged(b.guid, now);
                    }
                }
            }
        }
    }
    for (const auto& b : *blocks) {
        if (b.type == net::UpdateType::CreateObject || b.type == net::UpdateType::CreateObject2) {
            askForPlayedTime(b);
            askForCreatedObject(b);
            m_lootLists.erase(b.guid); // a new unit starts without looters (0x0073F660 zeroes +0xC40/+0xC48)
        }
        if (b.guid != playerGuid() || !b.movement || !b.movement->movement) {
            continue;
        }
        // Our own LIVING block carries the speeds the server wants us to move at.
        m_vehicleState.setMoverSpeeds(b.movement->speeds);
        if (b.type != net::UpdateType::CreateObject && b.type != net::UpdateType::CreateObject2) {
            continue;
        }
        m_trajectoryCounter = static_cast<std::uint32_t>(playerGuid()); // orig: 0x006E6B40 -> 0x007FE510
        // Our own create block places the player, as in the original client: SMSG_LOGIN_VERIFY_WORLD's
        // position is only used there when it names another map (orig: 0x00403DE0). A pending map
        // change wins: the server creates us again once the new map is loaded.
        const auto& m = *b.movement->movement;
        // The movement state comes with it: the client keeps Root, CanFly, WaterWalking and Hover as the
        // flags of its mover's MovementInfo, which SMSG_FORCE_MOVE_* / SMSG_MOVE_* set and clear, and
        // builds the mover afresh from this block after a map change (SMSG_NEW_WORLD destroys every
        // object, ours too). Keeping the old state instead froze a player that had been rooted (killed)
        // before a teleport and never got an unroot (T-0074).
        if (const auto flags = m.flags & kServerMoverFlags; flags != m_vehicleState.moverFlags()) {
            log::debug("session: our create block says our movement flags are {:#x}", flags);
            m_vehicleState.setMoverFlags(flags);
        }
        if (m.position.x == 0 && m.position.y == 0 && m.position.z == 0) {
            log::warn("session: the server put us at the map origin (re-login during a logout countdown? "
                      "docs/re/server-quirks.md)");
        }
        // The transport block of a create block is in the transport's frame (orig: CGUnit_C_PostInit 0x0073FCC0 ->
        // 0x006EA520 copies it into CMovement before setting its GUID). Keep it for the app: after a map change the
        // new transport does not exist yet when the block arrives (T-0423).
        m_serverTransport = m.transport;
        if (m_serverTransport) {
            log::debug("session: our create block puts us on transport {:#x} at ({:.2f}, {:.2f}, {:.2f})",
                       m_serverTransport->guid, m_serverTransport->offset.x, m_serverTransport->offset.y,
                       m_serverTransport->offset.z);
        }
        if (!m_teleport || !m_teleport->newMap) {
            m_teleport =
                Teleport{.mapId = m_mapId, .position = m.position, .orientation = m.orientation, .newMap = false};
        }
    }
}

void Session::onMove(const net::WorldPacket& p, std::uint32_t now) {
    auto move = net::parseMove(p.payload, p.opcode);
    if (!move) {
        {
            parseError(p, "move", move.error());
        }
        return;
    }
    // MSG_MOVE_KNOCK_BACK: the client also queues the knockback on that unit (FUN_006F0E30, move event 0x22, the
    // same FUN_006E9FF0 as ours); its MovementInfo, the unit's ack, already carries the jump that starts, so the
    // MovementInfo alone places it.
    m_objects.applyMove(move->guid, move->movement, now);
}

void Session::onMonsterMove(const net::WorldPacket& p, std::uint32_t now) {
    auto move = net::parseMonsterMove(p.payload, p.opcode == opcode::SMSG_MONSTER_MOVE_TRANSPORT);
    if (!move) {
        {
            parseError(p, "monster move", move.error());
        }
        return;
    }
    if (move->guid == playerGuid() && move->transport) {
        // Onto a vehicle seat (docs/re/vehicles.md): the path is in the vehicle's frame, our object stays where it was.
        startBoarding(*move, now);
        return;
    }
    m_objects.applyMonsterMove(*move, now);
    if (move->guid == playerGuid()) {
        m_selfSpline = move->splineId; // a later one replaces it (Charge sends two)
        m_selfSplineFlags = move->flags;
    }
}

void Session::objectGone(std::uint64_t guid) {
    m_objects.destroy(guid);
    m_spells.forget(guid); // casts and channels, and the auras the app's AuraFades follows
    // The client keeps a unit's attack target on the unit itself, so it goes with the object.
    m_attacks.erase(guid);
    m_attackHands.erase(guid); // the last swung hand lives on the unit too (T-0459)
    m_swings.erase(guid);
    m_threatState.lists.erase(guid);
    // The quest-giver and taxi-node status live on the unit, as does its looter list (+0xC40/+0xC48).
    m_questGiverStatus.erase(guid);
    m_taxiNodeStatus.erase(guid);
    m_lootLists.erase(guid);
    m_predictedPower.erase(guid);
    // The control bit, vehicle id and parked movement state are on the unit too (0x0071C930,
    // docs/re/vehicles.md): a guid that comes back must not still look controlled. The mover is left
    // alone here; applyControl owns that transition.
    m_vehicleState.forget(guid);
    // An aura update for this guid in the same batch must not resurrect the app's per-unit visuals after the
    // object presenter has forgotten it (SpellState::forget drops the queued update too).
    std::erase(m_auraUpdates, guid);
    // Our own player going away stops every mirror timer (0x006E6020 -> MirrorTimer_StopAll 0x00513EA0).
    if (guid == playerGuid()) {
        m_mirrorTimers = {};
    }
}

void Session::onDestroyObject(const net::WorldPacket& p, std::uint32_t) {
    auto destroyed = net::parseDestroyObject(p.payload);
    if (!destroyed) {
        {
            parseError(p, "destroy object", destroyed.error());
        }
        return;
    }
    // One of our items going: its destructor (0x0070AFC0) asks the givers again when a quest needs it.
    const auto* gone = m_objects.find(destroyed->guid);
    const std::uint32_t ownEntry = gone != nullptr && ownItem(*gone) ? gone->u32(net::uf::OBJECT_FIELD_ENTRY) : 0;
    objectGone(destroyed->guid);
    if (ownEntry != 0) {
        questItemChanged(ownEntry);
    }
}

const net::PlayerName* Session::playerName(std::uint64_t guid) {
    if (guid == 0) {
        return nullptr;
    }
    return cachedQuery(m_playerNames, guid, [&] { send(opcode::CMSG_NAME_QUERY, net::buildNameQuery(guid)); });
}

const net::CreatureName* Session::creatureName(std::uint32_t entry, std::uint64_t guid) {
    if (entry == 0) {
        return nullptr;
    }
    return cachedQuery(m_creatureNames, entry,
                       [&] { send(opcode::CMSG_CREATURE_QUERY, net::buildCreatureQuery(entry, guid)); });
}

const net::ItemStats* Session::itemStats(std::uint32_t entry) {
    if (entry == 0) {
        return nullptr;
    }
    return cachedQuery(m_items, entry, [&] { send(opcode::CMSG_ITEM_QUERY_SINGLE, net::buildItemQuery(entry)); });
}

bool Session::itemQueryPending(std::uint32_t entry) const {
    const auto it = m_items.find(entry);
    return it != m_items.end() && !it->second;
}

bool Session::creatureQueryPending(std::uint32_t entry) const {
    const auto it = m_creatureNames.find(entry);
    return it != m_creatureNames.end() && !it->second;
}

const net::ItemStats* Session::cachedItemStats(std::uint32_t entry) const {
    const auto it = m_items.find(entry);
    return it != m_items.end() && it->second && it->second->found ? &*it->second : nullptr;
}

const net::GameObjectStats* Session::gameObjectStats(std::uint32_t entry, std::uint64_t guid) {
    if (entry == 0) {
        return nullptr;
    }
    return cachedQuery(m_gameObjectStats, entry,
                       [&] { send(opcode::CMSG_GAMEOBJECT_QUERY, net::buildGameObjectQuery(entry, guid)); });
}

const net::GuildInfo* Session::guildInfo(std::uint32_t guildId) {
    if (guildId == 0) {
        return nullptr;
    }
    return cachedQuery(m_guildInfos, guildId, [&] { send(opcode::CMSG_GUILD_QUERY, net::buildGuildQuery(guildId)); });
}

const net::PetName* Session::petName(std::uint32_t petNumber, std::uint64_t guid) {
    if (petNumber == 0) {
        return nullptr;
    }
    return cachedQuery(m_petNames, petNumber,
                       [&] { send(opcode::CMSG_PET_NAME_QUERY, net::buildPetNameQuery(petNumber, guid)); });
}

void Session::setSelection(std::uint64_t guid) { send(opcode::CMSG_SET_SELECTION, net::buildSetSelection(guid)); }

void Session::onNameQueryResponse(const net::WorldPacket& p, std::uint32_t) {
    cacheQueryResponse(
        m_playerNames, p, net::parseNameQueryResponse, [](const auto& value) { return value.guid; },
        [this](const auto& packet, auto name, const auto& error) { parseError(packet, name, error); }, "name query");
}

void Session::onCreatureQueryResponse(const net::WorldPacket& p, std::uint32_t) {
    cacheQueryResponse(
        m_creatureNames, p, net::parseCreatureQueryResponse, [](const auto& value) { return value.entry; },
        [this](const auto& packet, auto name, const auto& error) { parseError(packet, name, error); },
        "creature query");
}

// orig: 0x006354D0 -> ItemStats::Read @ 0x0098D910.
void Session::onItemQueryResponse(const net::WorldPacket& p, std::uint32_t) {
    cacheQueryResponse(
        m_items, p, net::parseItemQueryResponse, [](const auto& value) { return value.entry; },
        [this](const auto& packet, auto name, const auto& error) { parseError(packet, name, error); }, "item query");
}

void Session::onGameObjectQueryResponse(const net::WorldPacket& p, std::uint32_t) {
    cacheQueryResponse(
        m_gameObjectStats, p, net::parseGameObjectQueryResponse, [](const auto& value) { return value.entry; },
        [this](const auto& packet, auto name, const auto& error) { parseError(packet, name, error); },
        "gameobject query");
}

void Session::onGuildQueryResponse(const net::WorldPacket& p, std::uint32_t) {
    cacheQueryResponse(
        m_guildInfos, p, net::parseGuildQueryResponse, [](const auto& value) { return value.id; },
        [this](const auto& packet, auto name, const auto& error) { parseError(packet, name, error); }, "guild query");
}

void Session::onPetNameQueryResponse(const net::WorldPacket& p, std::uint32_t) {
    cacheQueryResponse(
        m_petNames, p, net::parsePetNameQueryResponse, [](const auto& value) { return value.number; },
        [this](const auto& packet, auto name, const auto& error) { parseError(packet, name, error); },
        "pet name query");
}

// The original stores the status on the object (0x00744400, +0x90), so a guid it cannot find, or an object
// that is no quest giver, is dropped (0x006D11C0 / 0x006D1230); the entry goes with it (onDestroyObject).
void Session::setQuestGiverStatus(const net::QuestGiverStatus& giver) {
    const auto* o = m_objects.find(giver.guid);
    if (o != nullptr && object::isQuestGiver(*o)) {
        m_questGiverStatus[giver.guid] = giver.status;
    }
}

// orig: 0x006D7F10 -> 0x006D11C0 (SMSG_QUESTGIVER_STATUS).
void Session::onQuestGiverStatus(const net::WorldPacket& p, std::uint32_t) {
    auto giver = net::parseQuestGiverStatus(p.payload);
    if (!giver) {
        parseError(p, "quest giver status", giver.error());
        return;
    }
    setQuestGiverStatus(*giver);
}

// orig: 0x006D7F10 -> 0x006D1230 (SMSG_QUESTGIVER_STATUS_MULTIPLE). AzerothCore pushes it after login and answers
// CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY with it; the original sends that query only on quest events (T-0276).
void Session::onQuestGiverStatusMultiple(const net::WorldPacket& p, std::uint32_t) {
    auto givers = net::parseQuestGiverStatusMultiple(p.payload);
    if (!givers) {
        parseError(p, "quest giver status list", givers.error());
        return;
    }
    for (const auto& giver : *givers) {
        setQuestGiverStatus(giver);
    }
}

// orig: 0x006D5FC0 (SMSG_TAXINODE_STATUS, from ClientServices_HandleChatNotice 0x006E2E90): kept on a unit with
// UNIT_NPC_FLAGS 0x2000 only, as 7 for a node we do not know and 0 for one we do; then vtable +0x54 redraws the
// marker (not drawn yet, as the quest-giver marker). Without our player the packet is dropped (0x004038F0).
void Session::onTaxiNodeStatus(const net::WorldPacket& p, std::uint32_t) {
    constexpr std::uint8_t kMarkerUnknownNode = 7;
    const auto read = net::parseTaxiNodeStatus(p.payload);
    if (read.truncated) {
        parseError(p, "taxi node status", "truncated, read as the client does (zeros past the end)");
    }
    const auto* o = m_objects.find(read.status.guid);
    if (m_objects.find(playerGuid()) == nullptr || o == nullptr || !object::isUnit(*o) ||
        (o->u32(net::uf::UNIT_NPC_FLAGS) & kNpcFlagFlightMaster) == 0) {
        return;
    }
    m_taxiNodeStatus[read.status.guid] = read.status.known != 0 ? 0 : kMarkerUnknownNode;
}

std::uint8_t Session::taxiNodeStatus(std::uint64_t npc) const {
    const auto it = m_taxiNodeStatus.find(npc);
    return it == m_taxiNodeStatus.end() ? 0 : it->second;
}

std::uint8_t Session::questGiverStatus(std::uint64_t npc) const {
    const auto it = m_questGiverStatus.find(npc);
    return it == m_questGiverStatus.end() ? 0 : it->second;
}

void Session::onInitWorldStates(const net::WorldPacket& p, std::uint32_t) {
    auto states = net::parseInitWorldStates(p.payload);
    if (!states) {
        parseError(p, "init world states", states.error());
        return;
    }
    m_worldState.init = *states;
    m_worldState.states.clear();
    for (const auto& state : states->states) {
        m_worldState.states.insert_or_assign(state.id, state.value);
    }
}

void Session::onUpdateWorldState(const net::WorldPacket& p, std::uint32_t) {
    auto state = net::parseUpdateWorldState(p.payload);
    if (!state) {
        parseError(p, "update world state", state.error());
        return;
    }
    m_worldState.states.insert_or_assign(state->id, state->value);
}

void Session::onWorldStateUiTimerUpdate(const net::WorldPacket& p, std::uint32_t) {
    parseAndStore(p, net::parseWorldStateUiTimerUpdate, m_worldState.uiTimerTime, "world state UI timer update");
}

void Session::onWeather(const net::WorldPacket& p, std::uint32_t) {
    parseAndStore(p, net::parseWeather, m_worldState.weather, "weather");
}

void Session::onLoginTimeSpeed(const net::WorldPacket& p, std::uint32_t) {
    parseAndStore(p, net::parseLoginTimeSpeed, m_worldState.gameTime, "login time speed");
    if (m_worldState.gameTime.has_value()) {
        m_worldState.gameTimeAt = m_clock();
    }
}

void Session::onQueryTimeResponse(const net::WorldPacket& p, std::uint32_t) {
    parseAndStore(p, net::parseQueryTimeResponse, m_loginState.queryTimeResponse, "query time response");
}

void Session::onPlayedTime(const net::WorldPacket& p, std::uint32_t now) {
    parseAndStore(p, net::parsePlayedTime, m_loginState.playedTime, "played time");
    m_loginState.playedTimeAt = now;
}

// orig: 0x006E6330's 0x1EB case: u64 item, u32 slot, u32 seconds, u64 player. The item's end clock for the slot becomes
// now + seconds * 1000, 0 for none (0x007070E0). Not done: for an item we do not have yet the client keeps the update
// until it comes (0x006E61B0); we set the clock at once, which differs only by how late the item comes.
void Session::onItemEnchantTime(const net::WorldPacket& p, std::uint32_t now) {
    core::ByteReader r(p.payload);
    const auto item = r.getOr<std::uint64_t>(0);
    const auto slot = r.getOr<std::uint32_t>(0);
    const auto seconds = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        parseError(p, "item enchant time", "short packet");
        return;
    }
    m_loginState.enchantEnds[{item, slot}] = static_cast<std::int32_t>(seconds) < 1 ? 0 : now + (seconds * 1000);
}

std::uint32_t Session::enchantTimeLeft(std::uint64_t item, std::uint32_t slot) const {
    const auto it = m_loginState.enchantEnds.find({item, slot});
    if (it == m_loginState.enchantEnds.end() || it->second == 0) {
        return 0;
    }
    const auto left = static_cast<std::int32_t>(it->second - now());
    return left > 0 ? static_cast<std::uint32_t>(left) : 0;
}

// orig: 0x006CF440: the total from SMSG_PLAYED_TIME plus the seconds since it came; 0 before it came.
std::uint32_t Session::playedSeconds() const {
    const auto& played = m_loginState.playedTime;
    return played ? played->totalSeconds + ((now() - m_loginState.playedTimeAt) / 1000) : 0;
}

void Session::onInstanceDifficulty(const net::WorldPacket& p, std::uint32_t) {
    parseAndStore(p, net::parseInstanceDifficulty, m_loginState.instanceDifficulty, "instance difficulty");
}

void Session::onDungeonDifficulty(const net::WorldPacket& p, std::uint32_t) {
    parseAndStore(p, net::parseDungeonDifficulty, m_loginState.dungeonDifficulty, "dungeon difficulty");
}

void Session::onPhaseShift(const net::WorldPacket& p, std::uint32_t) {
    parseAndStore(p, net::parsePhaseShift, m_loginState.phaseMask, "phase shift");
}

void Session::onSetProficiency(const net::WorldPacket& p, std::uint32_t) {
    auto proficiency = net::parseSetProficiency(p.payload);
    if (!proficiency) {
        parseError(p, "set proficiency", proficiency.error());
        return;
    }
    m_loginState.proficiencies[proficiency->itemClass] = proficiency->subclassMask;
    log::debug("session: proficiency in item class {} is {:#x}", proficiency->itemClass, proficiency->subclassMask);
}

void Session::onInitializeFactions(const net::WorldPacket& p, std::uint32_t) {
    auto factions = net::parseInitializeFactions(p.payload);
    if (!factions) {
        parseError(p, "initialize factions", factions.error());
        return;
    }
    // The client overwrites the records the packet has and keeps the rest (0x005D2E30).
    std::ranges::copy(factions->standings, m_loginState.factionStandings.begin());
    ++m_reputationVersion;    // the client rebuilds the visible list here (0x005D2BC0)
    computeReputationBases(); // 0x005D2BC0
}

void Session::onSetForcedReactions(const net::WorldPacket& p, std::uint32_t) {
    auto reactions = net::parseSetForcedReactions(p.payload);
    if (!reactions) {
        parseError(p, "set forced reactions", reactions.error());
        return;
    }
    // The client replaces the whole table (0x005D15D0 sets its count and rewrites every pair): an
    // empty packet removes every forced reaction.
    m_loginState.forcedReactions = std::move(*reactions);
    // Then 0x0071F8F0 on our player, when there is one: the givers are asked again.
    if (m_objects.find(playerGuid()) != nullptr) {
        unitReactionChanged(playerGuid());
    }
}

void Session::onBindPointUpdate(const net::WorldPacket& p, std::uint32_t) {
    auto bind = net::parseBindPointUpdate(p.payload);
    if (!bind) {
        parseError(p, "bind point update", bind.error());
        return;
    }
    m_loginState.bindPoint = *bind;
    log::debug("session: hearthstone is at map {} area {} ({}, {}, {})", bind->map, bind->area, bind->x, bind->y,
               bind->z);
}

void Session::onTutorialFlags(const net::WorldPacket& p, std::uint32_t) {
    auto flags = net::parseTutorialFlags(p.payload);
    if (!flags) {
        parseError(p, "tutorial flags", flags.error());
        return;
    }
    m_loginState.tutorialFlags = *flags;
    m_tutorialFlagsReceived = !p.payload.empty();
}

// orig: 0x00530840 reads DAT_00BD1AE0 (the bit count the flags packet set) before touching a bit; no
// flags packet yet means the client does nothing. With showTutorials on it calls TutorialPopup, fires
// TUTORIAL_TRIGGER(index + 1) (0x175) and only then sets the bit (0x00530840); with it off it sets the bit
// and sends CMSG_TUTORIAL (0x00530450), leaving no event to fire. openwow has no TutorialPopup frame.
bool Session::triggerTutorial(std::uint8_t index, bool showTutorials) {
    if (!m_tutorialFlagsReceived) {
        return false;
    }
    const auto& word = m_loginState.tutorialFlags[index / 32];
    const std::uint32_t bit = 1U << (index % 32);
    if ((word & bit) != 0) {
        return false;
    }
    if (!showTutorials) {
        confirmTutorial(index);
        core::ByteWriter w;
        w.put(static_cast<std::uint32_t>(index));
        send(opcode::CMSG_TUTORIAL, w.data());
        return false;
    }
    return true;
}

void Session::confirmTutorial(std::uint8_t index) {
    auto& word = m_loginState.tutorialFlags[index / 32];
    word |= 1U << (index % 32);
}

void Session::onMotd(const net::WorldPacket& p, std::uint32_t now) {
    auto lines = net::parseMotd(p.payload);
    if (!lines) {
        parseError(p, "motd", lines.error());
        return;
    }
    m_loginState.motd = std::move(*lines);
    // The original shows the MOTD in its own frame (0x00551660); we also put the lines into the chat
    // log as the server's own lines, which is where the app shows them.
    for (const auto& line : m_loginState.motd) {
        m_chatLines.push_back(chatLine(0, net::ChatType::System, line, now, false, ChatLine::Origin::Motd));
        log::info("session: motd: {}", line);
    }
}

void Session::onFeatureSystemStatus(const net::WorldPacket& p, std::uint32_t) {
    parseAndStore(p, net::parseFeatureSystemStatus, m_loginState.featureSystemStatus, "feature system status");
}

void Session::onTriggerCinematic(const net::WorldPacket& p, std::uint32_t) {
    auto id = net::parseTriggerCinematic(p.payload);
    if (!id) {
        parseError(p, "trigger cinematic", id.error());
        return;
    }
    m_loginState.cinematic = *id;
    log::info("session: the server wants cinematic {} played", *id);
}

void Session::onObjectSound(const net::WorldPacket& p, std::uint32_t) {
    auto sound = net::parseObjectSound(p.payload);
    if (!sound) {
        parseError(p, "object sound", sound.error());
        return;
    }
    // orig: WorldState_HandleServerPackets @ 0x00526530, case 0x278: an object we know (any type) plays SoundEntries
    // row `soundId`; a unit (OBJECT_FIELD_TYPE bit 3) through 0x007469C0, anything else at its position (vtable +0x2C,
    // then 0x004C6A40). Sound only, and there is no audio yet: nothing to keep.
    log::debug("session: object {:#x} plays sound {} (no audio)", sound->source, sound->soundId);
}

void Session::onTimeSync(const net::WorldPacket& p, std::uint32_t now) {
    core::ByteReader r(p.payload);
    core::ByteWriter w;
    w.put(r.getOr<std::uint32_t>(0)).put(now); // counter, client ticks
    send(opcode::CMSG_TIME_SYNC_RESP, w.data());
}

void Session::onTeleport(const net::WorldPacket& p, std::uint32_t now) {
    auto forced = net::parseForcedMove(p.opcode, p.payload);
    if (!forced || !forced->movement) {
        {
            parseError(p, "teleport", forced ? "no movement" : forced.error());
        }
        return;
    }
    m_teleport = Teleport{
        .mapId = m_mapId,
        .position = forced->movement->position,
        .orientation = forced->movement->orientation,
        .newMap = false,
    };
    send(opcode::MSG_MOVE_TELEPORT_ACK, net::buildTeleportAck(forced->guid, forced->counter, now));
}

// orig: 0x006B08B0 (result, instant): a refusal is GameError 0x19A (ERR_LOGOUT_FAILED) and nothing pending any
// more; an accepted logout with a countdown is event 0x103 + the quit flag (PLAYER_CAMPING / PLAYER_QUITING); an
// instant one waits for SMSG_LOGOUT_COMPLETE without an event.
void Session::onLogoutResponse(const net::WorldPacket& p, std::uint32_t) {
    core::ByteReader r(p.payload);
    const auto result = r.getOr<std::uint32_t>(0);
    const auto instant = r.getOr<std::uint8_t>(0);
    log::debug("session: logout response {} (instant {})", result, instant);
    if (result != 0) {
        m_logoutEvents.push_back(LogoutEvent::Failed);
        m_logoutPending = false;
    } else if (instant == 0) {
        m_logoutEvents.push_back(m_logoutQuit ? LogoutEvent::Quitting : LogoutEvent::Camping);
    }
}

// orig: 0x006B0900: LOGOUT_CANCEL (event 0x105) only while a request is still pending - after CancelLogout() the
// ack raises nothing.
void Session::onLogoutCancelAck(const net::WorldPacket&, std::uint32_t) {
    log::debug("session: logout cancelled");
    if (m_logoutPending) {
        m_logoutEvents.push_back(LogoutEvent::Cancelled);
        m_logoutPending = false;
    }
}

// orig: 0x006B2180: the world is left (0x006B1840 raises LOGOUT_CANCEL if a request is still pending), then the
// character screen (0x00406510) or, after Quit(), the client closes. The app does both (takeLogoutComplete).
void Session::onLogoutComplete(const net::WorldPacket&, std::uint32_t) {
    log::info("session: logout complete");
    m_loggedOut = true;
    if (m_logoutPending) {
        m_logoutEvents.push_back(LogoutEvent::Cancelled);
    }
    m_logoutPending = false;
    m_logoutComplete = LogoutComplete{.quit = m_logoutQuit};
    m_achievementPackets.clear(); // 0x005B4F00 at world leave: nothing of this character reaches the next
}

// NOLINTNEXTLINE(readability-convert-member-functions-to-static) an entry in the handler table
void Session::onTransferPending(const net::WorldPacket&, std::uint32_t) { log::info("session: map transfer pending"); }

void Session::onNewWorld(const net::WorldPacket& p, std::uint32_t) {
    core::ByteReader r(p.payload);
    Teleport tp;
    tp.mapId = r.getOr<std::uint32_t>(0);
    tp.position = {.x = r.getOr<float>(0), .y = r.getOr<float>(0), .z = r.getOr<float>(0)};
    tp.orientation = r.getOr<float>(0);
    tp.newMap = true;
    if (!r.ok()) {
        {
            parseError(p, "new world", "truncated");
        }
        return;
    }
    m_mapId = tp.mapId;
    m_teleport = tp;
    // World_LoadPending (0x00403B70) passes on every roll not answered yet (0x006FAFD0).
    passAllLootRolls();
    // The whole old map goes, so every object on it takes its Session state with it as a destroy would.
    std::vector<std::uint64_t> oldObjects;
    m_objects.forEach([&](const object::Object& o) { oldObjects.push_back(o.guid()); });
    for (const auto guid : oldObjects) {
        objectGone(guid);
    }
    m_lootLists.clear();
    m_objects.clear(); // the server sends everything again after the worldport ack
    m_attacks.clear();
    m_attackHands.clear();
    m_swings.clear();
    m_meleeSwings.clear();
    m_threatState.lists.clear();
    m_mirrorTimers = {};    // our player object goes too, and with it the timers (see objectGone)
    m_vehicleState.reset(); // per-object state and everything pending from the old map
    m_auraUpdates.clear();
    m_serverTransport.reset(); // a transport of the old map is not on the new one; our create block names the new one
}

void Session::onForcedSpeedChange(const net::WorldPacket& p, std::uint32_t now) {
    auto forced = net::parseForcedMove(p.opcode, p.payload);
    if (!forced || !forced->speed) {
        {
            parseError(p, "speed change", forced ? "no speed" : forced.error());
        }
        return;
    }
    // A forced speed change for us: apply it, then acknowledge.
    // It names the unit: our mover, or our seated player while we drive a vehicle (docs/re/vehicles.md).
    if (const auto field = speedChange(p.opcode)) {
        m_vehicleState.speedsOf(forced->guid, playerGuid()).*(*field) = *forced->speed;
    }
    send(speedAckOpcode(p.opcode),
         net::buildSpeedChangeAck(forced->guid, forced->counter, infoOf(forced->guid, now), *forced->speed));
}

void Session::onCollisionHeight(const net::WorldPacket& p, std::uint32_t now) {
    auto forced = net::parseForcedMove(p.opcode, p.payload);
    if (!forced || !forced->height) {
        parseError(p, "collision height", forced ? "no height" : forced.error());
        return;
    }
    // orig 0x007307A0 -> CGUnit_QueueCollisionHeight 0x006EE760: move event 0x3A stores it in CMovement +0xCC
    // (0x006E9600, the camera pivot floor and the swim depth) and CGUnit_C_OnMoveEvent sends 0x517 with the same
    // layout as a speed-change ack (0x006EF860 case 0x3A). We keep the height on Session for future consumers;
    // the camera pivot and collision code still use their own constants (T-0521 is wire parity). The wire packet
    // is the same for a mounted vehicle and for our player.
    m_collisionHeight = forced->height;
    send(opcode::CMSG_MOVE_SET_COLLISION_HGT_ACK,
         net::buildSpeedChangeAck(forced->guid, forced->counter, infoOf(forced->guid, now), *forced->height));
}

void Session::onForcedRoot(const net::WorldPacket& p, std::uint32_t now) {
    auto forced = net::parseForcedMove(p.opcode, p.payload);
    if (!forced) {
        {
            parseError(p, "root", forced.error());
        }
        return;
    }
    const bool rooted = p.opcode == opcode::SMSG_FORCE_MOVE_ROOT;
    auto& flags = m_vehicleState.serverFlagsOf(forced->guid, playerGuid());
    flags = rooted ? (flags | net::movement_flag::Root) : (flags & ~net::movement_flag::Root);
    log::debug("session: server {} our mover", rooted ? "rooted" : "unrooted");
    send(rooted ? opcode::CMSG_FORCE_MOVE_ROOT_ACK : opcode::CMSG_FORCE_MOVE_UNROOT_ACK,
         net::buildMoveAck(forced->guid, forced->counter, infoOf(forced->guid, now)));
}

void Session::onKnockBack(const net::WorldPacket& p, std::uint32_t) {
    auto forced = net::parseForcedMove(p.opcode, p.payload);
    if (!forced || !forced->knockBack) {
        parseError(p, "knockback", forced ? "no knockback" : forced.error());
        return;
    }
    if (forced->guid != moverGuid()) {
        // orig FUN_0072D1B0 makes that unit the active mover first (FUN_00729010): a vehicle or a controlled unit,
        // which we do not have yet (T-0205).
        log::warn("session: knockback for {:#x}, not our mover; ignored", forced->guid);
        return;
    }
    // orig FUN_0072D1B0: a knockback closes the loot window (LootFrame_Close(1, 1, 0), sending the release) and
    // stops click-to-move (FUN_007272C0; Hud::clickToMove ends its walk when it sees the throw). The motion is queued
    // (move event 0x22) and the ack goes out once it is applied (FUN_006EF860): here, when the app has thrown the
    // player (finishKnockBack).
    closeLoot();
    // orig FUN_006E9FF0: a rooted mover is unrooted until it lands (Root -> PendingRoot), and CanFly goes
    // (AzerothCore sends SMSG_MOVE_SET_CAN_FLY again after a knockback for a unit with a flying aura).
    using namespace net::movement_flag;
    if ((m_vehicleState.moverFlags() & Root) != 0) {
        m_vehicleState.setMoverFlags((m_vehicleState.moverFlags() & ~Root) | PendingRoot);
    }
    m_vehicleState.setMoverFlags(m_vehicleState.moverFlags() & ~CanFly);
    m_knockBack = forced->knockBack;
    m_knockBackCounter = forced->counter;
    log::debug("session: knocked back (xy {:.2f}, z {:.2f})", forced->knockBack->horizontalSpeed,
               forced->knockBack->verticalSpeed);
}

void Session::onForcedFlagChange(const net::WorldPacket& p, std::uint32_t now) {
    // SMSG_MOVE_SET/UNSET_CAN_FLY, WATER_WALK/LAND_WALK, SET/UNSET_HOVER and
    // SET/UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY: packed guid, u32 counter, then the ack carries our
    // MovementInfo and a float that says whether the state was applied (T-0465).
    const auto change = net::forcedFlagChange(p.opcode);
    auto forced = net::parseForcedMove(p.opcode, p.payload);
    if (!change) {
        parseError(p, "flag change", "not a movement state packet");
        return;
    }
    if (!forced) {
        parseError(p, "flag change", forced.error());
        return;
    }
    auto& flags = m_vehicleState.serverFlagsOf(forced->guid, playerGuid());
    flags = (flags & ~change->clear) | change->set;
    // 0x33E/0x33F change CMovement's flags2 word, which every packet of ours then carries (move event 0x38/0x39
    // in CGUnit_ApplyMoveEvent 0x006ED0F0; T-0465).
    auto& flags2 = m_vehicleState.serverFlags2Of(forced->guid, playerGuid());
    flags2 = static_cast<std::uint16_t>((flags2 & ~change->clear2) | change->set2);
    log::debug("session: server set movement flags {:#x}/{:#x}, cleared {:#x}/{:#x} on {:#x}", change->set,
               change->set2, change->clear, change->clear2, forced->guid);
    // The applied float is 1.0 for a set and 0.0 for a clear (move events 0x38/0x39): for 0x33E/0x33F the
    // state lives in flags2, so neither `set` nor `clear` is populated (T-0465).
    const bool applied = change->set != 0 || change->set2 != 0;
    send(change->ackOpcode, net::buildMoveFlagAck(forced->guid, forced->counter, infoOf(forced->guid, now), applied));
}

void Session::onSplineMoveState(const net::WorldPacket& p, std::uint32_t) {
    // SMSG_SPLINE_MOVE_*: only the unit's guid; the flags change on that object. Our own mover keeps
    // the server-imposed part of its state in VehicleState (the object store is not what sends our
    // movement), so that part is mirrored; the rest (swimming, walking, flying) is the app's to report.
    auto state = net::parseSplineMove(p.opcode, p.payload);
    if (!state) {
        parseError(p, "spline move state", state.error());
        return;
    }
    if (auto* o = m_objects.find(state->guid)) {
        o->applySplineMoveState(state->opcode);
    }
    if (state->guid == moverGuid() || m_vehicleState.parked(state->guid)) {
        auto& own = m_vehicleState.serverFlagsOf(state->guid, playerGuid());
        const auto flags = net::splineMoveFlags(state->opcode, own, 0);
        own = (own & ~kServerMoverFlags) | (flags & kServerMoverFlags);
    }
}

void Session::onDismount(const net::WorldPacket& p, std::uint32_t) {
    // The client's handler (0x00741A40) clears unit state we do not model yet (CGUnit_C +0x9C0); it
    // changes no movement flags, so there is nothing to keep.
    auto guid = net::parseDismount(p.payload);
    if (!guid) {
        parseError(p, "dismount", guid.error());
        return;
    }
    log::debug("session: {:#x} dismounted", *guid);
}

void Session::onUnitSpeed(const net::WorldPacket& p, std::uint32_t) {
    // Another unit's speed (carriesMovementInfo says which of the two layouts).
    core::ByteReader r(p.payload);
    const auto guid = net::readPackedGuid(r);
    if (carriesMovementInfo(p.opcode)) {
        (void)net::readMovementInfo(r);
    }
    const auto speed = r.getOr<float>(0);
    if (!r.ok()) {
        {
            parseError(p, "speed", "truncated");
        }
        return;
    }
    if (auto* o = m_objects.find(guid)) {
        if (const auto field = speedChange(p.opcode)) {
            o->setSpeed(*field, speed);
        }
    }
}

void Session::attack(std::uint64_t target) {
    if (target == 0) {
        {
            stopAttack();
        }
        return;
    }
    // orig: ClientServices_SendAttackSwing @ 0x006E2610 stands us up before it sends the swing.
    if (standState() != 0) {
        requestStandState(0);
    }
    // ... and makes the target ours at once (CGUnit_C_SetAttackTarget 0x00754FF0 on our unit: +0xA20), before
    // SMSG_ATTACKSTART: its RefreshAnimation then stands us ready (CGUnit_C_EmoteStateAnimation 0x0071E0D0).
    m_attacks.insert_or_assign(playerGuid(), target);
    send(opcode::CMSG_ATTACKSWING, net::buildAttackSwing(target));
    ++m_attackSwingsSent;
    stopAutoRepeat(true); // orig: 0x006E2610 after the swing
}

void Session::setSheathed(std::uint8_t state) { send(opcode::CMSG_SETSHEATHED, net::buildSetSheathed(state)); }

void Session::stopAttack() {
    if (!attacking()) {
        return; // as in the client: nothing to stop
    }
    send(opcode::CMSG_ATTACKSTOP);
}

void Session::onAttackStart(const net::WorldPacket& p, std::uint32_t) {
    auto start = net::parseAttackStart(p.payload);
    if (!start) {
        {
            parseError(p, "attack start", start.error());
        }
        return;
    }
    m_attacks[start->attacker] = start->target;
    m_attackHands.erase(start->attacker); // the first hand is not known until the first state update
    log::debug("session: {:#x} attacks {:#x}", start->attacker, start->target);
}

void Session::onThreatUpdate(const net::WorldPacket& p, std::uint32_t) {
    const bool hasHighest = p.opcode == opcode::SMSG_HIGHEST_THREAT_UPDATE;
    auto update = net::parseThreatUpdate(p.payload, hasHighest);
    if (!update) {
        parseError(p, "threat update", update.error());
        return;
    }
    const auto* unit = m_objects.find(update->unit);
    if (unit == nullptr || !object::isUnit(*unit)) {
        return;
    }
    auto& list = m_threatState.lists[update->unit];
    list.victims.clear();
    for (const auto& entry : update->entries) {
        list.victims.insert_or_assign(entry.victim, entry.threat);
    }
    // orig: Unit_UpdateThreatList @ 0x007417A0 sets the highest only from SMSG_HIGHEST_THREAT_UPDATE; a plain
    // update keeps the server's choice even when another victim now has more threat.
    if (hasHighest) {
        list.highest = update->highest;
    }
}

void Session::onThreatClear(const net::WorldPacket& p, std::uint32_t) {
    auto unit = net::parseThreatClear(p.payload);
    if (!unit) {
        parseError(p, "threat clear", unit.error());
        return;
    }
    const auto* object = m_objects.find(*unit);
    if (object == nullptr || !object::isUnit(*object)) {
        return;
    }
    auto& list = m_threatState.lists[*unit];
    list.victims.clear();
    list.highest = 0;
}

void Session::onThreatRemove(const net::WorldPacket& p, std::uint32_t) {
    auto removed = net::parseThreatRemove(p.payload);
    if (!removed) {
        parseError(p, "threat remove", removed.error());
        return;
    }
    const auto* unit = m_objects.find(removed->unit);
    if (unit == nullptr || !object::isUnit(*unit)) {
        return;
    }
    const auto it = m_threatState.lists.find(removed->unit);
    if (it == m_threatState.lists.end()) {
        return;
    }
    it->second.victims.erase(removed->victim);
    // orig: FUN_00737750 zeroes the highest when it is the removed victim; the next highest update names one.
    if (it->second.highest == removed->victim) {
        it->second.highest = 0;
    }
}

void Session::onAiReaction(const net::WorldPacket& p, std::uint32_t) {
    auto reaction = net::parseAiReaction(p.payload);
    if (!reaction) {
        parseError(p, "AI reaction", reaction.error());
        return;
    }
    const auto* unit = m_objects.find(reaction->unit);
    if (unit == nullptr || !object::isUnit(*unit)) {
        return;
    }
    // orig: NetClient_HandleAiReaction @ 0x00716B10: reaction 0 plays the unit's sound kind 8 through its vtable +0x118
    // (CGUnit_C 0x00747310, CGPlayer_C 0x007631A0: a random roll, then the creature's or the character's sound);
    // 2 (hostile) the aggro sound, 0x007474B0(0) (CreatureSoundData). Any other value does nothing. Sound only, and
    // there is no audio yet: nothing to keep.
    log::debug("session: unit {:#x} AI reaction {} (sound only, no audio)", reaction->unit, reaction->reaction);
}

void Session::onEmote(const net::WorldPacket& p, std::uint32_t) {
    auto emote = net::parseEmote(p.payload);
    if (!emote) {
        parseError(p, "emote", emote.error());
        return;
    }
    const auto* unit = m_objects.find(emote->unit);
    if (unit == nullptr || !object::isUnit(*unit)) {
        return;
    }
    // orig: NetClient_HandleEmote @ 0x006CFE70 goes on only for a unit that is not asleep or swimming; the app checks
    // those with the rest (app::emoteAnimation), where our own mover's swimming is known.
    m_emotes.push_back(*emote);
}

void Session::onAttackStop(const net::WorldPacket& p, std::uint32_t) {
    auto stop = net::parseAttackStop(p.payload);
    if (!stop) {
        {
            parseError(p, "attack stop", stop.error());
        }
        return;
    }
    m_attacks.erase(stop->attacker);
    m_attackHands.erase(stop->attacker);
    log::debug("session: {:#x} stops attacking {:#x}", stop->attacker, stop->target);
}

void Session::onAttackerStateUpdate(const net::WorldPacket& p, std::uint32_t now) {
    auto swing = net::parseAttackerStateUpdate(p.payload);
    if (!swing) {
        {
            parseError(p, "attacker state update", swing.error());
        }
        return;
    }
    // orig: NetClient_HandleCombat 0x00756800's case 0x14A does not set the attacker's target (+0xA20): only
    // SMSG_ATTACKSTART does (the server sends it again for a fighting unit that comes into sight, AzerothCore's
    // PlayerUpdates.cpp SendInitialVisiblePackets).
    // The client's melee animator picks a different animation for the off hand on hitInfo & 0x4.
    m_attackHands.insert_or_assign(swing->attacker, static_cast<std::uint8_t>(swing->hit(net::hit_flag::Offhand)));
    ++m_swings[swing->attacker]; // orig: 0x00756800 draws the attacker's weapons before it looks at the hit
    m_meleeSwings.push_back({
        .attacker = swing->attacker,
        .offhand = swing->hit(net::hit_flag::Offhand),
        .plays = !swing->hit(net::hit_flag::NoAnimation) && swing->meleeSpellId == 0, // orig: 0x00755130
    });
    if (swing->miss() && swing->damage == 0) {
        return; // a refused swing is not an event to draw
    }
    m_combatEvents.push_back({
        .attacker = swing->attacker,
        .target = swing->target,
        .damage = swing->damage,
        .victimState = swing->victimState,
        .crit = swing->crit(),
        .at = now,
    });
}

void Session::onSwingError(const net::WorldPacket& p, std::uint32_t) {
    const auto error = net::swingError(p.opcode);
    if (!error) {
        return;
    }
    m_swingErrors.push_back(*error);
    log::debug("session: swing refused ({:#x})", p.opcode);
    // orig: NetClient_HandleCombat 0x00756800: a dead target or one we cannot attack calls the combat off
    // (CGPlayer_C_OnCancelCombat 0x006E1660), as SMSG_CANCEL_COMBAT does.
    if (*error == net::SwingError::DeadTarget || *error == net::SwingError::CantAttack) {
        stopAttack();
        ++m_combatCancels;
    }
}

void Session::dismissCritter(std::uint64_t critter) {
    core::ByteWriter w;
    w.put(critter);
    send(opcode::CMSG_DISMISS_CRITTER, w.data());
}

void Session::cancelAura(std::uint32_t spellId) {
    core::ByteWriter w;
    w.put(spellId);
    send(opcode::CMSG_CANCEL_AURA, w.data());
}

// orig: CGUnit_C_OnMountDisplayChanged 0x007419C0: UNIT_FIELD_MOUNTDISPLAYID's callback, which calls
// CGUnit_C_SetMountDisplay 0x00740450 only when the value differs. The local dismount hides the field's old
// value, so release it in the callback: a change away and back before anyone asks is still two changes.
void Session::mountDisplayChanged(const net::UpdateBlock& b) {
    if (!m_localDismount || b.guid != playerGuid()) {
        return;
    }
    const auto* self = b.type == net::UpdateType::Values ? m_objects.find(b.guid) : nullptr;
    for (const auto& [index, value] : b.values) {
        if (index != net::uf::UNIT_FIELD_MOUNTDISPLAYID) {
            continue;
        }
        // A create block replaces the unit, whose fields start at 0; a values block compares with what we have.
        const std::uint32_t old = self != nullptr ? self->u32(index) : 0;
        if (old != value) {
            m_localDismount.reset();
        }
        return;
    }
}

std::uint32_t Session::mountDisplay(const object::Object& unit) const {
    const std::uint32_t field = unit.u32(net::uf::UNIT_FIELD_MOUNTDISPLAYID);
    return unit.guid() == playerGuid() && m_localDismount && field == *m_localDismount ? 0 : field;
}

void Session::dismountLocally() {
    if (const auto* self = m_objects.find(playerGuid()); self != nullptr) {
        if (const auto field = self->u32(net::uf::UNIT_FIELD_MOUNTDISPLAYID); field != 0) {
            m_localDismount = field;
        }
    }
}

void Session::cancelMountAura() {
    send(opcode::CMSG_CANCEL_MOUNT_AURA);
    dismountLocally();
}

void Session::stopAutoRepeat(bool send) {
    if (m_autoRepeat == 0) {
        return;
    }
    if (send) {
        this->send(opcode::CMSG_CANCEL_AUTO_REPEAT_SPELL);
    }
    m_autoRepeat = 0;
}

// SMSG_CANCEL_AUTO_REPEAT (orig: 0x0072D130): a packed guid; ours stops it without telling the server back.
void Session::onCancelAutoRepeat(const net::WorldPacket& p, std::uint32_t) {
    if (p.payload.empty()) {
        parseError(p, "cancel auto repeat", "no guid");
        return;
    }
    core::ByteReader r(p.payload);
    if (net::readPackedGuid(r) == playerGuid()) {
        stopAutoRepeat(false);
    }
}

// The server ended our combat (an empty packet; AzerothCore's Unit::CombatStop). The client stops
// its own swing if it still has a target: it sends CMSG_ATTACKSTOP itself and lets SMSG_ATTACKSTOP
// clear the target. orig: NetClient_HandleCancelCombat @ 0x006E2210 -> 0x006E1660 (docs/protocol/combat.md)
// The auto-ranged-combat part of 0x006E1660 is the HUD's (Hud::cancelAutoCombat), which sees combatCancels() change.
void Session::onCancelCombat(const net::WorldPacket&, std::uint32_t) {
    log::debug("session: the server cancelled our combat");
    stopAttack();
    ++m_combatCancels;
}

namespace {

constexpr std::uint32_t kManaInterruptMs = 5000;
constexpr std::uint32_t kPowerFlag2IgnoreRegenPrediction = 0x100; // UNIT_FIELD_FLAGS_2
constexpr std::uint32_t kPowerFlag2RegeneratePower = 0x800;       // original uses on player regen step
constexpr int kMaxPowerType = 6;                                  // 0..6, rune(5) excluded from prediction regen

[[nodiscard]] bool powerTypeTracked(int type) { return type >= 0 && type <= kMaxPowerType && type != 5; }

[[nodiscard]] int powerTypeForUnit(const object::Object& o) {
    return static_cast<int>(o.byte(net::uf::UNIT_FIELD_BYTES_0, 3));
}

[[nodiscard]] bool isPlayerOrPet(const Session& session, const object::Object& o) {
    if (o.guid() == session.playerGuid()) {
        return true;
    }
    const auto* player = session.objects().find(session.playerGuid());
    if (player == nullptr) {
        return false;
    }
    // A pet's owner is UNIT_FIELD_SUMMONEDBY (the original's pet link).
    return player->u64(net::uf::UNIT_FIELD_SUMMON) == o.guid() ||
           o.u64(net::uf::UNIT_FIELD_SUMMONEDBY) == player->guid();
}

[[nodiscard]] float baseRegenRate(int power, bool interrupted) {
    static constexpr std::array<float, 7> kRegen{0.0f, -12.5f, 5.0f, 10.0f, 0.0f, 0.0f, -12.5f};
    static constexpr std::array<float, 7> kInterrupted{0.0f, 0.0f, 5.0f, 10.0f, 0.0f, 0.0f, 0.0f};
    if (power < 0 || power > kMaxPowerType) {
        return 0.0f;
    }
    return (interrupted ? kInterrupted : kRegen)[static_cast<std::size_t>(power)];
}

[[nodiscard]] double regenRatePerSec(const object::Object& o, int power, bool interrupted) {
    const auto field =
        static_cast<std::uint16_t>((interrupted ? net::uf::UNIT_FIELD_POWER_REGEN_INTERRUPTED_FLAT_MODIFIER
                                                : net::uf::UNIT_FIELD_POWER_REGEN_FLAT_MODIFIER) +
                                   std::clamp(power, 0, kMaxPowerType));
    return static_cast<double>(baseRegenRate(power, interrupted)) + static_cast<double>(o.f32(field)) + 0.001;
}

[[nodiscard]] std::int32_t clampPower(const object::Object& o, int type, std::int32_t value) {
    if (!powerTypeTracked(type)) {
        return value;
    }
    const auto max = static_cast<std::int32_t>(o.u32(static_cast<std::uint16_t>(net::uf::UNIT_FIELD_MAXPOWER1 + type)));
    return std::clamp(value, std::int32_t{0}, max);
}

} // namespace

void Session::initPredictedPower(std::uint64_t guid) {
    const auto* o = m_objects.find(guid);
    if (o == nullptr) {
        return;
    }
    auto& p = m_predictedPower[guid];
    if (p.inited) {
        return;
    }
    for (int t = 0; t <= kMaxPowerType; ++t) {
        p.value[static_cast<std::size_t>(t)] =
            static_cast<std::int32_t>(o->u32(static_cast<std::uint16_t>(net::uf::UNIT_FIELD_POWER1 + t)));
        p.acc[static_cast<std::size_t>(t)] = 0;
    }
    p.manaInterruptUntil = 0;
    p.lastTick = 0;
    p.inited = true;
}

void Session::notePowerFieldChanged(std::uint64_t guid, int type, std::uint32_t fieldValue, std::uint32_t nowMs) {
    if (!powerTypeTracked(type)) {
        return;
    }
    initPredictedPower(guid);
    auto const it = m_predictedPower.find(guid);
    if (it == m_predictedPower.end()) {
        return;
    }
    auto& p = it->second;
    const auto* o = m_objects.find(guid);
    if (o == nullptr) {
        return;
    }
    const auto v = static_cast<std::int32_t>(fieldValue);
    // orig 0x007234D0: for player/pet, do not lower prediction while predictedPower is on.
    if (m_predictedPowerEnabled && isPlayerOrPet(*this, *o) && v <= p.value[static_cast<std::size_t>(type)]) {
        return;
    }
    p.value[static_cast<std::size_t>(type)] = clampPower(*o, type, v);
    p.acc[static_cast<std::size_t>(type)] = 0;
    if (p.lastTick == 0) {
        p.lastTick = nowMs;
    }
}

void Session::noteMaxPowerFieldChanged(std::uint64_t guid, int type, std::uint32_t nowMs) {
    if (!powerTypeTracked(type)) {
        return;
    }
    initPredictedPower(guid);
    auto const it = m_predictedPower.find(guid);
    if (it == m_predictedPower.end()) {
        return;
    }
    const auto* o = m_objects.find(guid);
    if (o == nullptr) {
        return;
    }
    auto& p = it->second;
    p.value[static_cast<std::size_t>(type)] = clampPower(*o, type, p.value[static_cast<std::size_t>(type)]);
    if (p.lastTick == 0) {
        p.lastTick = nowMs;
    }
}

void Session::notePowerTypeChanged(std::uint64_t guid, std::uint32_t nowMs) {
    initPredictedPower(guid);
    auto const it = m_predictedPower.find(guid);
    if (it == m_predictedPower.end()) {
        return;
    }
    const auto* o = m_objects.find(guid);
    if (o == nullptr) {
        return;
    }
    auto& p = it->second;
    for (int t = 0; t <= kMaxPowerType; ++t) {
        p.value[static_cast<std::size_t>(t)] =
            static_cast<std::int32_t>(o->u32(static_cast<std::uint16_t>(net::uf::UNIT_FIELD_POWER1 + t)));
        p.acc[static_cast<std::size_t>(t)] = 0;
    }
    p.manaInterruptUntil = 0;
    p.lastTick = nowMs;
}

void Session::notePowerCost(std::uint64_t caster, int powerType, std::uint32_t nowMs) {
    if (powerType == 0) {
        initPredictedPower(caster);
        if (auto const it = m_predictedPower.find(caster); it != m_predictedPower.end()) {
            it->second.manaInterruptUntil = nowMs + kManaInterruptMs;
        }
    }
}

std::int32_t Session::predictedUnitPower(std::uint64_t guid, int type) const {
    const auto* o = m_objects.find(guid);
    if (o == nullptr) {
        return 0;
    }
    if (type < 0 || type > kMaxPowerType) {
        return 0;
    }
    if (m_predictedPowerEnabled) {
        auto const it = m_predictedPower.find(guid);
        if (it != m_predictedPower.end() && it->second.inited) {
            return it->second.value[static_cast<std::size_t>(type)];
        }
    }
    return static_cast<std::int32_t>(o->u32(static_cast<std::uint16_t>(net::uf::UNIT_FIELD_POWER1 + type)));
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) mirrors original regen step gates
void Session::regenPredictedPower(std::uint32_t nowMs) {

    if (!m_predictedPowerEnabled) {
        return;
    }
    // Only player and pet for now (spec).
    const std::uint64_t player = playerGuid();
    std::array<std::uint64_t, 2> guids{player, 0};
    if (const auto* p = m_objects.find(player)) {
        guids[1] = p->u64(net::uf::UNIT_FIELD_SUMMON);
    }
    for (const auto guid : guids) {
        if (guid == 0) {
            continue;
        }
        const auto* o = m_objects.find(guid);
        if (o == nullptr) {
            continue;
        }
        initPredictedPower(guid);
        auto const it = m_predictedPower.find(guid);
        if (it == m_predictedPower.end()) {
            continue;
        }
        auto& st = it->second;
        if (st.lastTick == 0) {
            st.lastTick = nowMs;
            continue;
        }
        const auto elapsed = nowMs - st.lastTick;
        if (elapsed <= 99) {
            continue;
        }
        st.lastTick = nowMs;
        // Skip if flagged to ignore prediction.
        if ((o->u32(net::uf::UNIT_FIELD_FLAGS_2) & kPowerFlag2IgnoreRegenPrediction) != 0) {
            continue;
        }
        // Dead units do not regen (vfunc +0x128 gate not directly modeled).
        if (static_cast<std::int32_t>(o->u32(net::uf::UNIT_FIELD_HEALTH)) <= 0) {
            continue;
        }
        // Original gate uses UNIT_FLAG2_REGENERATE_POWER for the per-unit step (player/pet).
        if ((o->u32(net::uf::UNIT_FIELD_FLAGS_2) & kPowerFlag2RegeneratePower) == 0) {
            // Still allow player/pet fallback? keep conservative: skip.
            continue;
        }
        const int ownType = powerTypeForUnit(*o);
        auto const stepType = [&](int type) {
            if (!powerTypeTracked(type)) {
                return;
            }
            const bool interrupted = (type == 0) && (st.manaInterruptUntil != 0) && (nowMs < st.manaInterruptUntil);
            const double rate = regenRatePerSec(*o, type, interrupted);
            // thousandths carry (orig +0xFD0): delta = rate * elapsed / 1000, accumulate fractional thousandths.
            const double delta = rate * static_cast<double>(elapsed) / 1000.0;
            const double whole = std::trunc(delta);
            const double frac = delta - whole;
            auto add = static_cast<std::int64_t>(whole);
            auto carry = static_cast<std::int64_t>(st.acc[static_cast<std::size_t>(type)]) +
                         static_cast<std::int64_t>(std::llround(frac * 1000.0));
            if (carry >= 1000) {
                add += carry / 1000;
                carry = carry % 1000;
            } else if (carry <= -1000) {
                add += carry / 1000; // negative
                carry = -((-carry) % 1000);
            }
            st.acc[static_cast<std::size_t>(type)] =
                static_cast<std::uint32_t>(std::clamp<std::int64_t>(carry, 0, 999));
            if (add == 0) {
                // still may need clamp
                st.value[static_cast<std::size_t>(type)] =
                    clampPower(*o, type, st.value[static_cast<std::size_t>(type)]);
                return;
            }
            const auto next =
                static_cast<std::int32_t>(static_cast<std::int64_t>(st.value[static_cast<std::size_t>(type)]) + add);
            st.value[static_cast<std::size_t>(type)] = clampPower(*o, type, next);
        };
        stepType(ownType);
        // Druid case (docs/re/power-prediction.md, 0x00728A20): mana and energy also regen when in another form.
        if (ownType == 1 || ownType == 3 || ownType == 6) {
            stepType(0);
        }
        if (ownType != 3 && (ownType == 1 || ownType == 0 || ownType == 6)) {
            stepType(3);
        }
    }
}
void Session::onPowerUpdate(const net::WorldPacket& p, std::uint32_t nowMs) {
    auto update = net::parsePowerUpdate(p.payload);
    if (!update) {
        parseError(p, "power update", update.error());
        return;
    }
    if (update->powerType > net::power::kMaxType) {
        log::debug("session: power update for type {} dropped", update->powerType);
        return;
    }
    auto* o = m_objects.find(update->unit);
    if (o == nullptr) { // a unit we do not have, as the client's ObjectManager_FindByGuid
        return;
    }
    // orig: CGUnit_C::SetPower @ 0x00722C50 clamps the value to the unit's maximum for the type.
    const auto max = o->u32(net::uf::UNIT_FIELD_MAXPOWER1 + update->powerType);
    const auto v = std::min(update->value, max);
    o->setField(net::uf::UNIT_FIELD_POWER1 + update->powerType, v);
    notePowerFieldChanged(update->unit, static_cast<int>(update->powerType), v, nowMs);
}

void Session::onLogXpGain(const net::WorldPacket& p, std::uint32_t now) {
    auto gain = net::parseLogXpGain(p.payload);
    if (!gain) {
        parseError(p, "xp gain", gain.error());
        return;
    }
    XpEvent e;
    e.kind = gain->type == 0 ? XpEvent::Kind::Kill : XpEvent::Kind::Quest;
    e.victim = gain->victim;
    e.amount = gain->total;
    e.base = gain->base;
    e.groupRate = gain->groupRate;
    e.type = gain->type;
    e.recruitAFriend = gain->recruitAFriend != 0;
    e.at = now;
    m_xpEvents.push_back(e);
}

void Session::onExplorationExperience(const net::WorldPacket& p, std::uint32_t now) {
    auto discovery = net::parseExplorationExperience(p.payload);
    if (!discovery) {
        parseError(p, "exploration experience", discovery.error());
        return;
    }
    XpEvent e;
    e.amount = discovery->xp;
    e.area = discovery->area;
    e.kind = XpEvent::Kind::Exploration;
    e.at = now;
    m_xpEvents.push_back(e);
}

void Session::onEnvironmentalDamage(const net::WorldPacket& p, std::uint32_t now) {
    auto damage = net::parseEnvironmentalDamageLog(p.payload);
    if (!damage) {
        parseError(p, "environmental damage", damage.error());
        return;
    }
    // orig: 0x00756800 drops the log of a unit it does not have.
    if (m_objects.find(damage->victim) == nullptr) {
        return;
    }
    CombatEvent e;
    e.kind = CombatEvent::Kind::Environment;
    e.target = damage->victim; // the environment is nobody: no attacker
    e.damage = damage->damage;
    e.environmentType = damage->type;
    e.at = now;
    m_combatEvents.push_back(e);
}

void Session::onEnergizeLog(const net::WorldPacket& p, std::uint32_t now) {
    auto gain = net::parseEnergizeLog(p.payload);
    if (!gain) {
        parseError(p, "energize log", gain.error());
        return;
    }
    m_combatEvents.push_back({
        .kind = CombatEvent::Kind::Energize,
        .attacker = gain->caster,
        .target = gain->target,
        .damage = gain->amount,
        .at = now,
        .spellId = gain->spellId,
        .powerType = gain->powerType,
    });
}

void Session::onItemPushResult(const net::WorldPacket& p, std::uint32_t) {
    auto push = net::parseItemPushResult(p.payload);
    if (!push) {
        parseError(p, "item push result", push.error());
        return;
    }
    m_itemPushes.push_back(*push);
}

void Session::onEnchantmentLog(const net::WorldPacket& p, std::uint32_t now) {
    auto entry = net::parseEnchantmentLog(p.payload);
    if (!entry) {
        parseError(p, "enchantment log", entry.error());
        return;
    }
    // orig: 0x00751050 builds an ENCHANT_APPLIED (or ENCHANT_REMOVED without a caster) combat-log entry and posts
    // it. Keep the packet and the client clock for the app's pump (T-0363).
    m_enchantmentLogs.push_back({.log = *entry, .at = now});
    log::debug("session: enchantment log: {:#x} by {:#x}, item {} spell {}", entry->target, entry->caster,
               entry->itemEntry, entry->enchantSpell);
}

template <auto Parse, auto Apply> void Session::onSpellPacket(const net::WorldPacket& p, std::uint32_t now) {
    auto parsed = Parse(p.payload);
    if (!parsed) {
        return parseError(p, "spell packet", parsed.error());
    }
    if constexpr (std::is_invocable_v<decltype(Apply), SpellState&, decltype(*parsed), std::uint32_t>) {
        (m_spells.*Apply)(*parsed, now);
    } else {
        (m_spells.*Apply)(*parsed);
    }
}

// The channel and delay packets: only for a unit that is in the world (the client's handlers look it up with the
// unit type mask and do nothing without it).
template <auto Parse, auto Apply> void Session::onUnitCastPacket(const net::WorldPacket& p, std::uint32_t now) {
    auto parsed = Parse(p.payload);
    if (!parsed) {
        return parseError(p, "cast packet", parsed.error());
    }
    const auto* unit = m_objects.find(parsed->caster);
    if (unit != nullptr && object::isUnit(*unit)) {
        (m_spells.*Apply)(*parsed, now);
    }
}

std::uint8_t Session::castSpell(std::uint32_t spellId, const net::SpellTargets& targets,
                                const std::optional<CastTrajectory>& trajectory, std::uint64_t caster) {
    const auto count = m_spells.nextCastCount();
    const bool asPlayer = caster == 0 || caster == playerGuid();
    std::optional<net::MissileTrajectory> form;
    net::SpellTargets sent = targets;
    if (trajectory) {
        form.emplace();
        form->pitch = trajectory->pitch;
        form->speed = trajectory->speed;
        net::watermarkTrajectory(m_stormHash, m_trajectoryCounter++, form->pitch, form->speed, sent.source, sent.dest);
        // 0x0071EF20: the mover writes its movement unless a server spline (CMovement +0xBC) moves it; the spline's
        // flag 0x400 and a few opcodes (0x009904E0) would let it through anyway, none of them MSG_MOVE_STOP.
        if (const auto mover = moverGuid(); mover != 0 && !onServerSpline()) {
            form->mover = mover;
            form->movement = moverInfo(now());
        }
    }
    const auto* t = form ? &*form : nullptr;
    if (asPlayer) {
        send(opcode::CMSG_CAST_SPELL, net::buildCastSpell(count, spellId, sent, t));
    } else {
        send(opcode::CMSG_PET_CAST_SPELL, net::buildPetCastSpell(caster, count, spellId, sent, t));
    }
    // orig: 0x0080B479 in Spell_C_SendCastSpell 0x0080AC90, once the packet is written: the caster's trajectory
    // window opens at its SPELL_START and holds a second trajectory cast off with 0x69 (docs/re/spell-rules.md).
    if (form) {
        m_spells.trajectorySent(asPlayer ? playerGuid() : caster, spellId, now());
    }
    log::debug("session: {:#x} casts {} (#{}) at {:#x}{}", asPlayer ? playerGuid() : caster, spellId, count,
               targets.unit,
               form ? std::format(", trajectory pitch {:.3f} speed {:.2f}", form->pitch, form->speed) : "");
    return count;
}

void Session::setActionButton(std::uint8_t slot, std::uint32_t action) {
    if (slot >= net::kActionButtons) {
        return;
    }
    send(opcode::CMSG_SET_ACTION_BUTTON, net::buildSetActionButton(slot, action));
    m_spells.setAction(slot, action);
    log::debug("session: action slot {} set to {:#x}", slot, action);
}

std::uint8_t Session::useItem(std::uint32_t spellId, const net::ItemPlace& item, const net::SpellTargets& targets) {
    const auto count = m_spells.nextCastCount();
    send(opcode::CMSG_USE_ITEM, net::buildUseItem(count, spellId, item, targets));
    log::debug("session: we use item {:#x} (bag {:#x} slot {}) for {} (#{}) at {:#x}", item.guid, item.bag, item.slot,
               spellId, count, targets.unit);
    return count;
}

void Session::cancelCast() {
    const auto* cast = m_spells.castOf(playerGuid());
    if (cast == nullptr) {
        return;
    }
    send(opcode::CMSG_CANCEL_CAST, net::buildCancelCast(cast->spellId));
}

void Session::cancelCast(std::uint32_t spellId) { send(opcode::CMSG_CANCEL_CAST, net::buildCancelCast(spellId)); }

void Session::onSpellDamage(const net::WorldPacket& p, std::uint32_t now) {
    auto d = net::parseSpellDamage(p.payload);
    if (!d) {
        {
            parseError(p, "spell damage", d.error());
        }
        return;
    }
    CombatEvent e{
        .kind = CombatEvent::Kind::Spell,
        .attacker = d->caster,
        .target = d->target,
        .damage = d->damage,
        .victimState = 0,
        .crit = d->crit(),
        .at = now,
    };
    e.spellId = d->spellId;
    e.school = d->schoolMask;
    m_combatEvents.push_back(e);
}

void Session::onPeriodicLog(const net::WorldPacket& p, std::uint32_t now) {
    auto log = net::parsePeriodicLog(p.payload);
    if (!log) {
        {
            parseError(p, "periodic aura log", log.error());
        }
        return;
    }
    for (const auto& tick : log->ticks) {
        if (!tick.damage() && !tick.heal()) {
            continue; // power gains are not combat text yet
        }
        CombatEvent e{
            .kind = tick.heal() ? CombatEvent::Kind::PeriodicHeal : CombatEvent::Kind::Periodic,
            .attacker = log->caster,
            .target = log->target,
            .damage = tick.amount,
            .victimState = 0,
            .crit = tick.crit,
            .at = now,
        };
        e.spellId = log->spellId;
        e.school = tick.schoolMask;
        m_combatEvents.push_back(e);
    }
}

void Session::say(const std::string& text, net::ChatType type, std::optional<std::uint32_t> languageId) {
    if (text.empty()) {
        return; // the client refuses an empty message
    }
    send(opcode::CMSG_MESSAGECHAT, net::buildChatMessage({
                                       .type = static_cast<std::uint8_t>(type),
                                       .languageId = languageId.value_or(m_chatLanguage),
                                       .target = {},
                                       .text = text,
                                   }));
    log::debug("session: we {} {:?}", net::chatTypeName(type), text);
}

void Session::sendTextEmote(std::uint32_t emoteId, std::uint32_t emoteNum, std::uint64_t target) {
    send(opcode::CMSG_TEXT_EMOTE, net::buildTextEmote(emoteId, emoteNum, target));
    log::debug("session: we text emote {} to {:x}", emoteId, target);
}

void Session::whisper(const std::string& name, const std::string& text, std::optional<std::uint32_t> languageId) {
    if (name.empty() || text.empty()) {
        return; // the client refuses both
    }
    send(opcode::CMSG_MESSAGECHAT, net::buildChatMessage({
                                       .type = static_cast<std::uint8_t>(net::ChatType::Whisper),
                                       .languageId = languageId.value_or(m_chatLanguage),
                                       .target = name,
                                       .text = text,
                                   }));
    log::debug("session: we whisper to {}: {}", name, text);
}

void Session::channel(const std::string& channelName, const std::string& text) {
    if (channelName.empty() || text.empty()) {
        return;
    }
    send(opcode::CMSG_MESSAGECHAT, net::buildChatMessage({
                                       .type = static_cast<std::uint8_t>(net::ChatType::Channel),
                                       .languageId = m_chatLanguage,
                                       .target = channelName,
                                       .text = text,
                                   }));
    log::debug("session: we say to [{}]: {}", channelName, text);
}

void Session::sendChat(std::uint8_t type, std::uint32_t languageId, const std::string& target,
                       const std::string& text) {
    send(opcode::CMSG_MESSAGECHAT, net::buildChatMessage({
                                       .type = type,
                                       .languageId = languageId,
                                       .target = net::chatHasTarget(type) ? target : std::string{},
                                       .text = text,
                                   }));
    log::debug("session: we send {} {:?}", net::chatTypeName(type), text);
}

std::vector<Session::ChatLine> Session::takeChatLines() { return std::exchange(m_chatLines, {}); }
std::vector<Session::TextEmoteEvent> Session::takeTextEmotes() { return std::exchange(m_textEmotes, {}); }

// SMSG_TEXT_EMOTE (0x105, read by 0x00504070): unlike a chat message it carries no text and no sender name -
// the client looks the name up and formats one of EmotesTextData.dbc's strings itself. We keep the packet's
// fields until the HUD, which has the DBCs, can do that (docs/protocol/chat.md).
void Session::onTextEmote(const net::WorldPacket& p, std::uint32_t now) {
    auto emote = net::parseTextEmote(p.payload);
    if (!emote) {
        parseError(p, "text emote", emote.error());
        return;
    }
    m_textEmotes.push_back({
        .sender = emote->sender,
        .emoteId = emote->emoteId,
        .emoteNum = emote->emoteNum,
        .targetName = std::move(emote->targetName),
        .at = now,
    });
}

bool Session::joinChannel(const std::string& name, const std::string& password) {
    auto payload = net::buildJoinChannel(name, password);
    if (!payload) {
        log::debug("session: {} ({})", payload.error(), name);
        return false;
    }
    // The client's slot first (orig: 0x005076B0, from ClientServices_SendJoinChannel 0x00507A80): none when the
    // name (or the zone channel's id) has one already, else the lowest free slot, a new one up to ten; with ten
    // taken the client shows error 0x1BA and sends nothing.
    const std::uint32_t zoneId = net::channelId(name).value_or(0);
    const auto known = std::ranges::find_if(m_chatChannels, [&](const ChatChannel& c) {
        return c.number != 0 && (core::iequals(c.name, name) || (zoneId != 0 && c.zoneId == zoneId));
    });
    if (known == m_chatChannels.end()) {
        auto free = std::ranges::find_if(m_chatChannels, [](const ChatChannel& c) { return c.number == 0; });
        if (free == m_chatChannels.end()) {
            if (m_chatChannels.size() >= 10) {
                log::debug("session: no free channel slot for [{}]", name);
                return false;
            }
            free = m_chatChannels.emplace(m_chatChannels.end());
        }
        *free = ChatChannel{
            .number = static_cast<int>(free - m_chatChannels.begin()) + 1,
            .name = name,
            .zoneId = zoneId,
            .flags = 0,
            .instance = 0,
            .active = false,
        };
    }
    send(opcode::CMSG_JOIN_CHANNEL, *payload);
    log::debug("session: we join [{}]", name);
    return true;
}

void Session::leaveChannel(const std::string& name) {
    auto payload = net::buildLeaveChannel(name);
    if (!payload) {
        log::debug("session: {} ({})", payload.error(), name);
        return;
    }
    send(opcode::CMSG_LEAVE_CHANNEL, *payload);
    log::debug("session: we leave [{}]", name);
}

void Session::onChatMessage(const net::WorldPacket& p, std::uint32_t now) { readChat(p, now, false); }
void Session::onGmChatMessage(const net::WorldPacket& p, std::uint32_t now) { readChat(p, now, true); }

// A line of chat as the server sent it. The sender's name is only in the packet for the types that
// have no name of their own (monster speech, battleground, achievements, GM chat) - for the rest the
// client looks the sender up in the object manager, as we do (the HUD asks the session).
void Session::readChat(const net::WorldPacket& p, std::uint32_t now, bool gmMessage) {
    auto message = net::parseChatMessage(p.payload, gmMessage);
    if (!message) {
        {
            parseError(p, "chat", message.error());
        }
        return;
    }
    auto& line = m_chatLines.emplace_back(
        chatLine(message->sender, message->type, message->text, now, false, ChatLine::Origin::Chat));
    line.senderName = message->senderName;
    line.language = message->languageId;
    line.receiver = message->receiver;
    line.receiverName = message->receiverName;
    line.channelName = message->channelName;
    line.chatTag = message->chatTag;
    line.achievementId = message->achievementId;
    // Channel join and leave notices: the text is the channel name, and it is how the client learns
    // which channels it is in.
    if (message->type == net::ChatType::ChannelJoin || message->type == net::ChatType::ChannelLeave) {
        const auto channel = message->channelName.empty() ? message->text : message->channelName;
        const auto it = std::ranges::find(m_channels, channel);
        const bool there = it != m_channels.end();
        if (message->type == net::ChatType::ChannelJoin && !there) {
            m_channels.push_back(channel);
        }
        if (message->type == net::ChatType::ChannelLeave && there) {
            m_channels.erase(it);
        }
        log::debug("session: [{}] {}", channel, message->type == net::ChatType::ChannelJoin ? "joined" : "left");
    }
    log::debug("session: chat {:#x} type {:#x}: {}", message->sender, static_cast<int>(message->type), message->text);
}

// A chat that never happened: a whisper nobody wants (SMSG_CHAT_PLAYER_NOT_FOUND carries the name),
// a whisper across factions, a mute. The client shows its own error boxes for these (0x006E2E90
// picks the error id per opcode); a line in the chat log is the same thing for us, and it is the
// only way to tell a refused whisper from a lost packet.
void Session::onChannelList(const net::WorldPacket& p, std::uint32_t now) {
    auto list = net::parseChannelList(p.payload);
    if (!list) {
        {
            parseError(p, "channel list", list.error());
        }
        return;
    }
    // We only get this for a channel we are on, so it is membership confirmed.
    std::erase(m_channelQueries, list->name);
    const auto it = std::ranges::find(m_channels, list->name);
    if (it == m_channels.end()) {
        m_channels.push_back(list->name);
    }
    log::debug("session: [{}] {} member(s)", list->name, list->members.size());
    (void)now;
}

// The channel table's slot a notice is about: by the zone channel's id when it has one, else by name (orig:
// 0x004FE020 / 0x004FDFC0).
Session::ChatChannel* Session::channelSlot(std::uint32_t zoneId, std::string_view name) {
    const auto it = std::ranges::find_if(m_chatChannels, [&](const ChatChannel& c) {
        return c.number != 0 && (zoneId != 0 ? c.zoneId == zoneId : core::iequals(c.name, name));
    });
    return it != m_chatChannels.end() ? &*it : nullptr;
}

// What the client's reader (0x0050E120) turns the notice into: CHAT_MSG_CHANNEL_NOTICE with its word.
Session::ChatLine Session::channelNoticeLine(const net::ChannelNotice& notice, std::string word, std::uint32_t now) {
    auto line = chatLine(0, net::ChatType::Notification, {}, now, true, ChatLine::Origin::ChannelNotice);
    line.channelName = notice.name;
    line.notice = std::move(word);
    return line;
}

void Session::channelYouJoined(const net::ChannelNotice& notice, std::uint32_t now) {
    if (std::ranges::find(m_channels, notice.name) == m_channels.end()) {
        m_channels.push_back(notice.name);
    }
    // YOU_CHANGED when the slot was active already (orig: 0x0050E120 case 2), then the slot takes it (0x00507880).
    ChatChannel* slot = channelSlot(notice.channelId, notice.name);
    auto line = channelNoticeLine(notice, slot != nullptr && slot->active ? "YOU_CHANGED" : "YOU_JOINED", now);
    if (slot != nullptr) {
        slot->active = true;
        slot->flags = notice.flags;
        if (slot->zoneId != 0) {
            slot->name = notice.name;
        }
        line.channel = *slot;
    }
    line.text = "Joined channel: [" + notice.name + "]";
    m_chatLines.push_back(std::move(line));
    log::debug("session: we joined [{}]", notice.name);
}

void Session::channelYouLeft(const net::ChannelNotice& notice, std::uint32_t now) {
    if (const auto it = std::ranges::find(m_channels, notice.name); it != m_channels.end()) {
        m_channels.erase(it);
    }
    auto line = channelNoticeLine(notice, "YOU_LEFT", now);
    line.text = "Left channel: [" + notice.name + "]";
    m_chatLines.push_back(std::move(line));
    if (ChatChannel* slot = channelSlot(notice.channelId, notice.name)) {
        m_chatLines.back().channel = *slot;
        *slot = ChatChannel{}; // orig: 0x00507900, then 0x00507A30 frees the number
    }
    log::debug("session: we left [{}]", notice.name);
}

// Somebody else: the name comes from the same cache as any other sender, so ask for it.
void Session::channelMember(const net::ChannelNotice& notice, std::uint32_t now) {
    const auto* who = playerName(notice.guid);
    const bool joined = notice.kind == net::ChannelNotice::Kind::Joined;
    const auto* const verb = joined ? " joined " : " left ";
    // The client's line is CHAT_MSG_CHANNEL_JOIN / _LEAVE from that guid, only for a channel in its table
    // (orig: 0x0050E120 cases 0 and 1, 0x004FDEE0).
    const bool slotted = channelSlot(0, notice.name) != nullptr;
    auto line = chatLine(notice.guid, joined ? net::ChatType::ChannelJoin : net::ChatType::ChannelLeave,
                         ((who != nullptr) ? who->name : std::string("Someone")) + verb + "[" + notice.name + "]", now,
                         true, slotted ? ChatLine::Origin::Chat : ChatLine::Origin::HudOnly);
    line.channelName = notice.name;
    m_chatLines.push_back(std::move(line));
    log::debug("session: {:#x} {} [{}]", notice.guid, verb, notice.name);
}

void Session::onChannelNotify(const net::WorldPacket& p, std::uint32_t now) {
    auto notice = net::parseChannelNotice(p.payload);
    if (!notice) {
        parseError(p, "channel notice", notice.error());
        return;
    }
    switch (notice->kind) {
    case net::ChannelNotice::Kind::YouJoined: channelYouJoined(*notice, now); break;
    case net::ChannelNotice::Kind::YouLeft: channelYouLeft(*notice, now); break;
    case net::ChannelNotice::Kind::Joined:
    case net::ChannelNotice::Kind::Left: channelMember(*notice, now); break;
    case net::ChannelNotice::Kind::WrongPassword: {
        auto line = channelNoticeLine(*notice, "WRONG_PASSWORD", now);
        line.text = "Wrong password for " + notice->name + ".";
        m_chatLines.push_back(std::move(line));
        if (ChatChannel* slot = channelSlot(0, notice->name)) {
            *slot = ChatChannel{}; // orig: 0x00507A30
        }
        break;
    }
    case net::ChannelNotice::Kind::NotMember:
    case net::ChannelNotice::Kind::NotModerator: {
        // The answer to askForChannels' query (ours, not the client's) says nothing; any other is the client's
        // NOT_MEMBER / NOT_MODERATOR notice.
        const bool ours = std::erase(m_channelQueries, notice->name) > 0;
        log::debug("session: [{}]: not a member", notice->name);
        if (!ours) {
            auto line = channelNoticeLine(
                *notice, notice->kind == net::ChannelNotice::Kind::NotMember ? "NOT_MEMBER" : "NOT_MODERATOR", now);
            line.notification = false; // the HUD never showed these
            m_chatLines.push_back(std::move(line));
        }
        break;
    }
    case net::ChannelNotice::Kind::Other: break; // moderation and ownership notices are not chat
    }
}

void Session::askForChannels() {
    for (const auto& channel : net::channels()) {
        send(opcode::CMSG_CHANNEL_LIST, net::buildChannelListQuery(channel.name));
        m_channelQueries.emplace_back(channel.name);
    }
    log::debug("session: we asked for the channel lists");
}

void Session::onChatNotice(const net::WorldPacket& p, std::uint32_t now) {
    auto text = net::parseChatNotice(p.opcode, p.payload);
    if (!text) {
        {
            parseError(p, "chat notice", text.error());
        }
        return;
    }
    auto line = chatLine(0, net::ChatType::Notification, *text, now, true, ChatLine::Origin::ChatError);
    if (const auto error = net::chatNoticeError(p.opcode, p.payload)) {
        line.notice = error->key;
        line.noticeArg = error->arg;
        line.errorInChat = error->chatLine;
    } else {
        line.origin = ChatLine::Origin::HudOnly; // 0x32D: the client shows nothing
    }
    m_chatLines.push_back(std::move(line));
    log::info("session: {}", *text);
}

void Session::onNotification(const net::WorldPacket& p, std::uint32_t now) {
    auto text = net::parseNotification(p.payload);
    if (!text) {
        {
            parseError(p, "notification", text.error());
        }
        return;
    }
    m_chatLines.push_back(chatLine(0, net::ChatType::Notification, *text, now, true, ChatLine::Origin::Notification));
    log::info("session: {}", *text);
}

// Our own life is not a packet: the server tells us through our own object's UNIT_FIELD_HEALTH and
// PLAYER_FLAGS, in the ordinary update blocks. Dying is health 0; the ghost bit comes a moment later,
// when the server has built the corpse and moved us to the graveyard.
bool Session::dead() const {
    const auto* self = m_objects.find(playerGuid());
    return (self != nullptr) && object::isDead(*self, playerGuid()); // our own Feign Death is not dying
}

// PLAYER_FLAGS_GHOST is 0x10 in the server (Player.h:463). The client reads the same bit out of the
// same field - its own update handler compares PLAYER_FLAGS against 0x10 before it allows a release
// or a resurrect.
bool Session::ghost() const {
    const auto* self = m_objects.find(playerGuid());
    return (self != nullptr) && object::isGhost(*self);
}

void Session::checkLifeState(std::uint32_t now) {
    const auto isDead = dead();
    const auto isGhost = ghost();
    if (!m_death.loggedLife) {
        firstLifeCheck(isDead, isGhost);
    }
    if (isDead != m_death.wasDead) {
        m_death.wasDead = isDead;
        m_death.events.push_back({.kind = isDead ? LifeEvent::Kind::Died : LifeEvent::Kind::Health, .at = now});
        if (isDead) {
            log::info("session: we died");
            m_death.corpseGuid = 0; // the corpse is a new object; we find it below
        } else {
            // A released spirit gets health back before the ghost bit is set, so this is not
            // "we are alive": the ghost line follows a moment later.
            log::info("session: our health is back ({} ghost bit)", isGhost ? "with" : "no");
            m_death.corpseGuid = 0;
        }
    }
    if (isGhost != m_death.wasGhost) {
        m_death.wasGhost = isGhost;
        askWhereOurCorpseIs(isGhost);
        m_death.events.push_back({.kind = isGhost ? LifeEvent::Kind::Ghost : LifeEvent::Kind::Resurrect, .at = now});
        if (isGhost) {
            log::info("session: we are a ghost (release spirit done, at the graveyard)");
        } else {
            log::info("session: the ghost bit is gone, we are back");
            m_death.resurrectRequest.reset();
        }
    }
    if (m_death.corpseGuid == 0 && (isDead || isGhost)) {
        findOwnCorpse();
    }
}

// orig: 0x00524A30 (GameUI_EnterWorld and Player_OnGhostChanged): the corpse's place is forgotten (0x00523DB0 with map
// -1, the minimap's corpse POI emptied), and a ghost asks for it again with MSG_CORPSE_QUERY. Not done: the arena
// exception (g_activeBattlefieldInstanceType 4) and the event 0x186 it fires.
void Session::askWhereOurCorpseIs(bool isGhost) {
    m_death.corpseQuery.reset();
    if (isGhost) {
        queryCorpse();
    }
}

void Session::firstLifeCheck(bool isDead, bool isGhost) {
    m_death.loggedLife = true;
    askWhereOurCorpseIs(isGhost);
    askForChannels(); // which channels we are on is only knowable by asking
    // The account's data times (the glue screens send this before the character list; the server answers in
    // the world too). The character's arrive by themselves on entering it.
    send(opcode::CMSG_READY_FOR_ACCOUNT_DATA_TIMES);
    if (const auto* self = m_objects.find(playerGuid())) {
        // A ghost has 1 health, so it is not dead by its health: the flag says it (T-0220).
        std::string_view state = isDead ? "dead" : "alive";
        if (isGhost) {
            state = "a ghost";
        }
        log::debug("session: our own state at login: {}/{} health, PLAYER_FLAGS {:#x} ({})",
                   self->u32(net::uf::UNIT_FIELD_HEALTH), self->u32(net::uf::UNIT_FIELD_MAXHEALTH),
                   self->u32(net::uf::PLAYER_FLAGS), state);
    }
}

// The corpse is a CORPSE object whose CORPSE_FIELD_OWNER is us (the server creates it right
// where we fell and sends it to the owner - AzerothCore's Corpse::UpdateToPlayer). It can
// turn up a moment after either state, so this keeps looking until it arrives.
void Session::findOwnCorpse() {
    m_objects.forEach([&](const object::Object& o) {
        if (m_death.corpseGuid != 0 || o.type() != net::ObjectTypeId::Corpse) {
            return;
        }
        if (o.u64(net::uf::CORPSE_FIELD_OWNER) == playerGuid()) {
            m_death.corpseGuid = o.guid();
            log::debug("session: our corpse is {:#x}", o.guid());
        } else if (!m_sawForeignCorpse) {
            m_sawForeignCorpse = true;
            log::debug("session: a corpse {:#x} belonging to someone else", o.guid());
        }
    });
}

std::vector<Session::LifeEvent> Session::takeLifeEvents() { return std::exchange(m_death.events, {}); }

void Session::releaseSpirit() {
    if (!dead() || ghost()) {
        return; // the client checks the same (FUN_006D2950's two vtable calls)
    }
    send(opcode::CMSG_REPOP_REQUEST, net::buildReleaseSpirit());
    log::debug("session: released our spirit");
}

void Session::onResurrectRequest(const net::WorldPacket& p, std::uint32_t) {
    auto request = net::parseResurrectRequest(p.payload);
    if (!request) {
        {
            parseError(p, "resurrect request", request.error());
        }
        return;
    }
    m_death.resurrectRequest = *request;
    log::debug("session: {} ({:#x}) wants to resurrect us{}",
               request->resurrectorName.empty() ? "someone" : request->resurrectorName, request->resurrector,
               (request->resurrectionSickness != 0) ? " (sickness)" : "");
}

void Session::queryCorpse() { send(opcode::MSG_CORPSE_QUERY, net::buildCorpseQuery()); }

void Session::onDeathReleaseLocation(const net::WorldPacket& p, std::uint32_t) {
    parseAndStore(p, net::parseDeathReleaseLocation, m_death.releaseLocation, "death release location");
}

void Session::onCorpseReclaimDelay(const net::WorldPacket& p, std::uint32_t now) {
    parseAndStore(p, net::parseCorpseReclaimDelay, m_death.corpseReclaimDelay, "corpse reclaim delay",
                  [now](auto delay) { return std::pair{delay, now}; });
}

void Session::onCorpseQuery(const net::WorldPacket& p, std::uint32_t) {
    parseAndStore(p, net::parseCorpseQueryResponse, m_death.corpseQuery, "corpse query");
}

void Session::onPreResurrect(const net::WorldPacket& p, std::uint32_t) {
    parseAndStore(p, net::parsePreResurrect, m_death.preResurrectGuid, "pre-resurrect");
}

// orig: NetClient_HandleMirrorTimer @ 0x00519A50. The client keeps only types 0..2 and ignores the
// rest after logging them; the tutorial it triggers for the first fatigue/breath bar is not ours.
void Session::onStartMirrorTimer(const net::WorldPacket& p, std::uint32_t now) {
    const auto start = net::parseStartMirrorTimer(p.payload);
    if (!start) {
        {
            parseError(p, "start mirror timer", start.error());
        }
        return;
    }
    log::debug("session: mirror timer {} started at {}/{} ms, scale {}{}", start->type, start->value, start->max,
               start->scale, (start->paused != 0) ? " (paused)" : "");
    if (start->type >= m_mirrorTimers.size()) {
        return;
    }
    m_mirrorTimers[start->type] = MirrorTimer{
        .value = start->value,
        .max = start->max,
        .scale = start->scale,
        .paused = start->paused != 0,
        .spellId = start->spellId,
        .startedAt = now,
    };
}

// The client hands a pause to the UI only; its MirrorTimerFrame then stops moving the bar, which
// MirrorTimer::progressAt does by holding the value reached now.
void Session::onPauseMirrorTimer(const net::WorldPacket& p, std::uint32_t now) {
    const auto pause = net::parsePauseMirrorTimer(p.payload);
    if (!pause) {
        {
            parseError(p, "pause mirror timer", pause.error());
        }
        return;
    }
    log::debug("session: mirror timer {} {}", pause->type, (pause->paused != 0) ? "paused" : "resumed");
    if (pause->type >= m_mirrorTimers.size()) {
        return;
    }
    auto& slot = m_mirrorTimers[pause->type];
    if (!slot) {
        return;
    }
    auto& timer = *slot;
    const bool paused = pause->paused != 0;
    if (paused == timer.paused) {
        return;
    }
    // Rebase on the value now, so it holds there (pausing) or runs on from there (resuming).
    timer.value = static_cast<std::uint32_t>(std::clamp<std::int64_t>(timer.progressAt(now), 0, timer.max));
    timer.startedAt = now;
    timer.paused = paused;
}

void Session::onStopMirrorTimer(const net::WorldPacket& p, std::uint32_t) {
    const auto type = net::parseStopMirrorTimer(p.payload);
    if (!type) {
        {
            parseError(p, "stop mirror timer", type.error());
        }
        return;
    }
    log::debug("session: mirror timer {} stopped", *type);
    if (*type < m_mirrorTimers.size()) {
        m_mirrorTimers[*type].reset();
    }
}

std::optional<net::ResurrectRequest> Session::takeResurrectRequest() {
    return std::exchange(m_death.resurrectRequest, std::nullopt);
}

void Session::answerResurrect(std::uint64_t resurrector, bool accept) {
    if (resurrector == 0) {
        return;
    }
    send(opcode::CMSG_RESURRECT_RESPONSE, net::buildResurrectResponse(resurrector, accept ? 1 : 0));
    log::debug("session: {} the resurrect request of {:#x}", accept ? "accepted" : "declined", resurrector);
}

std::vector<net::SwingError> Session::takeSwingErrors() { return std::exchange(m_swingErrors, {}); }

std::vector<CombatEvent> Session::takeCombatEvents() { return std::exchange(m_combatEvents, {}); }
std::vector<EnchantmentLogEvent> Session::takeEnchantmentLogs() { return std::exchange(m_enchantmentLogs, {}); }

std::vector<net::Emote> Session::takeEmotes() { return std::exchange(m_emotes, {}); }

std::vector<XpEvent> Session::takeXpEvents() { return std::exchange(m_xpEvents, {}); }

std::vector<net::ItemPushResult> Session::takeItemPushes() { return std::exchange(m_itemPushes, {}); }

std::optional<std::uint32_t> Session::takeCinematic() {
    std::optional<std::uint32_t> id;
    id.swap(m_loginState.cinematic);
    return id;
}

bool Session::logout(std::chrono::milliseconds wait) {
    if (m_disconnected) {
        return false;
    }
    send(opcode::CMSG_LOGOUT_REQUEST);
    const auto deadline = std::chrono::steady_clock::now() + wait;
    while (!m_loggedOut && !m_disconnected && std::chrono::steady_clock::now() < deadline) {
        update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    log::info("session: {}", m_loggedOut ? "logged out" : "logout not instant here; closing anyway");
    return m_loggedOut;
}

void Session::requestLogout(bool quit) {
    if (m_disconnected || m_logoutPending) {
        return;
    }
    m_logoutQuit = quit;
    m_logoutPending = true;
    send(opcode::CMSG_LOGOUT_REQUEST);
}

void Session::forceLogout() {
    if (m_disconnected) {
        return;
    }
    m_logoutQuit = false;
    send(opcode::CMSG_PLAYER_LOGOUT);
}

void Session::cancelLogout() {
    if (m_disconnected) {
        return;
    }
    send(opcode::CMSG_LOGOUT_CANCEL);
    m_logoutPending = false;
}

std::unique_ptr<Session> Session::leaveWorld() {
    m_stop = true;
    if (m_thread.joinable()) {
        m_thread.join();
    }
    // What the receive thread still queued belongs to the world just left.
    {
        std::scoped_lock const lock(m_inboxMutex);
        m_inbox.clear();
    }
    uploadConfigCaches(now(), true); // see saveConfigCache
    m_disconnected = true;
    return overTransport(std::move(m_world), m_timeout, m_clock);
}

std::optional<Teleport> Session::takeTeleport() { return std::exchange(m_teleport, std::nullopt); }

void Session::finishWorldPort() { send(opcode::MSG_MOVE_WORLDPORT_ACK); }

// The account data's times: ask for the macro files the server has (the client asks for a type whose time is newer
// than its cached copy; we keep none, so any time at all). The account's types come once we said we are ready
// (CMSG_READY_FOR_ACCOUNT_DATA_TIMES, update()), the character's on entering the world.
void Session::onAccountDataTimes(const net::WorldPacket& p, std::uint32_t) {
    const auto times = net::parseAccountDataTimes(p.payload);
    if (!times) {
        {
            parseError(p, "account data times", times.error());
        }
        return;
    }
    m_accountDataTime = times->serverTime; // orig: 0x006B94C0 -> 0x00C7BFF0
    for (const auto type : {net::account_data::kGlobalConfig, net::account_data::kCharacterConfig}) {
        // Nothing stored: the client's callback runs at once with its own file (0x006B9050); we have none.
        if ((times->mask & (1u << type)) != 0 && times->times[type] == 0) {
            m_configCaches.at(type).known = true;
        }
    }
    for (const auto type : {
             net::account_data::kGlobalConfig,
             net::account_data::kCharacterConfig,
             net::account_data::kGlobalMacros,
             net::account_data::kCharacterMacros,
         }) {
        const auto bit = 1u << type;
        if ((times->mask & bit) == 0 || times->times[type] == 0 || (m_accountDataAsked & bit) != 0) {
            continue;
        }
        m_accountDataAsked |= bit;
        send(opcode::CMSG_REQUEST_ACCOUNT_DATA, net::buildRequestAccountData(type));
        log::debug("session: asking for account data type {} (from {})", type, times->times[type]);
    }
}

// orig: 0x006B9730. The config and macro files; the others (bindings, layout, chat) are not read yet.
void Session::onUpdateAccountData(const net::WorldPacket& p, std::uint32_t) {
    auto data = net::parseUpdateAccountData(p.payload);
    if (!data) {
        {
            parseError(p, "account data", data.error());
        }
        return;
    }
    if (data->type == net::account_data::kGlobalConfig || data->type == net::account_data::kCharacterConfig) {
        auto& cache = m_configCaches.at(data->type);
        cache.text = std::move(data->text);
        cache.known = true;
        log::debug("session: {} config, {} byte(s)", data->type == 0 ? "account" : "character", cache.text.size());
        return;
    }
    if (data->type != net::account_data::kGlobalMacros && data->type != net::account_data::kCharacterMacros) {
        return;
    }
    auto& set = m_macros[data->type == net::account_data::kGlobalMacros ? 0 : 1];
    set = parseMacros(data->text);
    log::debug("session: {} {} macro(s)", set.size(),
               data->type == net::account_data::kGlobalMacros ? "account" : "character");
}

std::optional<std::string_view> Session::configCache(std::uint32_t type) const {
    if (type >= m_configCaches.size() || !m_configCaches.at(type).known) {
        return std::nullopt;
    }
    return m_configCaches.at(type).text;
}

void Session::saveConfigCache(std::uint32_t type, std::string text) {
    if (type >= m_configCaches.size()) {
        return;
    }
    constexpr std::uint32_t kSaveDelayMs = 30000; // orig: 0x006B9440 arms SaveTimerHandler for 30 s
    auto& cache = m_configCaches.at(type);
    cache.pending = std::move(text);
    cache.sendAt = now() + kSaveDelayMs;
}

void Session::uploadConfigCaches(std::uint32_t now, bool all) {
    for (std::uint32_t type = 0; type < m_configCaches.size(); ++type) {
        auto& cache = m_configCaches.at(type);
        if (!cache.pending) {
            continue;
        }
        if (!all && static_cast<std::int32_t>(now - cache.sendAt) < 0) {
            continue;
        }
        auto text = std::move(*cache.pending);
        cache.pending.reset();
        if (text == cache.text) {
            continue; // orig: 0x006B9340: the same MD5 sends nothing
        }
        auto packet = net::buildUpdateAccountData(type, m_accountDataTime++, text);
        if (!packet) {
            log::warn("session: config type {} not sent: {}", type, packet.error());
            continue;
        }
        send(opcode::CMSG_UPDATE_ACCOUNT_DATA, *packet);
        log::debug("session: sent the {} config ({} byte(s))", type == 0 ? "account" : "character", text.size());
        cache.text = std::move(text);
    }
}

const Macro* Session::macro(std::uint32_t id) const {
    for (const auto& set : m_macros) {
        for (const auto& m : set) {
            if (m.id == id) {
                return &m;
            }
        }
    }
    return nullptr;
}

// orig: 0x007FDC60 - both opcodes, the value replacing what that bit and op had.
void Session::onSpellModifier(const net::WorldPacket& p, std::uint32_t) {
    const auto update = net::parseSpellModifier(p.payload);
    if (!update) {
        {
            parseError(p, "spell modifier", update.error());
        }
        return;
    }
    const bool pct = p.opcode == opcode::SMSG_SET_PCT_SPELL_MODIFIER;
    m_spells.spellModifier(*update, pct);
    log::debug("session: spell modifier bit {} op {} = {}{}", update->bit, update->op, update->value, pct ? "%" : "");
}

// orig: 0x0080FC4C. The caster's field array starts at UNIT_FIELD_CHARM, so +0x18/+0x1C are CHARMEDBY and
// +0x20/+0x24 are SUMMONEDBY; the client falls through to SUMMONEDBY when CHARMEDBY is empty.
bool Session::ourMinion(std::uint64_t guid) const {
    if (guid == 0 || guid == playerGuid()) {
        return false;
    }
    const auto* unit = m_objects.find(guid);
    if (unit == nullptr) {
        return false;
    }
    return unit->u64(net::uf::UNIT_FIELD_CHARMEDBY) == playerGuid() ||
           unit->u64(net::uf::UNIT_FIELD_SUMMONEDBY) == playerGuid();
}

void Session::onSpellStart(const net::WorldPacket& p, std::uint32_t nowMs) {
    auto cast = net::parseSpellStart(p.payload);
    if (!cast) {
        parseError(p, "spell start", cast.error());
        return;
    }
    if ((cast->castFlags & net::cast_flag::PowerLeft) != 0u) {
        const auto* caster = m_objects.find(cast->caster);
        const int type = caster != nullptr ? powerTypeForUnit(*caster) : 0;
        // orig 0x00722C50: PowerLeft carries the power after the cast.
        if (powerTypeTracked(type)) {
            initPredictedPower(cast->caster);
            auto& st = m_predictedPower[cast->caster];
            st.value[static_cast<std::size_t>(type)] =
                caster != nullptr ? clampPower(*caster, type, static_cast<std::int32_t>(cast->power))
                                  : static_cast<std::int32_t>(cast->power);
            st.acc[static_cast<std::size_t>(type)] = 0;
            if (auto* mutableCaster = m_objects.find(cast->caster); mutableCaster != nullptr) {
                mutableCaster->setField(
                    static_cast<std::uint16_t>(net::uf::UNIT_FIELD_POWER1 + type),
                    static_cast<std::uint32_t>(std::max<std::int32_t>(0, st.value[static_cast<std::size_t>(type)])));
            }
        }
        if (type == 0) {
            notePowerCost(cast->caster, 0, nowMs);
        }
    }
    m_spells.spellStart(*cast, nowMs);
}

// orig: Spell_C_HandleSpellGo @ 0x0080E1B0, whose owner check at 0x0080FC4C puts a minion's cast on the pet's
// cooldown list (index 1) instead of ours.
void Session::onSpellGo(const net::WorldPacket& p, std::uint32_t nowMs) {
    auto go = net::parseSpellGo(p.payload);
    if (!go) {
        parseError(p, "spell go", go.error());
        return;
    }
    if ((go->castFlags & net::cast_flag::PowerLeft) != 0u) {
        const auto* caster = m_objects.find(go->caster);
        const int type = caster != nullptr ? powerTypeForUnit(*caster) : 0;
        if (powerTypeTracked(type)) {
            initPredictedPower(go->caster);
            auto& st = m_predictedPower[go->caster];
            st.value[static_cast<std::size_t>(type)] =
                caster != nullptr ? clampPower(*caster, type, static_cast<std::int32_t>(go->power))
                                  : static_cast<std::int32_t>(go->power);
            st.acc[static_cast<std::size_t>(type)] = 0;
            if (auto* mutableCaster = m_objects.find(go->caster); mutableCaster != nullptr) {
                // Keep field in sync with server-reported post-cast power.
                mutableCaster->setField(
                    static_cast<std::uint16_t>(net::uf::UNIT_FIELD_POWER1 + type),
                    static_cast<std::uint32_t>(std::max<std::int32_t>(0, st.value[static_cast<std::size_t>(type)])));
            }
        }
        if (type == 0) {
            notePowerCost(go->caster, 0, nowMs); // orig: mana interrupt window on spell go
        }
    }
    m_spells.spellGo(*go, nowMs, ourMinion(go->caster));
}

// orig: 0x005D6B90. A zero guid takes the bar away (the pet died, was dismissed or unsummoned).
void Session::onPetSpells(const net::WorldPacket& p, std::uint32_t now) {
    auto spells = net::parsePetSpells(p.payload);
    if (!spells) {
        {
            parseError(p, "pet spells", spells.error());
        }
        return;
    }
    // orig: 0x005D6B90 resets the pet's cooldown list before adding what the packet carries. It is the same list
    // Spell_C_SpellCooldownLeft reads with its hardcoded index 1 (0x00809000).
    m_spells.petSpells(spells->pet, spells->cooldowns, now);
    if (spells->pet == 0) {
        if (m_pet) {
            log::debug("session: our pet's bar is gone");
        }
        m_pet.reset();
        return;
    }
    log::debug("session: pet {:#x} (family {}), {} spells, react {} command {}", spells->pet, spells->family,
               spells->spells.size(), spells->reactState(), spells->commandState());
    m_pet = std::move(*spells);
}

// orig: 0x005D4210 (CastPetAction, PetAttack, PetFollow, ... all end here). The client's own checks before
// sending (a spell's range and cooldown, an attack's target) are the caller's.
void Session::petAction(std::size_t slot, std::uint64_t target) {
    if (slot >= net::kPetActionSlots) {
        return;
    }
    if (!m_pet) {
        return;
    }
    auto& pet = *m_pet;
    const auto action = pet.actions[slot];
    // An empty slot, or an empty spell slot (kind 1, id 0, as the server fills them): the client finds no spell
    // for it and sends nothing.
    if (action == 0 || (net::petActionKind(action) == 1 && net::petActionId(action) == 0)) {
        return;
    }
    send(opcode::CMSG_PET_ACTION, net::buildPetAction(pet.pet, action, target));
    // The client shows the new mode at once (0x005D2FF0 for a reaction, 0x005D3020 for stay/follow).
    const auto id = net::petActionId(action);
    if (net::petActionKind(action) == net::pet_action::Reaction) {
        pet.state = (pet.state & ~0xFFu) | (id & 0xFF);
    } else if (net::petActionKind(action) == net::pet_action::Command && id < net::pet_action::kCommandAttack) {
        pet.state = (pet.state & ~0xFF00u) | ((id & 0xFF) << 8);
    }
    log::debug("session: pet action {:#x} at {:#x}", action, target);
}

std::uint8_t Session::standState() const {
    const auto* self = m_objects.find(playerGuid());
    return (self != nullptr) ? self->byte(net::uf::UNIT_FIELD_BYTES_1, 0) : 0;
}

// orig: CGPlayer_C_RequestStandState @ 0x006DCB40. Its checks, as far as they are known: our health
// (field 0x18) above 0, no UNIT_FLAG_TAXI_FLIGHT (0x100000), no feign death (UNIT_FIELD_FLAGS_2 bit 1),
// no channelled spell (the client lets one through whose Attributes have 0x8000000, castable while
// sitting; we refuse them all), and for any state but standing none of the movement flags 0x2E0100F
// (moving, falling, swimming, flying), for sitting and sleeping not turning either (0x30). Four more
// (CGUnit_C + 0x9C0/0xA38/0xA60, FUN_0056C220, FUN_00714AC0) are not understood; docs/re/stand-state.md.
bool Session::requestStandState(std::uint8_t state) {
    const auto* self = m_objects.find(playerGuid());
    if (self == nullptr) {
        return false;
    }
    if (const auto refusal = standStateRefusal(*self, m_moverState, state)) {
        log::debug("session: stand state {} refused: {}", state, refusal->reason);
        return false;
    }
    send(opcode::CMSG_STANDSTATECHANGE, net::buildStandStateChange(state));
    m_standStatesAsked.push_back(state); // then CGUnit_C_OnStandStateChanged(state) on our unit at once
    log::debug("session: asked to change stand state {} -> {}", standState(), state);
    return true;
}

void Session::updateMover(const MoverState& state) {
    // Starting to move stands us up: the client asks for it after its move events (0x007413F0 calls
    // RequestStandState(0) when the stand state is not 0), and the server stands us up too.
    const auto translating = [](const MoverState& s) {
        return s.forward || s.backward || s.strafeLeft || s.strafeRight || s.airborne;
    };
    if (translating(state) && !translating(m_moverState) && standState() != 0) {
        m_moverState = state;
        requestStandState(0);
    }
    // orig: the mover's start calls (0x0072E5D0 forward/backward, 0x0072E680, 0x0072E730, the jump 0x0072E9B0) -
    // starting to walk, strafe, turn or jump while looting closes the loot window with its release
    // (LootFrame_Close(1, 1, 0)). Turning with the mouse (set facing, 0x0072EA50) does not.
    const auto started = [&](bool MoverState::* key) { return state.*key && !(m_moverState.*key); };
    if (m_lootGuid != 0 &&
        (started(&MoverState::forward) || started(&MoverState::backward) || started(&MoverState::strafeLeft) ||
         started(&MoverState::strafeRight) || started(&MoverState::turnLeft) || started(&MoverState::turnRight) ||
         (state.jumped && state.airborne && !m_moverState.airborne))) {
        closeLoot();
    }
    // orig FUN_0071C930 -> FUN_006E9A60 -> FUN_0098B540: landing with PendingRoot (rooted in the air, or a
    // knockback while rooted) sets Root then. Which of the landing's packets carries it first is not captured.
    if (m_moverState.airborne && !state.airborne &&
        (m_vehicleState.moverFlags() & net::movement_flag::PendingRoot) != 0) {
        m_vehicleState.setMoverFlags((m_vehicleState.moverFlags() & ~net::movement_flag::PendingRoot) |
                                     net::movement_flag::Root);
    }
    m_moverState = state;
    // What the server imposed on our mover rides along in every MovementInfo we send (moverInfo), and so does our
    // seat while it moves us on a vehicle we do not drive.
    m_moverState.serverFlags = m_vehicleState.moverFlags();
    m_moverState.serverFlags2 = m_vehicleState.moverFlags2();
    const auto mover = moverGuid();
    if (mover == playerGuid() && m_vehicleState.seat() && !m_moverState.transport) {
        m_moverState.transport = seatBlock();
    }
    if (m_selfSpline || mover == 0) {
        return; // the server moves us (finishServerSpline), or we move nothing
    }
    m_movePackets.clear();
    const auto time = now();
    m_mover.update(m_moverState, time, m_movePackets);
    for (const auto& packet : m_movePackets) {
        send(packet.opcode, net::buildMovePacket(mover, packet.movement));
        ++m_stats.moveSent;
    }
    // A vehicle we drive is not echoed back by the server: its object goes where we moved it, as the client's
    // unit is the one its CMovement moves.
    if (mover != playerGuid()) {
        m_objects.applyMove(mover, moverInfo(time), time);
    }
}

void Session::resetMover(const MoverState& state) {
    m_moverState = state;
    m_moverState.serverFlags = m_vehicleState.moverFlags();
    m_moverState.serverFlags2 = m_vehicleState.moverFlags2();
    m_mover.reset(m_moverState, now());
}

void Session::finishKnockBack(const MoverState& state) {
    if (!m_knockBackCounter) {
        return;
    }
    m_moverState = state;
    send(opcode::CMSG_MOVE_KNOCK_BACK_ACK, net::buildMoveAck(moverGuid(), *m_knockBackCounter, moverInfo(now())));
    m_knockBackCounter.reset();
    resetMover(state);
}

void Session::finishServerSpline(const MoverState& state) {
    if (!m_selfSpline) {
        return;
    }
    const auto& spline = *m_selfSpline;
    m_moverState = state;
    // orig: the 3→0 passenger state fires UNIT_EXITED_VEHICLE (0x24E) once the seat is gone.
    const bool leavingVehicle = m_vehicleState.seat().has_value();
    if (m_vehicleState.seat()) {
        queueVehicleTransition(VehicleTransition::Exited, *m_vehicleState.seat());
    }
    m_vehicleState.clearSeat(); // the spline off a seat (docs/re/vehicles.md); its acks still carried the seat
    const auto info = moverInfo(now());
    send(opcode::CMSG_MOVE_SPLINE_DONE, net::buildSplineDone(playerGuid(), info, spline));
    // The original's exit sends only SPLINE_DONE here, then the landing (0x0073D4A0) as FALL_LAND;
    // MSG_MOVE_STOP is what a normal server spline ends with (docs/re/vehicles.md).
    if (!leavingVehicle) {
        send(opcode::MSG_MOVE_STOP, net::buildMovePacket(playerGuid(), info));
    }
    m_stats.moveSent += leavingVehicle ? 1 : 2;
    m_selfSpline.reset();
    resetMover(state);
}

std::uint64_t Session::moverGuid() const {
    // Before our player's create block (a session fed packets in a test) our player is the mover.
    return m_vehicleState.moverGuid(playerGuid());
}

net::MovementInfo Session::moverInfo(std::uint32_t time) {
    m_moverState.serverFlags = m_vehicleState.moverFlags();
    m_moverState.serverFlags2 = m_vehicleState.moverFlags2();
    if (moverGuid() == playerGuid() && m_vehicleState.seat() && !m_moverState.transport) {
        m_moverState.transport = seatBlock(); // seated on a vehicle we do not drive (docs/re/vehicles.md)
    }
    return MovementSender::movementInfo(m_moverState, time);
}

} // namespace ow::client
