#include "ow/core/bytes.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"
#include "ow/object/object_manager.hpp"

#include <doctest/doctest.h>
#include <zlib.h>

#include <cmath>
#include <cstring>

using namespace ow::net;

TEST_CASE("update object: create (living, self) + values, then out of range") {
    ow::core::ByteWriter w;
    w.put(std::uint32_t{2});
    // block 1: CREATE_OBJECT2 of a player, guid 0x3EA packed as mask 0b11 + 2 bytes
    w.put(std::uint8_t{3}).put(std::uint8_t{0x03}).put(std::uint8_t{0xEA}).put(std::uint8_t{0x03});
    w.put(std::uint8_t{4}); // TYPEID_PLAYER
    w.put(std::uint16_t{update_flag::Self | update_flag::Living});
    w.put(std::uint32_t{0}).put(std::uint16_t{0}).put(std::uint32_t{1234}); // flags, flags2, time
    w.put(1.0f).put(2.0f).put(3.0f).put(0.5f);                              // position, orientation
    w.put(std::uint32_t{0});                                                // fall time
    for (int i = 0; i < 9; ++i) w.put(7.0f);                                // speeds
    // values: health (0x18) = 100 → mask block 0 bit 24
    w.put(std::uint8_t{1}).put(std::uint32_t{1u << uf::UNIT_FIELD_HEALTH}).put(std::uint32_t{100});
    // block 2: OUT_OF_RANGE with one guid
    w.put(std::uint8_t{4}).put(std::uint32_t{1}).put(std::uint8_t{0x01}).put(std::uint8_t{0x99});

    auto blocks = parseUpdateObject(w.data());
    REQUIRE(blocks.has_value());
    REQUIRE(blocks->size() == 2);
    const auto& b = (*blocks)[0];
    CHECK(b.guid == 0x3EA);
    CHECK(b.objectType == ObjectTypeId::Player);
    REQUIRE(b.movement.has_value());
    REQUIRE(b.movement->movement.has_value()); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 36.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 37.
    CHECK(b.movement->movement->position.y == doctest::Approx(2.0f));
    REQUIRE(b.values.size() == 1);
    CHECK(b.values[0].first == uf::UNIT_FIELD_HEALTH);
    CHECK((*blocks)[1].guids == std::vector<std::uint64_t>{0x99});

    ow::object::ObjectManager mgr;
    mgr.apply(*blocks);
    CHECK(mgr.activePlayer() == 0x3EA);
    const auto* player = mgr.find(0x3EA);
    REQUIRE(player != nullptr);
    CHECK(player->u32(uf::UNIT_FIELD_HEALTH) == 100);
    CHECK(player->fields().size() == uf::PLAYER_END);
}

TEST_CASE("update object: trailing bytes are an error") {
    ow::core::ByteWriter w;
    w.put(std::uint32_t{0}).put(std::uint8_t{0xAA});
    CHECK_FALSE(parseUpdateObject(w.data()).has_value());
}

TEST_CASE("update object: parseUpdatePacket takes either opcode") {
    // One OUT_OF_RANGE block, guid 0x99.
    ow::core::ByteWriter w;
    w.put(std::uint32_t{1}).put(std::uint8_t{4}).put(std::uint32_t{1}).put(std::uint8_t{0x01}).put(std::uint8_t{0x99});
    const auto& raw = w.data();

    auto plain = parseUpdatePacket(opcode::SMSG_UPDATE_OBJECT, raw);
    REQUIRE(plain.has_value());
    CHECK((*plain)[0].guids == std::vector<std::uint64_t>{0x99});

    // SMSG_COMPRESSED_UPDATE_OBJECT: u32 inflated size, then zlib.
    uLongf size = compressBound(static_cast<uLong>(raw.size()));
    std::vector<std::uint8_t> packed(4 + size);
    const auto rawSize = static_cast<std::uint32_t>(raw.size());
    std::memcpy(packed.data(), &rawSize, 4);
    REQUIRE(compress2(packed.data() + 4, &size, raw.data(), static_cast<uLong>(raw.size()), Z_DEFAULT_COMPRESSION) ==
            Z_OK);
    packed.resize(4 + size);
    auto inflated = parseUpdatePacket(opcode::SMSG_COMPRESSED_UPDATE_OBJECT, packed);
    REQUIRE(inflated.has_value());
    CHECK((*inflated)[0].guids == std::vector<std::uint64_t>{0x99});

    // The plain opcode doesn't inflate: a compressed payload is a parse error, not a crash.
    CHECK_FALSE(parseUpdatePacket(opcode::SMSG_UPDATE_OBJECT, packed).has_value());
}

