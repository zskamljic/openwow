#include "ow/net/tcp.hpp"

#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <format>
#include <memory>
#include <span>
#include <system_error>
#include <utility>

namespace ow::net {
namespace {

struct AddrInfoFree {
    void operator()(addrinfo* a) const { freeaddrinfo(a); }
};

std::string errnoText(const char* what) {
    return std::format("{}: {}", what, std::error_code{errno, std::generic_category()}.message());
}

} // namespace

std::expected<TcpStream, std::string> TcpStream::connect(const std::string& host, std::uint16_t port,
                                                         std::chrono::milliseconds timeout) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* raw = nullptr;
    const auto portText = std::to_string(port);
    if (int const rc = getaddrinfo(host.c_str(), portText.c_str(), &hints, &raw); rc != 0) {
        return std::unexpected(std::format("resolve {}: {}", host, gai_strerror(rc)));
    }
    std::unique_ptr<addrinfo, AddrInfoFree> const list(raw);

    std::string lastError = "no addresses";
    for (const auto* ai = list.get(); ai != nullptr; ai = ai->ai_next) {
        TcpStream stream(::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol));
        if (!stream.isOpen()) {
            lastError = errnoText("socket");
            continue;
        }
        timeval tv{};
        tv.tv_sec = static_cast<time_t>(timeout.count() / 1000);
        tv.tv_usec = static_cast<suseconds_t>((timeout.count() % 1000) * 1000);
        setsockopt(stream.m_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(stream.m_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        int one = 1;
        setsockopt(stream.m_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        if (::connect(stream.m_fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            return stream;
        }
        // A blocking connect that runs into SO_SNDTIMEO fails with EINPROGRESS ("Operation now in
        // progress"), which reads like anything but a timeout.
        if (errno == EINPROGRESS) {
            lastError = std::format("connect {}:{}: no answer within {} ms", host, port, timeout.count());
        } else {
            lastError = errnoText(std::format("connect {}:{}", host, port).c_str());
        }
    }
    return std::unexpected(lastError);
}

TcpStream::TcpStream(TcpStream&& other) noexcept : m_fd(std::exchange(other.m_fd, -1)) {}

TcpStream& TcpStream::operator=(TcpStream&& other) noexcept {
    if (this != &other) {
        close();
        m_fd = std::exchange(other.m_fd, -1);
    }
    return *this;
}

TcpStream::~TcpStream() { close(); }

void TcpStream::close() {
    if (m_fd >= 0) {
        ::close(std::exchange(m_fd, -1));
    }
}

void TcpStream::shutdown() const {
    if (m_fd >= 0) {
        ::shutdown(m_fd, SHUT_RDWR);
    }
}

std::expected<void, std::string> TcpStream::sendAll(std::span<const std::uint8_t> data) const {
    while (!data.empty()) {
        const auto n = ::send(m_fd, data.data(), data.size(), MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return std::unexpected(errnoText("send"));
        }
        data = data.subspan(static_cast<std::size_t>(n));
    }
    return {};
}

std::expected<std::vector<std::uint8_t>, std::string> TcpStream::recvExact(std::size_t n) const {
    std::vector<std::uint8_t> out(n);
    std::size_t got = 0;
    while (got < n) {
        const auto r = ::recv(m_fd, std::span{out}.subspan(got).data(), n - got, 0);
        if (r == 0) {
            return std::unexpected("connection closed by peer");
        }
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return std::unexpected(std::string(kReceiveTimedOut));
            }
            return std::unexpected(errnoText("recv"));
        }
        got += static_cast<std::size_t>(r);
    }
    return out;
}

std::expected<std::vector<std::uint8_t>, std::string> TcpStream::recvSome(std::size_t max) const {
    std::vector<std::uint8_t> out(max);
    for (;;) {
        const auto r = ::recv(m_fd, out.data(), max, 0);
        if (r == 0) {
            return std::unexpected("connection closed by peer");
        }
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return std::unexpected(std::string(kReceiveTimedOut));
            }
            return std::unexpected(errnoText("recv"));
        }
        out.resize(static_cast<std::size_t>(r));
        return out;
    }
}

} // namespace ow::net
