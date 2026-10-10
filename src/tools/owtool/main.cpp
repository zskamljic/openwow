// owtool — developer swiss-army knife for inspecting client data.
//
//   owtool [--client DIR] mpq archives            list mounted archives in priority order
//   owtool [--client DIR] mpq ls <mask>           list files matching a wildcard mask
//   owtool [--client DIR] mpq cat <path>          write a file's bytes to stdout
//   owtool [--client DIR] mpq extract <path> <out>
//
// The client directory defaults to $OPENWOW_CLIENT_DIR.

#include "ow/core/log.hpp"
#include "ow/vfs/filesystem.hpp"

#include <cstdio>
#include <print>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace {

int usage() {
    std::println(stderr, "usage: owtool [--client DIR] [-v] mpq (archives | ls <mask> | cat <path> | extract <path> <out>)");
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
    if (clientDir.empty()) {
        ow::log::error("no client directory: pass --client or set OPENWOW_CLIENT_DIR");
        return 2;
    }

    ow::vfs::FileSystem fs;
    if (fs.mountClient(clientDir) == 0) return 1;

    if (args[0] == "mpq") return runMpq(fs, {args.begin() + 1, args.end()});
    return usage();
}
