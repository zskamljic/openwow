// World-packet logger: records every unencrypted world packet in both directions to an
// .owpk capture (docs/protocol/capture-format.md).
//
//   client → server: NetClient::Send(CDataStore*) @ 0x00632B50, data = u32 opcode + body
//   server → client: NetClient::ProcessMessage(u32, CDataStore*, int) @ 0x00631FE0,
//                    data = u16 opcode + body (size header already stripped and decrypted)
//
// Captures go to $OW_CAPTURE_DIR (tools/run-original.sh sets <repo>/captures) or ./captures.

#include "game_types.hpp"
#include "hooks.hpp"
#include "log.hpp"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

namespace owhook {
namespace {

constexpr std::uintptr_t kNetClientSend = 0x00632B50;
constexpr std::uintptr_t kNetClientProcessMessage = 0x00631FE0;

struct FileCloser {
    void operator()(std::FILE* f) const { std::fclose(f); }
};

class CaptureWriter {
public:
    void write(std::uint8_t direction, std::uint32_t opcode, const std::uint8_t* body, std::uint32_t size) {
        std::lock_guard lock(m_mutex);
        if (!m_file && !open()) return;
        const std::uint8_t header[4] = {direction, 0, 0, 0};
        const std::uint32_t fields[3] = {GetTickCount() - m_startTicks, opcode, size};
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
        const std::uint32_t header[4] = {0x4B50574F /* OWPK */, 1 /* version, reserved */, 12340,
                                         static_cast<std::uint32_t>(now)};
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

// NetClient::Send(CDataStore* msg)
// Return values are passed through as int even where the decompiler says void: whatever the
// original leaves in EAX may be consumed by callers (ProcessMessage tail-calls the opcode
// handler, so it returns the handler's result). Dropping it broke world login (2026-10-10).
using SendFn = int(__fastcall*)(void* self, void* edx, CDataStore* msg); // == __thiscall(self, msg)
SendFn s_send = nullptr;

// Opcodes whose sender we want to identify: logs a return-address backtrace when sent.
// Comma-separated hex list in $OW_TRACE_OPCODES (e.g. "4B" for CMSG_LOGOUT_REQUEST).
bool traced(std::uint32_t opcode) {
    const char* env = std::getenv("OW_TRACE_OPCODES");
    if (!env) return false;
    for (const char* p = env; *p;) {
        char* end = nullptr;
        const auto v = std::strtoul(p, &end, 16);
        if (end == p) break;
        if (v == opcode) return true;
        p = *end ? end + 1 : end;
    }
    return false;
}

// Wow.exe is built without frame pointers, so scan the stack for values that point into
// its .text section: a heuristic list of likely return addresses (innermost first).
void logBacktrace(std::uint32_t opcode) {
    constexpr std::uintptr_t kTextBegin = 0x00401000, kTextEnd = 0x009DE3B3;
    const auto* sp = static_cast<const std::uintptr_t*>(__builtin_frame_address(0));
    std::string text;
    int found = 0;
    for (int i = 0; i < 2048 && found < 24; ++i) {
        const auto v = sp[i];
        if (v >= kTextBegin && v < kTextEnd) {
            text += std::format(" {:#010x}", v);
            ++found;
        }
    }
    log::print("packets: send {:#x} stack scan:{}", opcode, text);
}

// NetClient connection state (+0x534); NetClient::Send only transmits in state 5.
constexpr std::uintptr_t kNetClientStateOffset = 0x534;
constexpr int kStateAuthenticated = 5;

int __fastcall send(void* self, void* /*edx*/, CDataStore* msg) {
    const int state = *reinterpret_cast<const int*>(static_cast<const std::uint8_t*>(self) + kNetClientStateOffset);
    if (state == kStateAuthenticated && msg && msg->size >= msg->read + 4) {
        std::uint32_t opcode = 0;
        std::memcpy(&opcode, dataAt(*msg, msg->read), 4);
        g_capture.write(0, opcode, dataAt(*msg, msg->read + 4), msg->size - msg->read - 4);
        if (traced(opcode)) logBacktrace(opcode);
    }
    return s_send(self, nullptr, msg);
}

// NetClient::ProcessMessage(u32 unknown, CDataStore* msg, int unknown2)
using ProcessMessageFn = int(__fastcall*)(void* self, void* edx, std::uint32_t a, CDataStore* msg, int b);
ProcessMessageFn s_processMessage = nullptr;

int __fastcall processMessage(void* self, void* /*edx*/, std::uint32_t a, CDataStore* msg, int b) {
    if (msg && msg->size >= msg->read + 2) {
        std::uint16_t opcode = 0;
        std::memcpy(&opcode, dataAt(*msg, msg->read), 2);
        g_capture.write(1, opcode, dataAt(*msg, msg->read + 2), msg->size - msg->read - 2);
    }
    return s_processMessage(self, nullptr, a, msg, b);
}

} // namespace

bool installPacketHooks() {
    return hooks::attach("NetClient::Send", kNetClientSend, &send, &s_send) &&
           hooks::attach("NetClient::ProcessMessage", kNetClientProcessMessage, &processMessage, &s_processMessage);
}

} // namespace owhook
