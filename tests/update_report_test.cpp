#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/capture.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"
#include "ow/object/update_report.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

using namespace ow::net;
namespace uf = ow::net::uf;

namespace {

// The wire's packed guid: a mask of the nonzero bytes, then those bytes low first.
void putGuid(ow::core::ByteWriter& w, std::uint64_t guid) {
    std::array<std::uint8_t, 8> bytes{};
    std::uint8_t mask = 0;
    std::size_t count = 0;
    for (int i = 0; i < 8; ++i) {
        const auto byte = static_cast<std::uint8_t>(guid >> (8 * i));
        if (byte != 0) {
            mask |= static_cast<std::uint8_t>(1u << i);
            bytes[count] = byte;
            ++count;
        }
    }
    w.put(mask);
    for (std::size_t i = 0; i < count; ++i) {
        w.put(bytes[i]);
    }
}

// u8 maskBlocks, u32 mask[maskBlocks], then one u32 per set bit in index order.
void putValues(ow::core::ByteWriter& w, const ValuesUpdate& values) {
    std::uint8_t blocks = 1;
    for (const auto& entry : values) {
        blocks = std::max(blocks, static_cast<std::uint8_t>(entry.first / 32 + 1));
    }
    w.put(blocks);
    for (std::uint8_t block = 0; block < blocks; ++block) {
        std::uint32_t mask = 0;
        for (const auto& entry : values) {
            if (entry.first / 32 == block) {
                mask |= 1u << (entry.first % 32);
            }
        }
        w.put(mask);
    }
    for (std::uint8_t block = 0; block < blocks; ++block) {
        for (const auto& entry : values) {
            if (entry.first / 32 == block) {
                w.put(entry.second);
            }
        }
    }
}

// CREATE_OBJECT2 of `type`, with the movement block its kind of object carries: a unit or player
// lives and moves, a gameobject or corpse only has a position, an item has none at all.
void putCreate(ow::core::ByteWriter& w, std::uint64_t guid, ObjectTypeId type, const Vec3& at,
               const ValuesUpdate& values) {
    w.put(std::uint8_t{3});
    putGuid(w, guid);
    w.put(std::uint8_t{std::to_underlying(type)});
    if (type == ObjectTypeId::Unit || type == ObjectTypeId::Player) {
        w.put(std::uint16_t{update_flag::Living});
        w.put(std::uint32_t{0});                   // movement flags
        w.put(std::uint16_t{0});                   // flags2
        w.put(std::uint32_t{0});                   // time
        w.put(at.x).put(at.y).put(at.z).put(0.5f); // position, orientation
        w.put(std::uint32_t{0});                   // fall time
        for (int i = 0; i < 9; ++i) {
            w.put(1.0f); // run speeds, so a living block parses as one
        }
    } else if (type == ObjectTypeId::GameObject || type == ObjectTypeId::Corpse) {
        w.put(std::uint16_t{update_flag::StationaryPosition});
        w.put(at.x).put(at.y).put(at.z).put(0.5f);
    } else {
        w.put(std::uint16_t{0}); // no movement: nothing says where it is
    }
    putValues(w, values);
}

void putValuesBlock(ow::core::ByteWriter& w, std::uint64_t guid, const ValuesUpdate& values) {
    w.put(std::uint8_t{0}); // UpdateType::Values
    putGuid(w, guid);
    putValues(w, values);
}

std::vector<std::string> reportCapture(const std::filesystem::path& path) {
    std::vector<std::string> lines;
    const auto capture = ow::net::readCapture(path);
    REQUIRE(capture.has_value());
    ow::object::ObjectReport report;
    for (const auto& packet : capture->packets) {
        const auto parsed = parseUpdatePacket(packet.opcode, packet.payload);
        REQUIRE(parsed.has_value());
        for (const auto& line : report.apply(*parsed)) {
            lines.push_back(line);
        }
    }
    return lines;
}

} // namespace

