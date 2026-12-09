#pragma once

// A game session: logon, realm, character list, enter world, then the in-world packet traffic.
// login() does all of it for the client; tools can take the steps one at a time
// (connect -> characters / createCharacter -> enterWorld). Received packets are read on a network thread (as the
// original's WowConnection does) and handled on the main thread in update(), which keeps the object manager current and
// answers what the server expects answered (time sync, pings, movement acks).
//
// Threads: a Session belongs to the thread that calls update() (the main thread). Every member
// function, the accessors included, must be called from that thread only. The network thread
// touches nothing but the inbox (m_inbox, m_threadError under m_inboxMutex), the two atomics and
// net::WorldSession::receive(), which may run beside send() (world_session.hpp).
// Protocol notes: docs/protocol/world.md, docs/protocol/movement.md.

#include "ow/client/interact.hpp"
#include "ow/client/loot_roll.hpp"
#include "ow/client/macros.hpp"
#include "ow/client/movement_sender.hpp"
#include "ow/client/spells.hpp"
#include "ow/client/transport.hpp"
#include "ow/client/vehicle_state.hpp"
#include "ow/net/achievement.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/net/chat.hpp"
#include "ow/net/combat.hpp"
#include "ow/net/death.hpp"
#include "ow/net/equipment_set.hpp"
#include "ow/net/gm_ticket.hpp"
#include "ow/net/gossip.hpp"
#include "ow/net/group.hpp"
#include "ow/net/inventory.hpp"
#include "ow/net/login_state.hpp"
#include "ow/net/logs.hpp"
#include "ow/net/loot.hpp"
#include "ow/net/merchant.hpp"
#include "ow/net/mirror_timer.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/pet.hpp"
#include "ow/net/query.hpp"
#include "ow/net/quest.hpp"
#include "ow/net/spell.hpp"
#include "ow/net/world_session.hpp"
#include "ow/net/world_state.hpp"
#include "ow/object/object_manager.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <flat_map>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ow::client {

struct LoginOptions {
    std::string host = "127.0.0.1";
    std::uint16_t port = 3724;
    std::string user, password;
    std::string realm;                 // empty: the first realm
    std::string character;             // empty: the first character
    std::filesystem::path capturePath; // record the world session (.owpk) when set
    std::chrono::milliseconds timeout = std::chrono::seconds(10);
};

// The server placed or moved us: our own create block in SMSG_UPDATE_OBJECT (login, after a map
// change), a teleport within the map (MSG_MOVE_TELEPORT_ACK, already acknowledged), or another map
// (SMSG_NEW_WORLD; call Session::finishWorldPort once the new map is loaded).
struct Teleport {
    std::uint32_t mapId = 0;
    net::Vec3 position;
    float orientation = 0;
    bool newMap = false;
};

// One melee swing or one spell's damage (or heal), as the server reported it. The app shows the
// numbers and the words over the victim; `at` is the client clock (Session::now) so the two ends of a
// trade line up.
struct CombatEvent {
    enum class Kind : std::uint8_t { Swing, Spell, Periodic, Heal, PeriodicHeal, Energize, Environment };

    Kind kind = Kind::Swing;
    std::uint64_t attacker = 0, target = 0;
    std::uint32_t damage = 0;
    std::uint32_t victimState = 0; // 2 dodged, 3 parried, 4/5 blocked, 6 missed (else hit)
    bool crit = false;
    std::uint32_t at = 0;
    std::uint32_t spellId = 0; // 0 for a melee swing
    std::uint32_t school = 0;  // spells: the school mask (1 physical, 4 fire, 16 frost, ...)
    // A power gain (SMSG_SPELLENERGIZELOG): `damage` is the amount gained, drawn as "+N" like a heal.
    std::uint8_t powerType = 0; // an energize's net::power value
    // Environmental damage (SMSG_ENVIRONMENTAL_DAMAGE_LOG): no attacker, the victim takes `damage`
    // from `environmentType` (a net::environmentDamage value: falling, drowning, lava, ...).
    std::uint8_t environmentType = 0;
};

// SMSG_ENCHANTMENTLOG with the client clock at arrival, waiting for the app's combat-log pump (T-0363).
// orig: 0x00751050 turns it into an ENCHANT_APPLIED/ENCHANT_REMOVED combat-log entry, not a chat line.
struct EnchantmentLogEvent {
    net::EnchantmentLog log;
    std::uint32_t at = 0;
};

// Experience since the last takeXpEvents(): an SMSG_LOG_XPGAIN (a kill or a quest turn-in) or a
// discovered area (SMSG_EXPLORATION_EXPERIENCE). The client shows the gain and its "Discovered %s"
// line; we keep all three kinds in one list so the app sees them in arrival order.
struct XpEvent {
    enum class Kind : std::uint8_t { Kill, Quest, Exploration };

    Kind kind = Kind::Quest;
    std::uint64_t victim = 0; // LOG_XPGAIN only: 0 for quest and exploration xp
    std::uint32_t amount = 0; // the total xp, or the exploration's xp
    std::uint32_t base = 0;   // LOG_XPGAIN type 0 only: the xp before the group bonus
    float groupRate = 1.0f;   // ... and the group bonus rate that was applied
    std::uint32_t area = 0;   // EXPLORATION_EXPERIENCE only: the AreaTable id
    std::uint8_t type = 0;    // LOG_XPGAIN: 0 a kill, 1 quest/other
    bool recruitAFriend = false;
    std::uint32_t at = 0; // the client clock
};

// What every unit is attacking, from SMSG_ATTACKSTART/STOP. The unit swings on its own clock, so
// this is what the presenter needs to animate it; flat_map because it is read every frame.
using AttackTargets = std::flat_map<std::uint64_t, std::uint64_t>;

// A mirror timer (breath, fatigue, feign death) as the client keeps it: what the start packet said
// and when it arrived (the slot at 0x00BD0B80 + 28 * type, docs/protocol/mirror-timer.md).
struct MirrorTimer {
    std::uint32_t value = 0, max = 0; // ms, as of `startedAt`
    std::int32_t scale = 0;           // change per ms: -1 running out, > 0 refilling
    bool paused = false;
    std::uint32_t spellId = 0;   // names the bar when set (feign death), else the type's label
    std::uint32_t startedAt = 0; // the client clock
    // The value now, in ms. orig: Script_GetMirrorTimerProgress @ 0x00517AA0 - value + scale *
    // elapsed, not clamped (the status bar clamps). A paused timer holds the value it paused at, as
    // MirrorTimerFrame's OnUpdate stops reading while paused.
    [[nodiscard]] std::int64_t progressAt(std::uint32_t now) const {
        if (paused) {
            return value;
        }
        return value + std::int64_t{scale} * static_cast<std::int32_t>(now - startedAt);
    }
};
using MirrorTimers = std::array<std::optional<MirrorTimer>, net::kMirrorTimerTypes>;

// Our own unit's sheath changes the UI asks for, which the app runs at its next frame (it has the model the client's
// checks read): ToggleSheath (orig: 0x006E23A0) and a text emote's put-away (CGPlayer_C_DoTextEmote 0x006DD9E0 ->
// CGUnit_C_SetSheathState(0, 1, 0)).
enum class SelfSheath : std::uint8_t {
    Toggle,
    PutAway,
};

// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding) one per process; declaration order is teardown order
class Session {
public:
    struct ThreatState;
    struct WorldStateInfo;
    struct LoginState;
    struct DeathState;
    // Blocks until we are in the world (SMSG_LOGIN_VERIFY_WORLD) or something fails: connect(), then
    // enterWorld() with options.character (or the first character).
    static std::expected<std::unique_ptr<Session>, std::string> login(const LoginOptions& options);

    // The steps of login(), for tools. connect() stops at character select (options.character unused).
    static std::expected<std::unique_ptr<Session>, std::string> connect(const LoginOptions& options);
    // Clock source for Session::now() and gameTimeAt (defaults to std::chrono::steady_clock::now).
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    // A session at character select over `transport` (what Logon::connectTo builds from the world
    // session, and what tests build from a fake one). `timeout` bounds the blocking steps below.
    static std::unique_ptr<Session> overTransport(std::unique_ptr<Transport> transport,
                                                  std::chrono::milliseconds timeout, Clock clock = {});
    // The account logged in with and the realm's name (Logon::connectTo sets them; empty for a test's session):
    // where the client keeps the account's and the character's WTF files (WTF\Account\<account>\<realm>\...).
    void setIdentity(std::string account, std::string realm) {
        m_accountName = std::move(account);
        m_realmName = std::move(realm);
    }
    [[nodiscard]] const std::string& accountName() const { return m_accountName; }
    [[nodiscard]] const std::string& realmName() const { return m_realmName; }
    // Character select only (before enterWorld).
    std::expected<std::vector<net::CharacterInfo>, std::string> characters();
    std::expected<void, std::string> createCharacter(const net::NewCharacter& character);
    // Logs `name` in (case-insensitive) and blocks until the world is verified; then the network thread
    // starts and update() takes over.
    std::expected<void, std::string> enterWorld(std::string_view name);
    // The same with a character characters() listed (the character screen's EnterWorld: no new list).
    std::expected<void, std::string> enterWorld(const net::CharacterInfo& character);

    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    const net::CharacterInfo& character() const { return m_character; }
    std::uint64_t playerGuid() const { return m_character.guid; }
    std::uint32_t mapId() const { return m_mapId; }
    // Where SMSG_LOGIN_VERIFY_WORLD put us.
    const net::Vec3& loginPosition() const { return m_loginPosition; }
    float loginOrientation() const { return m_loginOrientation; }

    // The client clock (ms) used in movement packets and the time sync.
    std::uint32_t now() const;
    // The session's underlying steady clock sample (steady_clock::now() unless injected for tests).
    [[nodiscard]] std::chrono::steady_clock::time_point clockNow() const { return m_clock(); }
    // Predicted power (orig: 0x0071C2E0/0x00722C50/0x00722D80/0x00728A20, docs/re/power-prediction.md).
    void initPredictedPower(std::uint64_t guid);
    void notePowerFieldChanged(std::uint64_t guid, int type, std::uint32_t fieldValue, std::uint32_t nowMs);
    void noteMaxPowerFieldChanged(std::uint64_t guid, int type, std::uint32_t nowMs);
    void notePowerTypeChanged(std::uint64_t guid, std::uint32_t nowMs);
    void notePowerCost(std::uint64_t caster, int powerType, std::uint32_t nowMs);
    void regenPredictedPower(std::uint32_t nowMs);
    [[nodiscard]] std::int32_t predictedUnitPower(std::uint64_t guid, int type) const;
    [[nodiscard]] bool predictedPowerEnabled() const { return m_predictedPowerEnabled; }
    void setPredictedPowerEnabled(bool on) { m_predictedPowerEnabled = on; }

    // Main thread, once per frame: handles everything received since the last call. False once
    // the connection is gone (see disconnectReason()).
    bool update();
    const std::string& disconnectReason() const { return m_disconnectReason; }

    // Asks the server to log the character out (CMSG_LOGOUT_REQUEST, as the original does on quit)
    // and waits up to `wait` for SMSG_LOGOUT_COMPLETE. Outside rest areas the server answers with a
    // 20 s countdown; we don't wait for that, and AzerothCore then keeps the character in the world
    // for a while after the connection closes (docs/re/server-quirks.md). True if it completed.
    bool logout(std::chrono::milliseconds wait = std::chrono::milliseconds(1500));

    // GM tickets and responses (gm_ticket.cpp; docs/re/help.md): the two ids the client keeps (0x00C1E8D0 the open
    // ticket, 0x00C1E8D4 a GM response waiting), the requests the help frame sends (the callers check what the client
    // checks first) and what the server's answers make the UI do, oldest first.
    struct GmEvent {
        enum class Kind : std::uint8_t { Error, UpdateTicket, UpdateGmStatus, SurveyDisplay, ResponseReceived };
        Kind kind = Kind::UpdateTicket;
        std::string error;                       ///< Error: the GlobalStrings key, a UI error (kind 2)
        std::optional<net::GmTicketInfo> ticket; ///< UpdateTicket: the ticket; none fires it without arguments
        std::uint32_t status = 0;                ///< UpdateGmStatus
        std::string text, response;              ///< ResponseReceived
    };
    [[nodiscard]] std::vector<GmEvent> takeGmEvents() { return std::exchange(m_gmEvents, {}); }
    [[nodiscard]] std::uint32_t gmTicketId() const { return m_gmTicketId; }
    [[nodiscard]] std::uint32_t gmResponseId() const { return m_gmResponseId; }
    void requestGmTicket(); // GetGMTicket: CMSG_GMTICKET_GETTICKET (0x005ACBF0)
    void createGmTicket(const net::Vec3& at, std::string_view text, bool needResponse, bool needMoreHelp,
                        std::span<const net::TicketChatLine> lines);
    void updateGmTicketText(std::string_view text);
    void deleteGmTicket();
    void resolveGmResponse();
    void requestGmStatus();
    void reportGmLag(std::int32_t type, const net::Vec3& at);

    // Achievements (achievement.cpp; docs/re/achievements.md): the packets of 0x005B6DF0's handlers in arrival order,
    // for the UI to apply (its state needs the DBC tables); leaving the world drops what is left (0x005B4F00).
    [[nodiscard]] std::vector<net::AchievementPacket> takeAchievementPackets() {
        return std::exchange(m_achievementPackets, {});
    }
    void queryInspectAchievements(std::uint64_t guid); // SetAchievementComparisonUnit (0x005B1AB0)

