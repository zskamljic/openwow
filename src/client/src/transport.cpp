#include "ow/client/transport.hpp"

namespace ow::client {
namespace {

class WorldTransport final : public Transport {
public:
    explicit WorldTransport(net::WorldSession session) : m_session(std::move(session)) {}
    std::expected<void, std::string> send(std::uint32_t opcode, std::span<const std::uint8_t> payload) override {
        return m_session.send(opcode, payload);
    }
    std::expected<net::WorldPacket, std::string> receive() override { return m_session.receive(); }
    [[nodiscard]] bool broken() const override { return m_session.broken(); }
    void shutdown() override { m_session.shutdown(); }

private:
    net::WorldSession m_session;
};

} // namespace

std::unique_ptr<Transport> worldTransport(net::WorldSession session) {
    return std::make_unique<WorldTransport>(std::move(session));
}

} // namespace ow::client
