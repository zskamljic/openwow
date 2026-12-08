// owtool — developer swiss-army knife for inspecting client data.
//
//   owtool [--client DIR] mpq archives            list mounted archives in priority order
//   owtool [--client DIR] mpq ls <mask>           list files matching a wildcard mask
//   owtool [--client DIR] mpq cat <path>          write a file's bytes to stdout
//   owtool [--client DIR] mpq extract <path> <out>
//   owtool pkt dump <capture.owpk> [--hex] [--opcodes Opcodes.h]
//   owtool pkt updates <capture.owpk> [-v]     parse every (compressed) update object, report failures
//   owtool pkt gameobjects <capture.owpk>      list created gameobjects (display, position, rotations)
//   owtool pkt items <capture.owpk>            parse every item query response (T-0189)
//   owtool pkt objects <capture.owpk>          one line per created object, then per values update of its fields
//   owtool auth [--host H] [--port P] --user U --pass P   log in (SRP6) and list realms
//   owtool blp info <mpq-path>
//   owtool blp topng <mpq-path> <out.png> [--level N]
//   owtool blp scan <mask> [--limit N]
//   owtool adt textures <mask>                      MTEX textures without an _s sibling (T-0116)
//   owtool [--client DIR] dbc info <name>           print DBC header info (records, fields, string block)
//   owtool [--client DIR] dbc dump <name> [--csv]   dump a DBC (index + tab-separated fields; --csv: fields only)
//   owtool [--client DIR] dbc columns <name>        inferred type of each column (index, byte offset, type)
//   owtool [--client DIR] dbc headers              list every DBC with record/field counts
//   owtool [--client DIR] ui load <toc> [--debug N] [--game]   load a UI, print the client-format load log
//
// The client directory defaults to $OPENWOW_CLIENT_DIR. Opcode names for `pkt dump` are
// parsed at runtime from $OPENWOW_OPCODES_H (default: AzerothCore's Opcodes.h).

#include "commands.hpp"
#include "ow/core/args.hpp"
#include "ow/core/file.hpp"
#include "ow/core/log.hpp"
#include "ow/db/dbc.hpp"
#include "ow/db/dbc_columns.hpp"
#include "ow/net/auth_client.hpp"
#include "ow/net/capture.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/query.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/object/update_report.hpp"
#include "ow/vfs/filesystem.hpp"
#include "wmo_cmd.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <vector>

