// Group loot (T-0338; docs/protocol/loot.md "Group loot"): the pending rolls and their four windows (LootRoll.cpp:
// 0x006FB2C0, 0x006FB1F0, 0x006FBC70, 0x006FB180, 0x006FB700, 0x006FAFD0), the new packets, and the session's side
// (the map check, a decided roll freeing its loot row, the master looter, SMSG_LOOT_LIST, the pass on a new world).
// The expected values follow those functions, worked out by hand.

#include "ow/client/loot_roll.hpp"
#include "ow/core/bytes.hpp"
#include "ow/net/loot.hpp"
#include "session_fixture.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

// NOLINTBEGIN(bugprone-unchecked-optional-access) doctest's REQUIRE guards every optional; tidy does not see it
namespace {

using namespace ow;
using client::LootRollEvent;
using client::LootRolls;

constexpr std::uint64_t kMob = 0xF130000C2E000123ULL;
constexpr std::uint64_t kOther = 0x3F0;

net::LootStartRoll startRoll(std::uint32_t slot, std::uint8_t mask = 0x0F, std::uint32_t countdown = 60000) {
    net::LootStartRoll r;
    r.item = {.lootGuid = kMob, .slot = slot, .itemId = 117, .randomSuffix = 0, .randomPropertyId = 0};
    r.count = 1;
    r.countdownMs = countdown;
    r.voteMask = mask;
    return r;
}

std::vector<std::uint8_t> startRollPacket(std::uint32_t map, std::uint32_t slot, std::uint32_t item) {
    core::ByteWriter w;
    w.put(kMob).put(map).put(slot).put(item).put(std::uint32_t{0}).put(std::uint32_t{0});
    w.put(std::uint32_t{1}).put(std::uint32_t{60000}).put(std::uint8_t{0x0F});
    return std::move(w).data();
}

bool isStart(const LootRollEvent& e, std::int32_t id) { return e.kind == LootRollEvent::Kind::Start && e.id == id; }
bool isCancel(const LootRollEvent& e, std::int32_t id) { return e.kind == LootRollEvent::Kind::Cancel && e.id == id; }

} // namespace

TEST_CASE("loot rolls: ids from 0, a window once the item is cached, four at most, the rest queued in order") {
    LootRolls rolls;
    for (std::uint32_t slot = 0; slot < 6; ++slot) {
        CHECK(rolls.start(startRoll(slot), 1000) == static_cast<std::int32_t>(slot));
    }
    CHECK(rolls.takeEvents().empty()); // nothing until the item cache answers (0x006FB1F0)
    REQUIRE(rolls.byId(2) != nullptr);
    CHECK(rolls.byId(2)->expiresAt == 61000);
    for (std::int32_t id = 0; id < 6; ++id) {
        rolls.itemCached(id, true);
    }
    const auto events = rolls.takeEvents();
    REQUIRE(events.size() == 4);
    CHECK(isStart(events[0], 0));
    CHECK(isStart(events[3], 3));
    CHECK(events[0].countdownMs == 60000);
    CHECK(rolls.shown() == 4);
    CHECK(rolls.byId(4)->queued);
    CHECK(rolls.byId(5)->queued);

    // An answer frees a window: CANCEL for it, then the first queued one is shown (0x006FBC70 -> 0x006FB180).
    CHECK(rolls.roll(1, 1, true, std::nullopt) == LootRolls::Answer::Sent);
    const auto after = rolls.takeEvents();
    REQUIRE(after.size() == 2);
    CHECK(isCancel(after[0], 1));
    CHECK(isStart(after[1], 4));
    CHECK(rolls.byId(1)->done);
    CHECK(rolls.byId(1)->rolled);
    CHECK(rolls.roll(1, 1, true, std::nullopt) == LootRolls::Answer::None); // answered once

    // An item the server does not know drops its record without an event.
    rolls.start(startRoll(9), 1000);
    rolls.itemCached(6, false);
    CHECK(rolls.byId(6) == nullptr);
    CHECK(rolls.takeEvents().empty());
}

TEST_CASE("loot rolls: the vote mask and the confirmations of 0x006FBC70") {
    LootRolls rolls;
    rolls.start(startRoll(0, 0x05), 0); // pass and greed only
    rolls.itemCached(0, true);
    rolls.takeEvents();
    const LootRolls::ItemFacts bop{.bonding = 1, .quality = 3};
    const LootRolls::ItemFacts boe{.bonding = 2, .quality = 3};

    CHECK(rolls.roll(0, 1, true, boe) == LootRolls::Answer::None); // need is not in the mask
    CHECK(rolls.roll(0, 8, true, boe) == LootRolls::Answer::None); // no bit for 8 and up
    CHECK(rolls.roll(0, 2, false, bop) == LootRolls::Answer::ConfirmBind);
    CHECK(rolls.roll(0, 3, false, bop) == LootRolls::Answer::ConfirmDisenchant); // asked before the mask is read
    CHECK(rolls.roll(0, 3, false, LootRolls::ItemFacts{.bonding = 1, .quality = 2}) ==
          LootRolls::Answer::None); // an uncommon disenchant asks nothing, not even the bind
    CHECK(rolls.roll(0, 0, false, bop) == LootRolls::Answer::Sent); // a pass never asks
    CHECK(rolls.takeEvents().size() == 1);
}