    // Logging out from the world as the client's ClientServices does (docs/protocol/logout.md). What the UI hears of
    // it, oldest first: the countdown started (PLAYER_CAMPING, or PLAYER_QUITING when quitting), the server refused
    // (ERR_LOGOUT_FAILED), or a pending logout ended without completing (LOGOUT_CANCEL).
    enum class LogoutEvent : std::uint8_t { Camping, Quitting, Failed, Cancelled };
    [[nodiscard]] std::vector<LogoutEvent> takeLogoutEvents() { return std::exchange(m_logoutEvents, {}); }
    // orig: ClientServices::Logout 0x006B1930 (Logout(): quit false; Quit(): true; force false): CMSG_LOGOUT_REQUEST
    // and the request is pending - while it is, another is not sent. Nothing while disconnected.
    void requestLogout(bool quit);
    // orig: ForceLogout() (0x005109F0 -> 0x006B21F0 -> ClientServices::Logout(0, 1)): CMSG_PLAYER_LOGOUT, nothing
    // pending, not quitting.
    void forceLogout();
    // orig: CancelLogout() (0x0051AC90 -> 0x006B18C0): CMSG_LOGOUT_CANCEL; nothing pending any more (so the
    // server's SMSG_LOGOUT_CANCEL_ACK raises no LOGOUT_CANCEL).
    void cancelLogout();
    [[nodiscard]] bool logoutPending() const { return m_logoutPending; }
    // Whether SMSG_LOGOUT_COMPLETE arrived since the last call: the character has left the world. Then `quit`
    // says whether it was Quit() (orig: 0x006B2180 quits the client when ClientServices +0x2F58 is set).
    struct LogoutComplete {
        bool quit = false;
    };
    [[nodiscard]] std::optional<LogoutComplete> takeLogoutComplete() { return std::exchange(m_logoutComplete, {}); }
    // After SMSG_LOGOUT_COMPLETE: the connection, back at the character list, in a new Session with none of this
    // one's world state (orig: 0x00406510 clears every world subsystem and opens the "charselect" glue screen). This
    // one is left without a connection.
    [[nodiscard]] std::unique_ptr<Session> leaveWorld();

    // A teleport or map change waiting to be applied by the app.
    std::optional<Teleport> takeTeleport();
    // The transport block our own create block carried (a new map, or a teleport onto a transport). The app cannot
    // board until the new map's transport is shown, so this waits here (orig: ClntObjMgr_ReadCreateMovement's
    // transport fields, applied by CMovement_SetTransportAndPosition 0x006ECF80; T-0423).
    [[nodiscard]] std::optional<net::TransportInfo> takeServerTransport() {
        return std::exchange(m_serverTransport, std::nullopt);
    }
    // Null until our create block named a transport; the app keeps the block until the transport is shown.
    [[nodiscard]] const std::optional<net::TransportInfo>& serverTransport() const { return m_serverTransport; }
    // Sends MSG_MOVE_WORLDPORT_ACK after a Teleport with newMap has been loaded.
    void finishWorldPort();

    // Our own movement: call every frame with the player's state; sends the MSG_MOVE_* stream.
    void updateMover(const MoverState& state);
    // Resynchronise the movement stream after the app moved the player for a teleport.
    void resetMover(const MoverState& state);
    // A server spline moving us (SMSG_MONSTER_MOVE with our guid: Charge, a flight path). Our object follows
    // it (Object::estimate); while it runs updateMover sends nothing, as the original sends nothing then.
    [[nodiscard]] bool onServerSpline() const { return m_selfSpline.has_value() && moverGuid() == playerGuid(); }
    // The app has put us at the spline's end: CMSG_MOVE_SPLINE_DONE and MSG_MOVE_STOP from `state` (falling,
    // as the client starts a fall there), and the movement stream resumes from it.
    void finishServerSpline(const MoverState& state);
    // The MoveSpline flags of the server spline moving us (SMSG_MONSTER_MOVE), while onServerSpline().
    [[nodiscard]] std::uint32_t serverSplineFlags() const { return m_selfSplineFlags; }
    // SMSG_MOVE_KNOCK_BACK for our mover, waiting for the app: throw the player (PlayerController::knockBack),
    // then call finishKnockBack with the result. Taking it does not answer it.
    [[nodiscard]] std::optional<net::KnockBack> takeKnockBack() { return std::exchange(m_knockBack, std::nullopt); }
    // CMSG_MOVE_KNOCK_BACK_ACK from `state` (airborne with the knockback's jump block), and the movement stream
    // resumes from it: the original sends no MSG_MOVE_JUMP for a knockback.
    void finishKnockBack(const MoverState& state);
    // Imposed by the server on our mover (SMSG_FORCE_*_SPEED_CHANGE, root/unroot). VehicleState owns this
    // beside the parked movers' state (T-0484); these accessors stay for the app.
    const net::MoveSpeeds& moverSpeeds() const { return m_vehicleState.moverSpeeds(); }
    bool moverRooted() const { return (m_vehicleState.moverFlags() & net::movement_flag::Root) != 0; }
    // The rest of the state the server imposed on our mover: CanFly, WaterWalking and Hover (plus
    // Root, see moverRooted). A mover that may fly still has to be moved in the air by the app.
    std::uint32_t moverFlags() const { return m_vehicleState.moverFlags(); }
    bool moverCanFly() const { return (m_vehicleState.moverFlags() & net::movement_flag::CanFly) != 0; }
    // The last collision height SMSG_MOVE_SET_COLLISION_HGT gave us (the client's CMovement +0xCC, camera pivot
    // floor and swim depth; 0x006E9600). Null until the server sends one.
    [[nodiscard]] const std::optional<float>& collisionHeight() const { return m_collisionHeight; }
    bool moverWaterWalk() const { return (m_vehicleState.moverFlags() & net::movement_flag::WaterWalking) != 0; }
    bool moverHover() const { return (m_vehicleState.moverFlags() & net::movement_flag::Hover) != 0; }
    // MovementFlags2 0x4000 (SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY, T-0465).
    std::uint16_t moverFlags2() const { return m_vehicleState.moverFlags2(); }
    bool moverCanTransitionSwimFly() const {
        return (m_vehicleState.moverFlags2() & net::movement_flag::CanTransitionSwimAndFly2) != 0;
    }
    // MovementFlags2 0x2 (NoJumping), carried by a vehicle the server set it on (T-0462): the client's
    // CMovement_Jump 0x009883F0 refuses the jump key's jump with it.
    bool moverNoJumping() const { return (m_vehicleState.moverFlags2() & net::movement_flag::NoJumping2) != 0; }

    // Vehicles and the active mover (docs/re/vehicles.md). The unit our controls move (the client's DAT_00CA1238):
    // our player, a vehicle we drive, or none (0). The state updateMover is handed is this unit's, the packets carry
    // its GUID, and moverSpeeds/moverFlags are its own. VehicleState keeps that state (T-0484); Session keeps the
    // packet handlers and these accessors for the app.
    using VehicleSeat = VehicleState::Seat;
    using VehicleTransition = VehicleState::Transition;
    using VehicleTransitionView = VehicleState::TransitionView;
    [[nodiscard]] std::uint64_t activeMover() const { return m_vehicleState.activeMover(); }
    // Whether we control `guid` (SMSG_CLIENT_CONTROL_UPDATE; the unit's +0xA30 bit 10, 0x0071C930).
    [[nodiscard]] bool controls(std::uint64_t guid) const { return m_vehicleState.controls(guid); }
    // Our player's seat on a vehicle: the transport block a SMSG_MONSTER_MOVE_TRANSPORT put us on.
    [[nodiscard]] const std::optional<VehicleSeat>& vehicleSeat() const { return m_vehicleState.seat(); }
    // The passenger-state transitions that fire the four vehicle events (FUN_00749FB0 0x00749FB0 and
    // FUN_00749650 0x00749650; docs/re/vehicles.md), queued as packets change the seat and drained per frame.
    [[nodiscard]] std::vector<VehicleTransitionView> takeVehicleTransitions() {
        return m_vehicleState.takeTransitions();
    }
    // The Vehicle.dbc id a unit is (UPDATEFLAG_VEHICLE, SMSG_PLAYER_VEHICLE_DATA); 0 when none.
    [[nodiscard]] std::uint32_t vehicleIdOf(std::uint64_t guid) const { return m_vehicleState.vehicleIdOf(guid); }
    // VehicleExit (0x005FB660 -> 0x0074C7F0): leave the active mover. Driving the vehicle we sit on, with
    // `seatFlags` (VehicleSeat.dbc flags of our seat) allowing it (0x02000000), the dismiss
    // (CMSG_DISMISS_CONTROLLED_VEHICLE, 0x005D46F0); otherwise CMSG_REQUEST_VEHICLE_EXIT.
    void exitVehicle(std::uint32_t seatFlags);
    // CMSG_SPELLCLICK (0x006D2740): a click on a unit with UNIT_NPC_FLAG_SPELLCLICK.
    void spellClick(std::uint64_t guid);

    // Names, as the client's DBCache keeps them: the first call for a guid (players) or an entry
    // (creatures) asks the server (CMSG_NAME_QUERY / CMSG_CREATURE_QUERY), later calls return the
    // answer once it arrived. Null until then, and for what the server doesn't know.
    const net::PlayerName* playerName(std::uint64_t guid);
    const net::CreatureName* creatureName(std::uint32_t entry, std::uint64_t guid);
    // An item's record, as the name caches: the first call asks the server (CMSG_ITEM_QUERY_SINGLE), later ones
    // return it once SMSG_ITEM_QUERY_SINGLE_RESPONSE came; null until then or for an entry the server lacks.
    const net::ItemStats* itemStats(std::uint32_t entry);
    // The same without asking: what is cached already, else null.
    [[nodiscard]] const net::ItemStats* cachedItemStats(std::uint32_t entry) const;
    // Whether the record of `entry` was asked for and its answer has not come yet.
    [[nodiscard]] bool itemQueryPending(std::uint32_t entry) const;
    // The same for a creature's (CMSG_CREATURE_QUERY).
    [[nodiscard]] bool creatureQueryPending(std::uint32_t entry) const;
    const net::GameObjectStats* gameObjectStats(std::uint32_t entry, std::uint64_t guid);
    const net::GuildInfo* guildInfo(std::uint32_t guildId);
    const net::PetName* petName(std::uint32_t petNumber, std::uint64_t guid);
    // Tells the server what we target (CMSG_SET_SELECTION); 0 clears it.
    void setSelection(std::uint64_t guid);
    // The status the server gave an NPC for its quests (SMSG_QUESTGIVER_STATUS and _MULTIPLE): 0 while we
    // know nothing about it, else the server's byte. Like the original, which keeps it on the object
    // (0x00744400), a status for a guid we cannot see or that is no quest giver (object::isQuestGiver) is
    // dropped, and the entry goes away with the npc.
    // The marker over its head ("!"/"?") is drawn later. orig: 0x006D11C0 / 0x006D1230, docs/protocol/quests.md
    std::uint8_t questGiverStatus(std::uint64_t npc) const;
    // A flight master's taxi-node status as the client keeps it on the unit (+0x94): 7 (the marker for a node we do
    // not know yet, drawn when no quest status wins, 0x00745DA0) after SMSG_TAXINODE_STATUS said the node is
    // unknown, else 0. Asked with CMSG_TAXINODE_STATUS_QUERY wherever a quest giver is asked (0x00729F40,
    // 0x006D51F0); cleared with the quest status. orig: 0x006D5FC0, docs/protocol/quests.md "Who asks"
    std::uint8_t taxiNodeStatus(std::uint64_t npc) const;
    // CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY (0x006D50C0): the server answers with every visible giver's status.
    // The session sends it itself on the field changes the original's callbacks send it on (onUpdateObject's
    // quest-giver triggers, docs/protocol/quests.md); this is for the callers outside it (the quest log's failed
    // timers, a quest's item arriving).
    void questGiverStatusMultipleQuery();
    // `unit`'s reaction to `other` (CGUnit_C::UnitReaction 0x007251C0, 0 hated .. 7 exalted), which the app has the
    // faction tables for. The quest-giver queries use it: a giver hostile to us (below 3) has its status cleared
    // instead of asked (0x00729F40), as has one we cannot talk to (0x006D51F0). Unset, every unit is friendly.
    using UnitReactionLookup = std::function<int(const object::Object& unit, const object::Object& other)>;
    void setUnitReactionLookup(UnitReactionLookup lookup) { m_unitReaction = std::move(lookup); }
    // SkillLine.dbc's category (row +4) of a skill line, nullopt for none: a profession's (11) or a secondary
    // skill's (9) value changing asks the givers again (0x006DA4A0). Unset, a skill change asks nothing.
    // Stationery.dbc's ItemIDs (row +4), in file order. MailInfo.cpp's loader (0x00572210) keeps them from
    // startup; GameUI_EnterWorld (0x00528010) asks the item cache for each one so the send-mail stationery
    // icons have their names (0x00571530 -> DBCache_ItemStats_GetRecord 0x0067CA30, docs/re/mail.md).
    void setStationeryItems(std::span<const std::uint32_t> items) {
        m_stationeryItems.assign(items.begin(), items.end());
    }
    // The game UI entered the world (GameUI_EnterWorld 0x00528010 sets 0x00BD0792): from now on an item of ours
    // made or destroyed that a quest in the log needs asks the givers again (Item_AddToNameTable's 0x005E1250).
    void setGameUiInWorld() {
        m_gameUiInWorld = true;
        computeReputationBases(); // GameUI_EnterWorld's 0x005D2BC0
        for (const std::uint32_t entry : m_stationeryItems) {
            (void)itemStats(entry);
        }
    }
    using SkillCategoryLookup = std::function<std::optional<std::uint32_t>(std::uint32_t skillLine)>;
    void setSkillCategoryLookup(SkillCategoryLookup lookup) { m_skillCategory = std::move(lookup); }
    // The base reputation (Faction.dbc's ReputationBase for the first of its four race/class masks that matches,
    // as 0x005D2BC0 picks it) of reputation index `index` for a character of `race` and `cls`; nullopt when no
    // Faction.dbc row has that index. Taken when the factions arrive and when the game UI enters the world, as the
    // client does; the standing ranks (0x005D0600) are base + standing. Unset, no index has a row (every rank 3).
    using ReputationBaseLookup =
        std::function<std::optional<std::int32_t>(std::uint32_t index, std::uint8_t race, std::uint8_t cls)>;
    void setReputationBaseLookup(ReputationBaseLookup lookup) { m_reputationBase = std::move(lookup); }
    // The standing rank of reputation index `index` (0x005D0600): 0 hated .. 7 exalted, 3 without a Faction.dbc row.
    [[nodiscard]] int reputationRank(std::uint32_t index) const;
    /// Incremented whenever a faction packet changes the standings, so the UI can rebuild its cached list.
    [[nodiscard]] std::uint64_t reputationVersion() const { return m_reputationVersion; }
    /// One entry of SMSG_SET_FACTION_STANDING as the chat/rank lines need it (0x005D20A0). `generic` is the
    /// client's "without the number" form, `rankMessage` the allowed "You are now ..." line, `newlyAdded` a row
    /// the client had to add to its visible list first.
    struct FactionStandingNotice {
        std::uint32_t index = 0;
        std::int32_t delta = 0;
        int oldRank = 0, newRank = 0;
        bool message = false, generic = false, rankMessage = false, rankUp = false, newlyAdded = false;
    };
    struct FactionStandingNoticePacket {
        float referBonus = 0.0f;
        bool showIncrease = false;
        bool questLogUpdate = false;
        bool rankEffect = false;
        bool tutorialTrigger = false;
        std::vector<FactionStandingNotice> changes;
    };
    /// Standing packets since the last call, in arrival order. The UI turns them into chat lines, a quest-log
    /// rebuild, the rank-up effect and the tutorial event (0x005D20A0); no line is formatted here.
    [[nodiscard]] std::vector<FactionStandingNoticePacket> takeFactionStandingNotices() {
        return std::exchange(m_factionStandingNotices, {});
    }
    /// The three reputation-frame packets (0x005D0B30, 0x005D0BA0, 0x005D1C10). The arguments are the
    /// Faction.dbc row's reputation index for at-war/inactive, and -1 to stop watching a faction.
    void setFactionAtWar(std::uint32_t index, bool atWar);
    void setWatchedFaction(std::int32_t index);
    void setFactionInactive(std::uint32_t index, bool inactive);

