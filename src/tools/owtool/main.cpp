// owtool — developer swiss-army knife for inspecting client data.
//
//   owtool [--client DIR] mpq archives            list mounted archives in priority order
//   owtool [--client DIR] mpq ls <mask>           list files matching a wildcard mask
//   owtool [--client DIR] mpq cat <path>          write a file's bytes to stdout
//   owtool [--client DIR] mpq extract <path> <out>
//   owtool pkt dump <capture.owpk> [--hex] [--opcodes Opcodes.h]
//   owtool pkt updates <capture.owpk> [-v]     parse every (compressed) update object, report failures
//   owtool pkt gameobjects <capture.owpk>      list created gameobjects (display, position, rotations)
//   owtool auth [--host H] [--port P] --user U --pass P   log in (SRP6) and list realms
//   owtool blp info <mpq-path>
//   owtool blp topng <mpq-path> <out.png> [--level N]
//   owtool blp scan <mask> [--limit N]
//   owtool [--client DIR] dbc dump <name> [--csv]   dump a DBC (schema-aware)
//   owtool [--client DIR] dbc headers              list every DBC with record/field counts
//
// The client directory defaults to $OPENWOW_CLIENT_DIR. Opcode names for `pkt dump` are
// parsed at runtime from $OPENWOW_OPCODES_H (default: AzerothCore's Opcodes.h).

#include "ow/core/args.hpp"
#include "ow/core/file.hpp"
#include "ow/core/log.hpp"
#include "ow/db/dbc.hpp"
#include "ow/net/auth_client.hpp"
#include "ow/net/capture.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/vfs/filesystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <print>
#include <string>
#include <vector>