TEST_CASE("opcodes: the move list is the handler table's, by name") {
    CHECK(opcode::kMoveOpcodes.size() == 37); // registrations of NetClient_HandleMove @ 0x00741B60
    CHECK(opcode::isMoveOpcode(opcode::MSG_MOVE_HEARTBEAT));
    CHECK(opcode::isMoveOpcode(opcode::MSG_MOVE_GRAVITY_CHNG));
    CHECK_FALSE(opcode::isMoveOpcode(opcode::MSG_MOVE_TELEPORT_ACK));
    static_assert(opcode::isMoveOpcode(opcode::MSG_MOVE_JUMP)); // usable at compile time
}

TEST_CASE("update object: packed gameobject rotation (inverse of the client's packer)") {
    // A real create block from AzerothCore (captures/2026-10-13-073557.owpk): Northshire chair 151967,
    // orientation 2.766; its packed rotation unpacks to a pure yaw of the same angle.
    const float yaw = 2.766f;
    const Quaternion q{.x = 0, .y = 0, .z = std::sin(yaw / 2), .w = std::cos(yaw / 2)};
    const auto packed = packRotation(q);
    const auto back = unpackRotation(packed);
    CHECK(back.x == doctest::Approx(0.0f));
    CHECK(back.y == doctest::Approx(0.0f));
    CHECK(back.z == doctest::Approx(q.z).epsilon(1e-5));
    CHECK(back.w == doctest::Approx(q.w).epsilon(1e-4));
    CHECK(std::atan2(2.0f * back.w * back.z, 1.0f - 2.0f * back.z * back.z) == doctest::Approx(yaw).epsilon(1e-4));

    // Tilted, and w < 0: the packer flips the sign so w can be implied (the same rotation).
    const Quaternion tilt{.x = -0.2f, .y = 0.1f, .z = 0.5f, .w = -0.8366600f}; // unit length
    const auto t = unpackRotation(packRotation(tilt));
    CHECK(t.x == doctest::Approx(0.2f).epsilon(1e-5));
    CHECK(t.y == doctest::Approx(-0.1f).epsilon(1e-5));
    CHECK(t.z == doctest::Approx(-0.5f).epsilon(1e-5));
    CHECK(t.w == doctest::Approx(0.83666f).epsilon(1e-4));
    CHECK(unpackRotation(0).w == doctest::Approx(1.0f)); // no rotation
}

TEST_CASE("update object: a dynamic object's create block, LOWGUID and all (captured)") {
    // Blizzard's area object, as the test server sent it (T-0201's capture, 2026-10-22): one
    // CREATE_OBJECT2 block, flags POSITION | STATIONARY_POSITION | LOWGUID (0x150), the low guid 2.
    const std::vector<std::uint8_t> payload = {
        0x01, 0x00, 0x00, 0x00, 0x03, 0x81, 0x02, 0xf1, 0x06, 0x50, 0x01, 0x00, 0xc9, 0x5a, 0x0b, 0xc6,
        0xac, 0x9b, 0xf0, 0xc2, 0xa0, 0x23, 0xa4, 0x42, 0xc9, 0x5a, 0x0b, 0xc6, 0xac, 0x9b, 0xf0, 0xc2,
        0xa0, 0x23, 0xa4, 0x42, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
        0x01, 0x5f, 0x0f, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf1, 0x41, 0x00, 0x00,
        0x00, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3f, 0xee, 0x03, 0x00, 0x00, 0x01, 0x00, 0x00,
        0x00, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0x9e, 0x59, 0x06, 0x00,
    };
    const auto parsed = ow::net::parseUpdateObject(payload);
    REQUIRE(parsed.has_value());
    const auto all = parsed.value_or(std::vector<ow::net::UpdateBlock>{});
    REQUIRE(all.size() == 1);
    const auto& block = all.front();
    CHECK(block.type == ow::net::UpdateType::CreateObject2);
    CHECK(block.guid == 0xF100000000000002ull);
    CHECK(block.objectType == ow::net::ObjectTypeId::DynamicObject);
    REQUIRE(block.movement.has_value());
    const auto movement = block.movement.value_or(ow::net::MovementBlock{});
    CHECK(movement.updateFlags == 0x150);
    CHECK_FALSE(movement.unknown.has_value());
    CHECK(movement.lowGuid == std::optional<std::uint32_t>{2u}); // the GUID's counter
    REQUIRE(movement.position.has_value());
    const auto at = movement.position.value_or(ow::net::Vec3{});
    CHECK(at.x == doctest::Approx(-8918.7f).epsilon(1e-4));
    CHECK(at.z == doctest::Approx(82.07f).epsilon(1e-3));
}