    // Melee: ask the server to start (CMSG_ATTACKSWING) or stop (CMSG_ATTACKSTOP) attacking. As in
    // the client, the checks (range, facing, CanAttack) are ours to do before asking; the server
    // refuses the swing it does not like with one of the SMSG_ATTACKSWING_* answers.
    void attack(std::uint64_t target);
    void stopAttack();
    // Our stand state: UNIT_FIELD_BYTES_1 byte 0 of our own object (0 standing, 1 sitting, 3 asleep,
    // 4..6 on a chair, 8 kneeling), which only the server changes. requestStandState asks it for
    // another (CMSG_STANDSTATECHANGE) unless the client would refuse: not while dead, feigning death,
    // on a flight path or channelling, and sitting down only while standing still. Returns whether
    // it asked. Starting to move, attacking and casting (SpellBar) ask to stand up, as the client does.
    std::uint8_t standState() const;
    // Our pet's action bar (SMSG_PET_SPELLS); empty while we have none. petAction presses slot `slot`
    // (0..9) on `target` (0: none; the client passes our target): CMSG_PET_ACTION with the slot as it is.
    const std::optional<net::PetSpells>& pet() const { return m_pet; }
    // Our macros by id, the account's and the character's (account data types 4 and 5, asked for on entering the
    // world when the server has any): what an action slot of type 0x40 names. Null for an id we don't have.
    const Macro* macro(std::uint32_t id) const;
    // Both sets as they came: [0] the account's, [1] the character's.
    [[nodiscard]] const std::array<std::vector<Macro>, 2>& macros() const { return m_macros; }
    // The account's (0) and the character's (1) config-cache.wtf, account data types 0 and 1 (docs/protocol/
    // account-data.md "Config"): nullopt until known - asked for when the server has one, empty when it has none.
    // We keep no local copy, so the server's is the only one.
    [[nodiscard]] std::optional<std::string_view> configCache(std::uint32_t type) const;
    // A config-cache file written out (orig: 0x006B9BE0 when leaving the world): uploaded 30 s later when it differs
    // from the server's (SaveTimerHandler 0x006B9340 compares MD5s; 0x006B9100 sends it). Leaving the world sends a
    // pending one at once: the client's timer fires at the character screen, where our session runs no loop.
    void saveConfigCache(std::uint32_t type, std::string text);
    void petAction(std::size_t slot, std::uint64_t target);
    bool requestStandState(std::uint8_t state);
    // The stand states requestStandState sent since the last call: the client runs CGUnit_C_OnStandStateChanged
    // 0x0073F060 with each at once (0x006DCB40), before the server's field says so.
    [[nodiscard]] std::vector<std::uint8_t> takeStandStatesAsked() { return std::exchange(m_standStatesAsked, {}); }

    // Our own life state, straight out of our own object's fields, which is all the client has too:
    // dead is UNIT_FIELD_HEALTH 0, ghost is the PLAYER_FLAGS ghost bit the server sets once it has
    // moved us to a graveyard. update() logs both transitions and tells the app about them through
    // takeLifeEvents().
    bool dead() const;
    bool ghost() const;
    // What happened to us since the last call. Death and the ghost are separate things: a ghost has
    // health (the server gives the spirit a body it cannot hurt) and its own flag, so coming back
    // from a spirit healer clears the flag and health in two steps.
    struct LifeEvent {
        enum class Kind : std::uint8_t {
            Died,      // our health reached 0
            Health,    // our health is back (a released spirit counts too)
            Ghost,     // PLAYER_FLAGS ghost bit set: we are a spirit at the graveyard
            Resurrect, // the ghost bit is gone: we are properly back
        };
        Kind kind = Kind::Died;
        std::uint32_t at = 0; // the client clock
    };
    std::vector<LifeEvent> takeLifeEvents();
    // Releases the spirit (CMSG_REPOP_REQUEST): the server creates our corpse where we fell and
    // moves us to the graveyard as a ghost. Only while dead and not yet a ghost, as the client does.
    void releaseSpirit();
    // A spirit healer asked us to come back; takeResurrectRequest() hands it over (and clears it),
    // answerResurrect(true) accepts it (CMSG_RESURRECT_RESPONSE).
    std::optional<net::ResurrectRequest> takeResurrectRequest();
    void answerResurrect(std::uint64_t resurrector, bool accept);
    // Our own corpse, once the server has created it (CORPSE_FIELD_OWNER == our guid), 0 before.
    [[nodiscard]] const DeathState& deathState() const { return m_death; }
    void queryCorpse();
    // What the server last told us we are attacking (0 when not).
    std::uint64_t attackTarget() const { return attackTargetOf(playerGuid()); }
    bool attacking() const { return attackTarget() != 0; }
    // The swing errors (out of range, wrong facing, ...) since the last call, oldest first, and
    // cleared by it: the client shows one message per refused swing (FUN_006CEE70).
    std::vector<net::SwingError> takeSwingErrors();
    // The swings reported since the last call, oldest first, cleared by it (the damage text). A
    // spell's damage and heal, an aura tick, a power gain and environmental damage arrive here too.
    std::vector<CombatEvent> takeCombatEvents();
    // The enchantment logs since the last call, oldest first, cleared by it (the app's combat-log pump).
    std::vector<EnchantmentLogEvent> takeEnchantmentLogs();
    // The experience gains and discovered areas since the last call, oldest first, cleared by it.
    std::vector<XpEvent> takeXpEvents();
    // Items the server pushed into a player's bags (SMSG_ITEM_PUSH_RESULT) since the last call, oldest first,
    // cleared by it. SMSG_ENCHANTMENTLOG is the combat log's (takeEnchantmentLogs, T-0363).
    std::vector<net::ItemPushResult> takeItemPushes();
    [[nodiscard]] const WorldStateInfo& worldStateInfo() const { return m_worldState; }

    // CMSG_ITEM_TEXT_QUERY (T-0368): asks for a readable item's page, answered by takeItemTexts().
    void queryItemText(std::uint64_t item);
    // CMSG_BANKER_ACTIVATE (T-0368): asks the server to open the bank; SMSG_BANKER_ACTIVATE calls setBanker().
    void activateBanker(std::uint64_t banker);

    // --- Interacting and looting (docs/protocol/loot.md) ---
    // Sends what a right-click on `guid` does once unitInteraction (or, for a game object, the caller) has
    // decided: CMSG_LOOT (and remembers the guid, as the client keeps it at player +0x18E0 until the
    // answer), CMSG_GOSSIP_HELLO, CMSG_QUESTGIVER_HELLO or CMSG_GAMEOBJ_USE. The range checks are the
    // caller's (lootRange, npcInteractRange). Returns whether a packet went out.
    // `autoLoot` is the player's auto-loot flag for a loot (+0x18E8: autoLootDefault XOR the AUTOLOOTTOGGLE
    // modifier, which the caller decides as 0x00513700 does); the loot window takes everything when it is set.
    bool interact(std::uint64_t guid, Interaction what, bool autoLoot = false);
    // Our mover's MovementFlags as the next movement packet would carry them (the last updateMover's state).
    [[nodiscard]] std::uint32_t moverMovementFlags() const;
    // CMSG_LOOT is not sent with any of these set (0xC010FF: moving, strafing, turning, pitching, falling,
    // ascending, descending); a loot window that arrives with any of kLootClosesWhileFlags is closed at once.
    static constexpr std::uint32_t kNoLootWhileFlags = 0x00C010FF, kLootClosesWhileFlags = 0x00C000FF;
    [[nodiscard]] bool autoLoot() const { return m_autoLoot; }
    // The flag alone, for a loot that a spell of ours will open (orig: CGPlayer_C_SkinUnit 0x006D6F40).
    void setAutoLoot(bool autoLoot) { m_autoLoot = autoLoot; }
    // The open loot window: the client's LootFrame (0x005896B0), filled from SMSG_LOOT_RESPONSE and
    // kept current by SMSG_LOOT_REMOVED, _CLEAR_MONEY and _SLOT_CHANGED. Empty while none is open.
    struct LootWindow {
        std::uint64_t guid = 0;
        std::uint8_t type = 0;
        std::uint32_t money = 0; // copper; 0 once taken
        std::array<std::optional<net::LootItem>, net::kMaxLootSlots> slots{};
    };
    [[nodiscard]] const std::optional<LootWindow>& lootWindow() const { return m_lootWindow; }
    // The guid we asked to loot or are looting (player +0x18E0), 0 when none.
    [[nodiscard]] std::uint64_t lootGuid() const { return m_lootGuid; }
    // Takes the money (CMSG_LOOT_MONEY) or one item (CMSG_AUTOSTORE_LOOT_ITEM) out of the open window, as
    // the client's LootSlot (0x00589140) does; returns whether it asked. An item that must be rolled for
    // (slot type 1), is locked (3) or is the master looter's to give (2) is refused, as there. The
    // bind-on-pickup confirmation the client shows first is not ours yet (T-0331).
    bool lootMoney();
    bool lootItem(std::uint8_t slot);
    // Moving items (docs/protocol/items.md "Moving items"): between two of the player's own slots
    // (CMSG_SWAP_INV_ITEM), between any two bag slots (CMSG_SWAP_ITEM; net::kPlayerBag for the player's), and
    // putting one on (CMSG_AUTOEQUIP_ITEM). The server answers with the moved fields, or
    // SMSG_INVENTORY_CHANGE_FAILURE: the client's error text as a chat line (ChatError, a UI_ERROR_MESSAGE).
    void swapInvItem(std::uint8_t dstSlot, std::uint8_t srcSlot);
    void swapItem(std::uint8_t dstBag, std::uint8_t dstSlot, std::uint8_t srcBag, std::uint8_t srcSlot);
    void autoEquipItem(std::uint8_t bag, std::uint8_t slot);
    void autoStoreBagItem(std::uint8_t srcBag, std::uint8_t srcSlot, std::uint8_t dstBag); // CMSG_AUTOSTORE_BAG_ITEM
    // CMSG_OPEN_ITEM (0x006DCD70): a lootable item in our bags; CMSG_SET_AMMO (in 0x006DFC40): the ammunition used.
    void openItem(std::uint8_t bag, std::uint8_t slot);
    void setAmmo(std::uint32_t entry);
    /// The skill frame's packets (net/spell.hpp): CMSG_UNLEARN_SKILL, CMSG_SKILL_BUY_STEP, CMSG_SKILL_BUY_RANK.
    void unlearnSkill(std::uint32_t skill);
    void buySkillStep(std::uint32_t skill);
    void buySkillRanks(std::span<const std::pair<std::uint32_t, std::uint32_t>> ups);
    // Closes the window and tells the server (CMSG_LOOT_RELEASE), as LootFrame_Close (0x00523640) does.
    void closeLoot();
    // SMSG_LOOT_MONEY_NOTIFY since the last call, oldest first, cleared by it (the chat line "You loot ...").
    std::vector<net::LootMoneyNotify> takeLootMoneyNotices() { return std::exchange(m_lootMoneyNotices, {}); }

