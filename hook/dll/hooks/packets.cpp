// World-packet logger: records every unencrypted world packet in both directions to an
// .owpk capture (docs/protocol/capture-format.md).
//
//   client → server: NetClient::Send(CDataStore*) @ 0x00632B50, data = u32 opcode + body
//   server → client: NetClient::ProcessMessage(u32, CDataStore*, int) @ 0x00631FE0,
//                    data = u16 opcode + body (size header already stripped and decrypted)
//
// ClientServices::SendPacket @ 0x006B0B50 is tapped too: every send passes it before the
// connection-state gate in NetClient::Send, so it sees attempts the capture misses.
//
// Captures go to $OW_CAPTURE_DIR (tools/run-original.sh sets <repo>/captures) or ./captures.

#include "game_types.hpp"
#include "hooks.hpp"
#include "log.hpp"

#include "ow/formats/capture_format.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace owhook {

// The .owpk container is defined once, in a header shared with our own client (ow::net).
// This DLL is a separate 32-bit mingw build, so it includes the header rather than
// linking the module that also owns it.
namespace fcaps = ow::formats::owpk;

namespace {

constexpr std::uintptr_t kNetClientSend = 0x00632B50;
constexpr std::uintptr_t kNetClientProcessMessage = 0x00631FE0;
constexpr std::uintptr_t kClientServicesSendPacket = 0x006B0B50;

struct FileCloser {
    void operator()(std::FILE* f) const { std::fclose(f); }
};

class CaptureWriter {
public:
    void write(std::uint8_t direction, std::uint32_t opcode, const std::uint8_t* body, std::uint32_t size) {
        std::lock_guard lock(m_mutex);
        if (!m_file && !open()) return;
        const std::uint8_t header[4] = {direction, 0, 0, 0}; // u8 direction + u8 pad[3]
        const std::uint32_t fields[3] = {GetTickCount() - m_startTicks, opcode, size};
        static_assert(sizeof(header) + sizeof(fields) == fcaps::kRecordHeaderSize);
        std::fwrite(header, 1, sizeof(header), m_file.get());
        std::fwrite(fields, 1, sizeof(fields), m_file.get());
        if (size) std::fwrite(body, 1, size, m_file.get());
        std::fflush(m_file.get()); // keep complete records on disk if the game crashes
    }

private:
    bool open() {
        if (m_failed) return false;
        const char* dirEnv = std::getenv("OW_CAPTURE_DIR");
        std::filesystem::path dir = dirEnv && *dirEnv ? dirEnv : "captures";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);

        const std::time_t now = std::time(nullptr);
        char name[64];
        std::strftime(name, sizeof(name), "%Y-%m-%d-%H%M%S.owpk", std::localtime(&now));
        const auto path = dir / name;
        m_file.reset(std::fopen(path.string().c_str(), "wb"));
        if (!m_file) {
            log::print("packets: cannot create {}", path.string());
            m_failed = true;
            return false;
        }
        m_startTicks = GetTickCount();
        const std::uint32_t header[4] = {fcaps::kMagic, fcaps::kVersion, fcaps::kDefaultBuild,
                                         static_cast<std::uint32_t>(now)};
        static_assert(sizeof(header) == fcaps::kHeaderSize);
        std::fwrite(header, 1, sizeof(header), m_file.get());
        log::print("packets: capturing to {}", path.string());
        return true;
    }

    std::mutex m_mutex;
    std::unique_ptr<std::FILE, FileCloser> m_file;
    DWORD m_startTicks = 0;
    bool m_failed = false;
};

CaptureWriter g_capture;

// NetClient connection state (+0x534); NetClient::Send only transmits in state 5.
constexpr std::uintptr_t kNetClientStateOffset = 0x534;
constexpr int kStateAuthenticated = 5;

// NetClient::Send(CDataStore* msg)
// Return values are passed through as int even where the decompiler says void: whatever the
// original leaves in EAX may be consumed by callers (ProcessMessage tail-calls the opcode
// handler, so it returns the handler's result). Dropping it broke world login (2026-10-10).
using SendFn = int(__fastcall*)(void* self, void* edx, CDataStore* msg); // == __thiscall(self, msg)
SendFn s_send = nullptr;

