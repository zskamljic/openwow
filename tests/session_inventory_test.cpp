// SMSG_INVENTORY_CHANGE_FAILURE as the client shows it (0x006E2E90 -> 0x00753BB0), and the item requests T-0349
// added. The failure's layout is net/inventory.hpp's: u8 error, two u64 item guids, a u8, then what the error adds.

#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/inventory.hpp"
#include "ow/net/opcodes.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

using ow::test::SessionFixture;
namespace opcode = ow::net::opcode;

namespace {

std::vector<std::uint8_t> failure(std::uint8_t error, std::uint32_t level = 0) {
    ow::core::ByteWriter w;
    w.put(error).put(std::uint64_t{0x4000000000000001ull}).put(std::uint64_t{0}).put(std::uint8_t{0});
    if (error == 0x01 || error == 0x57) {
        w.put(level);
    }
    return std::move(w).data();
}

} // namespace

TEST_CASE("session: an inventory failure is the client's UI error") {
    SessionFixture f;
    auto& session = f.session();
    (void)session.takeChatLines();

    f.deliver(opcode::SMSG_INVENTORY_CHANGE_FAILURE, failure(0x01, 30)); // "You must reach level %d to use that item."
    auto lines = session.takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].origin == ow::client::Session::ChatLine::Origin::ChatError);
    CHECK(lines[0].notice == "ERR_CANT_EQUIP_LEVEL_I");
    CHECK(lines[0].noticeArg == "30");
    CHECK_FALSE(lines[0].errorInChat);

    f.deliver(opcode::SMSG_INVENTORY_CHANGE_FAILURE, failure(0x32)); // the bags are full
    lines = session.takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].notice == "ERR_INV_FULL");
    CHECK(lines[0].noticeArg.empty());

    f.deliver(opcode::SMSG_INVENTORY_CHANGE_FAILURE, {0x00}); // error 0: the client stops after the byte
    CHECK(session.takeChatLines().empty());
}

TEST_CASE("net: the inventory errors' game errors (0x00753BB0)") {
    using ow::net::inventoryErrorKey;
    CHECK(inventoryErrorKey(0x00).empty());
    CHECK(inventoryErrorKey(0x03) == "ERR_WRONG_SLOT");
    CHECK(inventoryErrorKey(0x04) == "ERR_BAG_FULL"); // not in the switch: its default
    CHECK(inventoryErrorKey(0x18) == "ERR_DROP_BOUND_ITEM");
    CHECK(inventoryErrorKey(0x51).empty());
    CHECK(inventoryErrorKey(0x5B) == "ERR_ITEM_INVENTORY_FULL_SATCHEL");
    CHECK(inventoryErrorKey(0x5C) == "ERR_BAG_FULL");
    CHECK(inventoryErrorKey(0xFF) == "ERR_BAG_FULL");
}

TEST_CASE("session: opening an item and choosing ammunition") {
    SessionFixture f;
    f.transport().clearSent();
    f.session().openItem(19, 2);
    f.session().setAmmo(2512);
    const auto sent = f.transport().sent();
    REQUIRE(sent.size() == 2);
    CHECK(sent[0].opcode == opcode::CMSG_OPEN_ITEM);
    CHECK(sent[0].payload == std::vector<std::uint8_t>{19, 2});
    CHECK(sent[1].opcode == opcode::CMSG_SET_AMMO);
    CHECK(sent[1].payload == std::vector<std::uint8_t>{0xD0, 0x09, 0x00, 0x00}); // 2512 = 0x09D0
}
