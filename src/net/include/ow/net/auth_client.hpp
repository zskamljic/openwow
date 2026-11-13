#pragma once

// Logon ("grunt") protocol client: SRP6 login and realm list. docs/protocol/auth.md.

#include "ow/net/srp6.hpp"
#include "ow/net/tcp.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

namespace ow::net {

// Identity the client reports in AUTH_LOGON_CHALLENGE. Defaults match the original
// 3.3.5a Windows client (the server picks Warden modules by OS).
struct ClientVersion {
    std::uint8_t major = 3, minor = 3, patch = 5;
    std::uint16_t build = 12340;
    std::string platform = "x86";
    std::string os = "Win";
    std::string locale = "enUS";
};

// Result codes of the logon protocol (AUTH_LOGON_CHALLENGE / AUTH_LOGON_PROOF `error` byte).
enum class AuthResult : std::uint8_t {
    Success = 0x00,
    FailBanned = 0x03,
    FailUnknownAccount = 0x04,
    FailIncorrectPassword = 0x05,
    FailAlreadyOnline = 0x06,
    FailNoTime = 0x07,
    FailDbBusy = 0x08,
    FailVersionInvalid = 0x09,
    FailVersionUpdate = 0x0A,
    FailInvalidServer = 0x0B,
    FailSuspended = 0x0C,
    FailNoAccess = 0x0D,
    SuccessSurvey = 0x0E,
    FailParentControl = 0x0F,
    FailLockedEnforced = 0x10,
    FailTrialEnded = 0x11,
    FailUseBattlenet = 0x12,
};

const char* toString(AuthResult r);

struct Realm {
    std::uint8_t type = 0;
    bool locked = false;
    std::uint8_t flags = 0;
    std::string name;
    std::string address; // "host:port"
    float population = 0;
    std::uint8_t characters = 0;
    std::uint8_t timezone = 0;
    std::uint8_t id = 0;
    std::optional<ClientVersion> build; // present when flags & 0x04
};

struct AuthError {
    std::string message;
    std::optional<AuthResult> result; // set when the server rejected the login
};

class AuthClient {
public:
    // Connects and performs the full SRP6 login. On success the session key is available.
    static std::expected<AuthClient, AuthError> login(const std::string& host, std::uint16_t port,
                                                      const std::string& username, const std::string& password,
                                                      const ClientVersion& version = {});

    std::expected<std::vector<Realm>, AuthError> requestRealmList();

    [[nodiscard]] const SessionKey& sessionKey() const { return m_sessionKey; }
    [[nodiscard]] const std::string& username() const { return m_username; }

private:
    AuthClient(TcpStream stream, std::string username, SessionKey key)
        : m_stream(std::move(stream)), m_username(std::move(username)), m_sessionKey(key) {}

    TcpStream m_stream;
    std::string m_username; // upper-case, as sent
    SessionKey m_sessionKey{};
};

} // namespace ow::net
