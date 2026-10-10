#pragma once

// Packet capture files (.owpk), written by the hook's packet logger and later by our
// own client. Format: docs/protocol/capture-format.md.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace ow::net {

enum class Direction : std::uint8_t { ClientToServer = 0, ServerToClient = 1 };

struct CapturedPacket {
    Direction direction;
    std::uint32_t timeMs; // since capture start
    std::uint32_t opcode;
    std::vector<std::uint8_t> payload; // body only: no size/opcode header
};

struct Capture {
    std::uint32_t build = 0;
    std::uint32_t startUnixTime = 0;
    std::vector<CapturedPacket> packets;
};

inline constexpr std::uint32_t kCaptureMagic = 0x4B50574F; // "OWPK" little-endian
inline constexpr std::uint16_t kCaptureVersion = 1;

std::expected<Capture, std::string> readCapture(const std::filesystem::path& path);
std::expected<Capture, std::string> parseCapture(const std::vector<std::uint8_t>& bytes);
std::vector<std::uint8_t> serializeCapture(const Capture& capture);

// Appends packets to an .owpk file as they happen (flushes every record, so a crash
// still leaves a readable capture).
class CaptureFileWriter {
public:
    static std::expected<CaptureFileWriter, std::string> create(const std::filesystem::path& path,
                                                                std::uint32_t build = 12340);
    void append(Direction direction, std::uint32_t opcode, std::span<const std::uint8_t> payload);

    CaptureFileWriter(CaptureFileWriter&&) noexcept;
    CaptureFileWriter& operator=(CaptureFileWriter&&) noexcept;
    ~CaptureFileWriter();

private:
    struct Impl;
    explicit CaptureFileWriter(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

// Opcode → name table parsed from a C/C++ enum with `NAME = 0xHEX,` lines
// (e.g. AzerothCore's Opcodes.h). Used only for display in tools.
using OpcodeNames = std::unordered_map<std::uint32_t, std::string>;
std::expected<OpcodeNames, std::string> loadOpcodeNames(const std::filesystem::path& header);

} // namespace ow::net
