#pragma once

// The logon half of a login: SRP6-authenticated and holding the realm list (docs/protocol/auth.md).
// Session::connect() is this plus connectTo(); a front end that shows the realm list before it
// connects (the glue screens, T-0117) takes the two steps itself instead.

#include "ow/net/auth_client.hpp"

#include <cstddef>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ow::client {

class Session;
struct LoginOptions;

// A completed logon: who we are, and the realms the server offers.
class Logon {
public:
    // Blocks: connects to options.host:options.port, does the SRP6 login and asks for the realm list.
    static std::expected<Logon, std::string> login(const LoginOptions& options);

    std::span<const net::Realm> realms() const { return m_realms; }
    // The account name as the server knows it (upper case), for the screens' status line.
    std::string_view account() const { return m_auth.username(); }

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
