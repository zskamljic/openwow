// owbot — headless client: logs in, lists characters and optionally enters the world.
//
//   owbot --user U --pass P [--host H] [--port 3724] [--realm NAME]
//         [--create CHARNAME] [--enter CHARNAME] [--seconds N] [--capture FILE.owpk] [-q] [-v]
//   --create  makes a human warrior with that name first (test characters)
//   -q  don't print every packet; just the world summary at the end
//
// Integration test for ow::net against a real server (tools/server.sh). While in the
// world it answers time-sync requests and prints every received opcode.

#include "ow/core/args.hpp"
#include "ow/core/bytes.hpp"
#include "ow/core/log.hpp"
#include "ow/net/auth_client.hpp"
#include "ow/net/capture.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"
#include "ow/net/world_session.hpp"
#include "ow/object/object_manager.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <print>
#include <string>

namespace {

struct Args {
    std::string host = "127.0.0.1", user, pass, realm, enter, capture, create;
    std::uint16_t port = 3724;
    int seconds = 15;
    bool quiet = false;
};

int usage() {
    std::println(stderr, "usage: owbot --user U --pass P [--host H] [--port P] [--realm NAME] [--enter CHAR] "
                         "[--create CHAR] [--seconds N] [--capture FILE.owpk] [-v]");
    return 2;
}

std::string opcodeName(const ow::net::OpcodeNames* names, std::uint32_t op) {
    if (names) {
        if (auto it = names->find(op); it != names->end()) return it->second;
    }
    return std::format("0x{:03X}", op);
}

} // namespace

