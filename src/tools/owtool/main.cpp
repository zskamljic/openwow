// owtool — developer swiss-army knife for inspecting client data.
//
//   owtool [--client DIR] mpq archives            list mounted archives in priority order
//   owtool [--client DIR] mpq ls <mask>           list files matching a wildcard mask
//   owtool [--client DIR] mpq cat <path>          write a file's bytes to stdout
//   owtool [--client DIR] mpq extract <path> <out>
//   owtool pkt dump <capture.owpk> [--hex] [--opcodes Opcodes.h]
//
// The client directory defaults to $OPENWOW_CLIENT_DIR. Opcode names for `pkt dump` are
// parsed at runtime from $OPENWOW_OPCODES_H (default: AzerothCore's Opcodes.h).

#include "ow/core/log.hpp"
#include "ow/net/capture.hpp"
#include "ow/vfs/filesystem.hpp"

#include <cstdio>
#include <print>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace {

int usage() {
    std::println(stderr, "usage: owtool [--client DIR] [-v] mpq (archives | ls <mask> | cat <path> | extract <path> <out>)\n"
                         "       owtool pkt dump <file.owpk> [--hex] [--opcodes Opcodes.h]");
    return 2;
}

int runMpq(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.empty()) return usage();
    const auto& cmd = args[0];
    if (cmd == "archives") {
        for (const auto& p : fs.mountedArchives()) std::println("{}", p.string());
        return 0;
    }
    if (cmd == "ls" && args.size() == 2) {
        fs.list(args[1], [](std::string_view name) {
            std::println("{}", name);
        });
        return 0;
    }
    if ((cmd == "cat" && args.size() == 2) || (cmd == "extract" && args.size() == 3)) {
        auto data = fs.read(args[1]);
        if (!data) {
            ow::log::error("cannot read {}", args[1]);
            return 1;
        }
        if (cmd == "cat") {
            std::fwrite(data->data(), 1, data->size(), stdout);
        } else {
            std::ofstream out(args[2], std::ios::binary);
            out.write(reinterpret_cast<const char*>(data->data()), static_cast<std::streamsize>(data->size()));
        }
        return 0;
    }
    return usage();
}

void hexdump(const std::vector<std::uint8_t>& bytes) {
    for (std::size_t row = 0; row < bytes.size(); row += 16) {
        std::string hex, ascii;
        for (std::size_t i = row; i < row + 16; ++i) {
            if (i < bytes.size()) {
                hex += std::format("{:02x} ", bytes[i]);
                ascii += (bytes[i] >= 32 && bytes[i] < 127) ? static_cast<char>(bytes[i]) : '.';
            } else {
                hex += "   ";
            }
        }
        std::println("    {:04x}  {} {}", row, hex, ascii);
    }
}

int runPkt(const std::vector<std::string>& args) {
    if (args.size() < 2 || args[0] != "dump") return usage();
    bool hex = false;
    const char* env = std::getenv("OPENWOW_OPCODES_H");
    std::string opcodesPath = env ? env : std::string(std::getenv("HOME") ? std::getenv("HOME") : "") +
                                              "/git/cpp/azerothcore-wotlk/src/server/game/Server/Protocol/Opcodes.h";
    for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--hex") hex = true;
        else if (args[i] == "--opcodes" && i + 1 < args.size()) opcodesPath = args[++i];
        else return usage();
    }

    auto capture = ow::net::readCapture(args[1]);
    if (!capture) {
        ow::log::error("{}", capture.error());
        return 1;
    }
    auto names = ow::net::loadOpcodeNames(opcodesPath);
    if (!names) ow::log::warn("opcode names unavailable ({}): {}", opcodesPath, names.error());

    std::println("# build {}, {} packets", capture->build, capture->packets.size());
    for (const auto& p : capture->packets) {
        std::string name = "?";
        if (names) {
            if (auto it = names->find(p.opcode); it != names->end()) name = it->second;
        }
        std::println("{:>9.3f}s {} 0x{:03X} {:<40} {:>6} bytes", p.timeMs / 1000.0,
                     p.direction == ow::net::Direction::ClientToServer ? "C>S" : "S>C", p.opcode, name,
                     p.payload.size());
        if (hex) hexdump(p.payload);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::string clientDir = std::getenv("OPENWOW_CLIENT_DIR") ? std::getenv("OPENWOW_CLIENT_DIR") : "";
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--client" && i + 1 < argc) clientDir = argv[++i];
        else if (a == "-v") ow::log::setLevel(ow::log::Level::Debug);
        else args.push_back(std::move(a));
    }
    if (args.empty()) return usage();
    if (args[0] == "pkt") return runPkt({args.begin() + 1, args.end()});
    if (clientDir.empty()) {
        ow::log::error("no client directory: pass --client or set OPENWOW_CLIENT_DIR");
        return 2;
    }

    ow::vfs::FileSystem fs;
    if (fs.mountClient(clientDir) == 0) return 1;

    if (args[0] == "mpq") return runMpq(fs, {args.begin() + 1, args.end()});
    return usage();
}
