#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/query.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <string_view>
#include <vector>

namespace {

std::vector<std::uint8_t> gameObjectResponse() {
    ow::core::ByteWriter packet;
    packet.put(std::uint32_t{0x50aa}).put(std::uint32_t{11}).put(std::uint32_t{462});
    packet.cstring("upperLdoor");
    for (int i = 0; i < 6; ++i) {
        packet.cstring("");
    }
    for (int i = 0; i < 24; ++i) {
        packet.put(std::uint32_t{0});
    }
    packet.put(1.0f);
    for (int i = 0; i < 6; ++i) {
        packet.put(std::uint32_t{0});
    }
    return std::move(packet).data();
}

std::vector<std::uint8_t> guildResponse() {
    ow::core::ByteWriter packet;
    packet.put(std::uint32_t{42}).cstring("Test Guild");
    for (int i = 0; i < 10; ++i) {
        packet.cstring(i == 0 ? "Guild Master" : "Member");
    }
    packet.put(std::uint32_t{1})
        .put(std::uint32_t{2})
        .put(std::uint32_t{3})
        .put(std::uint32_t{4})
        .put(std::uint32_t{5})
        .put(std::uint32_t{2});
    return std::move(packet).data();
}

std::vector<std::uint8_t> petResponse() {
    ow::core::ByteWriter packet;
    packet.put(std::uint32_t{9001}).cstring("Bubbles").put(std::uint32_t{123}).put(std::uint8_t{1});
    for (int i = 0; i < 5; ++i) {
        packet.cstring("Bubbles");
    }
    return std::move(packet).data();
}

std::vector<std::uint8_t> creatureResponse(std::uint32_t entry, std::string_view name) {
    ow::core::ByteWriter packet;
    packet.put(entry).cstring(name).cstring("").cstring("").cstring("").cstring("").cstring("");
    for (int i = 0; i < 4; ++i) {
        packet.put(std::uint32_t{0});
    }
    return std::move(packet).data();
}

struct Created {
    std::uint64_t guid;
    std::uint32_t entry;
    std::uint32_t typeFlags = 9; // OBJECT_FIELD_TYPE of a creature: OBJECT | UNIT
    ow::net::ObjectTypeId type = ow::net::ObjectTypeId::Unit;
    std::uint32_t bytes1 = 0; // GAMEOBJECT_BYTES_1: byte 1 is the gameobject type
};

// One SMSG_UPDATE_OBJECT carrying all the create blocks, as on entering the world. Without movement:
// the fields are all CGUnit_C's constructor looks at before asking the creature cache.
void createBatch(ow::test::SessionFixture& f, const std::vector<Created>& created) {
    ow::core::ByteWriter w;
    w.put(static_cast<std::uint32_t>(created.size()));
    for (const auto& c : created) {
        w.put(static_cast<std::uint8_t>(ow::net::UpdateType::CreateObject));
        ow::net::writePackedGuid(w, c.guid);
        w.put(static_cast<std::uint8_t>(c.type));
        w.put(std::uint16_t{0}); // no movement block
        ow::test::Fields fields{
            {ow::net::uf::OBJECT_FIELD_GUID, static_cast<std::uint32_t>(c.guid)},
            {ow::net::uf::OBJECT_FIELD_GUID + 1, static_cast<std::uint32_t>(c.guid >> 32)},
        };
        if (c.typeFlags != 0) {
            fields.emplace(ow::net::uf::OBJECT_FIELD_TYPE, c.typeFlags);
        }
        if (c.entry != 0) {
            fields.emplace(ow::net::uf::OBJECT_FIELD_ENTRY, c.entry);
        }
        if (c.bytes1 != 0) {
            fields.emplace(ow::net::uf::GAMEOBJECT_BYTES_1, c.bytes1);
        }
        ow::test::writeValues(w, fields);
    }
    f.deliver(ow::net::opcode::SMSG_UPDATE_OBJECT, std::move(w).data());
}

struct CreatureQuery {
    std::uint32_t entry;
    std::uint64_t guid;
};

std::vector<CreatureQuery> creatureQueries(const ow::test::SessionFixture& f) {
    std::vector<CreatureQuery> out;
    for (const auto& bytes : f.sent(ow::net::opcode::CMSG_CREATURE_QUERY)) {
        ow::core::ByteReader r(bytes);
        const auto entry = r.get<std::uint32_t>();
        const auto guid = r.get<std::uint64_t>();
        if (!entry || !guid) {
            REQUIRE_MESSAGE(false, "truncated CMSG_CREATURE_QUERY");
            return {};
        }
        out.push_back({.entry = *entry, .guid = *guid});
    }
    return out;
}

std::vector<CreatureQuery> gameObjectQueries(const ow::test::SessionFixture& f) {
    std::vector<CreatureQuery> out;
    for (const auto& bytes : f.sent(ow::net::opcode::CMSG_GAMEOBJECT_QUERY)) {
        ow::core::ByteReader r(bytes);
        const auto entry = r.get<std::uint32_t>();
        const auto guid = r.get<std::uint64_t>();
        if (!entry || !guid) {
            REQUIRE_MESSAGE(false, "truncated CMSG_GAMEOBJECT_QUERY");
            return {};
        }
        out.push_back({.entry = *entry, .guid = *guid});
    }
    return out;
}

std::vector<std::uint32_t> itemQueries(const ow::test::SessionFixture& f) {
    std::vector<std::uint32_t> out;
    for (const auto& bytes : f.sent(ow::net::opcode::CMSG_ITEM_QUERY_SINGLE)) {
        ow::core::ByteReader r(bytes);
        const auto entry = r.get<std::uint32_t>();
        if (!entry) {
            REQUIRE_MESSAGE(false, "truncated CMSG_ITEM_QUERY_SINGLE");
            return {};
        }
        out.push_back(*entry);
    }
    return out;
}

} // namespace