namespace {

int usage() {
    std::println(stderr,
                 "usage: owtool [--client DIR] [-v] mpq (archives | ls <mask> | cat <path> | extract <path> <out>)\n"
                 "       owtool pkt dump <file.owpk> [--hex] [--opcodes Opcodes.h]\n"
                 "       owtool pkt updates <file.owpk>\n"
                 "       owtool pkt gameobjects <file.owpk>\n"
                 "       owtool pkt items <file.owpk>\n"
                 "       owtool pkt objects <file.owpk>\n"
                 "       owtool auth [--host H] [--port P] --user U --pass P\n"
                 "       owtool blp info <mpq-path>\n"
                 "       owtool blp topng <mpq-path> <out.png> [--level N]\n"
                 "       owtool blp scan <mask> [--limit N]\n"
                 "       owtool m2 (particles <mpq-path> | ribbons <mask> | scan <mask>)\n"
                 "       owtool wmo (groups <root.wmo> | near <root.wmo> X Y Z [R])\n"
                 "       owtool adt textures <mask>\n"
                 "       owtool ui load <toc> [--debug N] [--game]\n"
                 "       owtool [--client DIR] [-v] dbc (dump <name> [--csv] | columns <name> | info <name>\n"
                 "                               | headers)");
    return 2;
}

int runMpq(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.empty()) {
        return usage();
    }
    const auto& cmd = args[0];
    if (cmd == "archives") {
        for (const auto& p : fs.mountedArchives()) {
            std::println("{}", p.string());
        }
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
            if (std::fwrite(data->data(), 1, data->size(), stdout) != data->size()) {
                ow::log::error("cannot write {} to stdout", args[1]);
                return 1;
            }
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
        std::string hex;
        std::string ascii;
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
    std::size_t packets = 0;
    std::size_t blocks = 0;
    std::size_t failures = 0;
    for (const auto& p : capture->packets) {
        if (p.direction != ow::net::Direction::ServerToClient ||
            (p.opcode != op::SMSG_UPDATE_OBJECT && p.opcode != op::SMSG_COMPRESSED_UPDATE_OBJECT)) {
            continue;
        }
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
// is given to place them. Transports (types 11 and 15) add the packet's capture time, the create
// block's transport time (UPDATEFLAG_TRANSPORT), GAMEOBJECT_LEVEL (a ship's period) and
// GAMEOBJECT_DYNAMIC; their SMSG_GAMEOBJECT_QUERY_RESPONSEs print the first data fields.
constexpr std::uint32_t kGoTypeTransport = 11;
constexpr std::uint32_t kGoTypeMoTransport = 15;

// A transport's SMSG_GAMEOBJECT_QUERY_RESPONSE: its entry, type and first nine data words.
void printTransportQuery(std::span<const std::uint8_t> payload) {
    auto stats = ow::net::parseGameObjectQueryResponse(payload);
    if (stats && stats->found && (stats->type == kGoTypeTransport || stats->type == kGoTypeMoTransport)) {
        const auto& d = stats->data;
        std::println("query entry {} type {} data {} {} {} {} {} {} {} {} {}", stats->entry, stats->type, d[0], d[1],
                     d[2], d[3], d[4], d[5], d[6], d[7], d[8]);
    }
}

// A game object's create block: entry, display, place, rotation and its parent rotation, and a transport's time.
template <typename Block, typename Movement>
void printGameObjectBlock(const Block& b, const Movement& m, std::uint32_t timeMs) {
    namespace uf = ow::net::uf;
    ow::object::Object o(b.guid, b.objectType);
    o.applyValues(b.values);
    const auto pos = m.position.value_or(ow::net::Vec3{});
    const auto q = ow::net::unpackRotation(m.rotation.value_or(0));
    const float yaw = std::atan2(2.0f * (q.w * q.z + q.x * q.y), 1.0f - 2.0f * (q.y * q.y + q.z * q.z));
    std::println("{:#x} entry {} display {} at ({:.1f}, {:.1f}, {:.1f}) o {:.3f} | rot ({:.3f}, {:.3f}, {:.3f}, "
                 "{:.3f}) yaw {:.3f} | parent ({:.3f}, {:.3f}, {:.3f}, {:.3f}) | bytes1 {:#010x}",
                 b.guid, o.u32(uf::OBJECT_FIELD_ENTRY), o.u32(uf::GAMEOBJECT_DISPLAYID), pos.x, pos.y, pos.z,
                 m.orientation, q.x, q.y, q.z, q.w, yaw, o.f32(uf::GAMEOBJECT_PARENTROTATION),
                 o.f32(uf::GAMEOBJECT_PARENTROTATION + 1), o.f32(uf::GAMEOBJECT_PARENTROTATION + 2),
                 o.f32(uf::GAMEOBJECT_PARENTROTATION + 3), o.u32(uf::GAMEOBJECT_BYTES_1));
    const auto type = o.byte(uf::GAMEOBJECT_BYTES_1, 1);
    if (type == kGoTypeTransport || type == kGoTypeMoTransport) {
        std::println("  transport: packet at {} ms, time {}, level {}, dynamic {:#010x}", timeMs,
                     m.transportTime.has_value() ? std::to_string(*m.transportTime) : std::string("-"),
                     o.u32(uf::GAMEOBJECT_LEVEL), o.u32(uf::GAMEOBJECT_DYNAMIC));
    }
}

int runPktGameObjects(const std::string& path) {
    auto capture = ow::net::readCapture(path);
    if (!capture) {
        ow::log::error("{}", capture.error());
        return 1;
    }
    namespace op = ow::net::opcode;
    for (const auto& p : capture->packets) {
        if (p.direction != ow::net::Direction::ServerToClient) {
            continue;
        }
        if (p.opcode == op::SMSG_GAMEOBJECT_QUERY_RESPONSE) {
            printTransportQuery(p.payload);
            continue;
        }
        if (p.opcode != op::SMSG_UPDATE_OBJECT && p.opcode != op::SMSG_COMPRESSED_UPDATE_OBJECT) {
            continue;
        }
        auto parsed = ow::net::parseUpdatePacket(p.opcode, p.payload);
        if (!parsed) {
            continue;
        }
        for (const auto& b : *parsed) {
            if (b.objectType == ow::net::ObjectTypeId::GameObject && b.movement) {
                printGameObjectBlock(b, *b.movement, p.timeMs);
            }
        }
    }
    return 0;
}

// `owtool pkt items`: every SMSG_ITEM_QUERY_SINGLE_RESPONSE parsed (entry, class, subclass, inventory type, quality,
// level, stats, the first damage, the delay, name), and how many would not parse.
int runPktItems(const std::string& path) {
    auto capture = ow::net::readCapture(path);
    if (!capture) {
        ow::log::error("{}", capture.error());
        return 1;
    }
    std::size_t parsed = 0;
    std::size_t failed = 0;
    for (const auto& p : capture->packets) {
        if (p.direction != ow::net::Direction::ServerToClient ||
            p.opcode != ow::net::opcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE) {
            continue;
        }
        const auto item = ow::net::parseItemQueryResponse(p.payload);
        if (!item) {
            ++failed;
            std::println("? {} bytes: {}", p.payload.size(), item.error());
            continue;
        }
        ++parsed;
        std::println("{} class {}/{} inv {} display {} material {} sheath {} q{} ilvl {} stats {} dmg {:.0f}-{:.0f} "
                     "delay {} | {}",
                     item->entry, item->itemClass, item->subClass, item->inventoryType, item->displayId, item->material,
                     item->sheath, item->quality, item->itemLevel, item->stats.size(), item->damage[0].min,
                     item->damage[0].max, item->delay, item->name);
    }
    std::println(stderr, "{} item records, {} failed", parsed, failed);
    return failed == 0 ? 0 : 1;
}

// `owtool pkt objects`: every object a create block names (guid, type, position and a few fields
// by type) plus each later values update of exactly those fields. The formatting is
// ow::object::ObjectReport, so a test can check it.
int runPktObjects(const std::string& path) {
    auto capture = ow::net::readCapture(path);
    if (!capture) {
        ow::log::error("{}", capture.error());
        return 1;
    }
    namespace op = ow::net::opcode;
    ow::object::ObjectReport report;
    for (const auto& p : capture->packets) {
        if (p.direction != ow::net::Direction::ServerToClient ||
            (p.opcode != op::SMSG_UPDATE_OBJECT && p.opcode != op::SMSG_COMPRESSED_UPDATE_OBJECT)) {
            continue;
        }
        auto parsed = ow::net::parseUpdatePacket(p.opcode, p.payload);
        if (!parsed.has_value()) {
            ow::log::warn("{:.3f}s: update parse failed: {}", p.timeMs / 1000.0, parsed.error());
            continue;
        }
        for (const auto& line : report.apply(*parsed)) {
            std::println("{}", line);
        }
    }
    return 0;
}

// $OPENWOW_OPCODES_H, else AzerothCore's Opcodes.h in the usual checkout under $HOME.
std::string defaultOpcodesPath() {
    const char* env =
        std::getenv("OPENWOW_OPCODES_H");   // NOLINT(concurrency-mt-unsafe) nothing in the process calls setenv
    const char* home = std::getenv("HOME"); // NOLINT(concurrency-mt-unsafe) a command-line tool, one thread
    return (env != nullptr) ? env
                            : std::string(home != nullptr ? home : "") +
                                  "/git/cpp/azerothcore-wotlk/src/server/game/Server/Protocol/Opcodes.h";
}

int runPktDump(const std::vector<std::string>& args);

int runPkt(const std::vector<std::string>& args) {
    if (args.size() == 2 && args[0] == "updates") {
        return runPktUpdates(args[1]);
    }
    if (args.size() == 2 && args[0] == "objects") {
        return runPktObjects(args[1]);
    }
    if (args.size() == 2 && args[0] == "gameobjects") {
        return runPktGameObjects(args[1]);
    }
    if (args.size() == 2 && args[0] == "items") {
        return runPktItems(args[1]);
    }
    if (args.size() < 2 || args[0] != "dump") {
        return usage();
    }
    return runPktDump(args);
}

// pkt dump CAPTURE [--hex] [--opcodes Opcodes.h]: one line per packet, its opcode named from AzerothCore's list.
int runPktDump(const std::vector<std::string>& args) {
    bool hex = false;
    std::string opcodesPath = defaultOpcodesPath();
    for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--hex") {
            hex = true;
        } else if (args[i] == "--opcodes" && i + 1 < args.size()) {
            opcodesPath = args[++i];
        } else {
            return usage();
        }
    }

    auto capture = ow::net::readCapture(args[1]);
    if (!capture) {
        ow::log::error("{}", capture.error());
        return 1;
    }
    auto names = ow::net::loadOpcodeNames(opcodesPath);
    if (!names) {
        ow::log::warn("opcode names unavailable ({}): {}", opcodesPath, names.error());
    }

    std::println("# build {}, {} packets", capture->build, capture->packets.size());
    for (const auto& p : capture->packets) {
        std::string name = "?";
        if (names) {
            if (auto const it = names->find(p.opcode); it != names->end()) {
                name = it->second;
            }
        }
        std::println("{:>9.3f}s {} 0x{:03X} {:<40} {:>6} bytes", p.timeMs / 1000.0,
                     p.direction == ow::net::Direction::ClientToServer ? "C>S" : "S>C", p.opcode, name,
                     p.payload.size());
        if (hex) {
            hexdump(p.payload);
        }
    }
    return 0;
}

int runAuth(const std::vector<std::string>& args) {
    std::string host = "127.0.0.1";
    std::string user;
    std::string pass;
    std::uint16_t port = 3724;
    // The span entry point also catches a flag with no value, which the old `args.size() % 2` guard
    // only caught by accident of parity.
    ow::core::ArgParser p{args, "owtool auth"};
    while (p.next()) {
        if (p.is("--host")) {
            host = p.text();
        } else if (p.is("--port")) {
            port = p.asPort(port);
        } else if (p.is("--user")) {
            user = p.text();
        } else if (p.is("--pass")) {
            pass = p.text();
        } else {
            p.fail("unknown option");
        }
    }
    if (p.failed()) {
        ow::log::error("{}", p.what());
        return usage();
    }
    if (user.empty()) {
        return usage();
    }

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
        const std::size_t size = data->size(); // the bytes move into the loader
        auto dbc = ow::db::DbcFile::load(std::move(*data));
        if (!dbc) {
            std::println("{:<45} ERROR ({}) size={}", path, dbcErrorName(dbc.error()), size);
            continue;
        }
        std::string shortName = path;
        if (shortName.starts_with("DBFilesClient\\")) {
            shortName = shortName.substr(14);
        }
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
    if (data->size() < 20) {
        return 0;
    }
    const auto magic = ow::core::readAt<uint32_t>(*data, 0);
    const auto recCount = ow::core::readAt<uint32_t>(*data, 4);
    const auto fCount = ow::core::readAt<uint32_t>(*data, 8);
    const auto rSize = ow::core::readAt<uint32_t>(*data, 12);
    const auto strSize = ow::core::readAt<uint32_t>(*data, 16);
    std::array<char, 5> magicStr{};
    std::memcpy(magicStr.data(), &magic, 4);
    std::println("  magic: '{}' (0x{:08x})", magicStr.data(), magic);
    std::println("  records: {}", recCount);
    std::println("  fields: {}", fCount);
    std::println("  record_size: {}", rSize);
    std::println("  string_block_size: {}", strSize);
    size_t expected = 20 + static_cast<size_t>(recCount) * rSize + strSize;
    std::println("  expected total size: {}", expected);
    std::println("  size delta: {}", static_cast<int64_t>(data->size()) - static_cast<int64_t>(expected));
    return 0;
}

// A string field, quoted, with C escapes for quotes, backslashes and the characters that would split
// a line or a tab-separated field (descriptions contain newlines).
void printQuoted(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default: out += c;
        }
    }
    out += '"';
    std::print("{}", out);
}

