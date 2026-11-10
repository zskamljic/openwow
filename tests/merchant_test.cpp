/// @file merchant_test.cpp
/// The vendor and trainer packets (T-0336): the layouts the client's readers take (0x006D9960, 0x006CDD10,
/// 0x006CDBA0, 0x006D1540, 0x006D12C0, 0x006D8410) and what it sends. docs/protocol/merchant.md.
#include "ow/core/bytes.hpp"
#include "ow/net/merchant.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

namespace net = ow::net;

namespace {

constexpr std::uint64_t kVendor = 0xF13000004400ABCDull;

std::vector<std::uint8_t> listOf(std::uint8_t count, int rows) {
    ow::core::ByteWriter w;
    w.put(kVendor).put(count);
    for (int i = 0; i < rows; ++i) {
        const auto n = static_cast<std::uint32_t>(i);
        // slot, item, display, stock, price, durability, buy count, extended cost
        w.put(n + 1)
            .put(2500 + n)
            .put(7000 + n)
            .put(i == 0 ? 0xFFFFFFFFu : 3u)
            .put(10 * (n + 1))
            .put(0u)
            .put(1u)
            .put(0u);
    }
    return std::move(w).data();
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("merchant: SMSG_LIST_INVENTORY rows, and the error byte of an empty list") {
    const auto list = net::parseListInventory(listOf(2, 2));
    REQUIRE(list);
    CHECK(list->vendor == kVendor);
    REQUIRE(list->items.size() == 2);
    CHECK(list->items[0].slot == 1);
    CHECK(list->items[0].item == 2500);
    CHECK(list->items[0].displayId == 7000);
    CHECK(list->items[0].stock == net::kUnlimitedStock);
    CHECK(list->items[1].stock == 3);
    CHECK(list->items[1].price == 20);
    CHECK(list->items[1].buyCount == 1);
    CHECK(list->error == 0xFF);

    auto empty = listOf(0, 0);
    empty.push_back(2); // "You are too far away"
    const auto none = net::parseListInventory(empty);
    REQUIRE(none);
    CHECK(none->items.empty());
    CHECK(none->error == 2);

    // 151 rows is a fatal error in the client (0x008889B0): not a packet it takes.
    CHECK(!net::parseListInventory(listOf(151, 0)));
    // Rows past the payload read as zeros (the client's reader past the end).
    const auto cut = net::parseListInventory(listOf(3, 2));
    REQUIRE(cut);
    REQUIRE(cut->items.size() == 3);
    CHECK(cut->items[2].item == 0);
}

TEST_CASE("merchant: SMSG_BUY_ITEM, SMSG_BUY_FAILED and SMSG_SELL_ITEM") {
    ow::core::ByteWriter buy;
    buy.put(kVendor).put(std::uint32_t{2}).put(std::uint32_t{4}).put(std::uint32_t{1});
    const auto b = net::parseBuyItem(std::move(buy).data());
    REQUIRE(b);
    CHECK(b->vendor == kVendor);
    CHECK(b->slot == 2);
    CHECK(b->stock == 4);
    CHECK(b->count == 1);

    ow::core::ByteWriter failed;
    failed.put(kVendor).put(std::uint32_t{2501}).put(std::uint8_t{1});
    const auto f = net::parseBuyFailed(std::move(failed).data());
    REQUIRE(f);
    CHECK(f->item == 2501);
    CHECK(f->error == 1);

    ow::core::ByteWriter sold;
    sold.put(kVendor).put(std::uint64_t{0x4000000000000123ull}).put(std::uint8_t{7});
    const auto s = net::parseSellItem(std::move(sold).data());
    REQUIRE(s);
    CHECK(s->item == 0x4000000000000123ull);
    CHECK(s->error == 7);
}

TEST_CASE("merchant: SMSG_TRAINER_LIST services and greeting") {
    ow::core::ByteWriter w;
    w.put(kVendor).put(std::uint32_t{0}).put(std::uint32_t{2});
    for (const std::uint32_t spell : {5143u, 205u}) {
        w.put(spell).put(static_cast<std::uint8_t>(spell == 205 ? 1 : 0)).put(std::uint32_t{100}).put(std::uint32_t{0});
        w.put(std::uint32_t{0}).put(std::uint8_t{8}).put(std::uint32_t{0}).put(std::uint32_t{0});
        w.put(spell == 205 ? 116u : 0u).put(std::uint32_t{0}).put(std::uint32_t{0});
    }
    w.cstring("Hello, $N.");
    const auto list = net::parseTrainerList(std::move(w).data());
    REQUIRE(list);
    CHECK(list->trainer == kVendor);
    REQUIRE(list->services.size() == 2);
    CHECK(list->services[0].spell == 5143);
    CHECK(list->services[0].state == 0);
    CHECK(list->services[0].cost == 100);
    CHECK(list->services[0].level == 8);
    CHECK(list->services[1].state == 1);
    CHECK(list->services[1].abilities[0] == 116);
    CHECK(list->greeting == "Hello, $N.");

    // A count far past the payload: no more rows than it could hold (the client's alloca would overflow).
    ow::core::ByteWriter huge;
    huge.put(kVendor).put(std::uint32_t{0}).put(std::uint32_t{0x10000000});
    const auto big = net::parseTrainerList(std::move(huge).data());
    REQUIRE(big);
    CHECK(big->services.size() == 1);

    ow::core::ByteWriter failed;
    failed.put(kVendor).put(std::uint32_t{5143}).put(std::uint32_t{1});
    const auto f = net::parseTrainerBuyFailed(std::move(failed).data());
    REQUIRE(f);
    CHECK(f->spell == 5143);
    CHECK(f->reason == 1);
}

TEST_CASE("merchant: the requests' layouts") {
    // CMSG_BUY_ITEM (0x006D2DE0): vendor, item, slot, count, u8 1.
    const auto buy = net::buildBuyItem(kVendor, 2500, 1, 5);
    ow::core::ByteReader r(buy);
    CHECK(r.get<std::uint64_t>() == kVendor);
    CHECK(r.get<std::uint32_t>() == 2500);
    CHECK(r.get<std::uint32_t>() == 1);
    CHECK(r.get<std::uint32_t>() == 5);
    CHECK(r.get<std::uint8_t>() == 1);
    CHECK(r.remaining() == 0);
    CHECK(net::buildSellItem(kVendor, 7, 0).size() == 20);
    CHECK(net::buildBuybackItem(kVendor, 74).size() == 12);
    const auto repair = net::buildRepairItem(kVendor, 0, true);
    REQUIRE(repair.size() == 17);
    CHECK(repair.back() == 1);
    CHECK(net::buildTrainerBuySpell(kVendor, 5143).size() == 12);
    CHECK(net::buildNpcGuid(kVendor).size() == 8);
}
// NOLINTEND(readability-function-cognitive-complexity)