    // --- Group loot (docs/protocol/loot.md "Group loot") ---
    // The pending rolls (LootRoll.cpp): GetLootRollItemInfo and friends read them by id.
    [[nodiscard]] const LootRolls& lootRolls() const { return m_lootRolls; }
    // RollOnLoot(id, type) / ConfirmLootRoll(id, type) (0x006FBC70): sends CMSG_LOOT_ROLL when the vote mask allows
    // the type; a bind-on-pickup item or a disenchant above uncommon asks first (the answer says which).
    LootRolls::Answer rollOnLoot(std::int32_t id, std::int32_t type, bool confirmed);
    // START_LOOT_ROLL / CANCEL_LOOT_ROLL since the last call, in order.
    std::vector<LootRollEvent> takeLootRollEvents() { return m_lootRolls.takeEvents(); }
    // The rolls' chat lines whose item and player name are cached, oldest first.
    std::vector<LootRollNotice> takeLootRollNotices() { return std::exchange(m_lootRollNotices, {}); }
    // The master looter's candidates (0x00CA0550: 40 guids, 0 for an empty entry), from SMSG_LOOT_MASTER_LIST.
    static constexpr std::size_t kMasterLootCandidates = 40;
    [[nodiscard]] const std::array<std::uint64_t, kMasterLootCandidates>& masterLootCandidates() const {
        return m_masterLootCandidates;
    }
    // GetMasterLootCandidate's name (0x00588920): the name cache's, asking the server the first time; empty until it
    // answers, and UPDATE_MASTER_LOOT_LIST once it does (takeMasterLootListUpdated).
    std::string_view masterLootCandidateName(std::size_t index);
    // Whether a candidate's name arrived since the last call (the callback 0x00588150).
    bool takeMasterLootListUpdated() { return std::exchange(m_masterLootListUpdated, false); }
    // GiveMasterLoot (0x005893A0): CMSG_LOOT_MASTER_GIVE for the server's table slot when the open loot has an item
    // there that the master looter gives (slot type 2). Returns whether it went out.
    bool giveMasterLoot(std::uint8_t slot, std::uint64_t target);
    // SMSG_LOOT_LIST's looters for a creature we see (unit +0xC40 master looter, +0xC48 looter; the unit tooltip's
    // MASTER_LOOTER and LOOTER lines); nullopt when none arrived for it.
    [[nodiscard]] std::optional<net::LootList> lootList(std::uint64_t creature) const;
    // CMSG_GROUP_INVITE (InviteUnit, 0x006D4300; not to ourselves: error 0x40, not shown here) and CMSG_GROUP_ACCEPT
    // (AcceptGroup, 0x006D4450).
    void inviteToGroup(std::string_view name, std::uint32_t flags = 0);
    void acceptGroup(std::uint32_t flags = 0);

    // --- The party table (SMSG_GROUP_LIST; docs/protocol/group.md) ---
    static constexpr std::size_t kPartySlots = 4;
    /// The four slots at 0x00BD1948: empty entries have guid 0. The array itself outlives every call.
    [[nodiscard]] std::span<const net::PartyMember> partyMembers() const { return m_party; }
    /// SMSG_GROUP_LIST's raid flag, kept for the duplicate filter (the group macro conditions read it).
    [[nodiscard]] bool partyIsRaid() const { return m_groupListWasRaid; }
    [[nodiscard]] std::size_t partyCount() const;
    [[nodiscard]] const net::PartyMember* partyMember(std::uint64_t guid) const;
    /// Party_IsSelfOrMember (0x0052D310) and its raid sibling (0x005726F0): self or one of the four party slots.
    /// openwow has no separate raid-member table, so raids are the party slots from SMSG_GROUP_LIST.
    [[nodiscard]] bool isGroupMember(std::uint64_t guid) const;
    /// The same test for a unit that may be a charm or summon of a group member (the original walks CHARMEDBY
    /// and CREATEDBY before asking the group table).
    [[nodiscard]] bool isGroupMember(const object::Object& unit) const;
    /// A member's record from SMSG_PARTY_MEMBER_STATS(_FULL) (orig: the group record 0x00513C30 the handler
    /// 0x006CF9B0 updates); null for a guid not in the group or never sent. Kept per member while in the group.
    [[nodiscard]] const net::PartyMemberStats* partyMemberStats(std::uint64_t guid) const;
    [[nodiscard]] std::uint64_t partyLeader() const { return m_partyLeader; }
    [[nodiscard]] std::uint8_t partyLootMethod() const { return m_partyLootMethod; }
    [[nodiscard]] std::uint64_t partyLootMaster() const { return m_partyLootMaster; }
    [[nodiscard]] std::uint8_t partyLootThreshold() const { return m_partyLootThreshold; }
    /// PARTY_MEMBERS_CHANGED, PARTY_LEADER_CHANGED, PARTY_LOOT_METHOD_CHANGED, PLAYER_ROLES_ASSIGNED and
    /// PARTY_INVITE_CANCEL since the last call, oldest first.
    std::vector<net::GroupEvent> takeGroupEvents() { return std::exchange(m_groupEvents, {}); }
    /// Members whose target the original clears (0x0052D410 for offline ones, 0x006D8EB0 for departed ones).
    std::vector<std::uint64_t> takeGroupTargetClears() { return std::exchange(m_groupTargetClears, {}); }

    // --- Gossip (docs/protocol/gossip.md) ---
    // The gossip packets since the last call, oldest first: a menu (SMSG_GOSSIP_MESSAGE), or nullopt for
    // SMSG_GOSSIP_COMPLETE. The client's GossipInfo.cpp state (the menu, its text, the events) is
    // ui::GossipFrame's; the session only hands the packets over and sends what the frame asks for.
    std::vector<std::optional<net::GossipMessage>> takeGossip() { return std::exchange(m_gossip, {}); }
    // CMSG_GOSSIP_SELECT_OPTION (0x0058AF10): the code goes with a coded option only.
    void selectGossipOption(std::uint64_t npc, std::uint32_t menuId, std::uint32_t optionId,
                            const std::optional<std::string>& code);
    // A quest picked from a gossip list: CMSG_QUESTGIVER_QUERY_QUEST (0x006D4C10) or
    // CMSG_QUESTGIVER_COMPLETE_QUEST (0x006D4D40). The answers are the quest dialogs' (T-0335).
    void questGiverQueryQuest(std::uint64_t npc, std::uint32_t quest);
    void questGiverCompleteQuest(std::uint64_t npc, std::uint32_t quest);
    // The npccache (DBCache<NPCText>): the first call for an id asks the server (CMSG_NPC_TEXT_QUERY with
    // `npc`, the guid of the first one waiting); `answered` once SMSG_NPC_TEXT_UPDATE came, with `text` null
    // when the server said it has none (the id's high bit).
    struct NpcTextLookup {
        bool answered = false;
        const net::NpcText* text = nullptr;
    };
    NpcTextLookup npcText(std::uint32_t id, std::uint64_t npc);

    // --- Quests (docs/protocol/quests.md) ---
    // The quest-giver dialog's packets since the last call, oldest first (the dispatcher 0x006D7F10's): the
    // client's QuestFrame.cpp state (ui::QuestFrame) does the rest, as with the gossip.
    std::vector<net::QuestGiverPacket> takeQuestGiver() { return std::exchange(m_questGiver, {}); }
    // The (delay, emote) chains a unit is to play (orig: 0x0071A260 on the giver, from the quest-giver handlers and
    // GossipInfo_Show 0x0058AC30 through askEmoteChain), in arrival order.
    struct EmoteChainAsked {
        std::uint64_t unit = 0;
        std::vector<net::QuestEmote> pairs;
    };
    void askEmoteChain(std::uint64_t unit, std::vector<net::QuestEmote> pairs) {
        m_emoteChains.push_back({.unit = unit, .pairs = std::move(pairs)});
    }
    std::vector<EmoteChainAsked> takeEmoteChains() { return std::exchange(m_emoteChains, {}); }
    // SMSG_QUESTUPDATE_* since the last call (0x006D8030): the quest log's (ui::QuestLog) messages and events.
    std::vector<net::QuestUpdate> takeQuestUpdates() { return std::exchange(m_questUpdates, {}); }
    // The questcache (DBCache<QuestCache>): the first call for an id asks the server (CMSG_QUEST_QUERY);
    // `answered` once SMSG_QUEST_QUERY_RESPONSE came, with `record` null for "no such quest" (an empty title).
    struct QuestLookup {
        bool answered = false;
        const net::QuestRecord* record = nullptr;
    };
    QuestLookup quest(std::uint32_t id);
    // The dialog's buttons: CMSG_QUESTGIVER_ACCEPT_QUEST / _REQUEST_REWARD / _CHOOSE_REWARD, and abandoning a quest
    // in the log (CMSG_QUESTLOG_REMOVE_QUEST with its slot).
    void questGiverAcceptQuest(std::uint64_t guid, std::uint32_t quest, std::uint32_t autoAccept);
    void questGiverRequestReward(std::uint64_t npc, std::uint32_t quest);
    void questGiverChooseReward(std::uint64_t npc, std::uint32_t quest, std::uint32_t choice);
    void questLogRemoveQuest(std::uint8_t slot);
    // CMSG_QUESTGIVER_HELLO / CMSG_GOSSIP_HELLO without the interaction checks (DeclineQuest goes back to them).
    void questGiverHello(std::uint64_t npc);
    void gossipHello(std::uint64_t npc);

