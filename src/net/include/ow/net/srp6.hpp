#pragma once

// Client side of WoW's SRP6 variant (grunt logon protocol). All big numbers are
// exchanged as 32-byte little-endian arrays. Protocol notes: docs/protocol/auth.md.

#include "ow/net/crypto.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace ow::net {

using SrpKey = std::array<std::uint8_t, 32>;     // A, B, N, s
using SessionKey = std::array<std::uint8_t, 40>; // K

struct SrpChallenge {
    SrpKey B{};
    std::uint8_t g = 7;
    SrpKey N{};
    SrpKey salt{};
};

struct SrpProof {
    SrpKey A{};
    Sha1Digest M1{};
    Sha1Digest expectedM2{};
    SessionKey K{};
};

// Computes the client proof for `challenge`. `privateA` is the client's secret
// exponent `a` (19 random bytes by default; pass fixed bytes in tests).
std::expected<SrpProof, std::string> srp6ClientProof(std::string_view username, std::string_view password,
                                                     const SrpChallenge& challenge);
std::expected<SrpProof, std::string> srp6ClientProof(std::string_view username, std::string_view password,
                                                     const SrpChallenge& challenge,
                                                     std::span<const std::uint8_t> privateA);

// WoW's "SHA1 interleave" key derivation from the 32-byte shared secret S.
std::expected<SessionKey, std::string> srp6Interleave(const SrpKey& S);

// Server-side helpers, used by tests to check the client against an independent
// implementation of the server equations.
std::expected<SrpKey, std::string> srp6Verifier(std::string_view username, std::string_view password,
                                                const SrpKey& salt, std::uint8_t g, const SrpKey& N);

} // namespace ow::net
