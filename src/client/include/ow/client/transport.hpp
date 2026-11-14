#pragma once

// What a Session talks to the world server through. In the client it is the encrypted TCP session
// (net::WorldSession, worldTransport()); tests give Session a fake one that records what it sends and
// hands it packets (tests/session_fixture.hpp). The threads are Session's: receive() runs on the
// network thread, beside send() and the rest on the main thread, as net::WorldSession allows.

#include "ow/net/world_session.hpp"

#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>

namespace ow::client {

class Transport {
public:
    Transport() = default;
    virtual ~Transport() = default;
    Transport(const Transport&) = delete;
    Transport& operator=(const Transport&) = delete;
    Transport(Transport&&) = delete;
    Transport& operator=(Transport&&) = delete;
    virtual std::expected<void, std::string> send(std::uint32_t opcode, std::span<const std::uint8_t> payload) = 0;
    // One packet, or net::kReceiveTimedOut when none came within the transport's timeout (harmless:
    // the caller asks again), or another error once the connection is gone.
    virtual std::expected<net::WorldPacket, std::string> receive() = 0;
    // A failed receive left the stream unusable (net::WorldSession::broken).
    [[nodiscard]] virtual bool broken() const = 0;
    // Wakes a receive() blocked on another thread and makes it fail; the transport is unusable after.
    virtual void shutdown() = 0;
};

// The real one: the encrypted world session.
std::unique_ptr<Transport> worldTransport(net::WorldSession session);

} // namespace ow::client
