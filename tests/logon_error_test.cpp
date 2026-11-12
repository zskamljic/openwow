/// @file logon_error_test.cpp
/// The login errors the glue shows for a failed logon (T-0288): the grunt result -> LOGIN_* code switch of
/// 0x008CB160 and the GlueString table at 0x00AB9548, both read from the 3.3.5a binary.
#include "ow/client/logon.hpp"
#include "ow/net/auth_client.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>

namespace {

std::uint32_t codeFor(std::uint8_t result) {
    return ow::client::loginErrorCode(
        ow::net::AuthError{.message = {}, .result = static_cast<ow::net::AuthResult>(result)});
}

} // namespace

TEST_CASE("logon error: the server's result picks the client's LOGIN_* string") {
    using ow::client::loginErrorName;
    // The client never says which of account and password was wrong.
    CHECK(loginErrorName(codeFor(0x04)) == "LOGIN_UNKNOWN_ACCOUNT");
    CHECK(loginErrorName(codeFor(0x05)) == "LOGIN_UNKNOWN_ACCOUNT");
    CHECK(loginErrorName(codeFor(0x03)) == "LOGIN_BANNED");
    CHECK(loginErrorName(codeFor(0x06)) == "LOGIN_ALREADYONLINE");
    CHECK(loginErrorName(codeFor(0x07)) == "LOGIN_NOTIME");
    CHECK(loginErrorName(codeFor(0x08)) == "LOGIN_DBBUSY");
    CHECK(loginErrorName(codeFor(0x09)) == "LOGIN_BADVERSION");
    CHECK(loginErrorName(codeFor(0x0C)) == "LOGIN_SUSPENDED");
    CHECK(loginErrorName(codeFor(0x0F)) == "LOGIN_PARENTALCONTROL");
    CHECK(loginErrorName(codeFor(0x10)) == "LOGIN_LOCKED_ENFORCED");
    CHECK(loginErrorName(codeFor(0x11)) == "LOGIN_TRIAL_EXPIRED");
    CHECK(loginErrorName(codeFor(0x12)) == "LOGIN_ACCOUNT_CONVERTED");
    CHECK(loginErrorName(codeFor(0x16)) == "LOGIN_CHARGEBACK");
    CHECK(loginErrorName(codeFor(0x17)) == "LOGIN_IGR_WITHOUT_BNET");
    CHECK(loginErrorName(codeFor(0x18)) == "LOGIN_GAME_ACCOUNT_LOCKED");
    CHECK(loginErrorName(codeFor(0x19)) == "LOGIN_UNLOCKABLE_LOCK");
    CHECK(loginErrorName(codeFor(0x20)) == "LOGIN_CONVERSION_REQUIRED");
    CHECK(loginErrorName(codeFor(0xFF)) == "DISCONNECTED");
    // The switch's default, and the patch download we do not have.
    CHECK(loginErrorName(codeFor(0x0B)) == "LOGIN_FAILED");
    CHECK(loginErrorName(codeFor(0x0A)) == "LOGIN_FAILED");
    CHECK(codeFor(0x00) == ow::client::loginerror::kOk);
    CHECK(codeFor(0x0E) == ow::client::loginerror::kOk);
}

TEST_CASE("logon error: no result (no connection, a malformed reply) is LOGIN_FAILED") {
    // The original showed CONNECTION_HELP_HTML (LOGIN_FAILED) for a refused connection (T-0288).
    CHECK(ow::client::loginErrorCode({.message = "connect: refused", .result = std::nullopt}) ==
          ow::client::loginerror::kFailed);
}

TEST_CASE("logon error: names past the table are LOGIN_UNKNOWN_<code>") {
    CHECK(ow::client::loginErrorName(0x28) == "LOGIN_ACCOUNT_LOCKED");
    CHECK(ow::client::loginErrorName(0x29) == "LOGIN_UNKNOWN_41");
}
