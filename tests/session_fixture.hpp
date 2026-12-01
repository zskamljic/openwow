#pragma once

// A client::Session in the world without a server: FakeTransport stands in for the encrypted world
// session (it records what Session sends and hands it the packets a test pushes), and SessionFixture
// logs in through the real steps (CMSG_CHAR_ENUM, CMSG_PLAYER_LOGIN, SMSG_LOGIN_VERIFY_WORLD) and
// creates our own player, so a test only has to deliver() the packet it is about. Session's network
// thread runs as in the client; deliver() pumps update() until the packet has been handled.
//
// Usage:
//     SessionFixture f;                                  // in the world as Owtwo, 100 health
//     f.deliver(opcode::SMSG_ATTACKSTART, payload);      // handled by Session::update()
//     CHECK(f.session().attacking());
//     CHECK(f.sent(opcode::CMSG_ATTACKSWING).size() == 1);

#include "ow/client/session.hpp"
#include "ow/client/transport.hpp"
#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/tcp.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace ow::test {

class FakeTransport final : public client::Transport {
public:
    struct Sent {
        std::uint32_t opcode = 0;
        std::vector<std::uint8_t> payload;
    };

    void push(std::uint32_t opcode, std::vector<std::uint8_t> payload) {
        {
            std::scoped_lock const lock(m_mutex);
            m_incoming.push_back({.opcode = opcode, .payload = std::move(payload)});
        }
        m_ready.notify_one();
    }
    std::vector<Sent> sent() const {
        std::scoped_lock const lock(m_mutex);
        return m_sent;
    }
    void clearSent() {
        std::scoped_lock const lock(m_mutex);
        m_sent.clear();
    }

    std::expected<void, std::string> send(std::uint32_t opcode, std::span<const std::uint8_t> payload) override {
        std::scoped_lock const lock(m_mutex);
        m_sent.push_back({.opcode = opcode, .payload = {payload.begin(), payload.end()}});
        return {};
    }
    std::expected<net::WorldPacket, std::string> receive() override {
        std::unique_lock lock(m_mutex);
        // Short, so Session's thread notices a shutdown quickly; a timeout is harmless to it.
        if (!m_ready.wait_for(lock, std::chrono::milliseconds(5), [&] { return m_closed || !m_incoming.empty(); })) {
            return std::unexpected(std::string(net::kReceiveTimedOut));
        }
        if (m_closed) {
            return std::unexpected(std::string("closed"));
        }
        auto p = std::move(m_incoming.front());
        m_incoming.pop_front();
        return p;
    }
    bool broken() const override { return false; }
    void shutdown() override {
        {
            std::scoped_lock const lock(m_mutex);
            m_closed = true;
        }
        m_ready.notify_all();
    }

private:
    mutable std::mutex m_mutex;
    std::condition_variable m_ready;
    std::deque<net::WorldPacket> m_incoming;
    std::vector<Sent> m_sent;
    bool m_closed = false;
};

// Update fields to write: field id -> value.
using Fields = std::map<std::uint16_t, std::uint32_t>;

// The values part of an update block: the mask blocks, then the set fields in order.
inline void writeValues(core::ByteWriter& w, const Fields& fields) {
    const std::size_t blocks = fields.empty() ? 0 : fields.rbegin()->first / 32 + 1;
    std::vector<std::uint32_t> mask(blocks);
    for (const auto& [field, value] : fields) {
        mask[field / 32] |= 1u << (field % 32);
    }
    w.put(static_cast<std::uint8_t>(blocks));
    for (const auto m : mask) {
        w.put(m);
    }
    for (const auto& [field, value] : fields) {
        w.put(value);
    }
}

class SessionFixture {
public:
    static constexpr std::uint64_t kSelf = 0x3EB;
    static constexpr std::uint32_t kMap = 0;
    static constexpr float kX = -8950.0f, kY = -132.5f, kZ = 83.5f;

    explicit SessionFixture(const Fields& self = {
                                {net::uf::UNIT_FIELD_HEALTH, 100},
                                {net::uf::UNIT_FIELD_MAXHEALTH, 100},
                            }) {
        auto transport = std::make_unique<FakeTransport>();
        m_transport = transport.get(); // owned by the session, which outlives every use here
        m_session = client::Session::overTransport(std::move(transport), std::chrono::seconds(2), [clock = m_clock] {
            return std::chrono::steady_clock::time_point{
                std::chrono::steady_clock::duration{clock->load(std::memory_order_relaxed)}};
        });
        m_transport->push(net::opcode::SMSG_CHAR_ENUM, charEnum());
        core::ByteWriter verify;
        verify.put(kMap).put(kX).put(kY).put(kZ).put(0.0f);
        m_transport->push(net::opcode::SMSG_LOGIN_VERIFY_WORLD, std::move(verify).data());
        const auto entered = m_session->enterWorld("Owtwo");
        REQUIRE_MESSAGE(entered, (entered ? std::string() : entered.error()));
        create(kSelf, net::ObjectTypeId::Player, self, net::update_flag::Self);
    }

