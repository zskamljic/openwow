#include "ow/net/capture.hpp"
#include "ow/core/bytes.hpp"
#include "ow/core/file.hpp"
#include "ow/core/log.hpp"

#include <bit>
#include <charconv>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iterator>
#include <memory>
#include <regex>
#include <span>

namespace ow::net {

std::expected<Capture, std::string> parseCapture(const std::vector<std::uint8_t>& bytes) {
    core::ByteReader r(bytes);
    Capture capture;
    const auto magic = r.get<std::uint32_t>();
    if (!magic) {
        return std::unexpected("truncated header");
    }
    if (*magic != kCaptureMagic) {
        return std::unexpected("not an .owpk file (bad magic)");
    }
    const auto version = r.get<std::uint16_t>();
    if (!version) {
        return std::unexpected("truncated header");
    }
    if (*version != kCaptureVersion) {
        return std::unexpected(std::format("unsupported .owpk version {}", *version));
    }
    const auto reserved = r.get<std::uint16_t>();
    const auto build = r.get<std::uint32_t>();
    const auto startUnixTime = r.get<std::uint32_t>();
    if (!reserved || !build || !startUnixTime) {
        return std::unexpected("truncated header");
    }
    capture.build = *build;
    capture.startUnixTime = *startUnixTime;

    while (r.remaining() != 0) {
        const auto recordStart = r.position();
        const auto direction = r.get<std::uint8_t>();
        const auto pad = r.bytes(3); // u8 pad[3]: keeps the following u32s 4-aligned
        const auto timeMs = r.get<std::uint32_t>();
        const auto opcode = r.get<std::uint32_t>();
        const auto size = r.get<std::uint32_t>();
        const auto payload = size ? r.bytes(*size) : std::optional<std::span<const std::uint8_t>>{};
        if (!direction || !pad || !timeMs || !opcode || !size || !payload) {
            // A capture cut off by a crash still yields every complete record.
            if (capture.packets.empty()) {
                return std::unexpected(std::format("truncated record at {}", recordStart));
            }
            break;
        }
        CapturedPacket p{};
        p.direction = static_cast<Direction>(*direction);
        p.timeMs = *timeMs;
        p.opcode = *opcode;
        p.payload.assign(payload->begin(), payload->end());
        capture.packets.push_back(std::move(p));
    }
    return capture;
}

std::expected<Capture, std::string> readCapture(const std::filesystem::path& path) {
    const auto bytes = core::readFile(path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    return parseCapture(*bytes);
}

std::vector<std::uint8_t> serializeCapture(const Capture& capture) {
    core::ByteWriter out;
    out.put(kCaptureMagic);
    out.put(kCaptureVersion);
    out.put(std::uint16_t{0});
    out.put(capture.build);
    out.put(capture.startUnixTime);
    for (const auto& p : capture.packets) {
        out.put(std::to_underlying(p.direction));
        out.put(std::uint8_t{0}).put(std::uint8_t{0}).put(std::uint8_t{0}); // pad[3]
        out.put(p.timeMs);
        out.put(p.opcode);
        out.put(static_cast<std::uint32_t>(p.payload.size()));
        out.bytes(p.payload);
    }
    return std::move(out).data();
}

struct CaptureFileWriter::Impl {
    std::ofstream out;
    bool failed = false; // a failed stream stays failed: said once, then the records are dropped
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

CaptureFileWriter::CaptureFileWriter(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
CaptureFileWriter::CaptureFileWriter(CaptureFileWriter&&) noexcept = default;
CaptureFileWriter& CaptureFileWriter::operator=(CaptureFileWriter&&) noexcept = default;
CaptureFileWriter::~CaptureFileWriter() = default;

std::expected<CaptureFileWriter, std::string> CaptureFileWriter::create(const std::filesystem::path& path,
                                                                        std::uint32_t build) {
    auto impl = std::make_unique<Impl>();
    std::error_code ec; // a directory that can't be made shows as the open failing below
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    impl->out.open(path, std::ios::binary | std::ios::trunc);
    if (!impl->out) {
        return std::unexpected(std::format("cannot create {}", path.string()));
    }
    Capture header;
    header.build = build;
    header.startUnixTime = static_cast<std::uint32_t>(std::time(nullptr));
    const auto bytes = serializeCapture(header);
    if (!core::writeBytes(impl->out, bytes) || !impl->out.flush()) {
        return std::unexpected(std::format("cannot write {}", path.string()));
    }
    return CaptureFileWriter(std::move(impl));
}

void CaptureFileWriter::append(Direction direction, std::uint32_t opcode, std::span<const std::uint8_t> payload) {
    if (m_impl->failed) {
        return;
    }
    core::ByteWriter record;
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - m_impl->start);
    record.put(std::to_underlying(direction));
    record.put(std::uint8_t{0}).put(std::uint8_t{0}).put(std::uint8_t{0}); // pad[3]
    record.put(static_cast<std::uint32_t>(ms.count()));
    record.put(opcode);
    record.put(static_cast<std::uint32_t>(payload.size()));
    record.bytes(payload);
    const auto& bytes = record.data();
    if (!core::writeBytes(m_impl->out, bytes) || !m_impl->out.flush()) {
        m_impl->failed = true;
        log::error("capture: cannot write packet {:#06x}; the capture ends here", opcode);
    }
}

std::expected<OpcodeNames, std::string> loadOpcodeNames(const std::filesystem::path& header) {
    std::ifstream in(header);
    if (!in) {
        return std::unexpected(std::format("cannot open {}", header.string()));
    }
    // At most 8 hex digits, so from_chars cannot overflow; a longer value is not an opcode.
    static const std::regex line(R"(^\s*((?:C|S|U)?MSG_\w+)\s*=\s*0x([0-9A-Fa-f]{1,8})\b)");
    OpcodeNames names;
    std::string text;
    std::smatch m;
    while (std::getline(in, text)) {
        if (std::regex_search(text, m, line)) {
            // The regex guarantees 1..8 hex digits, so from_chars can neither fail nor overflow here.
            const std::string hex = m[2].str();
            std::uint32_t opcode = 0;
            (void)std::from_chars(hex.data(), std::to_address(hex.end()), opcode, 16);
            names.emplace(opcode, m[1].str());
        }
    }
    if (names.empty()) {
        return std::unexpected("no opcode definitions found");
    }
    return names;
}

} // namespace ow::net
