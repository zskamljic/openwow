#include "ow/net/world_session.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/log.hpp"

#include <zlib.h>

#include <charconv>
#include <memory>
#include <span>

namespace ow::net {
namespace {

// RC4 key seeds for the header crypt. Both are in Wow.exe .rdata next to the
// WowConnection.cpp strings: 0x009E8A9C (server→client), 0x009E8AAC (client→server).
constexpr std::array<std::uint8_t, 16> kServerToClientSeed = {
    0xCC, 0x98, 0xAE, 0x04, 0xE8, 0x97, 0xEA, 0xCA, 0x12, 0xDD, 0xC0, 0x93, 0x42, 0x91, 0x53, 0x57,
};
constexpr std::array<std::uint8_t, 16> kClientToServerSeed = {
    0xC2, 0xB3, 0x72, 0x3C, 0xC6, 0xAE, 0xD9, 0xB5, 0x34, 0x3C, 0x53, 0xEE, 0x2F, 0x43, 0x67, 0xCE,
};
constexpr std::size_t kRc4Drop = 1024;

std::expected<std::pair<std::string, std::uint16_t>, std::string> splitAddress(const std::string& address) {
    const auto colon = address.rfind(':');
    if (colon == std::string::npos) {
        return std::unexpected(std::format("bad realm address '{}'", address));
    }
    std::uint16_t port = 0;
    const std::string_view digits = std::string_view{address}.substr(colon + 1);
    if (std::from_chars(std::to_address(digits.begin()), std::to_address(digits.end()), port).ec != std::errc{}) {
        return std::unexpected(std::format("bad port in '{}'", address));
    }
    return std::pair{address.substr(0, colon), port};
}

} // namespace

HeaderCrypt::HeaderCrypt(const Sha1Digest& c2s, const Sha1Digest& s2c) : m_encrypt(c2s), m_decrypt(s2c) {
    m_encrypt.discard(kRc4Drop);
    m_decrypt.discard(kRc4Drop);
}

std::expected<HeaderCrypt, std::string> HeaderCrypt::create(const SessionKey& key) {
    auto c2s = hmacSha1(kClientToServerSeed, key);
    if (!c2s) {
        return std::unexpected("world: client header key: " + c2s.error());
    }
    auto s2c = hmacSha1(kServerToClientSeed, key);
    if (!s2c) {
        return std::unexpected("world: server header key: " + s2c.error());
    }
    return HeaderCrypt(*c2s, *s2c);
}

std::vector<AddonInfo> defaultAddons() {
    std::vector<AddonInfo> out;
    for (const char* name : {
             "Blizzard_AchievementUI",
             "Blizzard_ArenaUI",
             "Blizzard_AuctionUI",
             "Blizzard_BarbershopUI",
             "Blizzard_BattlefieldMinimap",
             "Blizzard_BindingUI",
             "Blizzard_Calendar",
             "Blizzard_CombatLog",
             "Blizzard_CombatText",
             "Blizzard_DebugTools",
             "Blizzard_GMChatUI",
             "Blizzard_GMSurveyUI",
             "Blizzard_GlyphUI",
             "Blizzard_GuildBankUI",
             "Blizzard_InspectUI",
             "Blizzard_ItemSocketingUI",
             "Blizzard_MacroUI",
             "Blizzard_RaidUI",
             "Blizzard_TalentUI",
             "Blizzard_TimeManager",
             "Blizzard_TokenUI",
             "Blizzard_TradeSkillUI",
             "Blizzard_TrainerUI",
         }) {
        out.push_back({.name = name});
    }
    return out;
}

std::expected<std::vector<std::uint8_t>, std::string> encodeAddonInfo(const std::vector<AddonInfo>& addons) {
    core::ByteWriter raw;
    raw.put(static_cast<std::uint32_t>(addons.size()));
    for (const auto& a : addons) {
        raw.cstring(a.name).put(static_cast<std::uint8_t>(a.enabled)).put(a.keyCrc).put(a.urlCrc);
    }
    raw.put(std::uint32_t{0x4B44953B}); // timestamp the original client sends (2010-01-06)

    uLongf compressedSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<std::uint8_t> out(4 + compressedSize);
    const auto rawSize = static_cast<std::uint32_t>(raw.size());
    std::memcpy(out.data(), &rawSize, 4);
    if (const int rc = compress2(std::span{out}.subspan(4).data(), &compressedSize, raw.data().data(),
                                 static_cast<uLong>(raw.size()), Z_DEFAULT_COMPRESSION);
        rc != Z_OK) {
        return std::unexpected(std::format("zlib compress failed ({})", rc));
    }
    out.resize(4 + compressedSize);
    return out;
}

WorldSession::WorldSession(TcpStream stream) : m_stream(std::move(stream)) {}
WorldSession::WorldSession(WorldSession&& other) noexcept
    : m_stream(std::move(other.m_stream)), m_crypt(std::move(other.m_crypt)), m_capture(std::move(other.m_capture)),
      m_broken(other.m_broken.load()) {}

WorldSession& WorldSession::operator=(WorldSession&& other) noexcept {
    if (this != &other) {
        m_stream = std::move(other.m_stream);
        m_crypt = std::move(other.m_crypt);
        m_capture = std::move(other.m_capture);
        m_broken = other.m_broken.load();
    }
    return *this;
}

void WorldSession::shutdown() {
    m_broken = true;
    m_stream.shutdown();
}
WorldSession::~WorldSession() = default;

std::expected<void, std::string> WorldSession::startCapture(const std::filesystem::path& path) {
    auto writer = CaptureFileWriter::create(path);
    if (!writer) {
        return std::unexpected(writer.error());
    }
    std::scoped_lock const lock(m_captureMutex);
    m_capture.emplace(std::move(*writer));
    return {};
}

void WorldSession::record(Direction dir, std::uint32_t opcode, std::span<const std::uint8_t> payload) {
    std::scoped_lock const lock(m_captureMutex);
    if (m_capture) {
        m_capture->append(dir, opcode, payload);
    }
}

std::expected<WorldSession, std::string> WorldSession::connect(const std::string& address, const std::string& account,
                                                               const SessionKey& key, const Options& options) {
    auto hostPort = splitAddress(address);
    if (!hostPort) {
        return std::unexpected(hostPort.error());
    }
    auto stream = TcpStream::connect(hostPort->first, hostPort->second, options.timeout);
    if (!stream) {
        return std::unexpected(stream.error());
    }
    WorldSession session(std::move(*stream));
    if (!options.capturePath.empty()) {
        if (auto c = session.startCapture(options.capturePath); !c) {
            log::warn("world: capture disabled: {}", c.error());
        }
    }

    // SMSG_AUTH_CHALLENGE: u32 1, u8 serverSeed[4], u8 seeds[32]
    auto challenge = session.receiveRaw();
    if (!challenge) {
        return std::unexpected(challenge.error());
    }
    if (challenge->opcode != opcode::SMSG_AUTH_CHALLENGE) {
        return std::unexpected(std::format("expected SMSG_AUTH_CHALLENGE, got {:#x}", challenge->opcode));
    }
    core::ByteReader cr(challenge->payload);
    cr.skip(4);
    auto serverSeed = cr.bytes(4);
    if (!serverSeed) {
        return std::unexpected("malformed SMSG_AUTH_CHALLENGE");
    }

    // CMSG_AUTH_SESSION
    std::array<std::uint8_t, 4> clientSeed{};
    if (auto r = randomBytes(clientSeed); !r) {
        return std::unexpected(std::format("world: client seed: {}", r.error()));
    }
    const std::array<std::uint8_t, 4> zero{};
    auto digest = sha1({core::asBytes(account), zero, clientSeed, *serverSeed, key});
    if (!digest) {
        return std::unexpected(std::format("world: auth digest: {}", digest.error()));
    }

    core::ByteWriter auth;
    auth.put(options.build).put(std::uint32_t{0}); // build, login server id
    auth.cstring(account);
    auth.put(std::uint32_t{0}).bytes(clientSeed);                          // login server type, client seed
    auth.put(std::uint32_t{0}).put(std::uint32_t{0}).put(options.realmId); // region, battlegroup, realm
    auth.put(std::uint64_t{0});                                            // DoS response
    auth.bytes(*digest);
    auto addonInfo = encodeAddonInfo(options.addons);
    if (!addonInfo) {
        return std::unexpected(addonInfo.error());
    }
    auth.bytes(*addonInfo);
    if (auto s = session.send(opcode::CMSG_AUTH_SESSION, auth.data()); !s) {
        return std::unexpected(s.error());
    }
    auto crypt = HeaderCrypt::create(key);
    if (!crypt) {
        return std::unexpected(crypt.error());
    }
    session.m_crypt = std::make_unique<HeaderCrypt>(*crypt);

    // Wait for SMSG_AUTH_RESPONSE; Warden data may arrive first.
    for (;;) {
        auto packet = session.receive();
        if (!packet) {
            return std::unexpected(packet.error());
        }
        if (packet->opcode != opcode::SMSG_AUTH_RESPONSE) {
            log::debug("world: pre-auth packet {:#x} ({} bytes)", packet->opcode, packet->payload.size());
            continue;
        }
        core::ByteReader r(packet->payload);
        const auto code = r.getOr<std::uint8_t>(0xFF);
        if (code == kAuthOk) {
            return session;
        }
        if (code == kAuthWaitQueue) {
            log::info("world: in login queue, position {}", r.getOr<std::uint32_t>(0));
            continue;
        }
        return std::unexpected(std::format("world server rejected the session (code {:#x})", code));
    }
}

std::expected<void, std::string> WorldSession::send(std::uint32_t opcode, std::span<const std::uint8_t> payload) {
    if (m_broken) {
        return std::unexpected("world session is broken (desynchronised); reconnect");
    }
    if (payload.size() > kMaxClientPayload) {
        return std::unexpected(std::format("payload of {} bytes exceeds the client packet limit", payload.size()));
    }
    // Client header: u16 big-endian size (opcode + payload), u32 opcode.
    std::array<std::uint8_t, 6> header{};
    const auto size = static_cast<std::uint16_t>(payload.size() + 4);
    header[0] = static_cast<std::uint8_t>(size >> 8);
    header[1] = static_cast<std::uint8_t>(size);
    std::memcpy(std::span{header}.subspan(2, sizeof(opcode)).data(), &opcode, sizeof(opcode));
    if (m_crypt) {
        m_crypt->encryptClientHeader(header);
    }

    std::vector<std::uint8_t> frame(header.begin(), header.end());
    frame.insert(frame.end(), payload.begin(), payload.end());
    if (auto s = m_stream.sendAll(frame); !s) {
        m_broken = true; // a partial send also desynchronises the encrypt stream
        return std::unexpected(s.error());
    }
    record(Direction::ClientToServer, opcode, payload);
    return {};
}

std::expected<WorldPacket, std::string> WorldSession::receiveRaw() {
    auto header = m_stream.recvExact(4);
    if (!header) {
        return std::unexpected(header.error());
    }
    const std::size_t size = (static_cast<std::size_t>((*header)[0]) << 8) | (*header)[1];
    WorldPacket p;
    p.opcode = static_cast<std::uint32_t>((*header)[2] | ((*header)[3] << 8));
    if (size < 2) {
        return std::unexpected("malformed server header");
    }
    auto body = m_stream.recvExact(size - 2);
    if (!body) {
        return std::unexpected(body.error());
    }
    p.payload = std::move(*body);
    record(Direction::ServerToClient, p.opcode, p.payload);
    return p;
}

std::expected<WorldPacket, std::string> WorldSession::receive() {
    if (m_broken) {
        return std::unexpected("world session is broken (desynchronised); reconnect");
    }
    if (!m_crypt) {
        return receiveRaw();
    }

    // Server header: [0x80|size>>16] size>>8, size, u16 opcode. The first byte tells
    // whether the large (5-byte) form is used, so decrypt it before reading the rest.
    auto first = m_stream.recvExact(1);
    if (!first) {
        if (first.error() != kReceiveTimedOut) {
            m_broken = true; // disconnects are final too
        }
        return std::unexpected(first.error());
    }
    // From here on a failure leaves the cipher mid-header: the session cannot recover.
    auto const fail = [this](const std::string& what) {
        m_broken = true;
        return std::unexpected(what);
    };
    m_crypt->decryptServerHeader(*first);
    const bool large = ((*first)[0] & 0x80) != 0;
    auto rest = m_stream.recvExact(large ? 4 : 3);
    if (!rest) {
        return fail(rest.error());
    }
    m_crypt->decryptServerHeader(*rest);

    std::size_t size = 0;
    std::uint32_t op = 0;
    if (large) {
        size = (static_cast<std::size_t>((*first)[0] & 0x7F) << 16) | (static_cast<std::size_t>((*rest)[0]) << 8) |
               (*rest)[1];
        op = static_cast<std::uint32_t>((*rest)[2] | ((*rest)[3] << 8));
    } else {
        size = (static_cast<std::size_t>((*first)[0]) << 8) | (*rest)[0];
        op = static_cast<std::uint32_t>((*rest)[1] | ((*rest)[2] << 8));
    }
    if (size < 2) {
        return fail("malformed server header");
    }

    WorldPacket p;
    p.opcode = op;
    if (size > 2) {
        auto body = m_stream.recvExact(size - 2);
        if (!body) {
            return fail(body.error());
        }
        p.payload = std::move(*body);
    }
    record(Direction::ServerToClient, p.opcode, p.payload);
    return p;
}

} // namespace ow::net