// The opcode at the read position of a message (u32 for sends, u16 for received ones), if the
// store holds one.
template <typename T> std::optional<T> peekOpcode(const CDataStore* msg) {
    if (!msg || msg->size < msg->read + sizeof(T)) return std::nullopt;
    T opcode = 0;
    std::memcpy(&opcode, dataAt(*msg, msg->read), sizeof(T));
    return opcode;
}

// A set of opcodes from a comma-separated hex list in the environment. Parsed once, on first
// use: the hooks run for every packet.
class OpcodeFilter {
public:
    // `oneMeansAll`: the value "1" selects every opcode instead of opcode 0x1.
    static OpcodeFilter fromEnv(const char* name, bool oneMeansAll) {
        OpcodeFilter f;
        const char* env = std::getenv(name);
        if (!env || !*env) return f;
        if (oneMeansAll && std::strcmp(env, "1") == 0) {
            f.m_all = true;
            return f;
        }
        for (const char* p = env; *p;) {
            char* end = nullptr;
            const auto v = std::strtoul(p, &end, 16);
            if (end == p) break;
            f.m_opcodes.push_back(static_cast<std::uint32_t>(v));
            p = *end ? end + 1 : end;
        }
        return f;
    }
    bool matches(std::uint32_t opcode) const { return m_all || std::ranges::contains(m_opcodes, opcode); }

private:
    bool m_all = false;
    std::vector<std::uint32_t> m_opcodes;
};

// Opcodes whose sender we want to identify: logs a return-address backtrace when sent.
// $OW_TRACE_OPCODES, e.g. "4B" for CMSG_LOGOUT_REQUEST.
const OpcodeFilter& tracedOpcodes() {
    static const OpcodeFilter filter = OpcodeFilter::fromEnv("OW_TRACE_OPCODES", false);
    return filter;
}

// $OW_SEND_LOG=1 taps every send; a hex list taps only those opcodes. Off by default: a full
// session sends thousands of packets.
const OpcodeFilter& loggedSends() {
    static const OpcodeFilter filter = OpcodeFilter::fromEnv("OW_SEND_LOG", true);
    return filter;
}

// $OW_RECV_LOG=hexlist logs each of those opcodes as it is handled (its tick and the start of its body), into the
// same log as the anim trace (T-0631: a swing's start against its SMSG_ATTACKERSTATEUPDATE).
const OpcodeFilter& loggedReceives() {
    static const OpcodeFilter filter = OpcodeFilter::fromEnv("OW_RECV_LOG", true);
    return filter;
}

// ClientServices::s_currentConnection (0x00C79CF4) - the NetClient the world socket lives on.
// The image is never relocated (fixed base 0x400000), so the absolute address is fine.
int connectionState() {
    constexpr std::uintptr_t kCurrentConnection = 0x00C79CF4;
    const auto* connection = *reinterpret_cast<void* const*>(kCurrentConnection);
    if (!connection) return -1;
    return *reinterpret_cast<const int*>(static_cast<const std::uint8_t*>(connection) + kNetClientStateOffset);
}

std::string hexBody(const std::uint8_t* data, std::uint32_t size, std::uint32_t limit) {
    std::string out;
    for (std::uint32_t i = 0; i < size && i < limit; ++i) std::format_to(std::back_inserter(out), "{:02x}", data[i]);
    if (size > limit) out += "...";
    return out;
}

// Wow.exe is built without frame pointers, so scan the stack for values that point into
// its .text section: a heuristic list of likely return addresses (innermost first).
//
// The scan is clamped to this thread's committed stack (TEB StackLimit/StackBase, fs:[8]/fs:[4]).
// Without that it reads 16 KB above the frame, which faults with ERROR_ACCESS_VIOLATION inside
// the hook when the call chain is shallow - seen 2026-10-13, it killed the client on the first
// traced send of a login.
void logBacktrace(std::uint32_t opcode) {
    constexpr std::uintptr_t kTextBegin = 0x00401000, kTextEnd = 0x009DE3B3;
    const auto frame = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
    const std::uintptr_t stackBase = __readfsdword(0x04);
    const std::uintptr_t stackLimit = __readfsdword(0x08);
    if (frame < stackLimit || frame >= stackBase) return; // not on a sane stack: skip the scan
    const auto* sp = reinterpret_cast<const std::uintptr_t*>(frame);
    const std::size_t words = std::min<std::size_t>(2048, (stackBase - frame) / sizeof(*sp));
    std::string text;
    int found = 0;
    for (std::size_t i = 0; i < words && found < 24; ++i) {
        const auto v = sp[i];
        if (v >= kTextBegin && v < kTextEnd) {
            text += std::format(" {:#010x}", v);
            ++found;
        }
    }
    log::print("packets: send {:#x} stack scan:{}", opcode, text);
}

