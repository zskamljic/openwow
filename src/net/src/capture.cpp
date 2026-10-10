#include "ow/net/capture.hpp"

#include <bit>
#include <chrono>
#include <ctime>
#include <cstring>
#include <fstream>
#include <iterator>
#include <regex>
#include <span>

namespace ow::net {
namespace {

static_assert(std::endian::native == std::endian::little, "capture I/O assumes a little-endian host");

class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> data) : m_data(data) {}

    template <typename T>
    bool read(T& out) {
        if (m_data.size() - m_pos < sizeof(T)) return false;
        std::memcpy(&out, m_data.data() + m_pos, sizeof(T));
        m_pos += sizeof(T);
        return true;
    }

    bool readBytes(std::size_t n, std::vector<std::uint8_t>& out) {
        if (m_data.size() - m_pos < n) return false;
        out.assign(m_data.begin() + static_cast<std::ptrdiff_t>(m_pos),
                   m_data.begin() + static_cast<std::ptrdiff_t>(m_pos + n));
        m_pos += n;
        return true;
    }

    bool atEnd() const { return m_pos == m_data.size(); }
    std::size_t pos() const { return m_pos; }

private:
    std::span<const std::uint8_t> m_data;
    std::size_t m_pos = 0;
};

template <typename T>
void put(std::vector<std::uint8_t>& out, T value) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(&value);
    out.insert(out.end(), p, p + sizeof(T));
}

} // namespace

std::expected<Capture, std::string> parseCapture(const std::vector<std::uint8_t>& bytes) {
    Reader r(bytes);
    std::uint32_t magic = 0;
    std::uint16_t version = 0, reserved = 0;
    Capture capture;
    if (!r.read(magic) || magic != kCaptureMagic) return std::unexpected("not an .owpk file (bad magic)");
    if (!r.read(version) || version != kCaptureVersion)
        return std::unexpected(std::format("unsupported .owpk version {}", version));
    if (!r.read(reserved) || !r.read(capture.build) || !r.read(capture.startUnixTime))
        return std::unexpected("truncated header");

    while (!r.atEnd()) {
        const auto recordStart = r.pos();
        std::uint8_t direction = 0;
        std::uint8_t pad[3];
        std::uint32_t size = 0;
        CapturedPacket p{};
        if (!r.read(direction) || !r.read(pad) || !r.read(p.timeMs) || !r.read(p.opcode) || !r.read(size) ||
            !r.readBytes(size, p.payload)) {
            // A capture cut off by a crash still yields every complete record.
            if (capture.packets.empty()) return std::unexpected(std::format("truncated record at {}", recordStart));
            break;
        }
        p.direction = static_cast<Direction>(direction);
        capture.packets.push_back(std::move(p));
    }
    return capture;
}

std::expected<Capture, std::string> readCapture(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::unexpected(std::format("cannot open {}", path.string()));
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return parseCapture(bytes);
}

std::vector<std::uint8_t> serializeCapture(const Capture& capture) {
    std::vector<std::uint8_t> out;
    put(out, kCaptureMagic);
    put(out, kCaptureVersion);
    put(out, std::uint16_t{0});
    put(out, capture.build);
    put(out, capture.startUnixTime);
    for (const auto& p : capture.packets) {
        put(out, std::to_underlying(p.direction));
        out.insert(out.end(), 3, 0);
        put(out, p.timeMs);
        put(out, p.opcode);
        put(out, static_cast<std::uint32_t>(p.payload.size()));
        out.insert(out.end(), p.payload.begin(), p.payload.end());
    }
    return out;
}

struct CaptureFileWriter::Impl {
    std::ofstream out;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

CaptureFileWriter::CaptureFileWriter(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
CaptureFileWriter::CaptureFileWriter(CaptureFileWriter&&) noexcept = default;
CaptureFileWriter& CaptureFileWriter::operator=(CaptureFileWriter&&) noexcept = default;
CaptureFileWriter::~CaptureFileWriter() = default;

std::expected<CaptureFileWriter, std::string> CaptureFileWriter::create(const std::filesystem::path& path,
                                                                        std::uint32_t build) {
    auto impl = std::make_unique<Impl>();
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
    impl->out.open(path, std::ios::binary | std::ios::trunc);
    if (!impl->out) return std::unexpected(std::format("cannot create {}", path.string()));
    Capture header;
    header.build = build;
    header.startUnixTime = static_cast<std::uint32_t>(std::time(nullptr));
    const auto bytes = serializeCapture(header);
    impl->out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    impl->out.flush();
    return CaptureFileWriter(std::move(impl));
}

void CaptureFileWriter::append(Direction direction, std::uint32_t opcode, std::span<const std::uint8_t> payload) {
    std::vector<std::uint8_t> record;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                          m_impl->start);
    put(record, std::to_underlying(direction));
    record.insert(record.end(), 3, 0);
    put(record, static_cast<std::uint32_t>(ms.count()));
    put(record, opcode);
    put(record, static_cast<std::uint32_t>(payload.size()));
    record.insert(record.end(), payload.begin(), payload.end());
    m_impl->out.write(reinterpret_cast<const char*>(record.data()), static_cast<std::streamsize>(record.size()));
    m_impl->out.flush();
}

std::expected<OpcodeNames, std::string> loadOpcodeNames(const std::filesystem::path& header) {
    std::ifstream in(header);
    if (!in) return std::unexpected(std::format("cannot open {}", header.string()));
    static const std::regex line(R"(^\s*((?:C|S|U)?MSG_\w+)\s*=\s*0x([0-9A-Fa-f]+))");
    OpcodeNames names;
    std::string text;
    std::smatch m;
    while (std::getline(in, text)) {
        if (std::regex_search(text, m, line))
            names.emplace(static_cast<std::uint32_t>(std::stoul(m[2].str(), nullptr, 16)), m[1].str());
    }
    if (names.empty()) return std::unexpected("no opcode definitions found");
    return names;
}

} // namespace ow::net