    // --- Vendors and trainers (docs/protocol/merchant.md) ---
    // The vendor packets since the last call (the dispatcher 0x006DEFA0's) and the trainer packets (0x006D8410's),
    // oldest first: the client's MerchantFrame.cpp and ClassTrainerFrame.cpp state is ui::MerchantFrame's and
    // ui::TrainerFrame's, as with the gossip.
    std::vector<net::MerchantPacket> takeMerchant() { return std::exchange(m_merchant, {}); }
    std::vector<net::TrainerPacket> takeTrainer() { return std::exchange(m_trainer, {}); }
    // CMSG_LIST_INVENTORY (0x006DAF60), CMSG_BUY_ITEM, CMSG_SELL_ITEM, CMSG_BUYBACK_ITEM, CMSG_REPAIR_ITEM.
    void listInventory(std::uint64_t vendor);
    void buyItem(std::uint64_t vendor, std::uint32_t item, std::uint32_t slot, std::uint32_t count);
    void sellItem(std::uint64_t vendor, std::uint64_t item, std::uint32_t count);
    void buybackItem(std::uint64_t vendor, std::uint32_t slot);
    void repairItem(std::uint64_t vendor, std::uint64_t item, bool guildBank);
    // CMSG_TRAINER_LIST (0x006D1F20): the trainer asked for (0x00C9EAD8) is remembered, and the list is taken only
    // from it or from the gossip's NPC; each ask counts once in trainerAsks() (the client closes its open trainer).
    void trainerList(std::uint64_t trainer);
    [[nodiscard]] std::uint64_t trainerAsked() const { return m_trainerAsked; }
    [[nodiscard]] std::uint32_t trainerAsks() const { return m_trainerAsks; }
    // CMSG_TRAINER_BUY_SPELL (0x00594DA0).
    void trainerBuySpell(std::uint64_t trainer, std::uint32_t spell);
    [[nodiscard]] const LoginState& loginState() const { return m_loginState; }
    // Our played time in seconds as the client counts it (orig: 0x006CF440), 0 before SMSG_PLAYED_TIME.
    [[nodiscard]] std::uint32_t playedSeconds() const;
    // Milliseconds left of enchantment slot `slot` of item `item` (orig: CGItem_C_EnchantTimeLeft 0x00707120 reads the
    // end clock SMSG_ITEM_ENCHANT_TIME_UPDATE set); 0 when past or never set.
    [[nodiscard]] std::uint32_t enchantTimeLeft(std::uint64_t item, std::uint32_t slot) const;
    // orig: 0x00530840 / 0x00530450. With showTutorials off the client sets the bit and sends
    // CMSG_TUTORIAL (0xFE, a u32 index), so this returns false. With it on it returns true so the caller
    // can fire TUTORIAL_TRIGGER(index + 1) and then call confirmTutorial - the client sets the bit after
    // the event, so the handler still sees it unset. Nothing happens before SMSG_TUTORIAL_FLAGS (the
    // client's DAT_00BD1AE0 check); a u8 index always fits the 256-bit flag array.
    bool triggerTutorial(std::uint8_t index, bool showTutorials);
    void confirmTutorial(std::uint8_t index);
    // The cinematic the server asked us to play, cleared by the call: the client plays it at once, or
    // keeps it (0x00C9EAAC) until the world is up.
    std::optional<std::uint32_t> takeCinematic();
    // Spells (docs/protocol/spell.md). castSpell asks the server to cast one of our spells at
    // `targets` (CMSG_CAST_SPELL); it answers with SMSG_SPELL_START/GO, or SMSG_CAST_FAILED, which
    // spells() and spellEvents() report. As with melee, the checks (known, range, cooldown,
    // power) are the caller's; the server refuses what it does not like. Returns the cast count the
    // answers echo.
    //
    // A spell whose SpellMissile row has flag 1 carries `trajectory` (the pitch and speed of the solve; the targets
    // have its source and destination, mask 0x60): the cast is sent in the trajectory form, watermarked
    // (net::watermarkTrajectory), with our mover's movement under MSG_MOVE_STOP unless a server spline moves it (orig:
    // Unit_WriteMovementForSpell 0x0071F060 through 0x0071EF20). `caster` is the unit that casts: our player (0), or
    // a unit we control such as the vehicle we drive, which goes as CMSG_PET_CAST_SPELL (Spell_C_SendCastSpell
    // @ 0x0080AC90 picks the opcode by whether the caster is the active player).
    struct CastTrajectory {
        float pitch = 0.0f, speed = 0.0f;
    };
    std::uint8_t castSpell(std::uint32_t spellId, const net::SpellTargets& targets,
                           const std::optional<CastTrajectory>& trajectory = std::nullopt, std::uint64_t caster = 0);
    // The Storm hash table the trajectory watermark uses (core::loadStormHashTable; the fallback until set).
    void setStormHashTable(const core::StormHashTable& table) { m_stormHash = table; }
    // Puts `action` on bar slot `slot` (0..143; CMSG_SET_ACTION_BUTTON) and into our own bar; 0 clears it.
    void setActionButton(std::uint8_t slot, std::uint32_t action);
    // The same through a carried item (CMSG_USE_ITEM): `spellId` is its on-use spell.
    std::uint8_t useItem(std::uint32_t spellId, const net::ItemPlace& item, const net::SpellTargets& targets);
    // Stops our cast in progress (CMSG_CANCEL_CAST); nothing to do when we are not casting.
    void cancelCast();
    // CMSG_CANCEL_CAST for `spellId`, cast or not (the auto-repeat spell's, 0x00808200).
    void cancelCast(std::uint32_t spellId);
    // The auto-repeat spell we are shooting (Auto Shot, Shoot: AttributesEx2 0x20), 0 for none (orig: 0x00D397D0,
    // read by 0x007FE130; docs/re/action-bar.md "Auto-repeat").
    [[nodiscard]] std::uint32_t autoRepeat() const { return m_autoRepeat; }
    // A successful cast of one starts it (orig: 0x00800A00 from Spell_C_CastSpell).
    void startAutoRepeat(std::uint32_t spellId) { m_autoRepeat = spellId; }
    // What turning a companion off sends (orig: 0x00802F80): CMSG_DISMISS_CRITTER with the critter's guid, and
    // CMSG_CANCEL_AURA with a spell whose aura the player has (a mount's).
    void dismissCritter(std::uint64_t critter);
    void cancelAura(std::uint32_t spellId);
    // The mount a unit is drawn on (orig: CGUnit_C +0x9C0, which UNIT_FIELD_MOUNTDISPLAYID's callback 0x007419C0 ->
    // 0x00740450 sets when the field changes): the field, except for our own unit after a local dismount. The
    // callback clears the local dismount when the field changes; this is only a query.
    [[nodiscard]] std::uint32_t mountDisplay(const object::Object& unit) const;
    // Our mount's model comes off at once, before the server's answer (orig: 0x00740450(0) from Spell_C_TurnSpellOff
    // 0x00802F80, and 0x007412E0's 0x0073D940 + 0x9C0 = 0).
    void dismountLocally();
    // Dismount() (orig: 0x007412E0): CMSG_CANCEL_MOUNT_AURA and the local dismount. Not done: a vehicle's pending
    // state that sets +0xA30 0x10000000 instead of dismounting.
    void cancelMountAura();
    // orig: 0x00807560: nothing without one; else CMSG_CANCEL_AUTO_REPEAT_SPELL when `send`, and none. Not done: the
    // casts of it still in flight it ends (0x00806440) and the ranged attack animation it stops (0x0072AFE0).
    void stopAutoRepeat(bool send);
    // The ranged auto attack the auto-ranged-combat switch is waiting to shoot (orig: 0x00D397CC, set by 0x007FE140), 0
    // for none. It counts for IsAutoRepeatAction and the auto-repeat events as autoRepeat() does.
    [[nodiscard]] std::uint32_t autoRangedPending() const { return m_autoRangedPending; }
    void setAutoRangedPending(std::uint32_t spellId) { m_autoRangedPending = spellId; }
    // Our equipment sets (T-0434; orig: EquipmentManager.cpp, the list at 0x00ACFC04; docs/re/equipment-sets.md), in
    // the order the list and our saves added them. received(): a list has come (0x00C1E955; SaveEquipmentSet and
    // the list's skip need it). usePending(): a CMSG_EQUIPMENT_SET_USE has no answer yet (0x00C1E956).
    [[nodiscard]] std::span<const net::EquipmentSetRecord> equipmentSets() const { return m_equipmentSets; }
    [[nodiscard]] bool equipmentSetsReceived() const { return m_equipmentSetsReceived; }
    [[nodiscard]] bool equipmentSetUsePending() const { return m_equipmentSetUse.has_value(); }
    // What a save did: sent, kept back (the set has no SMSG_EQUIPMENT_SET_SAVED yet: 0x005ADE50 sends nothing and
    // fires nothing), or refused (a new set past ten, or no free index).
    enum class EquipmentSetSave : std::uint8_t { Sent, Held, Refused };
    // SaveEquipmentSet's tail (0x005AF9C0): a set named `name` is saved again (0x005AF8E0), else a new one takes the
    // first free index 0..9 (0x005AF7E0). `items` are the 19 guids the caller took from our equipment (0x005ADE50).
    EquipmentSetSave saveEquipmentSet(std::string_view name, std::string_view icon,
                                      const std::array<std::uint64_t, net::kEquipmentSetSlots>& items);
    // RenameEquipmentSet's 0x005AF400: nothing (nullopt) when no set is `oldName` or one is `newName` already;
    // else the set renamed and saved as saveEquipmentSet does.
    std::optional<EquipmentSetSave> renameEquipmentSet(std::string_view oldName, std::string_view newName,
                                                       const std::array<std::uint64_t, net::kEquipmentSetSlots>& items);
    // DeleteEquipmentSet's 0x005AE260: the action slots that hold it are cleared (0x005AAE20), the set dropped and
    // CMSG_DELETEEQUIPMENT_SET sent with its guid. False when no set has that name.
    bool deleteEquipmentSet(std::string_view name);
    // UseEquipmentSet's packet (0x005ADA20): sent, and the use pending until SMSG_EQUIPMENT_SET_USE_RESULT.
    void useEquipmentSet(std::uint32_t index,
                         const std::array<net::EquipmentSetUseSlot, net::kEquipmentSetSlots>& slots);
    // The SMSG_EQUIPMENT_SET_USE_RESULTs since the last call: the result (0 success) and the name of the set the use
    // was for, as the client looks it up when the answer comes (nullopt for a set gone since).
    struct EquipmentSwapResult {
        std::uint8_t result = 0;
        std::optional<std::string> name;
    };
    [[nodiscard]] std::vector<EquipmentSwapResult> takeEquipmentSwapResults() {
        return std::exchange(m_swapResults, {});
    }
    // How many SMSG_CANCEL_COMBAT have come: the HUD runs the client's combat cancel (0x006E1660) on a change.
    [[nodiscard]] std::uint32_t combatCancels() const { return m_combatCancels; }
    const SpellState& spells() const { return m_spells; }
    // Spell.dbc for the channel and delay handlers (SpellState::setSpellShowLookup).
    void setSpellShowLookup(SpellShowLookup lookup) { m_spells.setSpellShowLookup(std::move(lookup)); }
    // A cooldown our own cast started (SpellState::startCooldown).
    void startCooldown(std::uint32_t spellId, const StartedCooldown& cooldown) {
        m_spells.startCooldown(spellId, cooldown);
    }
    // The same for our minion's cast, on the pet's cooldown list.
    void startPetCooldown(std::uint32_t spellId, const StartedCooldown& cooldown) {
        m_spells.startPetCooldown(spellId, cooldown);
    }
    // orig: 0x00807F10's NOT_READY case. Drops a cooldown still waiting on its event.
    bool clearEventCooldown(std::uint32_t spellId, std::uint32_t item, std::uint32_t category) {
        return m_spells.clearEventCooldown(spellId, item, category);
    }
    // What happened to casts during the last update(), oldest first. Every reader of the frame sees
    // the same list (the HUD's cast bar and the visuals both need it); the next update() replaces it.
    const std::vector<SpellEvent>& spellEvents() const { return m_spellEvents; }
    // The units the last update()'s aura packets were for, one entry per packet (SpellState::takeAuraUpdates).
    const std::vector<std::uint64_t>& auraUpdates() const { return m_auraUpdates; }
    // Chat. `type` is a net::ChatType; `target` is the whisper's recipient name or the channel name
    // (both a plain name string, as the client sends), `languageId` a Languages.dbc id, chatLanguage() when
    // left out. The server answers a refused or unknown language with a notification, which the HUD shows
    // like any other; AzerothCore drops a message in a language the character doesn't know without a word.
    void say(const std::string& text, net::ChatType type = net::ChatType::Say,
             std::optional<std::uint32_t> languageId = std::nullopt);
    void whisper(const std::string& name, const std::string& text,
                 std::optional<std::uint32_t> languageId = std::nullopt);
    // The language say/whisper/channel send when given none: the character's race's own (ChrRaces.dbc's
    // BaseLanguage, as the client's default language, orig 0x006D5E70), which the front end sets once it
    // knows the race (Session has no DBCs); Common until then.
    void setChatLanguage(std::uint32_t languageId) { m_chatLanguage = languageId; }
    std::uint32_t chatLanguage() const { return m_chatLanguage; }
    void channel(const std::string& channelName, const std::string& text);
    // Any type with its target (a whisper's name, a channel's name; empty for the rest), as SendChatMessage sends.
    void sendChat(std::uint8_t type, std::uint32_t languageId, const std::string& target, const std::string& text);
    // CMSG_TEXT_EMOTE (0x104) from DoEmote: an EmotesText.dbc id, the language the client echoes in
    // SMSG_TEXT_EMOTE, and the target's guid (0 with no target; the client substitutes 0 for itself).
    void sendTextEmote(std::uint32_t emoteId, std::uint32_t emoteNum, std::uint64_t target);
    // Joining and leaving a channel (CMSG_JOIN_CHANNEL / CMSG_LEAVE_CHANNEL). The server answers
    // with a CHAT_MSG_CHANNEL_JOIN / LEAVE line carrying the channel name, which is what
    // joinedChannels() is built from - so a joined channel is only real once that line arrives.
    bool joinChannel(const std::string& name, const std::string& password = {});
    void leaveChannel(const std::string& name);
    // The client's channel table (orig: 0x00BCF094, 0xA8 a slot, at most 10; GetChannelName, SendChatMessage's
    // channel number): a slot is taken when we ask to join (the lowest free one, number = slot + 1; orig
    // 0x005076B0), active once the server says we joined (0x00507880), and freed when we leave or are refused
    // (0x00507900, 0x00507A30). A channel the server joins us to without our asking has no slot, as in the client.
    struct ChatChannel {
        int number = 0;             // 1..10; 0: a free slot
        std::string name;           // as joined ("General - Elwynn Forest", "General", a custom name)
        std::uint32_t zoneId = 0;   // ChatChannels.dbc's id; 0 for a custom channel
        std::uint8_t flags = 0;     // the YOU_JOINED notice's
        std::uint32_t instance = 0; // the YOU_JOINED notice's last u32 (GetChannelName's third answer)
        bool active = false;        // joined, not only asked for
    };
    // Every line since the last call, oldest first: what people said, what the server said, and the
    // channel notices (joined/left). `at` is the client clock so a name over a head lines up.
    struct ChatLine {
        std::uint64_t sender = 0;
        net::ChatType type = net::ChatType::Say;
        std::string senderName, text; // a notification or a channel notice has no sender
        std::uint32_t at = 0;
        bool notification = false; // SMSG_NOTIFICATION (the server's line) or channel notice (join/leave/permission)
        // What else the client's chat events carry (T-0329; ui::ChatWatch): the packet's language, receiver and
        // channel, the GM tag and achievement, and where the line came from.
        enum class Origin : std::uint8_t {
            Chat,          // SMSG_MESSAGECHAT / SMSG_GM_MESSAGECHAT, or another player's channel join/leave
            Motd,          // SMSG_MOTD (the client: CHAT_MSG_SYSTEM with "MOTD" for the flags)
            Notification,  // SMSG_NOTIFICATION (the client: UI_ERROR_MESSAGE, orig 0x00401280 -> 0x00513290)
            ChatError,     // a chat notice: the game error `notice` with `noticeArg` (orig 0x006E2E90)
            ChannelNotice, // SMSG_CHANNEL_NOTIFY about us: `notice` is the client's word ("YOU_JOINED")
            HudOnly,       // a line the client shows nothing for (somebody joined a channel it has no slot for)
        };
        Origin origin = Origin::Chat;
        std::uint32_t language = 0;
        std::uint64_t receiver = 0;
        std::string receiverName, channelName;
        std::uint8_t chatTag = 0;
        std::uint32_t achievementId = 0;
        std::string notice, noticeArg;
        bool errorInChat = true;            // ChatError: a SYSTEM line (else an informational or error UI message)
        bool infoMessage = false;           // ChatError, not in chat: UI_INFO_MESSAGE (GameError kind 1)
        std::optional<ChatChannel> channel; // ChannelNotice: our slot as the notice found it (before freeing it)
    };
    std::vector<ChatLine> takeChatLines();
    /// The item guids the server unlocked (SMSG_INVENTORY_CHANGE_FAILURE's two guids, T-0368), consumed by the
    /// HUD's GameWorld so Lua sees ITEM_UNLOCKED once.
    [[nodiscard]] std::vector<std::uint64_t> takeItemUnlocks() { return std::exchange(m_itemUnlocks, {}); }
    /// SMSG_ITEM_TEXT_QUERY_RESPONSEs (T-0368), consumed by the HUD's GameWorld to drive ItemTextFrame.
    [[nodiscard]] std::vector<net::ItemTextResponse> takeItemTexts() { return std::exchange(m_itemTexts, {}); }
    /// SMSG_BANKER_ACTIVATE's guids (T-0368), consumed by the HUD's GameWorld to fire BANKFRAME_OPENED.
    [[nodiscard]] std::vector<std::uint64_t> takeBankers() { return std::exchange(m_bankers, {}); }
    // SMSG_TEXT_EMOTE, before it is turned into a chat line: the client builds that line out of its
    // EmotesText/EmotesTextData tables and the sender's name, which Session does not have.
    struct TextEmoteEvent {
        std::uint64_t sender = 0;
        std::uint32_t emoteId = 0;
        std::uint32_t emoteNum = 0;
        std::string targetName;
        std::uint32_t at = 0;
    };
    std::vector<TextEmoteEvent> takeTextEmotes();
    // The names of the channels we are in, by the server's own notices (joined/left).
    std::vector<std::string> joinedChannels() const { return m_channels; }
    const std::vector<ChatChannel>& chatChannels() const { return m_chatChannels; }
    // The breath, fatigue and feign-death timers the server is running on us, by net::MirrorTimerType.
    const MirrorTimers& mirrorTimers() const { return m_mirrorTimers; }
    // What `attacker` is attacking, or 0.
    std::uint64_t attackTargetOf(std::uint64_t attacker) const {
        const auto it = m_attacks.find(attacker);
        return it == m_attacks.end() ? 0 : it->second;
    }
    // Every unit that is attacking something, and what: read by the presenter to animate swings.
    const AttackTargets& attacks() const { return m_attacks; }
    // The object left the world, either through SMSG_DESTROY_OBJECT or an OUT_OF_RANGE_OBJECTS block. The client
    // frees it with the same vtable destructor in both cases (0x004D7610 / 0x004D7230, docs/protocol/update-object.md),
    // so both paths drop the same per-guid state here. Also removes the object itself.
    void objectGone(std::uint64_t guid);
    // Which hand `attacker` last swung with, from SMSG_ATTACKERSTATEUPDATE's hitInfo & 0x4
    // (FUN_00755130, T-0459); empty until that unit has reported a swing.
    std::optional<bool> attackOffhand(std::uint64_t attacker) const {
        const auto it = m_attackHands.find(attacker);
        return it == m_attackHands.end() ? std::nullopt : std::optional<bool>{it->second != 0};
    }
    // How many SMSG_ATTACKERSTATEUPDATEs named `attacker` (NetClient_HandleCombat 0x00756800 draws the attacker's
    // weapons on each: CGUnit_C_SetSheathState(1) unless they are), refused swings included.
    std::uint32_t swingsOf(std::uint64_t attacker) const {
        const auto it = m_swings.find(attacker);
        return it == m_swings.end() ? 0 : it->second;
    }
    // How many CMSG_ATTACKSWINGs we sent (ClientServices_SendAttackSwing 0x006E2610 then draws our weapons).
    std::uint32_t attackSwingsSent() const { return m_attackSwingsSent; }
    // CMSG_SETSHEATHED with the sheath state our unit stored (CGUnit_C_SetSheathState 0x00736D30, not from the
    // server's field).
    void setSheathed(std::uint8_t state);
    // SelfSheath asks, in order, taken once by the app.
    void askSelfSheath(SelfSheath ask) { m_selfSheath.push_back(ask); }
    // A text emote's animation our unit plays at once (CGPlayer_C_DoTextEmote 0x006DD9E0 -> CGUnit_C_PlayAnimation when
    // 0x00724410 lets it), taken by the app.
    void askSelfEmoteAnimation(std::uint32_t animation) { m_selfEmoteAnimations.push_back(animation); }
    [[nodiscard]] std::vector<std::uint32_t> takeSelfEmoteAnimations() {
        return std::exchange(m_selfEmoteAnimations, {});
    }
    // Our mover's movement flags as we would send them now (MovementSender::movementInfo of the app's state).
    [[nodiscard]] std::uint32_t selfMovementFlags() const {
        return MovementSender::movementInfo(m_moverState, 0).flags;
    }
    [[nodiscard]] std::vector<SelfSheath> takeSelfSheath() { return std::exchange(m_selfSheath, {}); }