// One field as text: strings quoted, ints signed (-1 rather than 4294967295).
void printField(const ow::db::RecordView& rec, std::uint32_t field, ow::db::ColumnType type) {
    switch (type) {
    case ow::db::ColumnType::String: printQuoted(rec.getString(std::size_t{field} * 4)); return;
    case ow::db::ColumnType::Float: std::print("{}", rec.getFloat(std::size_t{field} * 4)); return;
    case ow::db::ColumnType::Int: std::print("{}", rec.getInt32(std::size_t{field} * 4)); return;
    }
}

// One record per line. Text: the record index, then the fields, all tab-separated, so `cut -f` and
// `awk -F'\t'` address field N as column N+2 whatever the index width. CSV: only the fields.
// Files that are not uniformly 4-byte fields print hex bytes.
void dumpRecord(const ow::db::DbcFile& dbc, std::span<const ow::db::ColumnType> types, uint32_t i, bool csv) {
    const auto rec = dbc.record(i);
    const char* separator = csv ? "," : "\t";
    if (!csv) {
        std::print("{}", i);
    }
    const auto fields = types.empty() ? rec.size() : types.size();
    for (std::size_t f = 0; f < fields; ++f) {
        if (!csv || f > 0) {
            std::print("{}", separator);
        }
        if (types.empty()) {
            std::print("{:02x}", rec.raw()[f]);
        } else {
            printField(rec, static_cast<std::uint32_t>(f), types[f]);
        }
    }
    std::println("");
}

