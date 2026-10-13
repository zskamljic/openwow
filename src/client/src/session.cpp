#include "ow/client/session.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/net/auth_client.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/update_object.hpp"

#include <algorithm>

namespace ow::client {

namespace opcode {
using namespace net::opcode;
inline constexpr std::uint32_t SMSG_NEW_WORLD = 0x03E;
inline constexpr std::uint32_t SMSG_TRANSFER_PENDING = 0x03F;
inline constexpr std::uint32_t SMSG_CHARACTER_LOGIN_FAILED = 0x041;
inline constexpr std::uint32_t CMSG_LOGOUT_REQUEST = 0x04B;
inline constexpr std::uint32_t SMSG_LOGOUT_RESPONSE = 0x04C;
inline constexpr std::uint32_t SMSG_LOGOUT_COMPLETE = 0x04D;
inline constexpr std::uint32_t MSG_MOVE_SET_RUN_SPEED = 0x0CD;
inline constexpr std::uint32_t MSG_MOVE_SET_RUN_BACK_SPEED = 0x0CF;
inline constexpr std::uint32_t MSG_MOVE_SET_WALK_SPEED = 0x0D1;
inline constexpr std::uint32_t MSG_MOVE_SET_SWIM_SPEED = 0x0D3;
inline constexpr std::uint32_t MSG_MOVE_SET_SWIM_BACK_SPEED = 0x0D5;
inline constexpr std::uint32_t MSG_MOVE_SET_TURN_RATE = 0x0D8;
inline constexpr std::uint32_t SMSG_FORCE_MOVE_ROOT = 0x0E8;
inline constexpr std::uint32_t CMSG_FORCE_MOVE_ROOT_ACK = 0x0E9;
inline constexpr std::uint32_t SMSG_FORCE_MOVE_UNROOT = 0x0EA;
inline constexpr std::uint32_t CMSG_FORCE_MOVE_UNROOT_ACK = 0x0EB;
inline constexpr std::uint32_t SMSG_SPLINE_SET_RUN_SPEED = 0x2FE;
inline constexpr std::uint32_t SMSG_SPLINE_SET_RUN_BACK_SPEED = 0x2FF;
inline constexpr std::uint32_t SMSG_SPLINE_SET_SWIM_SPEED = 0x300;
inline constexpr std::uint32_t SMSG_SPLINE_SET_WALK_SPEED = 0x301;
inline constexpr std::uint32_t SMSG_SPLINE_SET_SWIM_BACK_SPEED = 0x302;
inline constexpr std::uint32_t SMSG_SPLINE_SET_TURN_RATE = 0x303;
} // namespace opcode

namespace {

constexpr std::uint32_t kPingIntervalMs = 30'000;

// Index into the nine MovementBlock speeds for a speed-change opcode, or -1.
// Which speed a speed-change opcode refers to, as a member pointer rather than an index:
// `speedChange(op)` returns a `float MoveSpeeds::*` or nullopt. The field is then named at the
// call site (`m_moverSpeeds.*field`) and a wrong index cannot be written at all.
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

std::uint32_t speedAckOpcode(std::uint32_t op) {
    using namespace opcode;
    switch (op) {
    case SMSG_FORCE_WALK_SPEED_CHANGE: return CMSG_FORCE_WALK_SPEED_CHANGE_ACK;
    case SMSG_FORCE_RUN_SPEED_CHANGE: return CMSG_FORCE_RUN_SPEED_CHANGE_ACK;
    case SMSG_FORCE_RUN_BACK_SPEED_CHANGE: return CMSG_FORCE_RUN_BACK_SPEED_CHANGE_ACK;
    case SMSG_FORCE_SWIM_SPEED_CHANGE: return CMSG_FORCE_SWIM_SPEED_CHANGE_ACK;
    default: return 0;
    }
}

std::expected<net::WorldPacket, std::string> receiveUntil(net::WorldSession& world, std::uint32_t wanted,
                                                          std::vector<net::WorldPacket>* others,
                                                          std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        auto p = world.receive();
        if (!p) {
            if (p.error() == net::kReceiveTimedOut && !world.broken()) continue;
            return std::unexpected(p.error());
        }
        if (p->opcode == wanted) return std::move(*p);
        if (p->opcode == opcode::SMSG_CHARACTER_LOGIN_FAILED) {
            core::ByteReader r(p->payload);
            return std::unexpected(std::format("character login failed (code {:#x})", r.getOr<std::uint8_t>(0)));
        }
        if (others) others->push_back(std::move(*p));
    }
    return std::unexpected(std::format("timed out waiting for opcode {:#x}", wanted));
}

} // namespace