    struct ThreatList {
        std::uint64_t highest = 0;
        std::flat_map<std::uint64_t, std::uint32_t> victims;
    };
    struct ThreatState {
        std::flat_map<std::uint64_t, ThreatList> lists;
    };
    struct WorldStateInfo {
        std::flat_map<std::uint32_t, std::uint32_t> states;
        // SMSG_INIT_WORLD_STATES' map/zone/area: the zone text's ids before the client's own terrain lookup.
        std::optional<net::InitWorldStates> init;
        std::optional<net::Weather> weather;
        std::optional<net::LoginTimeSpeed> gameTime;
        std::chrono::steady_clock::time_point gameTimeAt; // when SMSG_LOGIN_SETTIMESPEED arrived
        std::optional<std::uint32_t> uiTimerTime;
    };
    struct LoginState {
        std::optional<net::QueryTimeResponse> queryTimeResponse;
        std::optional<net::PlayedTime> playedTime;
        std::uint32_t playedTimeAt = 0; // now() when it came
        // SMSG_ITEM_ENCHANT_TIME_UPDATE's end clocks (orig: the item's +0x3A4 + slot * 4), now() + seconds * 1000.
        std::flat_map<std::pair<std::uint64_t, std::uint32_t>, std::uint32_t> enchantEnds;
        std::optional<net::InstanceDifficulty> instanceDifficulty;
        std::optional<net::DungeonDifficulty> dungeonDifficulty;
        std::uint32_t phaseMask = 0;
        std::flat_map<std::uint8_t, std::uint32_t> proficiencies;
        std::array<net::FactionStanding, net::kFactionCount> factionStandings{};
        std::vector<net::ForcedReaction> forcedReactions;
        std::optional<net::BindPoint> bindPoint;
        net::TutorialFlags tutorialFlags{};
        std::vector<std::string> motd;
        std::optional<net::FeatureSystemStatus> featureSystemStatus;
        std::optional<std::uint32_t> cinematic;
    };
    struct DeathState {
        bool wasDead = false, wasGhost = false, loggedLife = false;
        std::vector<LifeEvent> events;
        std::optional<net::ResurrectRequest> resurrectRequest;
        std::optional<net::DeathReleaseLocation> releaseLocation;
        std::optional<std::pair<std::uint32_t, std::uint32_t>> corpseReclaimDelay;
        std::optional<net::CorpseQueryResponse> corpseQuery;
        std::optional<std::uint64_t> preResurrectGuid;
        std::uint64_t corpseGuid = 0;
    };
    [[nodiscard]] const ThreatState& threatState() const { return m_threatState; }
    // SMSG_EMOTE for a unit we know: the app plays the emote's animation on it (emoteAnimation, T-0301).
    [[nodiscard]] std::vector<net::Emote> takeEmotes();
    // A melee swing of SMSG_ATTACKERSTATEUPDATE (T-0631): NetClient_HandleCombat 0x00756800 plays it on the attacker
    // in the packet's frame (CGUnit_C_PlayMeleeSwingAnimation 0x00755130), with the off hand's animation on hitInfo
    // & 0x4. `plays`: 0x00755130 skips hitInfo & 0x40000 (NoAnimation) and a melee spell (meleeSpellId); the
    // attacker's own test (health > 0) is the app's.
    struct MeleeSwing {
        std::uint64_t attacker = 0;
        bool offhand = false;
        bool plays = true;
    };
    [[nodiscard]] std::vector<MeleeSwing> takeMeleeSwings() { return std::exchange(m_meleeSwings, {}); }

    object::ObjectManager& objects() { return m_objects; }
    const object::ObjectManager& objects() const { return m_objects; }

    struct Stats {
        std::size_t received = 0, sent = 0, moveSent = 0, parseErrors = 0;
    };
    const Stats& stats() const { return m_stats; }

    // Called from update() for every received packet, before it is handled (tools, logging).
    using PacketObserver = std::function<void(const net::WorldPacket&)>;
    void setPacketObserver(PacketObserver observer) { m_observer = std::move(observer); }

private:
    Session(std::unique_ptr<Transport> transport, std::chrono::milliseconds timeout, Clock clock)
        : m_timeout(timeout), m_world(std::move(transport)),
          m_clock(clock ? std::move(clock) : Clock{[] { return std::chrono::steady_clock::now(); }}),
          m_epoch(m_clock()) {}
    std::expected<net::WorldPacket, std::string> receiveUntil(std::uint32_t wanted,
                                                              std::vector<net::WorldPacket>* others = nullptr);
    void startReceiving();
    void receiveLoop();
    void send(std::uint32_t opcode, std::span<const std::uint8_t> payload = {});

