// SMSG_INVENTORY_CHANGE_FAILURE as the client shows it (0x006E2E90 -> 0x00753BB0), and the item requests T-0349
// added. The failure's layout is net/inventory.hpp's: u8 error, two u64 item guids, a u8, then what the error adds.

#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/inventory.hpp"
#include "ow/net/opcodes.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string_view>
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

TEST_CASE("session: a refusal unlocks both items (T-0368)") {
    SessionFixture f;
    auto& session = f.session();
    constexpr std::uint64_t kItem1 = 0x4000000000000001ull;
    constexpr std::uint64_t kItem2 = 0x4000000000000002ull;
    ow::core::ByteWriter w;
    w.put(std::uint8_t{0x01}).put(kItem1).put(kItem2).put(std::uint8_t{0}).put(std::uint32_t{30});
    f.deliver(opcode::SMSG_INVENTORY_CHANGE_FAILURE, std::move(w).data());
    CHECK(session.takeItemUnlocks() == std::vector<std::uint64_t>{kItem1, kItem2});
    CHECK(session.takeItemUnlocks().empty()); // drained once
}

TEST_CASE("session: item text and the banker (T-0368)") {
    SessionFixture f;
    f.transport().clearSent();
    f.session().queryItemText(0x4000000000000101ull);
    f.session().activateBanker(0xF130000000000123ull);
    const auto sent = f.transport().sent();
    REQUIRE(sent.size() == 2);
    CHECK(sent[0].opcode == opcode::CMSG_ITEM_TEXT_QUERY);
    CHECK(sent[0].payload.size() == 8);
    CHECK(sent[1].opcode == opcode::CMSG_BANKER_ACTIVATE);

    // SMSG_ITEM_TEXT_QUERY_RESPONSE: u8 flag (0 = the last page), u64 guid, the text and its NUL (0x00635A40).
    ow::core::ByteWriter text;
    text.put(std::uint8_t{0}).put(std::uint64_t{0x4000000000000101ull});
    for (const char c : std::string_view("A page to read")) {
        text.put(static_cast<std::uint8_t>(c));
    }
    text.put(std::uint8_t{0});
    f.deliver(opcode::SMSG_ITEM_TEXT_QUERY_RESPONSE, std::move(text).data());
    auto pages = f.session().takeItemTexts();
    REQUIRE(pages.size() == 1);
    CHECK_FALSE(pages[0].more);
    CHECK(pages[0].item == 0x4000000000000101ull);
    CHECK(pages[0].text == "A page to read");
    CHECK(f.session().takeItemTexts().empty());

    // The server answers a banker activation with its guid (0x0057B8D0); SMSG_GOSSIP_COMPLETE closes it.
    ow::core::ByteWriter bank;
    bank.put(std::uint64_t{0xF130000000000123ull});
    f.deliver(opcode::SMSG_BANKER_ACTIVATE, std::move(bank).data());
    CHECK(f.session().takeBankers() == std::vector<std::uint64_t>{0xF130000000000123ull});
}

TEST_CASE("net: item text response reads the client's flag, guid and text (0x00635A40)") {
    ow::core::ByteWriter w;
    w.put(std::uint8_t{1}); // a translation in progress: the client stops at the flag
    auto more = ow::net::parseItemTextResponse(w.data());
    REQUIRE(more);
    CHECK(more->more);
    CHECK(more->item == 0);
    CHECK(more->text.empty());

    ow::core::ByteWriter done;
    done.put(std::uint8_t{0}).put(std::uint64_t{0x1234});
    for (const char c : std::string_view("hello")) {
        done.put(static_cast<std::uint8_t>(c));
    }
    done.put(std::uint8_t{0});
    auto page = ow::net::parseItemTextResponse(done.data());
    REQUIRE(page);
    CHECK_FALSE(page->more);
    CHECK(page->item == 0x1234);
    CHECK(page->text == "hello");
    const std::vector<std::uint8_t> truncated{0}; // no guid after the flag
    CHECK_FALSE(ow::net::parseItemTextResponse(truncated));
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