int __fastcall send(void* self, void* /*edx*/, CDataStore* msg) {
    const int state = *reinterpret_cast<const int*>(static_cast<const std::uint8_t*>(self) + kNetClientStateOffset);
    if (const auto opcode = peekOpcode<std::uint32_t>(msg); state == kStateAuthenticated && opcode) {
        g_capture.write(0, *opcode, dataAt(*msg, msg->read + 4), msg->size - msg->read - 4);
        if (tracedOpcodes().matches(*opcode)) logBacktrace(*opcode);
    }
    return s_send(self, nullptr, msg);
}

// NetClient::ProcessMessage(u32 unknown, CDataStore* msg, int unknown2)
using ProcessMessageFn = int(__fastcall*)(void* self, void* edx, std::uint32_t a, CDataStore* msg, int b);
ProcessMessageFn s_processMessage = nullptr;

int __fastcall processMessage(void* self, void* /*edx*/, std::uint32_t a, CDataStore* msg, int b) {
    if (const auto opcode = peekOpcode<std::uint16_t>(msg)) {
        g_capture.write(1, *opcode, dataAt(*msg, msg->read + 2), msg->size - msg->read - 2);
        if (loggedReceives().matches(*opcode)) {
            const std::uint32_t bodySize = msg->size - msg->read - 2;
            log::print("packets: recv {:#x} t={} body={}", *opcode, GetTickCount(),
                       hexBody(dataAt(*msg, msg->read + 2), bodySize, 32));
        }
    }
    return s_processMessage(self, nullptr, a, msg, b);
}

// ClientServices::SendPacket(CDataStore* msg) @ 0x006B0B50
//
// The universal "send this buffer" entry point: 100+ call sites funnel through it and it forwards
// to NetClient::Send on the global connection (0x00C79CF4). Tapping it here rather than in
// NetClient::Send shows packets the connection state gate would swallow, and the caller is one
// frame closer to the code that built the buffer.
//
//   OW_SEND_LOG=1        log every send (opcode, CDataStore layout, connection state, body)
//   OW_SEND_LOG=hexlist  log only those opcodes
// Body bytes are capped at 64 unless the opcode is in OW_TRACE_OPCODES, which dumps it all and
// adds the stack scan.
using SendPacketFn = void(__cdecl*)(CDataStore*);
SendPacketFn s_sendPacket = nullptr;

void logSend(const CDataStore& msg, std::uint32_t opcode) {
    const bool trace = tracedOpcodes().matches(opcode);
    if (!trace && !loggedSends().matches(opcode)) return;
    const std::uint32_t bodySize = msg.size - msg.read - 4;
    log::print("packets: sendPacket {:#x} body={} store[base={:#x} alloc={} size={} read={}] state={} body={}", opcode,
               bodySize, msg.base, msg.alloc, msg.size, msg.read, connectionState(),
               hexBody(dataAt(msg, msg.read + 4), bodySize, trace ? 512 : 64));
    if (trace) logBacktrace(opcode);
}

void __cdecl sendPacket(CDataStore* msg) {
    if (const auto opcode = peekOpcode<std::uint32_t>(msg)) logSend(*msg, *opcode);
    s_sendPacket(msg);
}

} // namespace

bool installPacketHooks() {
    return hooks::attach("NetClient::Send", kNetClientSend, &send, &s_send) &&
           hooks::attach("NetClient::ProcessMessage", kNetClientProcessMessage, &processMessage, &s_processMessage) &&
           hooks::attach("ClientServices::SendPacket", kClientServicesSendPacket, &sendPacket, &s_sendPacket);
}

} // namespace owhook