std::expected<std::unique_ptr<Session>, std::string> Session::login(const LoginOptions& o) {
    auto auth = net::AuthClient::login(o.host, o.port, o.user, o.password);
    if (!auth) return std::unexpected(std::format("logon: {}", auth.error().message));
    auto realms = auth->requestRealmList();
    if (!realms) return std::unexpected(std::format("realm list: {}", realms.error().message));
    if (realms->empty()) return std::unexpected("the realm list is empty");
    const net::Realm* realm = &realms->front();
    if (!o.realm.empty()) {
        const auto it = std::ranges::find(*realms, o.realm, &net::Realm::name);
        if (it == realms->end()) return std::unexpected(std::format("no realm named '{}'", o.realm));
        realm = &*it;
    }
    log::info("session: realm '{}' at {}", realm->name, realm->address);

    net::WorldSession::Options worldOptions;
    worldOptions.realmId = realm->id;
    worldOptions.timeout = o.timeout;
    worldOptions.capturePath = o.capturePath;
    auto world = net::WorldSession::connect(realm->address, auth->username(), auth->sessionKey(), worldOptions);
    if (!world) return std::unexpected(std::format("world: {}", world.error()));

    std::unique_ptr<Session> s(new Session);
    s->m_world.emplace(std::move(*world));
    s->send(opcode::CMSG_CHAR_ENUM);
    auto enumPacket = receiveUntil(*s->m_world, opcode::SMSG_CHAR_ENUM, nullptr, o.timeout);
    if (!enumPacket) return std::unexpected(std::format("character list: {}", enumPacket.error()));
    auto characters = net::parseCharEnum(enumPacket->payload);
    if (!characters) return std::unexpected(characters.error());
    if (characters->empty()) return std::unexpected("this account has no characters");
    auto chosen = characters->begin();
    if (!o.character.empty()) {
        chosen = std::ranges::find_if(*characters,
                                      [&](const net::CharacterInfo& c) { return core::iequals(c.name, o.character); });
        if (chosen == characters->end()) return std::unexpected(std::format("no character named '{}'", o.character));
    }
    s->m_character = *chosen;

    core::ByteWriter login;
    login.put(s->m_character.guid);
    s->send(opcode::CMSG_PLAYER_LOGIN, login.data());
    // Anything that arrives before the world is verified is handled by the first update().
    std::vector<net::WorldPacket> early;
    auto verify = receiveUntil(*s->m_world, opcode::SMSG_LOGIN_VERIFY_WORLD, &early, o.timeout);
    if (!verify) return std::unexpected(std::format("entering the world: {}", verify.error()));
    core::ByteReader r(verify->payload);
    s->m_mapId = r.getOr<std::uint32_t>(0);
    s->m_loginPosition = {r.getOr<float>(0), r.getOr<float>(0), r.getOr<float>(0)};
    s->m_loginOrientation = r.getOr<float>(0);
    if (!r.ok()) return std::unexpected("malformed SMSG_LOGIN_VERIFY_WORLD");
    log::info("session: {} entered map {} at ({:.1f}, {:.1f}, {:.1f})", s->m_character.name, s->m_mapId,
              s->m_loginPosition.x, s->m_loginPosition.y, s->m_loginPosition.z);
    s->m_inbox = std::move(early);
    s->m_lastPing = s->now();
    s->startReceiving();
    return s;
}

Session::~Session() {
    m_stop = true;
    if (m_world) m_world->shutdown();
    if (m_thread.joinable()) m_thread.join();
}

std::uint32_t Session::now() const {
    // Never 0: some servers treat a zero client time as "unset".
    return 1 + static_cast<std::uint32_t>(
                   std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - m_epoch)
                       .count());
}

void Session::startReceiving() {
    m_thread = std::thread([this] { receiveLoop(); });
}

