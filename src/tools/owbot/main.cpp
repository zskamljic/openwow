// owbot — headless client: logs in, lists characters and optionally enters the world.
//
//   owbot --user U --pass P [--host H] [--port 3724] [--realm NAME]
//         [--create CHARNAME] [--enter CHARNAME] [--seconds N] [--capture FILE.owpk] [-q] [-v]
//         [--say TEXT] [--whisper NAME TEXT] [--loot N]
//   --create  makes a character with that name first (test characters): a human warrior, or what
//             --race N / --class N say (ChrRaces / ChrClasses ids: --class 8 is a mage)
//   --loot N  kills, loots and checks the backpack, up to N creatures (a GM account; loot_run.hpp)
//   --say, --whisper and --loot's GM commands are sent in Common: owbot has no DBCs to look up the race's
//             language (openwow does, T-0258), so use an Alliance character; the server silently drops a
//             Horde character's Common, GM commands included
//   -q  don't print every packet; just the world summary at the end
//
// Integration test for ow::client::Session against a real server (tools/server.sh): the same
// login and packet handling as the openwow client, without a window. Prints every received
// opcode while in the world (unless -q) and an object summary at the end.

#include "loot_run.hpp"
#include "ow/client/session.hpp"
#include "ow/core/args.hpp"
#include "ow/core/log.hpp"
#include "ow/net/capture.hpp"
#include "ow/net/update_fields.hpp"

#include <array>
#include <chrono>
#include <cstdlib>
#include <expected>
#include <format>
#include <optional>
#include <print>
#include <string>
#include <thread>
#include <utility>

