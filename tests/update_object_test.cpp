#include "ow/net/byte_buffer.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"
#include "ow/object/object_manager.hpp"

#include <doctest/doctest.h>

using namespace ow::net;

TEST_CASE("update object: create (living, self) + values, then out of range") {
    ByteWriter w;
    w.put(std::uint32_t{2});
    // block 1: CREATE_OBJECT2 of a player, guid 0x3EA packed as mask 0b11 + 2 bytes
    w.put(std::uint8_t{3}).put(std::uint8_t{0x03}).put(std::uint8_t{0xEA}).put(std::uint8_t{0x03});
    w.put(std::uint8_t{4}); // TYPEID_PLAYER
    w.put(std::uint16_t{update_flag::Self | update_flag::Living});
    w.put(std::uint32_t{0}).put(std::uint16_t{0}).put(std::uint32_t{1234});         // flags, flags2, time
    w.put(1.0f).put(2.0f).put(3.0f).put(0.5f);                                      // position, orientation
    w.put(std::uint32_t{0});                                                         // fall time
    for (int i = 0; i < 9; ++i) w.put(7.0f);                                         // speeds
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
    REQUIRE(b.movement->movement.has_value());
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
    ByteWriter w;
    w.put(std::uint32_t{0}).put(std::uint8_t{0xAA});
    CHECK_FALSE(parseUpdateObject(w.data()).has_value());
}
