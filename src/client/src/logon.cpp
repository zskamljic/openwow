#include "ow/client/logon.hpp"

#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/net/world_session.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <string_view>

namespace ow::client {

namespace {

// orig: the LOGIN_* GlueString table @ 0x00AB9548, by error code.
constexpr std::array<std::string_view, loginerror::kCount> kLoginErrorNames = {
    "LOGIN_OK",
    "LOGIN_INVALID_CHALLENGE_MESSAGE",
    "LOGIN_SRP_ERROR",
    "LOGIN_INVALID_PROOF_MESSAGE",
    "LOGIN_BAD_SERVER_PROOF",
    "LOGIN_INVALID_RECODE_MESSAGE",
    "LOGIN_BAD_SERVER_RECODE_PROOF",
    "LOGIN_UNKNOWN_ACCOUNT",
    "LOGIN_UNKNOWN_ACCOUNT_PIN",
    "LOGIN_UNKNOWN_ACCOUNT_CALL",
    "LOGIN_INCORRECT_PASSWORD",
    "LOGIN_FAILED",
    "LOGIN_SERVER_DOWN",
    "LOGIN_BANNED",
    "LOGIN_BADVERSION",
    "LOGIN_ALREADYONLINE",
    "LOGIN_NOTIME",
    "LOGIN_DBBUSY",
    "LOGIN_SUSPENDED",
    "LOGIN_PARENTALCONTROL",
    "LOGIN_LOCKED_ENFORCED",
    "DISCONNECTED",
    "LOGIN_ACCOUNT_CONVERTED",
    "LOGIN_ANTI_INDULGENCE",
    "LOGIN_EXPIRED",
    "LOGIN_TRIAL_EXPIRED",
    "LOGIN_NO_GAME_ACCOUNT",
    "LOGIN_AUTH_OUTAGE",
    "LOGIN_GAME_ACCOUNT_LOCKED",
    "LOGIN_NO_BATTLENET_MANAGER",
    "LOGIN_NO_BATTLENET_APPLICATION",
    "LOGIN_MALFORMED_ACCOUNT_NAME",
    "LOGIN_USE_GRUNT",
    "LOGIN_TOO_FAST",
    "LOGIN_CHARGEBACK",
    "LOGIN_IGR_WITHOUT_BNET",
    "LOGIN_UNLOCKABLE_LOCK",
    "LOGIN_CONVERSION_REQUIRED",
    "LOGIN_UNABLE_TO_DOWNLOAD_MODULE",
    "LOGIN_NO_GAME_ACCOUNTS_IN_REGION",
    "LOGIN_ACCOUNT_LOCKED",
};

} // namespace

// orig: 0x008CB160's switch on the grunt result. 4 and 5 are LOGIN_UNKNOWN_ACCOUNT (the client never says
// which); with its PIN flag (+0x440, which we never set) they would be _PIN or _CALL. 0x0A starts a patch
// download in the client, which we do not have: it falls to the default (LOGIN_FAILED) instead.
std::uint32_t loginErrorCode(const net::AuthError& error) {
    if (!error.result) {
        return loginerror::kFailed;
    }
    switch (static_cast<std::uint8_t>(*error.result)) {
    case 0x00:
    case 0x0E: return loginerror::kOk;
    case 0x03: return 0x0D; // LOGIN_BANNED
    case 0x04:
    case 0x05: return loginerror::kUnknownAccount;
    case 0x06: return 0x0F; // LOGIN_ALREADYONLINE
    case 0x07: return 0x10; // LOGIN_NOTIME
    case 0x08: return 0x11; // LOGIN_DBBUSY
    case 0x09: return 0x0E; // LOGIN_BADVERSION
    case 0x0C: return 0x12; // LOGIN_SUSPENDED
    case 0x0F: return loginerror::kParentalControl;
    case 0x10: return 0x14; // LOGIN_LOCKED_ENFORCED
    case 0x11: return 0x19; // LOGIN_TRIAL_EXPIRED
    case 0x12: return 0x16; // LOGIN_ACCOUNT_CONVERTED
    case 0x16: return 0x22; // LOGIN_CHARGEBACK
    case 0x17: return 0x23; // LOGIN_IGR_WITHOUT_BNET
    case 0x18: return 0x1C; // LOGIN_GAME_ACCOUNT_LOCKED
    case 0x19: return 0x24; // LOGIN_UNLOCKABLE_LOCK
    case 0x20: return 0x25; // LOGIN_CONVERSION_REQUIRED
    case 0xFF: return 0x15; // DISCONNECTED
    default: return loginerror::kFailed;
    }
}

std::string loginErrorName(std::uint32_t code) {
    if (code < kLoginErrorNames.size()) {
        return std::string(kLoginErrorNames.at(code));
    }
    return std::format("LOGIN_UNKNOWN_{}", code);
}

std::expected<Logon, net::AuthError> Logon::login(const LoginOptions& o) {
    auto auth = net::AuthClient::login(o.host, o.port, o.user, o.password);
    if (!auth) {
        auth.error().message = std::format("logon: {}", auth.error().message);
        return std::unexpected(std::move(auth.error()));
    }
    auto realms = auth->requestRealmList();
    if (!realms) {
        realms.error().message = std::format("realm list: {}", realms.error().message);
        return std::unexpected(std::move(realms.error()));
    }
    if (realms->empty()) {
        return std::unexpected(net::AuthError{.message = "the realm list is empty", .result = {}});
    }
    return Logon(std::move(*auth), std::move(*realms));
}

std::expected<std::size_t, std::string> Logon::defaultRealm(const LoginOptions& o) const {
    if (o.realm.empty()) {
        return 0;
    }
    const auto it = std::ranges::find(m_realms, o.realm, &net::Realm::name);
    if (it == m_realms.end()) {
        return std::unexpected(std::format("no realm named '{}'", o.realm));
    }
    return static_cast<std::size_t>(std::distance(m_realms.begin(), it));
}

std::expected<std::unique_ptr<Session>, std::string> Logon::connectTo(std::size_t index, const LoginOptions& o) const {
    if (index >= m_realms.size()) {
        return std::unexpected(std::format("realm {} is not in the realm list", index));
    }
    const net::Realm& realm = m_realms[index];
    log::info("session: realm '{}' at {}", realm.name, realm.address);

    net::WorldSession::Options worldOptions;
    worldOptions.realmId = realm.id;
    worldOptions.timeout = o.timeout;
    worldOptions.capturePath = o.capturePath;
    auto world = net::WorldSession::connect(realm.address, m_auth.username(), m_auth.sessionKey(), worldOptions);
    if (!world) {
        return std::unexpected(std::format("world: {}", world.error()));
    }

    auto session = Session::overTransport(worldTransport(std::move(*world)), o.timeout);
    session->setIdentity(m_auth.username(), realm.name);
    return session;
}

} // namespace ow::client
