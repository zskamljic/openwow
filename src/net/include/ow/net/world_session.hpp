#pragma once

// World-server connection: framing, header encryption and the authentication
// handshake. Protocol notes: docs/protocol/world.md.

#include "ow/net/capture.hpp"
#include "ow/net/crypto.hpp"
#include "ow/net/srp6.hpp"
#include "ow/net/tcp.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace ow::net {

struct WorldPacket {
    std::uint32_t opcode = 0;
    std::vector<std::uint8_t> payload;
};

// Opcodes the session layer itself needs (values from the 3.3.5a protocol).
namespace opcode {
inline constexpr std::uint32_t CMSG_CHAR_ENUM = 0x037;
inline constexpr std::uint32_t SMSG_CHAR_ENUM = 0x03B;
inline constexpr std::uint32_t CMSG_PLAYER_LOGIN = 0x03D;
inline constexpr std::uint32_t SMSG_UPDATE_OBJECT = 0x0A9;
inline constexpr std::uint32_t SMSG_COMPRESSED_UPDATE_OBJECT = 0x1F6;
inline constexpr std::uint32_t CMSG_PING = 0x1DC;
inline constexpr std::uint32_t SMSG_PONG = 0x1DD;
inline constexpr std::uint32_t SMSG_AUTH_CHALLENGE = 0x1EC;
inline constexpr std::uint32_t CMSG_AUTH_SESSION = 0x1ED;
inline constexpr std::uint32_t SMSG_AUTH_RESPONSE = 0x1EE;
inline constexpr std::uint32_t SMSG_LOGIN_VERIFY_WORLD = 0x236;
inline constexpr std::uint32_t SMSG_WARDEN_DATA = 0x2E6;
inline constexpr std::uint32_t SMSG_ADDON_INFO = 0x2EF;
inline constexpr std::uint32_t SMSG_TIME_SYNC_REQ = 0x390;
inline constexpr std::uint32_t CMSG_TIME_SYNC_RESP = 0x391;
} // namespace opcode

// SMSG_AUTH_RESPONSE result codes used here.
inline constexpr std::uint8_t kAuthOk = 0x0C;
inline constexpr std::uint8_t kAuthWaitQueue = 0x1B;

// Encrypts the 6-byte client header and decrypts the 4/5-byte server header
// (RC4-drop1024 keyed with HMAC-SHA1 of the session key).
class HeaderCrypt {
public:
    // Deriving the RC4 keys can fail, so this returns a result rather than throwing.
    [[nodiscard]] static std::expected<HeaderCrypt, std::string> create(const SessionKey& key);
    void encryptClientHeader(std::span<std::uint8_t> header) { m_encrypt.apply(header); }
    void decryptServerHeader(std::span<std::uint8_t> header) { m_decrypt.apply(header); }

private:
    HeaderCrypt(const Sha1Digest& c2s, const Sha1Digest& s2c);
    Rc4 m_encrypt;
    Rc4 m_decrypt;
};

// The addon list sent in CMSG_AUTH_SESSION. Defaults to the 23 Blizzard addons the
// original client reports with no user addons installed.
struct AddonInfo {
    std::string name;
    bool enabled = true;
    std::uint32_t keyCrc = 0x4C1C776D; // CRC of Blizzard's addon signing key
    std::uint32_t urlCrc = 0;
};
std::vector<AddonInfo> defaultAddons();
std::expected<std::vector<std::uint8_t>, std::string> encodeAddonInfo(const std::vector<AddonInfo>& addons);

// Largest payload a client packet can carry (u16 size field counts the 4-byte opcode).
inline constexpr std::size_t kMaxClientPayload = 0xFFFF - 4;

// Thread safety: send() and receive() may run concurrently on two threads (one sending, one
// receiving), as the client does with its network thread. The header cipher has independent
// encrypt/decrypt streams, so they share nothing but the capture and the broken flag, which are
// synchronised. Everything else, including concurrent calls to the same function, is not safe.
class WorldSession {
public:
    struct Options {
        std::uint32_t build = 12340;
        std::uint32_t realmId = 1;
        std::vector<AddonInfo> addons = defaultAddons();
        std::chrono::milliseconds timeout = std::chrono::seconds(30);
        std::filesystem::path capturePath; // record the whole session, handshake included, when set
    };

    // Connects to "host:port" and completes the handshake up to SMSG_AUTH_RESPONSE (AUTH_OK).
    static std::expected<WorldSession, std::string> connect(const std::string& address, const std::string& account,
                                                            const SessionKey& key, const Options& options);
    static std::expected<WorldSession, std::string> connect(const std::string& address, const std::string& account,
                                                            const SessionKey& key) {
        return connect(address, account, key, Options{});
    }

    std::expected<void, std::string> send(std::uint32_t opcode, std::span<const std::uint8_t> payload = {});

    // Receives one packet. A timeout before the first header byte returns kReceiveTimedOut
    // and leaves the session usable. Any failure after that point (partial header or body)
    // desynchronises the header cipher, so the session is marked broken and every later
    // call fails; reconnect instead.
    std::expected<WorldPacket, std::string> receive();
    bool broken() const { return m_broken.load(std::memory_order_relaxed); }

    // Wakes a receive() blocked on another thread and makes it fail; the session is unusable after.
    void shutdown();

    // Records every packet sent/received from now on to an .owpk capture.
    std::expected<void, std::string> startCapture(const std::filesystem::path& path);

    WorldSession(WorldSession&&) noexcept;
    WorldSession& operator=(WorldSession&&) noexcept;
    ~WorldSession();

private:
    explicit WorldSession(TcpStream stream);
    std::expected<WorldPacket, std::string> receiveRaw(); // before encryption starts
    void record(Direction dir, std::uint32_t opcode, std::span<const std::uint8_t> payload);

    TcpStream m_stream;
    std::unique_ptr<HeaderCrypt> m_crypt; // null until AUTH_SESSION has been sent
    std::optional<CaptureFileWriter> m_capture;
    std::mutex m_captureMutex; // not moved: a session is moved only before it is shared
    std::atomic<bool> m_broken{false};
};

} // namespace ow::net
