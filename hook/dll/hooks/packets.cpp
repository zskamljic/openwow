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
using SendFn = void(__fastcall*)(void* self, void* edx, CDataStore* msg); // == __thiscall(self, msg)
SendFn s_send = nullptr;

void __fastcall send(void* self, void* /*edx*/, CDataStore* msg) {
    if (msg && msg->size >= msg->read + 4) {
        std::uint32_t opcode = 0;
        std::memcpy(&opcode, dataAt(*msg, msg->read), 4);
        g_capture.write(0, opcode, dataAt(*msg, msg->read + 4), msg->size - msg->read - 4);
    }
    s_send(self, nullptr, msg);
}

// NetClient::ProcessMessage(u32 unknown, CDataStore* msg, int unknown2)
using ProcessMessageFn = void(__fastcall*)(void* self, void* edx, std::uint32_t a, CDataStore* msg, int b);
ProcessMessageFn s_processMessage = nullptr;

void __fastcall processMessage(void* self, void* /*edx*/, std::uint32_t a, CDataStore* msg, int b) {
    if (msg && msg->size >= msg->read + 2) {
        std::uint16_t opcode = 0;
        std::memcpy(&opcode, dataAt(*msg, msg->read), 2);
        g_capture.write(1, opcode, dataAt(*msg, msg->read + 2), msg->size - msg->read - 2);
    }
    s_processMessage(self, nullptr, a, msg, b);
}

} // namespace

bool installPacketHooks() {
    return hooks::attach("NetClient::Send", kNetClientSend, &send, &s_send) &&
           hooks::attach("NetClient::ProcessMessage", kNetClientProcessMessage, &processMessage, &s_processMessage);
}

} // namespace owhook