namespace {

int usage() {
    std::println(stderr,
                 "usage: owtool [--client DIR] [-v] mpq (archives | ls <mask> | cat <path> | extract <path> <out>)\n"
                 "       owtool pkt dump <file.owpk> [--hex] [--opcodes Opcodes.h]\n"
                 "       owtool pkt updates <file.owpk>\n"
                 "       owtool pkt gameobjects <file.owpk>\n"
                 "       owtool auth [--host H] [--port P] --user U --pass P\n"
                 "       owtool blp info <mpq-path>\n"
                 "       owtool blp topng <mpq-path> <out.png> [--level N]\n"
                 "       owtool blp scan <mask> [--limit N]\n"
                 "       owtool m2 (particles <mpq-path> | scan <mask>)\n"
                 "       owtool [--client DIR] [-v] dbc (dump <name> [--csv] | headers)");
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
        fs.list(args[1], [](std::string_view name) { std::println("{}", name); });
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
            if (auto written = ow::core::writeFile(args[2], *data); !written) {
                std::println(stderr, "{}", written.error());
                return 1;
            }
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

int runPktUpdates(const std::string& path) {
    auto capture = ow::net::readCapture(path);
    if (!capture) {
        ow::log::error("{}", capture.error());
        return 1;
    }
    namespace op = ow::net::opcode;
    ow::object::ObjectManager objects;
    std::size_t packets = 0, blocks = 0, failures = 0;
    for (const auto& p : capture->packets) {
        if (p.direction != ow::net::Direction::ServerToClient ||
            (p.opcode != op::SMSG_UPDATE_OBJECT && p.opcode != op::SMSG_COMPRESSED_UPDATE_OBJECT))
            continue;
        ++packets;
        auto parsed = ow::net::parseUpdatePacket(p.opcode, p.payload);
        if (!parsed) {
            std::println("{:>9.3f}s parse failed ({} bytes): {}", p.timeMs / 1000.0, p.payload.size(), parsed.error());
            ++failures;
            continue;
        }
        blocks += parsed->size();
        objects.apply(*parsed);
    }
    const auto& st = objects.stats();
    std::println("{} update packets, {} blocks, {} failures", packets, blocks, failures);
    std::println("objects: {} live, {} created, {} value updates, {} movement updates, {} destroyed, {} unknown guids",
                 objects.size(), st.created, st.updated, st.moved, st.destroyed, st.unknownGuid);
    std::println("active player guid {:#x}", objects.activePlayer());
    return failures == 0 ? 0 : 1;
}

// Every gameobject the capture creates: entry, display id, position, the orientation float, the
// packed rotation (unpacked, with its yaw) and the parent rotation field - to check what the client
// is given to place them.
int runPktGameObjects(const std::string& path) {
    auto capture = ow::net::readCapture(path);
    if (!capture) {
        ow::log::error("{}", capture.error());
        return 1;
    }
    namespace op = ow::net::opcode;
    namespace uf = ow::net::uf;
    for (const auto& p : capture->packets) {
        if (p.direction != ow::net::Direction::ServerToClient ||
            (p.opcode != op::SMSG_UPDATE_OBJECT && p.opcode != op::SMSG_COMPRESSED_UPDATE_OBJECT))
            continue;
        auto parsed = ow::net::parseUpdatePacket(p.opcode, p.payload);
        if (!parsed) continue;
        for (const auto& b : *parsed) {
            if (b.objectType != ow::net::ObjectTypeId::GameObject || !b.movement) continue;
            ow::object::Object o(b.guid, b.objectType);
            o.applyValues(b.values);
            const auto& m = *b.movement;
            const auto pos = m.position.value_or(ow::net::Vec3{});
            const auto q = ow::net::unpackRotation(m.rotation.value_or(0));
            const float yaw = std::atan2(2.0f * (q.w * q.z + q.x * q.y), 1.0f - 2.0f * (q.y * q.y + q.z * q.z));
            std::println(
                "{:#x} entry {} display {} at ({:.1f}, {:.1f}, {:.1f}) o {:.3f} | rot ({:.3f}, {:.3f}, {:.3f}, "
                "{:.3f}) yaw {:.3f} | parent ({:.3f}, {:.3f}, {:.3f}, {:.3f}) | bytes1 {:#010x}",
                b.guid, o.u32(uf::OBJECT_FIELD_ENTRY), o.u32(uf::GAMEOBJECT_DISPLAYID), pos.x, pos.y, pos.z,
                m.orientation, q.x, q.y, q.z, q.w, yaw, o.f32(uf::GAMEOBJECT_PARENTROTATION),
                o.f32(uf::GAMEOBJECT_PARENTROTATION + 1), o.f32(uf::GAMEOBJECT_PARENTROTATION + 2),
                o.f32(uf::GAMEOBJECT_PARENTROTATION + 3), o.u32(uf::GAMEOBJECT_BYTES_1));
        }
    }
    return 0;
}

int runPkt(const std::vector<std::string>& args) {
    if (args.size() == 2 && args[0] == "updates") return runPktUpdates(args[1]);
    if (args.size() == 2 && args[0] == "gameobjects") return runPktGameObjects(args[1]);
    if (args.size() < 2 || args[0] != "dump") return usage();
    bool hex = false;
    const char* env = std::getenv("OPENWOW_OPCODES_H");
    std::string opcodesPath = env ? env
                                  : std::string(std::getenv("HOME") ? std::getenv("HOME") : "") +
                                        "/git/cpp/azerothcore-wotlk/src/server/game/Server/Protocol/Opcodes.h";
    for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--hex")
            hex = true;
        else if (args[i] == "--opcodes" && i + 1 < args.size())
            opcodesPath = args[++i];
        else
            return usage();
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

int runAuth(const std::vector<std::string>& args) {
    std::string host = "127.0.0.1", user, pass;
    std::uint16_t port = 3724;
    // ArgParser wants (argc, argv), so bridge the already-split vector. It also catches a flag
    // with no value, which the old `args.size() % 2` guard only caught by accident of parity.
    std::vector<const char*> argv{"owtool auth"};
    for (const auto& a : args) argv.push_back(a.c_str());
    ow::core::ArgParser p(static_cast<int>(argv.size()), argv.data());
    while (p.next()) {
        if (p.is("--host"))
            host = p.text();
        else if (p.is("--port"))
            port = p.asPort(port);
        else if (p.is("--user"))
            user = p.text();
        else if (p.is("--pass"))
            pass = p.text();
        else
            p.fail("unknown option");
    }
    if (p.failed()) {
        ow::log::error("{}", p.what());
        return usage();
    }
    if (user.empty()) return usage();

    auto client = ow::net::AuthClient::login(host, port, user, pass);
    if (!client) {
        ow::log::error("{}", client.error().message);
        return 1;
    }
    std::println("logged in as {}", client->username());
    auto realms = client->requestRealmList();
    if (!realms) {
        ow::log::error("{}", realms.error().message);
        return 1;
    }
    for (const auto& r : *realms) {
        std::println("realm {:>3} {:<24} {:<22} type={} flags={:#04x} locked={} pop={:.2f} chars={} tz={}", r.id,
                     r.name, r.address, r.type, r.flags, r.locked, r.population, r.characters, r.timezone);
    }
    return 0;
}

std::string normalizeDbcPath(std::string_view name) {
    std::string path(name);
    if (!path.ends_with(".dbc") && !path.ends_with(".DBC")) {
        path += ".dbc";
    }
    if (!path.contains('/') && !path.contains('\\')) {
        path = "DBFilesClient\\" + path;
    }
    return path;
}

std::string_view dbcErrorName(ow::db::DbcError e) {
    switch (e) {
    case ow::db::DbcError::TooSmall: return "TooSmall";
    case ow::db::DbcError::BadMagic: return "BadMagic";
    case ow::db::DbcError::SizeMismatch: return "SizeMismatch";
    case ow::db::DbcError::BadStringOffset: return "BadStringOffset";
    }
    return "";
}

int dbcHeaders(const ow::vfs::FileSystem& fs) {
    std::vector<std::string> dbcFiles;
    fs.list("DBFilesClient\\*.dbc", [&](std::string_view name) { dbcFiles.emplace_back(name); });
    std::ranges::sort(dbcFiles);

    std::println("{:<45} {:>8} {:>6} {:>8} {:>10}", "Name", "records", "fields", "rec_size", "str_block");
    std::println("{}", std::string(82, '-'));

    for (const auto& path : dbcFiles) {
        auto data = fs.read(path);
        if (!data) {
            std::println("{:<45} ERROR (read)", path);
            continue;
        }
        auto dbc = ow::db::DbcFile::load(std::move(*data));
        if (!dbc) {
            std::println("{:<45} ERROR ({}) size={}", path, dbcErrorName(dbc.error()), data ? data->size() : 0);
            continue;
        }
        std::string shortName = path;
        if (shortName.starts_with("DBFilesClient\\")) shortName = shortName.substr(14);
        std::println("{:<45} {:>8} {:>6} {:>8} {:>10}", shortName, dbc->recordCount(), dbc->fieldCount(),
                     dbc->recordSize(), dbc->stringBlockSize());
    }
    return 0;
}

int dbcInfo(const ow::vfs::FileSystem& fs, std::string_view name) {
    const std::string path = normalizeDbcPath(name);
    auto data = fs.read(path);
    if (!data) {
        ow::log::error("cannot read {}", path);
        return 1;
    }
    std::println("File: {}, size: {} bytes", path, data->size());
    if (data->size() < 20) return 0;
    uint32_t magic, recCount, fCount, rSize, strSize;
    std::memcpy(&magic, data->data(), 4);
    std::memcpy(&recCount, data->data() + 4, 4);
    std::memcpy(&fCount, data->data() + 8, 4);
    std::memcpy(&rSize, data->data() + 12, 4);
    std::memcpy(&strSize, data->data() + 16, 4);
    char magicStr[5] = {0};
    std::memcpy(magicStr, &magic, 4);
    std::println("  magic: '{}' (0x{:08x})", magicStr, magic);
    std::println("  records: {}", recCount);
    std::println("  fields: {}", fCount);
    std::println("  record_size: {}", rSize);
    std::println("  string_block_size: {}", strSize);
    size_t expected = 20 + static_cast<size_t>(recCount) * rSize + strSize;
    std::println("  expected total size: {}", expected);
    std::println("  size delta: {}", static_cast<int64_t>(data->size()) - static_cast<int64_t>(expected));
    return 0;
}

// The dump guesses which 4-byte fields are strings: a value that is a valid offset into the string
// block pointing at printable text (field 0 is always the row id). T-0094 replaces the guess.
std::optional<std::string_view> guessedString(const ow::db::RecordView& rec, std::uint32_t field,
                                              std::uint32_t stringBlockSize) {
    const uint32_t val = rec.getUInt32(field * 4);
    if (field == 0 || val == 0 || val >= stringBlockSize) return std::nullopt;
    const std::string_view str = rec.getString(field * 4);
    const bool printable = !str.empty() && std::ranges::none_of(str, [](char c) {
        return static_cast<unsigned char>(c) < 32 && c != '\t';
    });
    return printable ? std::optional(str) : std::nullopt;
}

// One record: CSV (comma-separated, strings quoted) or text (space-prefixed fields after the index).
void dumpRecord(const ow::db::DbcFile& dbc, uint32_t i, bool csv) {
    const auto rec = dbc.record(i);
    const uint32_t fCount = dbc.fieldCount();
    const bool uniform32 = fCount > 0 && dbc.recordSize() == fCount * 4; // uniformly 4-byte fields
    if (!csv) std::print("[{:>4}] ", i);
    const auto separator = [&](std::size_t n) { return csv ? (n > 0 ? "," : "") : " "; };
    if (uniform32) {
        for (uint32_t f = 0; f < fCount; ++f) {
            if (const auto str = guessedString(rec, f, dbc.stringBlockSize()))
                std::print("{}\"{}\"", separator(f), *str);
            else
                std::print("{}{}", separator(f), rec.getUInt32(f * 4));
        }
    } else { // non-uniform: hex bytes
        for (size_t b = 0; b < rec.size(); ++b) std::print("{}{:02x}", separator(b), rec.raw()[b]);
    }
    std::println("");
}

int dbcDump(const ow::vfs::FileSystem& fs, std::string_view name, bool csv) {
    const std::string path = normalizeDbcPath(name);
    auto data = fs.read(path);
    if (!data) {
        ow::log::error("cannot read {}", path);
        return 1;
    }
    auto dbc = ow::db::DbcFile::load(std::move(*data));
    if (!dbc) {
        ow::log::error("cannot parse DBC {}", path);
        return 1;
    }
    if (!csv) {
        std::println("Loaded {}: {} records, {} fields, {} bytes/record, {} string block", path, dbc->recordCount(),
                     dbc->fieldCount(), dbc->recordSize(), dbc->stringBlockSize());
    }
    for (uint32_t i = 0; i < dbc->recordCount(); ++i) dumpRecord(*dbc, i, csv);
    return 0;
}

int runDbc(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.empty()) return usage();
    const auto& cmd = args[0];
    if (cmd == "headers") return dbcHeaders(fs);
    if (cmd == "info" && args.size() == 2) return dbcInfo(fs, args[1]);
    if (cmd == "dump" && (args.size() == 2 || (args.size() == 3 && args[2] == "--csv")))
        return dbcDump(fs, args[1], args.size() == 3);
    return usage();
}

} // namespace

int runBlp(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args);
int runM2(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args);

int main(int argc, char** argv) {
    std::string clientDir = std::getenv("OPENWOW_CLIENT_DIR") ? std::getenv("OPENWOW_CLIENT_DIR") : "";
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--client" && i + 1 < argc)
            clientDir = argv[++i];
        else if (a == "-v")
            ow::log::setLevel(ow::log::Level::Debug);
        else
            args.push_back(std::move(a));
    }
    if (args.empty()) return usage();
    if (args[0] == "pkt") return runPkt({args.begin() + 1, args.end()});
    if (args[0] == "auth") return runAuth({args.begin() + 1, args.end()});
    if (clientDir.empty()) {
        ow::log::error("no client directory: pass --client or set OPENWOW_CLIENT_DIR");
        return 2;
    }

    ow::vfs::FileSystem fs;
    if (fs.mountClient(clientDir) == 0) return 1;

    if (args[0] == "mpq") return runMpq(fs, {args.begin() + 1, args.end()});
    if (args[0] == "blp") return runBlp(fs, {args.begin() + 1, args.end()});
    if (args[0] == "dbc") return runDbc(fs, {args.begin() + 1, args.end()});
    if (args[0] == "m2") return runM2(fs, {args.begin() + 1, args.end()});
    return usage();
}
