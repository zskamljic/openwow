#pragma once

// A logged-in game session: logon, realm, character, enter world, then the in-world packet
// traffic. Received packets are read on a network thread (as the original's WowConnection does)
// and handled on the main thread in update(), which keeps the object manager current and
// answers what the server expects answered (time sync, pings, movement acks).
// Protocol notes: docs/protocol/world.md, docs/protocol/movement.md.

#include "ow/client/movement_sender.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/net/world_session.hpp"
#include "ow/object/object_manager.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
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

// The server moved us: within the map (MSG_MOVE_TELEPORT_ACK, already acknowledged) or to another
// map (SMSG_NEW_WORLD; call Session::finishWorldPort once the new map is loaded).
struct Teleport {
    std::uint32_t mapId = 0;
    net::Vec3 position;
    float orientation = 0;
    bool newMap = false;
};

class Session {
public:
    // Blocks until we are in the world (SMSG_LOGIN_VERIFY_WORLD) or something fails.
    static std::expected<std::unique_ptr<Session>, std::string> login(const LoginOptions& options);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    const net::CharacterInfo& character() const { return m_character; }
    std::uint64_t playerGuid() const { return m_character.guid; }
    std::uint32_t mapId() const { return m_mapId; }
    // Where SMSG_LOGIN_VERIFY_WORLD put us.
    const net::Vec3& loginPosition() const { return m_loginPosition; }
    float loginOrientation() const { return m_loginOrientation; }

    // The client clock (ms) used in movement packets and the time sync.
    std::uint32_t now() const;

    // Main thread, once per frame: handles everything received since the last call. False once
    // the connection is gone (see disconnectReason()).
    bool update();
    const std::string& disconnectReason() const { return m_disconnectReason; }

    // Asks the server to log the character out (CMSG_LOGOUT_REQUEST, as the original does on quit)
    // and waits up to `wait` for SMSG_LOGOUT_COMPLETE. Outside rest areas the server answers with a
    // 20 s countdown; we don't wait for that, and AzerothCore then keeps the character in the world
    // for a while after the connection closes (docs/re/server-quirks.md). True if it completed.
    bool logout(std::chrono::milliseconds wait = std::chrono::milliseconds(1500));

    // A teleport or map change waiting to be applied by the app.
    std::optional<Teleport> takeTeleport();
    // Sends MSG_MOVE_WORLDPORT_ACK after a Teleport with newMap has been loaded.
    void finishWorldPort();

    // Our own movement: call every frame with the player's state; sends the MSG_MOVE_* stream.
    void updateMover(const MoverState& state);
    // Resynchronise the movement stream after the app moved the player for a teleport.
    void resetMover(const MoverState& state);
    // Imposed by the server on our mover (SMSG_FORCE_*_SPEED_CHANGE, root/unroot).
    const std::array<float, 9>& moverSpeeds() const { return m_moverSpeeds; }
    bool moverRooted() const { return m_rooted; }

    object::ObjectManager& objects() { return m_objects; }
    const object::ObjectManager& objects() const { return m_objects; }

    struct Stats {
        std::size_t received = 0, sent = 0, moveSent = 0, parseErrors = 0;
    };
    const Stats& stats() const { return m_stats; }

private:
    Session() = default;
    void startReceiving();
    void receiveLoop();
    void handle(const net::WorldPacket& packet);
    void send(std::uint32_t opcode, std::span<const std::uint8_t> payload = {});

    std::optional<net::WorldSession> m_world;
    net::CharacterInfo m_character;
    std::uint32_t m_mapId = 0;
    net::Vec3 m_loginPosition;
    float m_loginOrientation = 0;
    std::chrono::steady_clock::time_point m_epoch = std::chrono::steady_clock::now();

    object::ObjectManager m_objects;
    MovementSender m_mover;
    MoverState m_moverState;
    std::vector<MovementSender::Packet> m_movePackets; // reused every frame
    std::array<float, 9> m_moverSpeeds{2.5f, 7.0f, 4.5f, 4.722222f, 2.5f, 7.0f, 4.5f, 3.141594f, 3.141594f};
    bool m_rooted = false;
    std::optional<Teleport> m_teleport;
    std::uint32_t m_lastPing = 0, m_pingSerial = 0;

    // Network thread -> main thread.
    std::mutex m_inboxMutex;
    std::vector<net::WorldPacket> m_inbox, m_draining;
    std::string m_threadError; // guarded by m_inboxMutex
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_disconnected{false};
    bool m_loggedOut = false;
    std::string m_disconnectReason;
    std::thread m_thread; // last: joined in the destructor before anything above goes away

    Stats m_stats;
};

} // namespace ow::client