std::optional<ow::db::DbcFile> loadDbc(const ow::vfs::FileSystem& fs, std::string_view name) {
    const std::string path = normalizeDbcPath(name);
    auto data = fs.read(path);
    if (!data) {
        ow::log::error("cannot read {}", path);
        return std::nullopt;
    }
    auto dbc = ow::db::DbcFile::load(std::move(*data));
    if (!dbc) {
        ow::log::error("cannot parse DBC {}: {}", path, dbcErrorName(dbc.error()));
        return std::nullopt;
    }
    return std::move(*dbc);
}

int dbcDump(const ow::vfs::FileSystem& fs, std::string_view name, bool csv) {
    const auto dbc = loadDbc(fs, name);
    if (!dbc) {
        return 1;
    }
    const auto types = ow::db::columnTypes(*dbc, normalizeDbcPath(name));
    if (!csv) {
        std::println("# {}: {} records, {} fields, {} bytes/record, {} string block", normalizeDbcPath(name),
                     dbc->recordCount(), dbc->fieldCount(), dbc->recordSize(), dbc->stringBlockSize());
    }
    for (uint32_t i = 0; i < dbc->recordCount(); ++i) {
        dumpRecord(*dbc, types, i, csv);
    }
    return 0;
}

// The inferred type of each column with its byte offset (what `db::schema` constants are).
int dbcColumns(const ow::vfs::FileSystem& fs, std::string_view name) {
    const auto dbc = loadDbc(fs, name);
    if (!dbc) {
        return 1;
    }
    const auto types = ow::db::columnTypes(*dbc, normalizeDbcPath(name));
    if (types.empty()) {
        std::println("{}: records are not {} 4-byte fields", normalizeDbcPath(name), dbc->fieldCount());
        return 0;
    }
    for (std::size_t f = 0; f < types.size(); ++f) {
        std::println("{}\t{}\t{}", f, f * 4, ow::db::columnTypeName(types[f]));
    }
    return 0;
}

