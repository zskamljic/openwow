#pragma once

// The .owpk packet-capture container, as a header-only description of the bytes.
//
// Two very different builds write this file: `ow::net` (our client, host C++23) and
// `hook/dll` (a 32-bit mingw DLL injected into the original client). They must agree
// exactly, so the constants and the record layout live here - in `ow::formats`, which
// neither build links, only includes. Keep this header free of dependencies beyond
// <cstdint> and <cstddef> so the mingw build can include it as-is.
//
// Format: docs/protocol/capture-format.md.

#include <cstddef>
#include <cstdint>

namespace ow::formats::capture {

// "OWPK" stored little-endian, so the file starts with the bytes K P W O.
inline constexpr std::uint32_t kMagic = 0x4B50574F;
inline constexpr std::uint16_t kVersion = 1;
inline constexpr std::uint32_t kDefaultBuild = 12340;

// Directions, as written in the first byte of every record.
inline constexpr std::uint8_t kClientToServer = 0;
inline constexpr std::uint8_t kServerToClient = 1;

// File header: u32 magic, u16 version, u16 reserved, u32 build, u32 startUnixTime.
inline constexpr std::size_t kHeaderSize = 16;

// Record: u8 direction, u8 pad[3], u32 timeMs, u32 opcode, u32 size, u8 payload[size].
// The pad keeps the following u32s 4-aligned in the file.
inline constexpr std::size_t kRecordHeaderSize = 16;

} // namespace ow::formats::capture