int main(int argc, char** argv) {
    using namespace ow::net;
    Args a;
    ow::core::ArgParser args(argc, argv);
    while (args.next()) {
        const auto k = args.flag();
        if (k == "--host")
            a.host = args.text();
        else if (k == "--port")
            a.port = args.asPort(a.port);
        else if (k == "--user")
            a.user = args.text();
        else if (k == "--pass")
            a.pass = args.text();
        else if (k == "--realm")
            a.realm = args.text();
        else if (k == "--enter")
            a.enter = args.text();
        else if (k == "--create")
            a.create = args.text();
        else if (k == "--seconds")
            a.seconds = args.asInt32(a.seconds);
        else if (k == "--capture")
            a.capture = args.text();
        else if (k == "-q")
            a.quiet = true;
        else if (k == "-v")
            ow::log::setLevel(ow::log::Level::Debug);
        else
            args.fail("unknown option");
    }
    if (args.failed()) {
        ow::log::error("{}", args.what());
        return usage();
    }
    if (a.user.empty()) return usage();

    const char* home = std::getenv("HOME");
    auto names = loadOpcodeNames(std::string(home ? home : "") +
                                 "/git/cpp/azerothcore-wotlk/src/server/game/Server/Protocol/Opcodes.h");
    const OpcodeNames* opNames = names ? &*names : nullptr;

    auto auth = AuthClient::login(a.host, a.port, a.user, a.pass);
    if (!auth) {
        ow::log::error("auth: {}", auth.error().message);
        return 1;
    }
    auto realms = auth->requestRealmList();
    if (!realms || realms->empty()) {
        ow::log::error("realm list: {}", realms ? "no realms" : realms.error().message);
        return 1;
    }
    const Realm* realm = &realms->front();
    for (const auto& r : *realms) {
        if (r.name == a.realm) realm = &r;
    }
    std::println("auth ok, connecting to realm '{}' at {}", realm->name, realm->address);

    WorldSession::Options options;
    options.realmId = realm->id;
    options.timeout = std::chrono::seconds(5);
    options.capturePath = a.capture;
    auto world = WorldSession::connect(realm->address, auth->username(), auth->sessionKey(), options);
    if (!world) {
        ow::log::error("world: {}", world.error());
        return 1;
    }
    std::println("world session authenticated");

    if (!a.create.empty()) {
        // CMSG_CHAR_CREATE: name, race, class, gender, skin, face, hair style, hair colour, facial hair, outfit.
        constexpr std::uint32_t kCharCreate = 0x036, kCharCreateResult = 0x03A;
        ow::core::ByteWriter create;
        create.cstring(a.create);
        for (const std::uint8_t b : {1, 1, 0, 0, 0, 0, 0, 0, 0}) create.put(b); // human warrior, male
        if (auto s = world->send(kCharCreate, create.data()); !s) {
            ow::log::error("send: {}", s.error());
            return 1;
        }
        for (;;) {
            auto p = world->receive();
            if (!p) {
                ow::log::error("receive: {}", p.error());
                return 1;
            }
            if (p->opcode != kCharCreateResult) continue;
            const auto code = p->payload.empty() ? 0xFF : p->payload[0];
            std::println("character create '{}': result {:#x}{}", a.create, code, code == 0x2F ? " (success)" : "");
            break;
        }
    }
    if (auto s = world->send(opcode::CMSG_CHAR_ENUM); !s) {
        ow::log::error("send: {}", s.error());
        return 1;
    }
    std::vector<CharacterInfo> characters;
    for (;;) {
        auto p = world->receive();
        if (!p) {
            ow::log::error("receive: {}", p.error());
            return 1;
        }
        if (p->opcode != opcode::SMSG_CHAR_ENUM) continue;
        auto parsed = parseCharEnum(p->payload);
        if (!parsed) {
            ow::log::error("{}", parsed.error());
            return 1;
        }
        characters = std::move(*parsed);
        break;
    }
    std::println("{} character(s):", characters.size());
    for (const auto& c : characters) {
        std::println("  {:<12} guid={:#x} level {} race {} class {} map {} zone {} ({:.1f}, {:.1f}, {:.1f})", c.name,
                     c.guid, c.level, c.race, c.cls, c.map, c.zone, c.x, c.y, c.z);
    }
    if (a.enter.empty()) return 0;

    const auto it = std::ranges::find(characters, a.enter, &CharacterInfo::name);
    if (it == characters.end()) {
        ow::log::error("no character named {}", a.enter);
        return 1;
    }
    ow::core::ByteWriter login;
    login.put(it->guid);
    if (auto s = world->send(opcode::CMSG_PLAYER_LOGIN, login.data()); !s) {
        ow::log::error("send: {}", s.error());
        return 1;
    }

    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::seconds(a.seconds);
    int received = 0, updateFailures = 0;
    int moves = 0, moveGuids = 0, unknownMoveGuids = 0, moveFailures = 0;
    ow::object::ObjectManager objects;
    while (std::chrono::steady_clock::now() < deadline) {
        auto p = world->receive();
        if (!p) {
            if (p.error() == ow::net::kReceiveTimedOut && !world->broken()) continue;
            ow::log::error("receive: {}", p.error());
            return 1;
        }
        ++received;
        const auto t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (!a.quiet)
            std::println("{:>8.3f}s S>C {:<40} {:>6} bytes", t, opcodeName(opNames, p->opcode), p->payload.size());
        if (p->opcode == opcode::SMSG_UPDATE_OBJECT || p->opcode == opcode::SMSG_COMPRESSED_UPDATE_OBJECT) {
            std::vector<std::uint8_t> inflated;
            std::span<const std::uint8_t> payload = p->payload;
            if (p->opcode == opcode::SMSG_COMPRESSED_UPDATE_OBJECT) {
                auto raw = inflateUpdateObject(p->payload);
                if (raw) inflated = std::move(*raw);
                payload = inflated;
            }
            if (auto blocks = parseUpdateObject(payload)) {
                objects.apply(*blocks, static_cast<std::uint32_t>(t * 1000));
            } else {
                ++updateFailures;
                ow::log::error("update object at {:.3f}s: {}", t, blocks.error());
            }
        }
        if (ow::net::opcode::isMoveOpcode(p->opcode)) {
            // The payload is the same MovementInfo a MOVEMENT update block carries.
            if (auto move = ow::net::parseMove(p->payload)) {
                ++moves;
                if (objects.applyMove(move->guid, move->movement, static_cast<std::uint32_t>(t * 1000)))
                    ++moveGuids;
                else
                    ++unknownMoveGuids;
            } else {
                ++moveFailures;
                if (!a.quiet) ow::log::error("move at {:.3f}s: {}", t, move.error());
            }
        }
        if (p->opcode == ow::net::opcode::SMSG_MONSTER_MOVE ||
            p->opcode == ow::net::opcode::SMSG_MONSTER_MOVE_TRANSPORT) {
            if (auto move =
                    ow::net::parseMonsterMove(p->payload, p->opcode == ow::net::opcode::SMSG_MONSTER_MOVE_TRANSPORT)) {
                ++moves;
                if (objects.applyMonsterMove(*move, static_cast<std::uint32_t>(t * 1000)))
                    ++moveGuids;
                else
                    ++unknownMoveGuids;
            } else {
                ++moveFailures;
                if (!a.quiet) ow::log::error("monster move at {:.3f}s: {}", t, move.error());
            }
        }
        if (p->opcode == opcode::SMSG_DESTROY_OBJECT) {
            if (auto destroyed = ow::net::parseDestroyObject(p->payload))
                objects.destroy(destroyed->guid);
            else
                ++moveFailures;
        }
        if (p->opcode == opcode::SMSG_TIME_SYNC_REQ) {
            ow::core::ByteReader r(p->payload);
            ow::core::ByteWriter resp;
            resp.put(r.getOr<std::uint32_t>(0));
            resp.put(static_cast<std::uint32_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start)
                    .count()));
            (void)world->send(opcode::CMSG_TIME_SYNC_RESP, resp.data());
        }
    }
    std::println("received {} packets in {} s", received, a.seconds);
    std::println("movement: {} move packets ({} applied to a known object, {} unknown guid, {} parse failures)", moves,
                 moveGuids, unknownMoveGuids, moveFailures);

    namespace uf = ow::net::uf;
    const auto& st = objects.stats();
    std::println(
        "objects: {} live ({} created, {} value updates, {} moves, {} destroyed, {} unknown); {} update parse failures",
        objects.size(), st.created, st.updated, st.moved, st.destroyed, st.unknownGuid, updateFailures);
    std::array<int, 8> byType{};
    objects.forEach([&](const ow::object::Object& o) { ++byType[std::to_underlying(o.type()) & 7]; });
    std::println("  items {} containers {} units {} players {} gameobjects {} dynobjects {} corpses {}", byType[1],
                 byType[2], byType[3], byType[4], byType[5], byType[6], byType[7]);
    if (const auto* me = objects.find(objects.activePlayer())) {
        std::println("  me: guid {:#x} level {} health {}/{} at ({:.1f}, {:.1f}, {:.1f}) money {}c", me->guid(),
                     me->u32(uf::UNIT_FIELD_LEVEL), me->u32(uf::UNIT_FIELD_HEALTH), me->u32(uf::UNIT_FIELD_MAXHEALTH),
                     me->position().x, me->position().y, me->position().z, me->u32(uf::PLAYER_FIELD_COINAGE));
    }
    return updateFailures == 0 ? 0 : 1;
}