namespace {

struct Args {
    std::string host = "127.0.0.1", user, pass, realm, enter, capture, create, say;
    std::pair<std::string, std::string> whisperTo; // --whisper NAME TEXT
    std::uint16_t port = 3724;
    int seconds = 15;
    int loot = 0;                   // --loot N: creatures to try
    std::uint8_t race = 1, cls = 1; // --create: a human warrior unless --race / --class say otherwise
    bool quiet = false;
};

int usage() {
    std::println(stderr, "usage: owbot --user U --pass P [--host H] [--port P] [--realm NAME] [--enter CHAR] "
                         "[--create CHAR [--race N] [--class N]] [--seconds N] [--capture FILE.owpk] [--say TEXT] "
                         "[--whisper NAME TEXT] [--loot N] [-v]");
    return 2;
}

std::string opcodeName(const ow::net::OpcodeNames* names, std::uint32_t op) {
    if (names != nullptr) {
        if (auto const it = names->find(op); it != names->end()) {
            return it->second;
        }
    }
    return std::format("0x{:03X}", op);
}

std::expected<Args, std::string> parseArgs(int argc, char* const* argv) {
    Args a;
    ow::core::ArgParser args(argc, argv);
    while (args.next()) {
        const auto k = args.flag();
        if (k == "--host") {
            a.host = args.text();
        } else if (k == "--port") {
            a.port = args.asPort(a.port);
        } else if (k == "--user") {
            a.user = args.text();
        } else if (k == "--pass") {
            a.pass = args.text();
        } else if (k == "--realm") {
            a.realm = args.text();
        } else if (k == "--enter") {
            a.enter = args.text();
        } else if (k == "--create") {
            a.create = args.text();
        } else if (k == "--race") {
            a.race = static_cast<std::uint8_t>(args.asInt32(a.race));
        } else if (k == "--class") {
            a.cls = static_cast<std::uint8_t>(args.asInt32(a.cls));
        } else if (k == "--seconds") {
            a.seconds = args.asInt32(a.seconds);
        } else if (k == "--capture") {
            a.capture = args.text();
        } else if (k == "--say") { // chat, so two clients can be made to talk to each other
            a.say = args.text();
        } else if (k == "--whisper") {
            a.whisperTo.first = args.text();
            a.whisperTo.second = args.text();
        } else if (k == "--loot") {
            a.loot = args.asInt32(a.loot);
        } else if (k == "-q") {
            a.quiet = true;
        } else if (k == "-v") {
            ow::log::setLevel(ow::log::Level::Debug);
        } else {
            args.fail("unknown option");
        }
    }
    if (args.failed()) {
        return std::unexpected(args.what());
    }
    return a;
}

bool listCharacters(ow::client::Session& s) {
    auto characters = s.characters();
    if (!characters) {
        ow::log::error("{}", characters.error());
        return false;
    }
    std::println("{} character(s):", characters->size());
    for (const auto& c : *characters) {
        std::println("  {:<12} guid={:#x} level {} race {} class {} map {} zone {} ({:.1f}, {:.1f}, {:.1f})", c.name,
                     c.guid, c.level, c.race, c.cls, c.map, c.zone, c.x, c.y, c.z);
        std::string worn;
        constexpr std::size_t kWornSlots = 19; // CHAR_ENUM's equipment slots, not the 4 bags after them
        for (std::size_t slot = 0; slot < kWornSlots; ++slot) {
            if (c.equipment[slot].displayId != 0) {
                worn += std::format(" {}:{}", slot, c.equipment[slot].displayId);
            }
        }
        if (!worn.empty()) {
            std::println("    wears (slot:display){}", worn);
        }
    }
    return true;
}

void printWorldSummary(const ow::client::Session& s, int seconds) {
    namespace uf = ow::net::uf;
    const auto& objects = s.objects();
    const auto& st = objects.stats();
    std::println("received {} packets in {} s; {} parse failures", s.stats().received, seconds, s.stats().parseErrors);
    std::println("objects: {} live ({} created, {} value updates, {} moves, {} destroyed, {} unknown guid)",
                 objects.size(), st.created, st.updated, st.moved, st.destroyed, st.unknownGuid);
    std::array<int, 8> byType{};
    objects.forEach([&](const ow::object::Object& o) { ++byType[std::to_underlying(o.type()) & 7]; });
    std::println("  items {} containers {} units {} players {} gameobjects {} dynobjects {} corpses {}", byType[1],
                 byType[2], byType[3], byType[4], byType[5], byType[6], byType[7]);
    if (const auto* me = objects.find(objects.activePlayer())) {
        std::println("  me: guid {:#x} level {} health {}/{} at ({:.1f}, {:.1f}, {:.1f}) money {}c", me->guid(),
                     me->u32(uf::UNIT_FIELD_LEVEL), me->u32(uf::UNIT_FIELD_HEALTH), me->u32(uf::UNIT_FIELD_MAXHEALTH),
                     me->position().x, me->position().y, me->position().z, me->u32(uf::PLAYER_FIELD_COINAGE));
    }
}

// Every chat line that arrived. The name comes from the cache, which asks the server the first time: if the answer
// has not arrived yet, the guid shows instead of a question mark.
void printChatLines(ow::client::Session& s) {
    for (const auto& line : s.takeChatLines()) {
        if (line.notification) {
            std::println("{:>8.1f}s server: {}", line.at / 1000.0, ow::net::stripChatCodes(line.text));
            continue;
        }
        const auto* name = s.playerName(line.sender);
        std::println("{:>8.1f}s {} {}: {}", line.at / 1000.0, ow::net::chatTypeName(line.type),
                     (name != nullptr) ? name->name : std::format("#{:#x}", line.sender),
                     ow::net::stripChatCodes(line.text));
    }
}

// --say and --whisper, once.
void speak(ow::client::Session& s, const Args& a) {
    if (!a.say.empty()) {
        s.say(a.say);
    }
    if (!a.whisperTo.first.empty()) {
        s.whisper(a.whisperTo.first, a.whisperTo.second);
    }
}

// Enters the world as `a.enter`, handles the traffic for `a.seconds` (printing every received
// packet unless -q), logs out and prints the summary.
int playInWorld(ow::client::Session& s, const Args& a, const ow::net::OpcodeNames* opNames) {
    if (auto entered = s.enterWorld(a.enter); !entered) {
        ow::log::error("{}", entered.error());
        return 1;
    }
    const auto start = std::chrono::steady_clock::now();
    if (!a.quiet) {
        s.setPacketObserver([&](const ow::net::WorldPacket& p) {
            const auto t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            std::println("{:>8.3f}s S>C {:<40} {:>6} bytes", t, opcodeName(opNames, p.opcode), p.payload.size());
        });
    }
    // Chat: say or whisper once, and print every line that arrives (the other end of a whisper round
    // trip with openwow).
    bool spoken = false;
    std::optional<owbot::LootRun> loot;
    if (a.loot > 0) {
        loot.emplace(a.loot);
    }
    const auto deadline = start + std::chrono::seconds(a.seconds);
    while (std::chrono::steady_clock::now() < deadline) {
        if (!s.update()) {
            ow::log::error("disconnected: {}", s.disconnectReason());
            return 1;
        }
        printChatLines(s);
        if (!spoken) {
            spoken = true;
            speak(s, a);
        }
        if (loot && !loot->update(s)) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    s.logout();
    printWorldSummary(s, a.seconds);
    if (loot && !loot->passed()) {
        return 1;
    }
    return s.stats().parseErrors == 0 ? 0 : 1;
}

} // namespace

// The standard fixes main's signature; a developer tool, so an escaping exception ends it with its message.
// NOLINTNEXTLINE(misc-const-correctness,bugprone-exception-escape) see above
int main(int argc, char** argv) {
    const auto parsed = parseArgs(argc, argv);
    if (!parsed) {
        ow::log::error("{}", parsed.error());
        return usage();
    }
    const Args& a = *parsed;
    if (a.user.empty()) {
        return usage();
    }

    const char* home = std::getenv("HOME"); // NOLINT(concurrency-mt-unsafe) nothing in the process calls setenv
    auto names = ow::net::loadOpcodeNames(std::string((home != nullptr) ? home : "") +
                                          "/git/cpp/azerothcore-wotlk/src/server/game/Server/Protocol/Opcodes.h");
    const ow::net::OpcodeNames* opNames = names ? &*names : nullptr;

    ow::client::LoginOptions options;
    options.host = a.host;
    options.port = a.port;
    options.user = a.user;
    options.password = a.pass;
    options.realm = a.realm;
    options.capturePath = a.capture;
    options.timeout = std::chrono::seconds(5);
    auto session = ow::client::Session::connect(options);
    if (!session) {
        ow::log::error("{}", session.error());
        return 1;
    }
    std::println("world session authenticated");

    if (!a.create.empty()) {
        if (auto created = (*session)->createCharacter({.name = a.create, .race = a.race, .cls = a.cls}); !created) {
            ow::log::error("{}", created.error());
            return 1;
        }
        std::println("created character '{}'", a.create);
    }
    if (!listCharacters(**session)) {
        return 1;
    }
    if (a.enter.empty()) {
        return 0;
    }
    return playInWorld(**session, a, opNames);
}