TEST_CASE("loot rolls: a result cancels a window still open; a new world passes on the rest") {
    LootRolls rolls;
    for (std::uint32_t slot = 0; slot < 3; ++slot) {
        rolls.start(startRoll(slot), 0);
    }
    rolls.itemCached(0, true);
    rolls.itemCached(1, true);
    rolls.takeEvents();
    REQUIRE(rolls.roll(0, 2, true, std::nullopt) == LootRolls::Answer::Sent);
    rolls.takeEvents();

    // ROLL_WON for an answered roll: no CANCEL again; for an open one: CANCEL and its window back.
    REQUIRE(rolls.find(kMob, 0) == 0);
    rolls.finish(0);
    CHECK(rolls.takeEvents().empty());
    CHECK(rolls.byId(0) == nullptr);
    CHECK_FALSE(rolls.find(kMob, 7).has_value());
    rolls.finish(rolls.find(kMob, 1));
    const auto cancelled = rolls.takeEvents();
    REQUIRE(cancelled.size() == 1);
    CHECK(isCancel(cancelled[0], 1));
    CHECK(rolls.shown() == 0);

    // Roll 2 never had its item cached: it is passed on and cancelled all the same (0x006FAFD0).
    const auto passed = rolls.passAll();
    REQUIRE(passed.size() == 1);
    CHECK(passed[0].slot == 2);
    const auto events = rolls.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK(isCancel(events[0], 2));
    CHECK(rolls.rolls().empty());
}

TEST_CASE("net: SMSG_LOOT_LIST and the group loot builders") {
    core::ByteWriter w;
    w.put(kMob).put(std::uint8_t{0x03}).put(std::uint8_t{0xF0}).put(std::uint8_t{0x03}); // master 0x3F0
    w.put(std::uint8_t{0});                                                              // no looter
    const auto list = net::parseLootList(w.data());
    REQUIRE(list);
    CHECK(list->creature == kMob);
    CHECK(list->masterLooter == 0x3F0);
    CHECK(list->looter == 0);
    CHECK_FALSE(net::parseLootList(std::vector<std::uint8_t>{1, 2, 3}));

    // CMSG_LOOT_MASTER_GIVE (0x005893A0): u64 loot, u8 slot, u64 target.
    CHECK(net::buildLootMasterGive(kMob, 4, kOther) ==
          std::vector<std::uint8_t>{0x23, 0x01, 0x00, 0x2E, 0x0C, 0x00, 0x30, 0xF1, 4, 0xF0, 0x03, 0, 0, 0, 0, 0, 0});
    // CMSG_GROUP_INVITE (0x006D4300): the name and u32 flags; CMSG_GROUP_ACCEPT (0x006D4450): u32 flags.
    CHECK(net::buildGroupInvite("Ow") == std::vector<std::uint8_t>{'O', 'w', 0, 0, 0, 0, 0});
    CHECK(net::buildGroupAccept() == std::vector<std::uint8_t>{0, 0, 0, 0});
}

