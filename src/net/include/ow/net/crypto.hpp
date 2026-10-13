#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <span>
#include <string>

namespace ow::net {

using Sha1Digest = std::array<std::uint8_t, 20>;

// SHA-1 over the concatenation of all parts.
// These can fail (OpenSSL allocating, or RAND_bytes); they return a result rather than
// throwing, because callers include the network thread. See the error policy in
// docs/ARCHITECTURE.md.
std::expected<Sha1Digest, std::string> sha1(std::initializer_list<std::span<const std::uint8_t>> parts);

inline std::expected<Sha1Digest, std::string> sha1(std::span<const std::uint8_t> data) { return sha1({data}); }

// HMAC-SHA1(key, data).
std::expected<Sha1Digest, std::string> hmacSha1(std::span<const std::uint8_t> key, std::span<const std::uint8_t> data);

// Fills `out` with cryptographically secure random bytes.
std::expected<void, std::string> randomBytes(std::span<std::uint8_t> out);

// Plain RC4 stream cipher (the world protocol's header encryption). Implemented here
// because OpenSSL 3 only ships RC4 in its legacy provider.
class Rc4 {
public:
    explicit Rc4(std::span<const std::uint8_t> key);
    void apply(std::span<std::uint8_t> data); // encrypt == decrypt
    void discard(std::size_t n);              // advance the keystream (RC4-drop)

private:
    std::array<std::uint8_t, 256> m_s{};
    std::uint8_t m_i = 0, m_j = 0;
};

} // namespace ow::net
