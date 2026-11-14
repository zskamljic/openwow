// WorldSession against an in-process fake server that implements the server side of the
// handshake and header encryption independently (key seeds as documented in
// docs/protocol/world.md), over a real localhost TCP connection.

#include "ow/core/bytes.hpp"
#include "ow/net/crypto.hpp"
#include "ow/net/world_session.hpp"

#include <doctest/doctest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstring>
#include <future>
#include <span>

using namespace ow::net;

namespace {

struct Fd {
    explicit Fd(int descriptor) : fd(descriptor) {}
    int fd = -1;
    ~Fd() {
        if (fd >= 0) {
            ::close(fd);
        }
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&&) = delete;
    Fd& operator=(Fd&&) = delete;
};

bool readAll(int fd, void* data, std::size_t n) {
    const std::span bytes(static_cast<std::uint8_t*>(data), n);
    std::size_t got = 0;
    while (got != n) {
        const auto r = ::recv(fd, bytes.subspan(got).data(), n - got, 0);
        if (r <= 0) {
            return false;
        }
        got += static_cast<std::size_t>(r);
    }
    return true;
}

void writeAll(int fd, std::span<const std::uint8_t> data) {
    while (!data.empty()) {
        const auto r = ::send(fd, data.data(), data.size(), MSG_NOSIGNAL);
        if (r <= 0) {
            return;
        }
        data = data.subspan(static_cast<std::size_t>(r));
    }
}

// Server → client packet; header encrypted when `crypt` is given.
void serverSend(int fd, Rc4* crypt, std::uint16_t opcode, std::span<const std::uint8_t> body) {
    const std::size_t size = body.size() + 2;
    std::vector<std::uint8_t> header;
    if (size > 0x7FFF) {
        header.push_back(static_cast<std::uint8_t>(0x80 | (size >> 16)));
    }
    header.push_back(static_cast<std::uint8_t>(size >> 8));
    header.push_back(static_cast<std::uint8_t>(size));
    header.push_back(static_cast<std::uint8_t>(opcode));
    header.push_back(static_cast<std::uint8_t>(opcode >> 8));
    if (crypt != nullptr) {
        crypt->apply(header);
    }
    writeAll(fd, header);
    writeAll(fd, body);
}

struct ClientPacket {
    std::uint32_t opcode = 0;
    std::vector<std::uint8_t> body;
};

std::optional<ClientPacket> serverRecv(int fd, Rc4* crypt) {
    std::array<std::uint8_t, 6> h{};
    if (!readAll(fd, h.data(), h.size())) {
        return std::nullopt;
    }
    if (crypt != nullptr) {
        crypt->apply(h);
    }
    const std::size_t size = (static_cast<std::size_t>(h[0]) << 8) | h[1];
    ClientPacket p;
    std::memcpy(&p.opcode, &h[2], 4);
    p.body.resize(size - 4);
    if (!p.body.empty() && !readAll(fd, p.body.data(), p.body.size())) {
        return std::nullopt;
    }
    return p;
}

constexpr std::array<std::uint8_t, 16> kS2C = {
    0xCC, 0x98, 0xAE, 0x04, 0xE8, 0x97, 0xEA, 0xCA, 0x12, 0xDD, 0xC0, 0x93, 0x42, 0x91, 0x53, 0x57,
};
constexpr std::array<std::uint8_t, 16> kC2S = {
    0xC2, 0xB3, 0x72, 0x3C, 0xC6, 0xAE, 0xD9, 0xB5, 0x34, 0x3C, 0x53, 0xEE, 0x2F, 0x43, 0x67, 0xCE,
};

} // namespace