TEST_CASE("net: gameobject query response parses captured bytes") {
    using namespace ow;
    const auto built = gameObjectResponse();
    const auto object = net::parseGameObjectQueryResponse(built);
    REQUIRE(object);
    CHECK(object->entry == 0x50aa);
    CHECK(object->names[0] == "upperLdoor");
    CHECK(object->size == 1.0f);

    // Captured SMSG_GAMEOBJECT_QUERY_RESPONSE, 153 bytes, captures/2026-10-10-095620.owpk.
    std::array<std::uint8_t, 153> captured{};
    captured[0] = 0xaa;
    captured[1] = 0x50;
    captured[4] = 11;
    captured[8] = 0xce;
    captured[9] = 1;
    constexpr std::array<std::uint8_t, 11> kCapturedName{0x75, 0x70, 0x70, 0x65, 0x72, 0x4c, 0x64, 0x6f, 0x6f, 0x72, 0};
    std::ranges::copy(kCapturedName, std::next(captured.begin(), 12));
    captured[127] = 0x80;
    captured[128] = 0x3f;
    const auto capturedObject = net::parseGameObjectQueryResponse(captured);
    REQUIRE(capturedObject);
    CHECK(capturedObject->names[0] == "upperLdoor");
}

TEST_CASE("net: guild and pet query response parsers") {
    using namespace ow;
    const auto guild = guildResponse();
    const auto info = net::parseGuildQueryResponse(guild);
    REQUIRE(info);
    CHECK(info->id == 42);
    CHECK(info->name == "Test Guild");
    CHECK(info->rankCount == 2);

    const auto pet = petResponse();
    const auto name = net::parsePetNameQueryResponse(pet);
    REQUIRE(name);
    CHECK(name->number == 9001);
    CHECK(name->name == "Bubbles");
    CHECK(name->hasDeclinedNames);
}

TEST_CASE("net: query builders and unknown-entry responses") {
    using namespace ow;
    CHECK(net::buildGameObjectQuery(0x50aa, 0x1122334455667788) ==
          std::vector<std::uint8_t>{0xaa, 0x50, 0, 0, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11});
    CHECK(net::buildGuildQuery(42) == std::vector<std::uint8_t>{42, 0, 0, 0});
    CHECK(net::buildPetNameQuery(9001, 0x1122334455667788) ==
          std::vector<std::uint8_t>{0x29, 0x23, 0, 0, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11});

    ow::core::ByteWriter unknown;
    unknown.put(std::uint32_t{0x8000002a});
    const auto object = net::parseGameObjectQueryResponse(unknown.data());
    const auto guild = net::parseGuildQueryResponse(unknown.data());
    const auto pet = net::parsePetNameQueryResponse(unknown.data());
    REQUIRE(object);
    REQUIRE(guild);
    REQUIRE(pet);
    CHECK_FALSE(object->found);
    CHECK_FALSE(guild->found);
    CHECK_FALSE(pet->found);
}

