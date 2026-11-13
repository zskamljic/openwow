#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::net {

// Error text returned by the recv functions when the receive timeout expires.
inline constexpr std::string_view kReceiveTimedOut = "receive timed out";

// Blocking TCP stream with a receive timeout. Owns its socket (closed on destruction).
class TcpStream {
public:
    static std::expected<TcpStream, std::string> connect(const std::string& host, std::uint16_t port,
                                                         std::chrono::milliseconds timeout = std::chrono::seconds(10));

    TcpStream(TcpStream&& other) noexcept;
    TcpStream& operator=(TcpStream&& other) noexcept;
    TcpStream(const TcpStream&) = delete;
    TcpStream& operator=(const TcpStream&) = delete;
    ~TcpStream();

    std::expected<void, std::string> sendAll(std::span<const std::uint8_t> data) const;
    // Reads exactly `n` bytes, or fails on timeout/disconnect.
    std::expected<std::vector<std::uint8_t>, std::string> recvExact(std::size_t n) const;
    // Reads at least one byte (up to `max`), or fails on timeout/disconnect.
    std::expected<std::vector<std::uint8_t>, std::string> recvSome(std::size_t max) const;

    [[nodiscard]] bool isOpen() const { return m_fd >= 0; }
    void close();
    // Shuts both directions down without closing the descriptor, which wakes a thread blocked
    // in recv on this stream (it then fails with "connection closed by peer").
    void shutdown() const;

private:
    explicit TcpStream(int fd) : m_fd(fd) {}
    int m_fd = -1;
};

} // namespace ow::net