int runDbc(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.empty()) {
        return usage();
    }
    const auto& cmd = args[0];
    if (cmd == "headers") {
        return dbcHeaders(fs);
    }
    if (cmd == "info" && args.size() == 2) {
        return dbcInfo(fs, args[1]);
    }
    if (cmd == "columns" && args.size() == 2) {
        return dbcColumns(fs, args[1]);
    }
    if (cmd == "dump" && (args.size() == 2 || (args.size() == 3 && args[2] == "--csv"))) {
        return dbcDump(fs, args[1], args.size() == 3);
    }
    return usage();
}

} // namespace

// The standard fixes main's signature; a developer tool, so an escaping exception ends it with its message.
// NOLINTNEXTLINE(misc-const-correctness,bugprone-exception-escape) see above
int main(int argc, char** argv) {
    const char* clientEnv = std::getenv("OPENWOW_CLIENT_DIR"); // NOLINT(concurrency-mt-unsafe) before any thread
    std::string clientDir = clientEnv != nullptr ? clientEnv : "";
    std::vector<std::string> args;
    const std::span<char*> argList(argv, static_cast<std::size_t>(argc));
    for (std::size_t i = 1; i < argList.size(); ++i) {
        std::string a = argList[i];
        if (a == "--client" && i + 1 < argList.size()) {
            clientDir = argList[++i];
        } else if (a == "-v") {
            ow::log::setLevel(ow::log::Level::Debug);
        } else {
            args.push_back(std::move(a));
        }
    }
    if (args.empty()) {
        return usage();
    }
    if (args[0] == "pkt") {
        return runPkt({args.begin() + 1, args.end()});
    }
    if (args[0] == "auth") {
        return runAuth({args.begin() + 1, args.end()});
    }
    if (clientDir.empty()) {
        ow::log::error("no client directory: pass --client or set OPENWOW_CLIENT_DIR");
        return 2;
    }

    ow::vfs::FileSystem fs;
    if (fs.mountClient(clientDir) == 0) {
        return 1;
    }

    if (args[0] == "mpq") {
        return runMpq(fs, {args.begin() + 1, args.end()});
    }
    if (args[0] == "blp") {
        return runBlp(fs, {args.begin() + 1, args.end()});
    }
    if (args[0] == "dbc") {
        return runDbc(fs, {args.begin() + 1, args.end()});
    }
    if (args[0] == "m2") {
        return runM2(fs, {args.begin() + 1, args.end()});
    }
    if (args[0] == "wmo") {
        return ow::tools::runWmo(fs, {args.begin() + 1, args.end()});
    }
    if (args[0] == "adt") {
        return runAdt(fs, {args.begin() + 1, args.end()});
    }
    if (args[0] == "ui") {
        return runUi(fs, {args.begin() + 1, args.end()});
    }
    return usage();
}