TEST_CASE("client: Session caches and sends gameobject, guild and pet queries once") {
    using namespace ow;
    test::SessionFixture fixture;
    auto& session = fixture.session();

    CHECK(session.gameObjectStats(0x50aa, 0x1122334455667788) == nullptr);
    CHECK(session.gameObjectStats(0x50aa, 0) == nullptr);
    CHECK(fixture.sent(net::opcode::CMSG_GAMEOBJECT_QUERY).size() == 1);
    fixture.deliver(net::opcode::SMSG_GAMEOBJECT_QUERY_RESPONSE, gameObjectResponse());
    REQUIRE(session.gameObjectStats(0x50aa, 0) != nullptr);
    CHECK(session.gameObjectStats(0x50aa, 0)->names[0] == "upperLdoor");

    CHECK(session.guildInfo(42) == nullptr);
    CHECK(session.guildInfo(42) == nullptr);
    CHECK(fixture.sent(net::opcode::CMSG_GUILD_QUERY).size() == 1);
    fixture.deliver(net::opcode::SMSG_GUILD_QUERY_RESPONSE, guildResponse());
    REQUIRE(session.guildInfo(42) != nullptr);
    CHECK(session.guildInfo(42)->name == "Test Guild");

    CHECK(session.petName(9001, 0x1122334455667788) == nullptr);
    CHECK(session.petName(9001, 0) == nullptr);
    CHECK(fixture.sent(net::opcode::CMSG_PET_NAME_QUERY).size() == 1);
    fixture.deliver(net::opcode::SMSG_PET_NAME_QUERY_RESPONSE, petResponse());
    REQUIRE(session.petName(9001, 0) != nullptr);
    CHECK(session.petName(9001, 0)->name == "Bubbles");
}

TEST_CASE("client: creature queries leave with the create batch, in block order") {
    using namespace ow;
    test::SessionFixture f;
    f.transport().clearSent();
    constexpr std::uint64_t kWolf = 0xF130000000000111ull;
    constexpr std::uint64_t kPlayer = 0x0000000000000112ull;
    constexpr std::uint64_t kBear = 0xF130000000000113ull;
    constexpr std::uint64_t kChest = 0xF040000000000114ull;
    constexpr std::uint64_t kNoEntry = 0xF130000000000115ull;
    constexpr std::uint64_t kBoar = 0xF130000000000116ull;

    createBatch(f, {
                       {.guid = kWolf, .entry = 0x17e},
                       {.guid = kPlayer, .entry = 0x55, .typeFlags = 0x19, .type = net::ObjectTypeId::Player},
                       {.guid = kBear, .entry = 0x1e5},
                       {.guid = kChest, .entry = 0x77, .typeFlags = 0x5, .type = net::ObjectTypeId::GameObject},
                       {.guid = kNoEntry, .entry = 0},
                       {.guid = kBoar, .entry = 0x2d1},
                   });
    const auto queries = creatureQueries(f);
    REQUIRE(queries.size() == 3);
    CHECK(queries[0].entry == 0x17e);
    CHECK(queries[0].guid == kWolf);
    CHECK(queries[1].entry == 0x1e5);
    CHECK(queries[1].guid == kBear);
    CHECK(queries[2].entry == 0x2d1);
    CHECK(queries[2].guid == kBoar);
}

TEST_CASE("client: one creature query per entry until its answer arrives") {
    using namespace ow;
    test::SessionFixture f;
    auto& session = f.session();
    f.transport().clearSent();
    constexpr std::uint64_t kFirst = 0xF130000000000201ull;
    constexpr std::uint64_t kSecond = 0xF130000000000202ull;
    constexpr std::uint64_t kThird = 0xF130000000000203ull;

    createBatch(f, {{.guid = kFirst, .entry = 0x2a1}, {.guid = kSecond, .entry = 0x2a1}});
    auto queries = creatureQueries(f);
    REQUIRE(queries.size() == 1);
    CHECK(queries[0].guid == kFirst); // the cache's query names the guid of the first unit
    CHECK(session.creatureQueryPending(0x2a1));

    // A second batch with the same entry while the first answer is out only adds a waiter.
    createBatch(f, {{.guid = kThird, .entry = 0x2a1}});
    CHECK(creatureQueries(f).size() == 1);

    f.deliver(net::opcode::SMSG_CREATURE_QUERY_RESPONSE, creatureResponse(0x2a1, "Marshal Marris"));
    CHECK_FALSE(session.creatureQueryPending(0x2a1));
    REQUIRE(session.creatureName(0x2a1, kFirst) != nullptr);
    CHECK(session.creatureName(0x2a1, kFirst)->name == "Marshal Marris");

    // Cached: a new creature of that entry asks nothing; a new entry still does.
    createBatch(f, {{.guid = kFirst + 3, .entry = 0x2a1}, {.guid = kFirst + 4, .entry = 0x2a2}});
    queries = creatureQueries(f);
    REQUIRE(queries.size() == 2);
    CHECK(queries[1].entry == 0x2a2);
}