TEST_CASE("client: the session's group loot") {
    ow::test::SessionFixture f;
    auto& s = f.session();
    using net::opcode::CMSG_LOOT_ROLL;

    SUBCASE("a roll for another map is skipped; ours asks for the item and waits for it") {
        f.deliver(net::opcode::SMSG_LOOT_START_ROLL, startRollPacket(ow::test::SessionFixture::kMap + 1, 0, 117));
        CHECK(s.lootRolls().rolls().empty());
        f.deliver(net::opcode::SMSG_LOOT_START_ROLL, startRollPacket(ow::test::SessionFixture::kMap, 0, 117));
        REQUIRE(s.lootRolls().rolls().size() == 1);
        CHECK_FALSE(s.lootRolls().rolls()[0].cached);
        CHECK(f.sent(net::opcode::CMSG_ITEM_QUERY_SINGLE).size() == 1);
        CHECK(s.takeLootRollEvents().empty());

        // An item the server does not know (bit 31) drops the roll.
        core::ByteWriter unknown;
        unknown.put(std::uint32_t{117 | 0x80000000U});
        f.deliver(net::opcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, std::move(unknown).data());
        CHECK(s.lootRolls().rolls().empty());
    }
    SUBCASE("a new world passes on every roll not answered (World_LoadPending -> 0x006FAFD0)") {
        f.deliver(net::opcode::SMSG_LOOT_START_ROLL, startRollPacket(ow::test::SessionFixture::kMap, 2, 117));
        core::ByteWriter world;
        world.put(std::uint32_t{1}).put(1.0f).put(2.0f).put(3.0f).put(0.0f);
        f.deliver(net::opcode::SMSG_NEW_WORLD, std::move(world).data());
        const auto sent = f.sent(CMSG_LOOT_ROLL);
        REQUIRE(sent.size() == 1);
        CHECK(sent[0] == net::buildLootRoll(kMob, 2, 0));
        CHECK(s.lootRolls().rolls().empty());
    }
    SUBCASE("a decided roll frees its row in the loot we have open (0x006DC770)") {
        f.create(kMob, net::ObjectTypeId::Unit, {{net::uf::UNIT_FIELD_HEALTH, 0}});
        REQUIRE(s.interact(kMob, client::Interaction::Loot));
        core::ByteWriter w;
        w.put(kMob).put(net::lootKind::kCorpse).put(std::uint32_t{0}).put(std::uint8_t{1});
        w.put(std::uint8_t{3}).put(std::uint32_t{117}).put(std::uint32_t{1}).put(std::uint32_t{0});
        w.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint8_t{1}); // slot 3, a roll item
        f.deliver(net::opcode::SMSG_LOOT_RESPONSE, std::move(w).data());
        REQUIRE(s.lootWindow());
        CHECK_FALSE(s.lootItem(3));

        core::ByteWriter passed; // another loot's result changes nothing here
        passed.put(kOther).put(std::uint32_t{3}).put(std::uint32_t{117}).put(std::uint32_t{0}).put(std::uint32_t{0});
        f.deliver(net::opcode::SMSG_LOOT_ALL_PASSED, std::move(passed).data());
        CHECK(s.lootWindow()->slots[3]->slotType == 1);
        core::ByteWriter ours;
        ours.put(kMob).put(std::uint32_t{3}).put(std::uint32_t{117}).put(std::uint32_t{0}).put(std::uint32_t{0});
        f.deliver(net::opcode::SMSG_LOOT_ALL_PASSED, std::move(ours).data());
        CHECK(s.lootWindow()->slots[3]->slotType == 0);
        CHECK(s.lootItem(3));
    }
    SUBCASE("the master looter's list, its give, and the looters of a corpse") {
        core::ByteWriter list;
        list.put(std::uint8_t{2}).put(ow::test::SessionFixture::kSelf).put(kOther);
        f.deliver(net::opcode::SMSG_LOOT_MASTER_LIST, std::move(list).data());
        CHECK(s.masterLootCandidates()[0] == ow::test::SessionFixture::kSelf);
        CHECK(s.masterLootCandidates()[1] == kOther);
        CHECK(s.masterLootCandidates()[2] == 0);
        CHECK(s.masterLootCandidateName(40).empty());

        CHECK_FALSE(s.giveMasterLoot(0, kOther)); // no loot open
        f.create(kMob, net::ObjectTypeId::Unit, {{net::uf::UNIT_FIELD_HEALTH, 0}});
        REQUIRE(s.interact(kMob, client::Interaction::Loot));
        core::ByteWriter w;
        w.put(kMob).put(net::lootKind::kCorpse).put(std::uint32_t{0}).put(std::uint8_t{2});
        w.put(std::uint8_t{0}).put(std::uint32_t{117}).put(std::uint32_t{1}).put(std::uint32_t{0});
        w.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint8_t{2}); // slot 0: the master looter's
        w.put(std::uint8_t{1}).put(std::uint32_t{118}).put(std::uint32_t{1}).put(std::uint32_t{0});
        w.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint8_t{0}); // slot 1: free for all
        f.deliver(net::opcode::SMSG_LOOT_RESPONSE, std::move(w).data());
        CHECK_FALSE(s.giveMasterLoot(1, kOther));
        CHECK(s.giveMasterLoot(0, kOther));
        CHECK(f.sent(net::opcode::CMSG_LOOT_MASTER_GIVE) ==
              std::vector<std::vector<std::uint8_t>>{net::buildLootMasterGive(kMob, 0, kOther)});

        core::ByteWriter looters;
        looters.put(kMob).put(std::uint8_t{0x03}).put(std::uint8_t{0xF0}).put(std::uint8_t{0x03});
        looters.put(std::uint8_t{0x01}).put(std::uint8_t{0xEB});
        f.deliver(net::opcode::SMSG_LOOT_LIST, std::move(looters).data());
        const auto kept = s.lootList(kMob);
        REQUIRE(kept);
        CHECK(kept->masterLooter == kOther);
        CHECK(kept->looter == 0xEB);
        core::ByteWriter unknown; // a unit we do not know: skipped
        unknown.put(std::uint64_t{0xF130000C2E000999ULL}).put(std::uint8_t{0}).put(std::uint8_t{0});
        f.deliver(net::opcode::SMSG_LOOT_LIST, std::move(unknown).data());
        CHECK_FALSE(s.lootList(0xF130000C2E000999ULL));
    }
}
// NOLINTEND(bugprone-unchecked-optional-access)
