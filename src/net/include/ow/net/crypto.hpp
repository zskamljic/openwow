#pragma once

#include <array>
#include <cstdint>
#include <initializer_list>
#include <span>

namespace ow::net {

using Sha1Digest = std::array<std::uint8_t, 20>;

// SHA-1 over the concatenation of all parts.
Sha1Digest sha1(std::initializer_list<std::span<const std::uint8_t>> parts);

inline Sha1Digest sha1(std::span<const std::uint8_t> data) { return sha1({data}); }

// Fills `out` with cryptographically secure random bytes.
void randomBytes(std::span<std::uint8_t> out);

} // namespace ow::net