void Session::receiveLoop() {
    while (!m_stop) {
        auto p = m_world->receive();
        if (!p) {
            if (p.error() == net::kReceiveTimedOut && !m_world->broken()) continue;
            std::scoped_lock lock(m_inboxMutex);
            m_threadError = m_stop ? "closed" : p.error();
            m_disconnected = true;
            return;
        }
        std::scoped_lock lock(m_inboxMutex);
        m_inbox.push_back(std::move(*p));
    }
}

void Session::send(std::uint32_t op, std::span<const std::uint8_t> payload) {
    if (auto r = m_world->send(op, payload); !r) {
        if (!m_disconnected.exchange(true)) log::error("session: send {:#x}: {}", op, r.error());
        return;
    }
    ++m_stats.sent;
}

bool Session::update() {
    {
        std::scoped_lock lock(m_inboxMutex);
        m_draining.swap(m_inbox);
        if (m_disconnected && m_disconnectReason.empty()) m_disconnectReason = m_threadError;
    }
    for (const auto& p : m_draining) handle(p);
    m_stats.received += m_draining.size();
    m_draining.clear();

    if (const auto t = now(); t - m_lastPing >= kPingIntervalMs) {
        core::ByteWriter w;
        w.put(++m_pingSerial).put(std::uint32_t{0}); // serial, latency (not measured yet)
        send(opcode::CMSG_PING, w.data());
        m_lastPing = t;
    }
    if (m_disconnected && m_disconnectReason.empty()) m_disconnectReason = "send failed";
    return !m_disconnected;
}