TEST_CASE("client: gameobject queries leave with the create batch, one per entry") {
    using namespace ow;
    test::SessionFixture f;
    auto& session = f.session();
    f.transport().clearSent();
    constexpr std::uint64_t kChest = 0xF040000000000201ull;
    constexpr std::uint64_t kDoor = 0xF040000000000202ull;
    constexpr std::uint64_t kSecondChest = 0xF040000000000203ull;
    constexpr std::uint64_t kNoEntry = 0xF040000000000204ull;
    constexpr std::uint64_t kWolf = 0xF130000000000205ull;
    constexpr std::uint32_t kMoTransport = static_cast<std::uint32_t>(net::uf::kGoTypeMoTransport) << 8;

    createBatch(f, {
                       {
                           .guid = kChest,
                           .entry = 0x50aa,
                           .typeFlags = 0x21,
                           .type = net::ObjectTypeId::GameObject,
                           .bytes1 = (2U << 8) | 1U,
                       },
                       {
                           .guid = kDoor,
                           .entry = 0x50ab,
                           .typeFlags = 0x21,
                           .type = net::ObjectTypeId::GameObject,
                           .bytes1 = (8U << 8) | 1U,
                       },
                       {
                           .guid = kSecondChest,
                           .entry = 0x50aa,
                           .typeFlags = 0x21,
                           .type = net::ObjectTypeId::GameObject,
                           .bytes1 = (2U << 8) | 1U,
                       },
                       {.guid = kNoEntry, .entry = 0, .typeFlags = 0x21, .type = net::ObjectTypeId::GameObject},
                       {.guid = kWolf, .entry = 0x17e},
                   });
    // Every gameobject type asks, not just MoTransports; cache misses send one query per distinct entry,
    // in block order, naming the guid of the first object of that entry (T-0520).
    auto queries = gameObjectQueries(f);
    REQUIRE(queries.size() == 2);
    CHECK(queries[0].entry == 0x50aa);
    CHECK(queries[0].guid == kChest);
    CHECK(queries[1].entry == 0x50ab);
    CHECK(queries[1].guid == kDoor);

    // A MoTransport still asks for the fields its path needs.
    createBatch(f, {
                       {
                           .guid = kChest + 0x20,
                           .entry = 0x50ac,
                           .typeFlags = 0x21,
                           .type = net::ObjectTypeId::GameObject,
                           .bytes1 = kMoTransport | 1U,
                       },
                   });
    queries = gameObjectQueries(f);
    REQUIRE(queries.size() == 3);
    CHECK(queries[2].entry == 0x50ac);

    f.deliver(net::opcode::SMSG_GAMEOBJECT_QUERY_RESPONSE, gameObjectResponse());
    createBatch(f, {
                       {
                           .guid = kChest + 0x30,
                           .entry = 0x50aa,
                           .typeFlags = 0x21,
                           .type = net::ObjectTypeId::GameObject,
                           .bytes1 = (2U << 8) | 1U,
                       },
                   });
    CHECK(gameObjectQueries(f).size() == 3); // cached entry: no second query
    CHECK(session.gameObjectStats(0x50aa, kChest) != nullptr);
}

TEST_CASE("client: entering the world asks for Stationery.dbc item entries") {
    using namespace ow;
    test::SessionFixture f;
    f.transport().clearSent();
    constexpr std::array<std::uint32_t, 7> kStationery{8164, 9311, 18154, 21140, 22058, 34171, 46830};

    f.session().setStationeryItems(kStationery);
    f.session().setGameUiInWorld();
    CHECK(itemQueries(f) == std::vector<std::uint32_t>(kStationery.begin(), kStationery.end()));

    // Entering again asks nothing: the original's item cache also keeps one query per entry.
    f.session().setGameUiInWorld();
    CHECK(itemQueries(f).size() == kStationery.size());
}
