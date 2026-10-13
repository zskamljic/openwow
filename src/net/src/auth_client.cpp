#include "ow/net/auth_client.hpp"

#include "ow/core/log.hpp"
#include "ow/net/byte_buffer.hpp"

#include <algorithm>
#include <cctype>
#include <ranges>

namespace ow::net {
namespace {

enum class Command : std::uint8_t {
    LogonChallenge = 0x00,
    LogonProof = 0x01,
    RealmList = 0x10,
};

constexpr std::uint8_t kRealmFlagSpecifyBuild = 0x04;

// Four-character identifiers are sent reversed and zero-padded ("x86" → "68x\0").
std::array<std::uint8_t, 4> fourCC(std::string_view s) {
    std::array<std::uint8_t, 4> out{};
    for (std::size_t i = 0; i < s.size() && i < 4; ++i) out[s.size() - 1 - i] = static_cast<std::uint8_t>(s[i]);
    return out;
}

std::string upper(std::string_view s) {
    return s | std::views::transform([](unsigned char c) { return static_cast<char>(std::toupper(c)); }) |
           std::ranges::to<std::string>();
}

AuthError ioError(std::string what, const std::string& detail) { return {std::move(what) + ": " + detail, {}}; }

AuthError rejected(AuthResult r) { return {std::format("login rejected: {}", toString(r)), r}; }

} // namespace

const char* toString(AuthResult r) {
    switch (r) {
    case AuthResult::Success: return "success";
    case AuthResult::FailBanned: return "account banned";
    case AuthResult::FailUnknownAccount: return "unknown account or wrong password";
    case AuthResult::FailIncorrectPassword: return "incorrect password";
    case AuthResult::FailAlreadyOnline: return "account already online";
    case AuthResult::FailNoTime: return "no game time";
    case AuthResult::FailDbBusy: return "server busy";
    case AuthResult::FailVersionInvalid: return "client version not accepted";
    case AuthResult::FailVersionUpdate: return "client update required";
    case AuthResult::FailInvalidServer: return "invalid server";
    case AuthResult::FailSuspended: return "account suspended";
    case AuthResult::FailNoAccess: return "no access";
    case AuthResult::SuccessSurvey: return "success (survey)";
    case AuthResult::FailParentControl: return "parental control";
    case AuthResult::FailLockedEnforced: return "account locked";
    case AuthResult::FailTrialEnded: return "trial ended";
    case AuthResult::FailUseBattlenet: return "use Battle.net";
    }
    return "unknown result";
}

std::expected<AuthClient, AuthError> AuthClient::login(const std::string& host, std::uint16_t port,
                                                       const std::string& username, const std::string& password,
                                                       const ClientVersion& version) {
    auto stream = TcpStream::connect(host, port);
    if (!stream) return std::unexpected(ioError("connect", stream.error()));
    const auto user = upper(username);

    // --- AUTH_LOGON_CHALLENGE -------------------------------------------------
    ByteWriter c;
    c.put(Command::LogonChallenge).put(std::uint8_t{8}); // protocol version byte sent by 3.3.5a
    const auto sizeOffset = c.size();
    c.put(std::uint16_t{0});
    c.chars("WoW").put(std::uint8_t{0});
    c.put(version.major).put(version.minor).put(version.patch).put(version.build);
    c.bytes(fourCC(version.platform)).bytes(fourCC(version.os)).bytes(fourCC(version.locale));
    c.put(std::uint32_t{0});          // timezone bias (minutes)
    c.put(std::uint32_t{0x0100007F}); // client IP (127.0.0.1)
    c.put(static_cast<std::uint8_t>(user.size())).chars(user);
    c.patch(sizeOffset, static_cast<std::uint16_t>(c.size() - 4));
    if (auto r = stream->sendAll(c.data()); !r) return std::unexpected(ioError("send challenge", r.error()));

    auto head = stream->recvExact(3); // cmd, unknown, result
    if (!head) return std::unexpected(ioError("receive challenge", head.error()));
    if (static_cast<Command>((*head)[0]) != Command::LogonChallenge)
        return std::unexpected(AuthError{"unexpected reply to challenge", {}});
    if (const auto result = static_cast<AuthResult>((*head)[2]); result != AuthResult::Success)
        return std::unexpected(rejected(result));

    // B(32) g_len(1) g(1) N_len(1) N(32) s(32) versionChallenge(16) securityFlags(1)
    auto body = stream->recvExact(32 + 1 + 1 + 1 + 32 + 32 + 16 + 1);
    if (!body) return std::unexpected(ioError("receive challenge", body.error()));
    ByteReader r(*body);
    SrpChallenge challenge;
    r.copyTo(challenge.B);
    const auto gLen = r.getOr<std::uint8_t>(0);
    challenge.g = r.getOr<std::uint8_t>(0);
    const auto nLen = r.getOr<std::uint8_t>(0);
    r.copyTo(challenge.N);
    r.copyTo(challenge.salt);
    r.skip(16);
    const auto securityFlags = r.getOr<std::uint8_t>(0);
    if (!r.ok() || gLen != 1 || nLen != 32)
        return std::unexpected(AuthError{"malformed challenge (unexpected g/N sizes)", {}});
    if (securityFlags != 0)
        return std::unexpected(
            AuthError{std::format("unsupported security flags {:#x} (PIN/matrix/token)", securityFlags), {}});

    // --- AUTH_LOGON_PROOF -----------------------------------------------------
    auto proof = srp6ClientProof(user, password, challenge);
    if (!proof) return std::unexpected(AuthError{proof.error(), {}});

    ByteWriter p;
    p.put(Command::LogonProof).bytes(proof->A).bytes(proof->M1);
    p.bytes(
        std::array<std::uint8_t, 20>{}); // CRC/version hash: TODO(re) compute like the client (docs/protocol/auth.md)
    p.put(std::uint8_t{0});              // number of keys
    p.put(std::uint8_t{0});              // security flags
    if (auto s = stream->sendAll(p.data()); !s) return std::unexpected(ioError("send proof", s.error()));

    auto proofHead = stream->recvExact(2); // cmd, result
    if (!proofHead) return std::unexpected(ioError("receive proof", proofHead.error()));
    if (static_cast<Command>((*proofHead)[0]) != Command::LogonProof)
        return std::unexpected(AuthError{"unexpected reply to proof", {}});
    if (const auto result = static_cast<AuthResult>((*proofHead)[1]); result != AuthResult::Success) {
        (void)stream->recvExact(2); // trailing login flags; ignore errors
        return std::unexpected(rejected(result));
    }
    // M2(20) accountFlags(4) surveyId(4) loginFlags(2)
    auto proofBody = stream->recvExact(20 + 4 + 4 + 2);
    if (!proofBody) return std::unexpected(ioError("receive proof", proofBody.error()));
    if (!std::ranges::equal(std::span(*proofBody).first(20), proof->expectedM2))
        return std::unexpected(AuthError{"server proof (M2) mismatch: server does not know the password", {}});

    log::debug("auth: logged in as {}", user);
    return AuthClient(std::move(*stream), user, proof->K);
}

std::expected<std::vector<Realm>, AuthError> AuthClient::requestRealmList() {
    ByteWriter req;
    req.put(Command::RealmList).put(std::uint32_t{0});
    if (auto s = m_stream.sendAll(req.data()); !s) return std::unexpected(ioError("send realm list", s.error()));

    auto head = m_stream.recvExact(3); // cmd, u16 size
    if (!head) return std::unexpected(ioError("receive realm list", head.error()));
    if (static_cast<Command>((*head)[0]) != Command::RealmList)
        return std::unexpected(AuthError{"unexpected reply to realm list", {}});
    const auto size = static_cast<std::size_t>((*head)[1] | ((*head)[2] << 8));
    auto body = m_stream.recvExact(size);
    if (!body) return std::unexpected(ioError("receive realm list", body.error()));

    ByteReader r(*body);
    r.skip(4); // unused
    const auto count = r.getOr<std::uint16_t>(0);
    std::vector<Realm> realms;
    for (std::uint16_t i = 0; i < count && r.ok(); ++i) {
        Realm realm;
        realm.type = r.getOr<std::uint8_t>(0);
        realm.locked = r.getOr<std::uint8_t>(0) != 0;
        realm.flags = r.getOr<std::uint8_t>(0);
        realm.name = r.cstring().value_or("");
        realm.address = r.cstring().value_or("");
        realm.population = r.getOr<float>(0);
        realm.characters = r.getOr<std::uint8_t>(0);
        realm.timezone = r.getOr<std::uint8_t>(0);
        realm.id = r.getOr<std::uint8_t>(0);
        if (realm.flags & kRealmFlagSpecifyBuild) {
            ClientVersion v;
            v.major = r.getOr<std::uint8_t>(0);
            v.minor = r.getOr<std::uint8_t>(0);
            v.patch = r.getOr<std::uint8_t>(0);
            v.build = r.getOr<std::uint16_t>(0);
            realm.build = v;
        }
        realms.push_back(std::move(realm));
    }
    if (!r.ok()) return std::unexpected(AuthError{"malformed realm list", {}});
    return realms;
}

} // namespace ow::net
