#pragma once

// The logon half of a login: SRP6-authenticated and holding the realm list (docs/protocol/auth.md).
// Session::connect() is this plus connectTo(); a front end that shows the realm list before it
// connects (the glue screens, T-0117) takes the two steps itself instead.

#include "ow/net/auth_client.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ow::client {

class Session;
struct LoginOptions;

// The login errors the client shows: indices into its LOGIN_* GlueString table (orig: 0x00AB9548, 41
// entries; Glue_ShowLoginStatus 0x004D80C0 shows them).
namespace loginerror {
inline constexpr std::uint32_t kOk = 0x00;
inline constexpr std::uint32_t kUnknownAccount = 0x07;
inline constexpr std::uint32_t kFailed = 0x0B;          // shown with the CONNECTION_HELP dialog
inline constexpr std::uint32_t kParentalControl = 0x13; // shown with the PARENTAL_CONTROL dialog
inline constexpr std::uint32_t kCount = 0x29;
} // namespace loginerror

// The error the client shows for a failed logon, as its grunt login's result handler (orig: 0x008CB160) picks
// it from the server's result; without one (no connection, a malformed reply) kFailed, the handler's default
// and what the original showed for a refused connection (T-0288: CONNECTION_HELP_HTML).
std::uint32_t loginErrorCode(const net::AuthError& error);
// The GlueString name for a code: the table's entry, else "LOGIN_UNKNOWN_<code>" (orig: 0x00465480).
std::string loginErrorName(std::uint32_t code);

// A completed logon: who we are, and the realms the server offers.
class Logon {
public:
    // Blocks: connects to options.host:options.port, does the SRP6 login and asks for the realm list.
    // A failed realm list request is an error without a result, as a failed login.
    static std::expected<Logon, net::AuthError> login(const LoginOptions& options);

    [[nodiscard]] std::span<const net::Realm> realms() const { return m_realms; }
    // The account name as the server knows it (upper case), for the screens' status line.
    [[nodiscard]] std::string_view account() const { return m_auth.username(); }

    // The index of the realm options.realm names, else 0 (the first). An error if the name is unknown.
    std::expected<std::size_t, std::string> defaultRealm(const LoginOptions& options) const;

    // Blocks: connects to realms()[index] and stops at character select, where Session::characters()
    // and Session::enterWorld() take over.
    std::expected<std::unique_ptr<Session>, std::string> connectTo(std::size_t index,
                                                                   const LoginOptions& options) const;

private:
    Logon(net::AuthClient auth, std::vector<net::Realm> realms)
        : m_auth(std::move(auth)), m_realms(std::move(realms)) {}

    net::AuthClient m_auth;
    std::vector<net::Realm> m_realms;
};

} // namespace ow::client