void Session::handle(const net::WorldPacket& p) {
    using namespace opcode;
    const std::uint32_t t = now();
    const auto op = p.opcode;
    const auto fail = [&](std::string_view what, const std::string& error) {
        ++m_stats.parseErrors;
        log::warn("session: {} ({:#x}): {}", what, op, error);
    };

    if (op == SMSG_UPDATE_OBJECT || op == SMSG_COMPRESSED_UPDATE_OBJECT) {
        std::vector<std::uint8_t> inflated;
        std::span<const std::uint8_t> payload = p.payload;
        if (op == SMSG_COMPRESSED_UPDATE_OBJECT) {
            auto raw = net::inflateUpdateObject(p.payload);
            if (!raw) return fail("update object", raw.error());
            inflated = std::move(*raw);
            payload = inflated;
        }
        auto blocks = net::parseUpdateObject(payload);
        if (!blocks) return fail("update object", blocks.error());
        m_objects.apply(*blocks, t);
        // Our own LIVING block carries the speeds the server wants us to move at.
        for (const auto& b : *blocks) {
            if (b.guid == playerGuid() && b.movement && b.movement->movement) m_moverSpeeds = b.movement->speeds;
        }
    } else if (net::opcode::isMoveOpcode(op)) {
        auto move = net::parseMove(p.payload);
        if (!move) return fail("move", move.error());
        m_objects.applyMove(move->guid, move->movement, t);
    } else if (op == SMSG_MONSTER_MOVE || op == SMSG_MONSTER_MOVE_TRANSPORT) {
        auto move = net::parseMonsterMove(p.payload, op == SMSG_MONSTER_MOVE_TRANSPORT);
        if (!move) return fail("monster move", move.error());
        m_objects.applyMonsterMove(*move, t);
    } else if (op == SMSG_DESTROY_OBJECT) {
        auto destroyed = net::parseDestroyObject(p.payload);
        if (!destroyed) return fail("destroy object", destroyed.error());
        m_objects.destroy(destroyed->guid);
    } else if (op == SMSG_TIME_SYNC_REQ) {
        core::ByteReader r(p.payload);
        core::ByteWriter w;
        w.put(r.getOr<std::uint32_t>(0)).put(t); // counter, client ticks
        send(CMSG_TIME_SYNC_RESP, w.data());
    } else if (op == MSG_MOVE_TELEPORT_ACK) {
        auto forced = net::parseForcedMove(op, p.payload);
        if (!forced || !forced->movement) return fail("teleport", forced ? "no movement" : forced.error());
        m_teleport = Teleport{m_mapId, forced->movement->position, forced->movement->orientation, false};
        send(MSG_MOVE_TELEPORT_ACK, net::buildTeleportAck(forced->guid, forced->counter, t));
    } else if (op == SMSG_LOGOUT_RESPONSE) {
        core::ByteReader r(p.payload);
        const auto reason = r.getOr<std::uint32_t>(0);
        const auto instant = r.getOr<std::uint8_t>(0);
        log::debug("session: logout response {} (instant {})", reason, instant);
    } else if (op == SMSG_LOGOUT_COMPLETE) {
        m_loggedOut = true;
    } else if (op == SMSG_TRANSFER_PENDING) {
        log::info("session: map transfer pending");
    } else if (op == SMSG_NEW_WORLD) {
        core::ByteReader r(p.payload);
        Teleport tp;
        tp.mapId = r.getOr<std::uint32_t>(0);
        tp.position = {r.getOr<float>(0), r.getOr<float>(0), r.getOr<float>(0)};
        tp.orientation = r.getOr<float>(0);
        tp.newMap = true;
        if (!r.ok()) return fail("new world", "truncated");
        m_mapId = tp.mapId;
        m_teleport = tp;
        m_objects.clear(); // the server sends everything again after the worldport ack
    } else if (const auto ack = speedAckOpcode(op)) {
        auto forced = net::parseForcedMove(op, p.payload);
        if (!forced || !forced->speed) return fail("speed change", forced ? "no speed" : forced.error());
        // A forced speed change for us: apply it, then acknowledge.
        if (auto field = speedChange(op)) m_moverSpeeds.*(*field) = *forced->speed;
        send(ack, net::buildSpeedChangeAck(forced->guid, forced->counter, MovementSender::movementInfo(m_moverState, t),
                                           *forced->speed));
    } else if (op == SMSG_FORCE_MOVE_ROOT || op == SMSG_FORCE_MOVE_UNROOT) {
        auto forced = net::parseForcedMove(op, p.payload);
        if (!forced) return fail("root", forced.error());
        m_rooted = op == SMSG_FORCE_MOVE_ROOT;
        auto info = MovementSender::movementInfo(m_moverState, t);
        if (m_rooted) info.flags = (info.flags & ~(net::movement_flag::MoveMask)) | net::movement_flag::Root;
        core::ByteWriter w;
        net::writePackedGuid(w, forced->guid);
        w.put(forced->counter);
        net::writeMovementInfo(w, info);
        send(m_rooted ? CMSG_FORCE_MOVE_ROOT_ACK : CMSG_FORCE_MOVE_UNROOT_ACK, w.data());
    } else if (auto field = speedChange(op)) {
        // Another unit's speed: MSG_MOVE_SET_*_SPEED (guid, MovementInfo, speed) or
        // SMSG_SPLINE_SET_*_SPEED (guid, speed).
        core::ByteReader r(p.payload);
        const auto guid = net::readPackedGuid(r);
        if (op < SMSG_SPLINE_SET_RUN_SPEED) (void)net::readMovementInfo(r);
        const auto speed = r.getOr<float>(0);
        if (!r.ok()) return fail("speed", "truncated");
        if (auto* o = m_objects.find(guid)) o->setSpeed(*field, speed);
    }
}

bool Session::logout(std::chrono::milliseconds wait) {
    if (m_disconnected) return false;
    send(opcode::CMSG_LOGOUT_REQUEST);
    const auto deadline = std::chrono::steady_clock::now() + wait;
    while (!m_loggedOut && !m_disconnected && std::chrono::steady_clock::now() < deadline) {
        update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    log::info("session: {}", m_loggedOut ? "logged out" : "logout not instant here; closing anyway");
    return m_loggedOut;
}

std::optional<Teleport> Session::takeTeleport() { return std::exchange(m_teleport, std::nullopt); }

void Session::finishWorldPort() { send(opcode::MSG_MOVE_WORLDPORT_ACK); }

void Session::updateMover(const MoverState& state) {
    m_moverState = state;
    m_movePackets.clear();
    m_mover.update(state, now(), m_movePackets);
    for (const auto& packet : m_movePackets) {
        send(packet.opcode, net::buildMovePacket(playerGuid(), packet.movement));
        ++m_stats.moveSent;
    }
}

void Session::resetMover(const MoverState& state) {
    m_moverState = state;
    m_mover.reset(state, now());
}

} // namespace ow::client