    // Packet handlers, dispatched by opcode through handlers() (like the client's own
    // NetClient::SetMessageHandler table). `now` is the client clock when handling started.
    using Handler = void (Session::*)(const net::WorldPacket& packet, std::uint32_t now);
    static const std::flat_map<std::uint32_t, Handler>& handlers();
    static void addLoginStateHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    static void addItemStateHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    static void addMovementStateHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    static void addSpellHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    static void addChatHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    void handle(const net::WorldPacket& packet);
    void parseError(const net::WorldPacket& packet, std::string_view what, std::string_view error);
    template <typename Parser, typename Destination, typename Transform>
    void parseAndStore(const net::WorldPacket& packet, Parser parser, Destination& destination, std::string_view label,
                       Transform transform) {
        auto value = parser(packet.payload);
        if (!value) {
            parseError(packet, label, value.error());
            return;
        }
        destination = transform(std::move(*value));
    }
    template <typename Parser, typename Destination>
    void parseAndStore(const net::WorldPacket& packet, Parser parser, Destination& destination,
                       std::string_view label) {
        parseAndStore(packet, parser, destination, label,
                      [](auto&& value) { return std::forward<decltype(value)>(value); });
    }
    void onUpdateObject(const net::WorldPacket& p, std::uint32_t now);
    // UNIT_FIELD_MOUNTDISPLAYID's callback (0x007419C0 -> 0x00740450), run on the old field values before a block
    // is applied: a change away and back must release a local dismount even if nobody asks for the field between.
    void mountDisplayChanged(const net::UpdateBlock& block);
    // The record an object the server just created makes us ask for (item stats, a quest giver's status).
    void askForCreatedObject(const net::UpdateBlock& block);
    // The quest-giver queries a values block causes (quest_givers.cpp): the field callbacks that end in
    // 0x006D50C0, 0x006DC5A0 or 0x0071F8F0, in the order of the fields, found before the block is applied.
    enum class QuestGiverTrigger : std::uint8_t {
        Query,
        Refresh,
        GhostToggled,
        ReactionChanged,
        SkillChanged,
        ItemCount,
    };
    struct QuestGiverTriggers {
        std::uint64_t guid = 0;
        // The trigger and its argument: SkillChanged's slot << 16 | old value, ItemCount's item entry.
        std::vector<std::pair<QuestGiverTrigger, std::uint32_t>> list;
    };
    [[nodiscard]] QuestGiverTriggers questGiverTriggers(const net::UpdateBlock& block) const;
    void runQuestGiverTriggers(const QuestGiverTriggers& triggers);
    // vtable +0x50 (0x00729F40 units, 0x007111A0 game objects): asks for one giver's status, or clears it.
    void requestQuestGiverStatus(const object::Object& o);
    // 0x006DC5A0: clears the givers we can no longer talk to (0x006D51F0), then asks for every status.
    void refreshQuestGivers();
    // 0x0071F8F0: a unit's reaction to us may have changed.
    void unitReactionChanged(std::uint64_t guid);
    // 0x005E1250: an item of ours with `entry` came, went or changed its count; a quest in the log that needs it
    // asks the givers again.
    void questItemChanged(std::uint32_t entry);
    // An item or bag whose ITEM_FIELD_OWNER is our player.
    [[nodiscard]] bool ownItem(const object::Object& o) const;
    [[nodiscard]] int unitReaction(const object::Object& unit, const object::Object& other) const;
    void onMove(const net::WorldPacket& p, std::uint32_t now);
    void onMonsterMove(const net::WorldPacket& p, std::uint32_t now);
    void onDestroyObject(const net::WorldPacket& p, std::uint32_t now);
    void onTimeSync(const net::WorldPacket& p, std::uint32_t now);
    void onInitWorldStates(const net::WorldPacket& p, std::uint32_t now);
    void onUpdateWorldState(const net::WorldPacket& p, std::uint32_t now);
    void onWorldStateUiTimerUpdate(const net::WorldPacket& p, std::uint32_t now);
    void onWeather(const net::WorldPacket& p, std::uint32_t now);
    void onLoginTimeSpeed(const net::WorldPacket& p, std::uint32_t now);
    void onQueryTimeResponse(const net::WorldPacket& p, std::uint32_t now);
    void askForPlayedTime(const net::UpdateBlock& created);
    void onPlayedTime(const net::WorldPacket& p, std::uint32_t now);
    void onItemEnchantTime(const net::WorldPacket& p, std::uint32_t now);
    void onInstanceDifficulty(const net::WorldPacket& p, std::uint32_t now);
    void onDungeonDifficulty(const net::WorldPacket& p, std::uint32_t now);
    void onPhaseShift(const net::WorldPacket& p, std::uint32_t now);
    void onSetProficiency(const net::WorldPacket& p, std::uint32_t now);
    void onInitializeFactions(const net::WorldPacket& p, std::uint32_t now);
    void onSetForcedReactions(const net::WorldPacket& p, std::uint32_t now);
    void onSetFactionStanding(const net::WorldPacket& p, std::uint32_t now);
    void onSetFactionAtWar(const net::WorldPacket& p, std::uint32_t now);
    void computeReputationBases();
    void onBindPointUpdate(const net::WorldPacket& p, std::uint32_t now);
    void onTutorialFlags(const net::WorldPacket& p, std::uint32_t now);
    void onMotd(const net::WorldPacket& p, std::uint32_t now);
    void onFeatureSystemStatus(const net::WorldPacket& p, std::uint32_t now);
    void onTriggerCinematic(const net::WorldPacket& p, std::uint32_t now);
    void onObjectSound(const net::WorldPacket& p, std::uint32_t now);
    void onTeleport(const net::WorldPacket& p, std::uint32_t now);
    void onLogoutResponse(const net::WorldPacket& p, std::uint32_t now);
    void onLogoutComplete(const net::WorldPacket& p, std::uint32_t now);
    void onLogoutCancelAck(const net::WorldPacket& p, std::uint32_t now);
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static) an entry in the handler table
    void onTransferPending(const net::WorldPacket& p, std::uint32_t now);
    void onNewWorld(const net::WorldPacket& p, std::uint32_t now);
    void onForcedSpeedChange(const net::WorldPacket& p, std::uint32_t now);
    void onCollisionHeight(const net::WorldPacket& p, std::uint32_t now);
    void onForcedRoot(const net::WorldPacket& p, std::uint32_t now);
    void onKnockBack(const net::WorldPacket& p, std::uint32_t now);
    void onForcedFlagChange(const net::WorldPacket& p, std::uint32_t now);
    void onSplineMoveState(const net::WorldPacket& p, std::uint32_t now);
    void onDismount(const net::WorldPacket& p, std::uint32_t now);
    void onUnitSpeed(const net::WorldPacket& p, std::uint32_t now);
    void onNameQueryResponse(const net::WorldPacket& p, std::uint32_t now);
    void onCreatureQueryResponse(const net::WorldPacket& p, std::uint32_t now);
    void onItemQueryResponse(const net::WorldPacket& p, std::uint32_t now);
    void onGameObjectQueryResponse(const net::WorldPacket& p, std::uint32_t now);
    void onGuildQueryResponse(const net::WorldPacket& p, std::uint32_t now);
    void onPetNameQueryResponse(const net::WorldPacket& p, std::uint32_t now);
    void onQuestGiverStatus(const net::WorldPacket& p, std::uint32_t now);
    void onQuestGiverStatusMultiple(const net::WorldPacket& p, std::uint32_t now);
    void setQuestGiverStatus(const net::QuestGiverStatus& giver);
    void onTaxiNodeStatus(const net::WorldPacket& p, std::uint32_t now);
    void onAttackStart(const net::WorldPacket& p, std::uint32_t now);
    void onThreatUpdate(const net::WorldPacket& p, std::uint32_t now);
    void onThreatClear(const net::WorldPacket& p, std::uint32_t now);
    void onThreatRemove(const net::WorldPacket& p, std::uint32_t now);
    void onAiReaction(const net::WorldPacket& p, std::uint32_t now);
    void onEmote(const net::WorldPacket& p, std::uint32_t now);
    void onTextEmote(const net::WorldPacket& p, std::uint32_t now);
    void onAttackStop(const net::WorldPacket& p, std::uint32_t now);
    void onAttackerStateUpdate(const net::WorldPacket& p, std::uint32_t now);
    void onSwingError(const net::WorldPacket& p, std::uint32_t now);
    void onCancelCombat(const net::WorldPacket& p, std::uint32_t now);
    void onCancelAutoRepeat(const net::WorldPacket& p, std::uint32_t now);
    void onPowerUpdate(const net::WorldPacket& p, std::uint32_t now);
    void onLogXpGain(const net::WorldPacket& p, std::uint32_t now);
    void onExplorationExperience(const net::WorldPacket& p, std::uint32_t now);
    void onEnvironmentalDamage(const net::WorldPacket& p, std::uint32_t now);
    void onEnergizeLog(const net::WorldPacket& p, std::uint32_t now);
    void onItemPushResult(const net::WorldPacket& p, std::uint32_t now);
    void onEnchantmentLog(const net::WorldPacket& p, std::uint32_t now);
    // A spell packet SpellState takes as it is: `Parse` reads the payload, `Apply` (a SpellState member,
    // with or without the clock) takes the result.
    template <auto Parse, auto Apply> void onSpellPacket(const net::WorldPacket& p, std::uint32_t now);
    template <auto Parse, auto Apply> void onUnitCastPacket(const net::WorldPacket& p, std::uint32_t now);
    void onSpellDamage(const net::WorldPacket& p, std::uint32_t now);
    void onPeriodicLog(const net::WorldPacket& p, std::uint32_t now);
    void onResurrectRequest(const net::WorldPacket& p, std::uint32_t now);
    void onDeathReleaseLocation(const net::WorldPacket& p, std::uint32_t now);
    void onCorpseReclaimDelay(const net::WorldPacket& p, std::uint32_t now);
    void onCorpseQuery(const net::WorldPacket& p, std::uint32_t now);
    // SMSG_SPELL_GO needs the caster's owner fields to tell our pet's cast from another unit's (0x0080FC4C).
    void onSpellStart(const net::WorldPacket& p, std::uint32_t now);
    void onSpellGo(const net::WorldPacket& p, std::uint32_t now);
    [[nodiscard]] bool ourMinion(std::uint64_t guid) const;
    void onPreResurrect(const net::WorldPacket& p, std::uint32_t now);
    void onStartMirrorTimer(const net::WorldPacket& p, std::uint32_t now);
    void onPauseMirrorTimer(const net::WorldPacket& p, std::uint32_t now);
    void onPetSpells(const net::WorldPacket& p, std::uint32_t now);
    void onSpellModifier(const net::WorldPacket& p, std::uint32_t now);
    void onAccountDataTimes(const net::WorldPacket& p, std::uint32_t now);
    void onUpdateAccountData(const net::WorldPacket& p, std::uint32_t now);
    void uploadConfigCaches(std::uint32_t now, bool all); // the save timers that ran out (all: every pending one)
    void onStopMirrorTimer(const net::WorldPacket& p, std::uint32_t now);
    void onChatMessage(const net::WorldPacket& p, std::uint32_t now);
    void onGmChatMessage(const net::WorldPacket& p, std::uint32_t now);
    void onNotification(const net::WorldPacket& p, std::uint32_t now);
    void onChatNotice(const net::WorldPacket& p, std::uint32_t now);
    void onChannelList(const net::WorldPacket& p, std::uint32_t now);
    void onChannelNotify(const net::WorldPacket& p, std::uint32_t now);
    // onChannelNotify()'s parts: a CHAT_MSG_CHANNEL_NOTICE line with its word; we joined or left; someone else did.
    static ChatLine channelNoticeLine(const net::ChannelNotice& notice, std::string word, std::uint32_t now);
    void channelYouJoined(const net::ChannelNotice& notice, std::uint32_t now);
    void channelYouLeft(const net::ChannelNotice& notice, std::uint32_t now);
    void channelMember(const net::ChannelNotice& notice, std::uint32_t now);
    static void addLootHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    static void addGroupHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    void onLootResponse(const net::WorldPacket& p, std::uint32_t now);
    void onInventoryChangeFailure(const net::WorldPacket& p, std::uint32_t now);
    void onItemTextResponse(const net::WorldPacket& p, std::uint32_t now);
    void onBankerActivate(const net::WorldPacket& p, std::uint32_t now);
    void onEquipmentSetList(const net::WorldPacket& p, std::uint32_t now);
    void onEquipmentSetSaved(const net::WorldPacket& p, std::uint32_t now);
    void onEquipmentSetUseResult(const net::WorldPacket& p, std::uint32_t now);
    EquipmentSetSave sendEquipmentSet(net::EquipmentSetRecord& set,
                                      const std::array<std::uint64_t, net::kEquipmentSetSlots>& items);
    void onLootReleaseResponse(const net::WorldPacket& p, std::uint32_t now);
    void onLootRemoved(const net::WorldPacket& p, std::uint32_t now);
    void onLootMoneyNotify(const net::WorldPacket& p, std::uint32_t now);
    void onLootClearMoney(const net::WorldPacket& p, std::uint32_t now);
    void onLootSlotChanged(const net::WorldPacket& p, std::uint32_t now);
    void onLootLogOnly(const net::WorldPacket& p, std::uint32_t now);
    void onLootStartRoll(const net::WorldPacket& p, std::uint32_t now);
    void onLootRoll(const net::WorldPacket& p, std::uint32_t now);
    void onLootRollWon(const net::WorldPacket& p, std::uint32_t now);
    void onLootAllPassed(const net::WorldPacket& p, std::uint32_t now);
    void onLootMasterList(const net::WorldPacket& p, std::uint32_t now);
    void onLootList(const net::WorldPacket& p, std::uint32_t now);
    void onGroupList(const net::WorldPacket& p, std::uint32_t now);
    void onPartyMemberStats(const net::WorldPacket& p, std::uint32_t now);
    void onPartyCommandResult(const net::WorldPacket& p, std::uint32_t now);
    // 0x0052D6E0: clear the slots, refresh each member's and our own reaction, then optionally signal.
    void clearParty(bool notify);
    bool groupListDuplicate(const net::GroupList& list, std::uint32_t now) const;
    std::size_t addGroupListMembers(const net::GroupList& list, std::size_t oldCount);
    void applyGroupListSettings(const net::GroupList& list, std::size_t added, std::size_t oldCount,
                                std::uint64_t oldLeader, std::uint8_t oldRole, std::uint8_t oldMethod,
                                std::uint64_t oldMaster, std::uint8_t oldThreshold);
    void queuePartyError(std::string_view key, std::string_view arg, std::uint8_t kind, std::uint32_t now);
    // A roll result whose ending (0x006FB700 / 0x006FB470) waits for the item cache and the player's name.
    struct LootRollResult {
        LootRollNotice notice;
        std::optional<std::int32_t> roll; // the record it ends; nullopt for SMSG_LOOT_ROLL and a stand-in
        bool ends = false;                // ROLL_WON / ALL_PASSED: finish() the record after the line
    };
    // Whether the item cache (and the name cache, for a result with a player) answered for a result.
    enum class CacheAnswer : std::uint8_t { Pending, Found, Missing };
    CacheAnswer lootRollCaches(const LootRollNotice& notice);
    // The caches' answers for the waiting rolls and results (called from update()).
    void pumpLootRolls();
    // World_LoadPending -> 0x006FAFD0: every roll not answered is passed on.
    void passAllLootRolls();
    void rollDecided(std::uint64_t lootGuid, std::uint32_t slot);
    [[nodiscard]] bool lootLeft() const;
    static void addNpcHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    void onGossipMessage(const net::WorldPacket& p, std::uint32_t now);
    void onGossipComplete(const net::WorldPacket& p, std::uint32_t now);
    void onGossipPoi(const net::WorldPacket& p, std::uint32_t now);
    void onNpcTextUpdate(const net::WorldPacket& p, std::uint32_t now);
    static void addQuestHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    void onQuestGiverPacket(const net::WorldPacket& p, std::uint32_t now);
    void onQuestUpdate(const net::WorldPacket& p, std::uint32_t now);
    void onQuestQueryResponse(const net::WorldPacket& p, std::uint32_t now);
    // Vendors and trainers (merchant.cpp).
    static void addMerchantHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    void onMerchantPacket(const net::WorldPacket& p, std::uint32_t now);
    void onTrainerPacket(const net::WorldPacket& p, std::uint32_t now);
    void onSpellChange(const net::WorldPacket& p, std::uint32_t now);
    // Which of ChatChannels.dbc's channels we are on. The server puts us into the "initial" ones
    // without saying so, so the only way to know is to ask (CMSG_CHANNEL_LIST), which is what the
    // client does once it is in the world.
    void askForChannels();
    ChatChannel* channelSlot(std::uint32_t zoneId, std::string_view name);
    // Both SMSG_MESSAGECHAT and SMSG_GM_MESSAGECHAT: the same reader, told which it is.
    void readChat(const net::WorldPacket& p, std::uint32_t now, bool gmMessage);
    // Compares our own health and PLAYER_FLAGS with what we last saw and queues a LifeEvent for
    // each change; also notes our corpse when the server creates it. Called from update().
    void checkLifeState(std::uint32_t now);
    // checkLifeState()'s parts: the first check in the world (channels, account data times, our state logged) and
    // the search for our corpse.
    void firstLifeCheck(bool isDead, bool isGhost);
    void askWhereOurCorpseIs(bool isGhost);
    void findOwnCorpse();
    // The MovementInfo our mover sends now: the app's state with VehicleState's mover flags merged in. Every ack
    // for a server-imposed state change answers with this.
    [[nodiscard]] net::MovementInfo moverInfo(std::uint32_t time);
    // Vehicles (vehicle.cpp, docs/re/vehicles.md).
    static void addVehicleHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    static void addAchievementHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    void onAchievementEarned(const net::WorldPacket& p, std::uint32_t now);
    void onCriteriaUpdate(const net::WorldPacket& p, std::uint32_t now);
    void onAllAchievementData(const net::WorldPacket& p, std::uint32_t now);
    void onRespondInspectAchievements(const net::WorldPacket& p, std::uint32_t now);
    void onCriteriaDeleted(const net::WorldPacket& p, std::uint32_t now);
    void onAchievementDeleted(const net::WorldPacket& p, std::uint32_t now);
    static void addGmTicketHandlers(std::flat_map<std::uint32_t, Handler>& handlers);
    void onGmTicketResult(const net::WorldPacket& p, std::uint32_t now);
    void onGmTicketGetTicket(const net::WorldPacket& p, std::uint32_t now);
    void onGmTicketDeleteTicket(const net::WorldPacket& p, std::uint32_t now);
    void onGmTicketSystemStatus(const net::WorldPacket& p, std::uint32_t now);
    void onGmTicketStatusUpdate(const net::WorldPacket& p, std::uint32_t now);
    void onGmResponseDbError(const net::WorldPacket& p, std::uint32_t now);
    void onGmResponseReceived(const net::WorldPacket& p, std::uint32_t now);
    void onGmResponseStatusUpdate(const net::WorldPacket& p, std::uint32_t now);
    void onClientControlUpdate(const net::WorldPacket& p, std::uint32_t now);
    void onPlayerVehicleData(const net::WorldPacket& p, std::uint32_t now);
    void onExpectedRideVehicleAura(const net::WorldPacket& p, std::uint32_t now);
    // 0x0072CCA0: the control bit, then the mover by the camera's unit.
    void applyControl(std::uint64_t guid, bool allow);
    // SetActiveMover 0x00729010.
    void setActiveMover(std::uint64_t guid);
    // The PLAYER_FARSIGHT callback 0x006E2880, for our player's field value `farSight`.
    void farSightChanged(std::uint64_t farSight);
    // After an update block was applied: our player's creation and its PLAYER_FARSIGHT, a pending control.
    void vehicleBlockApplied(const net::UpdateBlock& block);
    // A transport spline on our player (SMSG_MONSTER_MOVE_TRANSPORT): seated at its end (finishBoarding).
    void startBoarding(const net::MonsterMove& move, std::uint32_t now);
    void finishBoarding(std::uint32_t now);
    // Queues one of the four vehicle events at the seat/control state change (docs/re/vehicles.md).
    void queueVehicleTransition(VehicleTransition kind, const VehicleSeat& seat);
    // The MovementInfo of a unit we control that is not the active mover (our seated player).
    [[nodiscard]] net::MovementInfo infoOf(std::uint64_t guid, std::uint32_t time);
    // The unit our packets move: the active mover, or our player before its create block.
    [[nodiscard]] std::uint64_t moverGuid() const;
    // Our seat as a MovementInfo transport block.
    [[nodiscard]] std::optional<net::TransportInfo> seatBlock() const;

    std::chrono::milliseconds m_timeout;
    std::unique_ptr<Transport> m_world;
    Clock m_clock;
    net::CharacterInfo m_character;
    std::uint32_t m_mapId = 0;
    net::Vec3 m_loginPosition;
    float m_loginOrientation = 0;
    std::chrono::steady_clock::time_point m_epoch;

    object::ObjectManager m_objects;
    MovementSender m_mover;
    MoverState m_moverState;
    std::vector<MovementSender::Packet> m_movePackets; // reused every frame
    // The server-imposed flags and speeds of our mover and of the units parked while we drive another live in
    // VehicleState, beside the control, camera, far-sight, vehicle-id and seat state (T-0484).
    VehicleState m_vehicleState;
    // The last collision height SMSG_MOVE_SET_COLLISION_HGT gave us (the client's CMovement +0xCC): the app's
    // camera pivot and collision code read it; it is not part of the mover's packet state.
    std::optional<float> m_collisionHeight; // SMSG_MOVE_SET_COLLISION_HGT (0x516)
    std::optional<Teleport> m_teleport;
    // The transport block of our latest own create block (a map change, a teleport onto a ship, or login on one).
    std::optional<net::TransportInfo> m_serverTransport;
    std::optional<std::uint32_t> m_selfSpline; // the id of the server spline moving us
    std::uint32_t m_selfSplineFlags = 0;       // and its flags
    // The trajectory watermark's counter (0x00D3F4EC): our player's guid's low dword when the client creates our player
    // object (CGPlayer_C ctor 0x006E6B40 -> 0x007FE510), one more per trajectory cast.
    std::uint32_t m_trajectoryCounter = 0;
    core::StormHashTable m_stormHash = core::fallbackStormHashTable();
    std::optional<net::KnockBack> m_knockBack;       // SMSG_MOVE_KNOCK_BACK not yet taken by the app
    std::optional<std::uint32_t> m_knockBackCounter; // its counter, until finishKnockBack acks it
    std::uint32_t m_lastPing = 0, m_pingSerial = 0;
    // The name caches; an entry without a value is a query still in flight.
    std::unordered_map<std::uint64_t, std::optional<net::PlayerName>> m_playerNames;
    std::unordered_map<std::uint32_t, std::optional<net::CreatureName>> m_creatureNames;
    std::unordered_map<std::uint32_t, std::optional<net::GameObjectStats>> m_gameObjectStats;
    std::unordered_map<std::uint32_t, std::optional<net::GuildInfo>> m_guildInfos;
    std::unordered_map<std::uint32_t, std::optional<net::PetName>> m_petNames;
    std::unordered_map<std::uint32_t, std::optional<net::ItemStats>> m_items; // by entry; nullopt: asked
    // Quest givers we were told about: npc guid -> the server's status byte, kept until the npc goes.
    std::unordered_map<std::uint64_t, std::uint8_t> m_questGiverStatus;
    std::unordered_map<std::uint64_t, std::uint8_t> m_taxiNodeStatus; // taxiNodeStatus
    UnitReactionLookup m_unitReaction;
    SkillCategoryLookup m_skillCategory;
    ReputationBaseLookup m_reputationBase;
    // Per reputation index: the base reputation (0x00C22B78 + index * 16), nullopt without a Faction.dbc row.
    std::array<std::optional<std::int32_t>, net::kFactionCount> m_reputationBases{};
    std::uint64_t m_reputationVersion = 0;
    std::vector<FactionStandingNoticePacket> m_factionStandingNotices; // takeFactionStandingNotices
    std::vector<std::uint32_t> m_stationeryItems;                      // Stationery.dbc row +4, in file order
    bool m_gameUiInWorld = false;
    // Melee: attacker -> what it attacks, from SMSG_ATTACKSTART/STOP; and this frame's swings and
    // refused swings, drained by the app.
    AttackTargets m_attacks;
    // attacker -> the hand of its last reported swing (hitInfo & 0x4), for the swing animation.
    std::flat_map<std::uint64_t, std::uint8_t>
        m_attackHands; // 0 main hand, 1 off hand (flat_map's vector<bool> has proxy refs)
    std::flat_map<std::uint64_t, std::uint32_t> m_swings; // swingsOf
    std::uint32_t m_attackSwingsSent = 0;                 // attackSwingsSent
    std::vector<SelfSheath> m_selfSheath;                 // askSelfSheath
    std::vector<std::uint32_t> m_selfEmoteAnimations;     // askSelfEmoteAnimation
    std::vector<std::uint8_t> m_standStatesAsked;         // takeStandStatesAsked
    ThreatState m_threatState;
    std::vector<net::Emote> m_emotes;
    std::vector<MeleeSwing> m_meleeSwings; // takeMeleeSwings
    std::vector<CombatEvent> m_combatEvents;
    std::vector<EnchantmentLogEvent> m_enchantmentLogs;
    std::vector<net::SwingError> m_swingErrors;
    // Experience (LOG_XPGAIN and discoveries) and items the server pushed: the chat frame drains them each frame.
    std::vector<XpEvent> m_xpEvents;
    std::vector<net::ItemPushResult> m_itemPushes;
    WorldStateInfo m_worldState;
    LoginState m_loginState;
    bool m_tutorialFlagsReceived = false; // DAT_00BD1AE0: no bit array yet, so no tutorial can be triggered
    // Spells: what we know, every unit's cast, our cooldowns, the auras (the spell damage goes into
    // m_combatEvents with the swings).
    SpellState m_spells;
    std::uint32_t m_autoRepeat = 0; // autoRepeat()
    // The field value our local dismount hid (mountDisplay); cleared by UNIT_FIELD_MOUNTDISPLAYID's callback.
    std::optional<std::uint32_t> m_localDismount;
    std::uint32_t m_autoRangedPending = 0;    // autoRangedPending()
    std::uint32_t m_combatCancels = 0;        // combatCancels()
    std::vector<SpellEvent> m_spellEvents;    // the last update()'s
    std::vector<std::uint64_t> m_auraUpdates; // the last update()'s
    // Predicted power (orig: CGUnit_C+0xFB4, docs/re/power-prediction.md): local regen between server updates.
    struct PredictedPower {
        std::array<std::int32_t, 7> value{};  // CGUnit_C+0xFB4 + type*4
        std::array<std::uint32_t, 7> acc{};   // CGUnit_C+0xFD0, thousandths
        std::uint32_t manaInterruptUntil = 0; // +0xFD4, client ms
        std::uint32_t lastTick = 0;
        bool inited = false;
    };
    std::unordered_map<std::uint64_t, PredictedPower> m_predictedPower;
    bool m_predictedPowerEnabled = true;                   // cached from CVar (default on)
    std::uint32_t m_chatLanguage = net::language::kCommon; // setChatLanguage()
    // Chat: this frame's lines for the app, and the channels the server told us we joined.
    std::vector<ChatLine> m_chatLines;
    std::vector<std::uint64_t> m_itemUnlocks;
    std::vector<net::ItemTextResponse> m_itemTexts;
    std::vector<std::uint64_t> m_bankers;
    std::vector<TextEmoteEvent> m_textEmotes;
    std::vector<std::string> m_channels;
    std::vector<ChatChannel> m_chatChannels;   // the client's channel table, grown to at most 10 slots
    std::vector<std::string> m_channelQueries; // askForChannels' names whose answer is still out
    // Our own life and corpse records.
    DeathState m_death;
    MirrorTimers m_mirrorTimers;
    std::optional<net::PetSpells> m_pet;
    // The macros of account data types 4 (index 0) and 5 (index 1), and the types we asked for already.
    std::array<std::vector<Macro>, 2> m_macros;
    std::vector<net::EquipmentSetRecord> m_equipmentSets;
    bool m_equipmentSetsReceived = false;           // 0x00C1E955
    std::optional<std::uint32_t> m_equipmentSetUse; // 0x00C1E956 (pending) and 0x00C1E958 (the set's index)
    std::vector<EquipmentSwapResult> m_swapResults;
    std::uint32_t m_accountDataAsked = 0;
    std::string m_accountName, m_realmName; // setIdentity
    struct ConfigCache {
        bool known = false;
        std::string text;                   // the server's copy (or what we last sent it)
        std::optional<std::string> pending; // saved, not sent yet
        std::uint32_t sendAt = 0;           // when the save timer runs out
    };
    std::array<ConfigCache, 2> m_configCaches;
    std::uint32_t m_accountDataTime = 0; // orig: 0x00C7BFF0, the times packet's server time, one up per upload
    bool m_sawForeignCorpse = false;     // one line of debug output, not per corpse
    std::uint64_t m_lootGuid = 0;        // player +0x18E0
    bool m_autoLoot = false;             // player +0x18E8
    std::optional<LootWindow> m_lootWindow;
    std::vector<net::LootMoneyNotify> m_lootMoneyNotices;
    LootRolls m_lootRolls;
    std::vector<LootRollResult> m_lootRollResults;
    std::vector<LootRollNotice> m_lootRollNotices;
    std::array<std::uint64_t, kMasterLootCandidates> m_masterLootCandidates{};
    std::vector<std::uint64_t> m_candidateNamesAsked; // GetMasterLootCandidate's name queries still open
    bool m_masterLootListUpdated = false;
    std::unordered_map<std::uint64_t, net::LootList> m_lootLists; // by creature, while it exists
    // The party table (0x00BD1948) and the group settings the Lua API reads.
    std::array<net::PartyMember, kPartySlots> m_party{};
    std::unordered_map<std::uint64_t, net::PartyMemberStats> m_partyStats; // partyMemberStats
    std::uint64_t m_partyLeader = 0;
    std::uint64_t m_partyLootMaster = 0;
    std::uint8_t m_partyLootMethod = 3;
    std::uint8_t m_partyLootThreshold = 2;
    std::uint8_t m_partyRole = 0; // 0x00BD198A
    // The duplicate filter of 0x006D8880 (60 seconds, one party cache).
    std::uint64_t m_groupListGuid = 0;
    std::uint32_t m_groupListCounter = 0;
    std::uint32_t m_groupListAt = 0;
    bool m_groupListWasRaid = false;
    std::vector<net::GroupEvent> m_groupEvents;
    std::vector<std::uint64_t> m_groupTargetClears;
    std::vector<std::optional<net::GossipMessage>> m_gossip;
    std::vector<net::QuestGiverPacket> m_questGiver;
    std::vector<EmoteChainAsked> m_emoteChains; // takeEmoteChains
    std::vector<net::MerchantPacket> m_merchant;
    std::vector<net::TrainerPacket> m_trainer;
    std::uint64_t m_trainerAsked = 0; // 0x00C9EAD8
    std::uint32_t m_trainerAsks = 0;
    std::vector<net::QuestUpdate> m_questUpdates;
    // The questcache: nullopt while asked, then the record or nullopt for "no such quest".
    std::unordered_map<std::uint32_t, std::optional<std::optional<net::QuestRecord>>> m_quests;
    // The npccache: an entry without a value is a query in flight; a value without a text is "the server has
    // none".
    std::unordered_map<std::uint32_t, std::optional<std::optional<net::NpcText>>> m_npcTexts;

    // Network thread -> main thread.
    std::mutex m_inboxMutex;
    std::vector<net::WorldPacket> m_inbox, m_draining;
    std::string m_threadError; // guarded by m_inboxMutex
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_disconnected{false};
    bool m_loggedOut = false;
    // orig: ClientServices +0x2F59 (a logout request is pending) and +0x2F58 (it is a Quit)
    bool m_logoutPending = false;
    bool m_logoutQuit = false;
    std::vector<GmEvent> m_gmEvents;                          // takeGmEvents
    std::vector<net::AchievementPacket> m_achievementPackets; // takeAchievementPackets
    std::uint32_t m_gmTicketId = 0;                           // 0x00C1E8D0
    std::uint32_t m_gmResponseId = 0;                         // 0x00C1E8D4
    std::vector<LogoutEvent> m_logoutEvents;                  // takeLogoutEvents
    std::optional<LogoutComplete> m_logoutComplete;           // takeLogoutComplete
    std::string m_disconnectReason;
    Stats m_stats;
    PacketObserver m_observer;
    std::thread m_thread; // last: joined in the destructor before anything above goes away
};

} // namespace ow::client
