#include "ow/client/logon.hpp"

#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/net/world_session.hpp"

#include <algorithm>
#include <format>
#include <iterator>

namespace ow::client {

std::expected<Logon, std::string> Logon::login(const LoginOptions& o) {
    auto auth = net::AuthClient::login(o.host, o.port, o.user, o.password);
    if (!auth) return std::unexpected(std::format("logon: {}", auth.error().message));
    auto realms = auth->requestRealmList();
    if (!realms) return std::unexpected(std::format("realm list: {}", realms.error().message));
    if (realms->empty()) return std::unexpected("the realm list is empty");
    return Logon(std::move(*auth), std::move(*realms));
}

std::expected<std::size_t, std::string> Logon::defaultRealm(const LoginOptions& o) const {
    if (o.realm.empty()) return 0;
    const auto it = std::ranges::find(m_realms, o.realm, &net::Realm::name);
    if (it == m_realms.end()) return std::unexpected(std::format("no realm named '{}'", o.realm));
    return static_cast<std::size_t>(std::distance(m_realms.begin(), it));
}

std::expected<std::unique_ptr<Session>, std::string> Logon::connectTo(std::size_t index, const LoginOptions& o) const {
    if (index >= m_realms.size()) return std::unexpected(std::format("realm {} is not in the realm list", index));
    const net::Realm& realm = m_realms[index];
    log::info("session: realm '{}' at {}", realm.name, realm.address);

    net::WorldSession::Options worldOptions;
    worldOptions.realmId = realm.id;
    worldOptions.timeout = o.timeout;
    worldOptions.capturePath = o.capturePath;
    auto world = net::WorldSession::connect(realm.address, m_auth.username(), m_auth.sessionKey(), worldOptions);
    if (!world) return std::unexpected(std::format("world: {}", world.error()));

    std::unique_ptr<Session> s(new Session(o.timeout)); // private constructor
    s->m_world.emplace(std::move(*world));
    return s;
}

} // namespace ow::client