TEST_CASE("world session: handshake, header crypt, large packets, timeouts") {
    Fd listener{::socket(AF_INET, SOCK_STREAM, 0)};
    REQUIRE(listener.fd >= 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast) the sockets API takes a sockaddr*
    REQUIRE(::bind(listener.fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);
    REQUIRE(::listen(listener.fd, 1) == 0);
    socklen_t len = sizeof addr;
    ::getsockname(listener.fd, reinterpret_cast<sockaddr*>(&addr), &len);
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
    const auto port = ntohs(addr.sin_port);

    SessionKey key{};
    for (std::size_t i = 0; i < key.size(); ++i) {
        key[i] = static_cast<std::uint8_t>(i * 13 + 5);
    }
    const std::string account = "TESTER";
    std::vector<std::uint8_t> bigPayload(40000);
    for (std::size_t i = 0; i < bigPayload.size(); ++i) {
        bigPayload[i] = static_cast<std::uint8_t>(i * 7);
    }

    std::promise<void> clientReady; // client has finished its timeout probe
    auto clientReadyFuture = clientReady.get_future();
    auto server = std::async(std::launch::async, [&] -> std::string {
        Fd const conn{::accept(listener.fd, nullptr, nullptr)};
        if (conn.fd < 0) {
            return "accept failed";
        }
        const std::array<std::uint8_t, 4> serverSeed = {0xDE, 0xAD, 0xBE, 0xEF};
        ow::core::ByteWriter challenge;
        challenge.put(std::uint32_t{1}).bytes(serverSeed).bytes(std::array<std::uint8_t, 32>{});
        serverSend(conn.fd, nullptr, 0x1EC, challenge.data());

        auto session = serverRecv(conn.fd, nullptr);
        if (!session || session->opcode != 0x1ED) {
            return "no CMSG_AUTH_SESSION";
        }
        ow::core::ByteReader r(session->body);
        r.skip(8); // build, login server id
        const auto name = r.cstring();
        r.skip(4); // login server type
        auto clientSeed = r.bytes(4);
        r.skip(4 + 4 + 4 + 8); // region, battlegroup, realm, DoS response
        auto digest = r.bytes(20);
        if (!name || *name != account || !clientSeed || !digest) {
            return "malformed CMSG_AUTH_SESSION";
        }
        const std::array<std::uint8_t, 4> zero{};
        const auto expected = sha1({
            ow::core::asBytes(account),
            zero,
            *clientSeed,
            serverSeed,
            key,
        });
        if (!expected) {
            return "digest: " + expected.error();
        }
        if (!std::equal(expected->begin(), expected->end(), digest->begin())) {
            return "digest mismatch";
        }

        auto s2cKey = hmacSha1(kS2C, key);
        auto c2sKey = hmacSha1(kC2S, key);
        if (!s2cKey || !c2sKey) {
            return "hmac: " + s2cKey.error();
        }
        Rc4 encrypt(*s2cKey);
        Rc4 decrypt(*c2sKey);
        encrypt.discard(1024);
        decrypt.discard(1024);
        std::vector<std::uint8_t> authOk(11, 0);
        authOk[0] = 0x0C;
        serverSend(conn.fd, &encrypt, 0x1EE, authOk);

        clientReadyFuture.wait(); // let the client observe a clean timeout first
        auto charEnum = serverRecv(conn.fd, &decrypt);
        if (!charEnum || charEnum->opcode != 0x037 || !charEnum->body.empty()) {
            return "bad encrypted CMSG_CHAR_ENUM";
        }
        serverSend(conn.fd, &encrypt, 0x1F6, bigPayload);                   // large (5-byte) header
        serverSend(conn.fd, &encrypt, 0x03B, std::vector<std::uint8_t>{0}); // small after large
        return {};
    });

    WorldSession::Options options;
    options.timeout = std::chrono::milliseconds(300);
    auto world = WorldSession::connect("127.0.0.1:" + std::to_string(port), account, key, options);
    REQUIRE_MESSAGE(world.has_value(), (world ? "" : world.error()));

    // Nothing pending: a clean timeout must not break the session.
    auto idle = world->receive();
    CHECK_FALSE(idle.has_value());
    CHECK(idle.error() == kReceiveTimedOut);
    CHECK_FALSE(world->broken());

    // Oversized payloads are rejected without touching the stream.
    std::vector<std::uint8_t> tooBig(kMaxClientPayload + 1);
    CHECK_FALSE(world->send(0x123, tooBig).has_value());
    CHECK_FALSE(world->broken());

    clientReady.set_value();
    REQUIRE(world->send(opcode::CMSG_CHAR_ENUM).has_value());
    auto big = world->receive();
    REQUIRE_MESSAGE(big.has_value(), (big ? "" : big.error()));
    CHECK(big->opcode == 0x1F6);
    CHECK(big->payload == bigPayload);
    auto small = world->receive();
    REQUIRE(small.has_value());
    CHECK(small->opcode == 0x03B);
    CHECK(small->payload.size() == 1);

    CHECK(server.get().empty());
}