    client::Session& session() { return *m_session; }
    FakeTransport& transport() { return *m_transport; }
    // Advances Session's clock so time-driven work in update() runs deterministically without sleeping.
    void advance(std::chrono::steady_clock::duration delta) {
        m_clock->fetch_add(delta.count(), std::memory_order_relaxed);
    }

    // Hands Session one packet and runs update() until it has been handled.
    void deliver(std::uint32_t opcode, std::vector<std::uint8_t> payload) {
        const auto before = m_session->stats().received;
        m_transport->push(opcode, std::move(payload));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (m_session->stats().received == before && std::chrono::steady_clock::now() < deadline) {
            m_session->update();
        }
        REQUIRE_MESSAGE(m_session->stats().received > before, "the session never handled opcode " << opcode);
    }

    // SMSG_UPDATE_OBJECT creating a living object (a player or a unit) at the fixture's position.
    void create(std::uint64_t guid, net::ObjectTypeId type, const Fields& fields, std::uint16_t extraFlags = 0,
                std::uint32_t movementFlags = 0, std::uint16_t flags2 = 0) {
        core::ByteWriter w;
        w.put(std::uint32_t{1});
        w.put(static_cast<std::uint8_t>(net::UpdateType::CreateObject2));
        net::writePackedGuid(w, guid);
        w.put(static_cast<std::uint8_t>(type));
        w.put(static_cast<std::uint16_t>(net::update_flag::Living | extraFlags));
        w.put(movementFlags).put(flags2).put(std::uint32_t{1}); // movement flags, flags2, time
        w.put(kX).put(kY).put(kZ).put(0.0f);                    // position, orientation
        w.put(std::uint32_t{0});                                // fall time
        for (int i = 0; i < 9; ++i) {
            w.put(7.0f); // speeds
        }
        Fields all = fields;
        all.emplace(net::uf::OBJECT_FIELD_GUID, static_cast<std::uint32_t>(guid));
        all.emplace(net::uf::OBJECT_FIELD_GUID + 1, static_cast<std::uint32_t>(guid >> 32));
        writeValues(w, all);
        deliver(net::opcode::SMSG_UPDATE_OBJECT, std::move(w).data());
    }

    // SMSG_UPDATE_OBJECT creating an object without movement (an item or a bag).
    void createStill(std::uint64_t guid, net::ObjectTypeId type, const Fields& fields) {
        core::ByteWriter w;
        w.put(std::uint32_t{1});
        w.put(static_cast<std::uint8_t>(net::UpdateType::CreateObject));
        net::writePackedGuid(w, guid);
        w.put(static_cast<std::uint8_t>(type));
        w.put(std::uint16_t{0}); // no update flags: nothing says where it is
        Fields all = fields;
        all.emplace(net::uf::OBJECT_FIELD_GUID, static_cast<std::uint32_t>(guid));
        all.emplace(net::uf::OBJECT_FIELD_GUID + 1, static_cast<std::uint32_t>(guid >> 32));
        writeValues(w, all);
        deliver(net::opcode::SMSG_UPDATE_OBJECT, std::move(w).data());
    }

    // SMSG_UPDATE_OBJECT changing some fields of an object we have.
    void setValues(std::uint64_t guid, const Fields& fields) {
        core::ByteWriter w;
        w.put(std::uint32_t{1});
        w.put(static_cast<std::uint8_t>(net::UpdateType::Values));
        net::writePackedGuid(w, guid);
        writeValues(w, fields);
        deliver(net::opcode::SMSG_UPDATE_OBJECT, std::move(w).data());
    }

    // The payloads Session sent with `opcode` since the fixture logged in (or clearSent()).
    [[nodiscard]] std::vector<std::vector<std::uint8_t>> sent(std::uint32_t opcode) const {
        std::vector<std::vector<std::uint8_t>> out;
        for (const auto& s : m_transport->sent()) {
            if (s.opcode == opcode) {
                out.push_back(s.payload);
            }
        }
        return out;
    }

private:
    // SMSG_CHAR_ENUM with our one character, as parseCharEnum reads it.
    static std::vector<std::uint8_t> charEnum() {
        core::ByteWriter w;
        w.put(std::uint8_t{1});
        w.put(kSelf).cstring("Owtwo");
        w.put(std::uint8_t{1}).put(std::uint8_t{1}).put(std::uint8_t{0}); // human warrior, male
        for (int i = 0; i < 5; ++i) {
            w.put(std::uint8_t{0}); // skin, face, hair, colour, facial
        }
        w.put(std::uint8_t{3});                                              // level
        w.put(std::uint32_t{12}).put(kMap).put(kX).put(kY).put(kZ);          // zone, map, position
        w.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0}); // guild, flags, customise
        w.put(std::uint8_t{0});                                              // first login
        w.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0}); // pet
        for (int i = 0; i < 23; ++i) {
            w.put(std::uint32_t{0}).put(std::uint8_t{0}).put(std::uint32_t{0});
        }
        return std::move(w).data();
    }

    using ClockTicks = std::atomic<std::chrono::steady_clock::duration::rep>;

    FakeTransport* m_transport = nullptr;
    std::shared_ptr<ClockTicks> m_clock = std::make_shared<ClockTicks>(0);
    std::unique_ptr<client::Session> m_session;
};

} // namespace ow::test