TEST_CASE("report: a capture's created objects and the value updates of their fields") {
    const auto path = ow::test::tempDir("report") / "objects.owpk";

    constexpr std::uint64_t kUnit = 0xF130000000000007ull;
    constexpr std::uint64_t kPlayer = 0xF100000000000001ull;
    constexpr std::uint64_t kGameObject = 0xF110000000000002ull;
    constexpr std::uint64_t kCorpse = 0xF120000000000003ull;
    constexpr std::uint64_t kItem = 0xF14000000000000Aull;
    constexpr std::uint64_t kUnknown = 0xF150000000000009ull;
    static constexpr auto kOwnerHigh = static_cast<std::uint16_t>(uf::CORPSE_FIELD_OWNER + 1);

    const Vec3 unitAt{.x = 1.0f, .y = 2.0f, .z = 3.0f};
    const Vec3 playerAt{.x = 4.0f, .y = 5.0f, .z = 6.0f};
    const Vec3 gameObjectAt{.x = 7.0f, .y = 8.0f, .z = 9.0f};
    const Vec3 corpseAt{.x = 10.0f, .y = 11.0f, .z = 12.0f};

    const ValuesUpdate unitValues{
        {uf::UNIT_FIELD_HEALTH, 1000u},
        {uf::UNIT_FIELD_DISPLAYID, 456u},
        {uf::UNIT_FIELD_BYTES_1, 0u},
    };
    const ValuesUpdate playerValues{
        {uf::UNIT_FIELD_BYTES_0, 0x00000101u}, // race 1, class 1
        {uf::UNIT_FIELD_HEALTH, 1000u},
        {uf::UNIT_FIELD_DISPLAYID, 1u},
        {uf::UNIT_FIELD_BYTES_1, 0u},
    };
    const ValuesUpdate gameObjectValues{
        {uf::GAMEOBJECT_DISPLAYID, 151967u},
        {uf::GAMEOBJECT_BYTES_1, 0xFF000001u}, // state 1 in byte 0; the rest of the word is not the state
    };
    const ValuesUpdate corpseValues{
        {uf::CORPSE_FIELD_OWNER, 1u},
        {kOwnerHigh, 0xF1000000u},
        {uf::CORPSE_FIELD_DISPLAY_ID, 10000u},
        {uf::CORPSE_FIELD_FLAGS, 0x05u},
    };

    // Packet 1: one create block per type the report has fields for, plus an item it has not.
    ow::core::ByteWriter creates;
    creates.put(std::uint32_t{5});
    putCreate(creates, kUnit, ObjectTypeId::Unit, unitAt, unitValues);
    putCreate(creates, kPlayer, ObjectTypeId::Player, playerAt, playerValues);
    putCreate(creates, kGameObject, ObjectTypeId::GameObject, gameObjectAt, gameObjectValues);
    putCreate(creates, kCorpse, ObjectTypeId::Corpse, corpseAt, corpseValues);
    const Vec3 nowhere{}; // no movement block: the report must not claim a position it was never given
    const ValuesUpdate noValues{};
    putCreate(creates, kItem, ObjectTypeId::Item, nowhere, noValues);

    // Packet 2: value updates - a watched field, an unwatched one, the high word of a guid field,
    // an object created before the capture (nothing to say about it) and one with no watched fields.
    const ValuesUpdate unitUpdates{
        {uf::UNIT_FIELD_HEALTH, 500u},
        {uf::UNIT_FIELD_LEVEL, 10u}, // not one of the reported fields
        {uf::UNIT_FIELD_BYTES_1, 1u},
    };
    ow::core::ByteWriter updates;
    updates.put(std::uint32_t{4});
    putValuesBlock(updates, kUnit, unitUpdates);
    putValuesBlock(updates, kCorpse, {{kOwnerHigh, 0xF1000001u}});
    putValuesBlock(updates, kUnknown, {{uf::UNIT_FIELD_HEALTH, 42u}});
    putValuesBlock(updates, kItem, {{uf::OBJECT_FIELD_ENTRY, 64u}});

    {
        auto writer = ow::net::CaptureFileWriter::create(path, 12340);
        REQUIRE(writer.has_value());
        writer->append(ow::net::Direction::ServerToClient, opcode::SMSG_UPDATE_OBJECT, creates.data());
        writer->append(ow::net::Direction::ServerToClient, opcode::SMSG_UPDATE_OBJECT, updates.data());
    }

    // Kept out of the list below: clang-format would split the literal and the split reads like a
    // missing comma to bugprone-suspicious-missing-comma.
    const std::string corpseCreate =
        "0xf120000000000003 create corpse at (10.0, 11.0, 12.0) owner=0xf100000000000001 display=10000 flags=0x5 bones";

    const auto lines = reportCapture(path);
    const std::vector<std::string> expected{
        "0xf130000000000007 create unit at (1.0, 2.0, 3.0) display=456 health=1000 stand=stand",
        "0xf100000000000001 create player at (4.0, 5.0, 6.0) display=1 health=1000 stand=stand race/class=1/1",
        "0xf110000000000002 create gameobject at (7.0, 8.0, 9.0) display=151967 state=1",
        corpseCreate,
        "0xf14000000000000a create item",
        "0xf130000000000007 update health=500",
        "0xf130000000000007 update stand=sit",
        "0xf120000000000003 update owner=0xf100000100000001",
    };
    CHECK(lines == expected);
}
