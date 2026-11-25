// The loot packets (ow/net/loot.hpp), the right-click decision (ow/client/interact.hpp) and the
// session's loot window. Byte layouts: docs/protocol/loot.md.

#include "ow/client/interact.hpp"
#include "ow/net/loot.hpp"
#include "ow/object/skills.hpp"
#include "ow/object/unit.hpp"
#include "session_fixture.hpp"

#include <doctest/doctest.h>

#include <bit>
#include <vector>

// expansions; every optional is behind a REQUIRE, which tidy does not see
namespace {

using namespace ow;
using net::opcode::SMSG_LOOT_RESPONSE;
namespace uf = net::uf;

constexpr std::uint64_t kMob = 0xF130000C2E000123ULL;

void putItem(core::ByteWriter& w, std::uint8_t slot, std::uint32_t itemId, std::uint32_t count,
             std::uint8_t slotType = 0) {
    w.put(slot).put(itemId).put(count).put(std::uint32_t{1234}); // display id
    w.put(std::uint32_t{0}).put(std::uint32_t{0}).put(slotType); // suffix, property, slot type
}

std::vector<std::uint8_t> lootResponse(std::uint64_t guid, std::uint8_t type, std::uint32_t money, std::uint8_t count) {
    core::ByteWriter w;
    w.put(guid).put(type).put(money).put(count);
    return std::move(w).data();
}

std::vector<std::uint8_t> twoItems(std::uint64_t guid) {
    core::ByteWriter w;
    w.put(guid).put(net::lootKind::kCorpse).put(std::uint32_t{57}).put(std::uint8_t{2});
    putItem(w, 0, 2589, 2);   // Linen Cloth x2
    putItem(w, 3, 117, 1, 1); // a roll item
    return std::move(w).data();
}

std::uint32_t floatBits(float f) { return std::bit_cast<std::uint32_t>(f); }

ow::test::Fields deadLootableMob() {
    return {{uf::UNIT_FIELD_HEALTH, 0}, {uf::UNIT_DYNAMIC_FLAGS, client::kDynamicFlagLootable}};
}

} // namespace

TEST_CASE("net: SMSG_LOOT_RESPONSE reads money and items in the client's order") {
    const auto parsed = net::parseLootResponse(twoItems(kMob));
    REQUIRE(parsed);
    CHECK(parsed->guid == kMob);
    CHECK(parsed->type == net::lootKind::kCorpse);
    CHECK(parsed->money == 57);
    REQUIRE(parsed->items.size() == 2);
    CHECK(parsed->items[0].itemId == 2589);
    CHECK(parsed->items[0].count == 2);
    CHECK(parsed->items[0].displayId == 1234);
    CHECK(parsed->items[1].slot == 3);
    CHECK(parsed->items[1].slotType == 1);
}

TEST_CASE("net: SMSG_LOOT_RESPONSE is as lenient as 0x006D53B0") {
    SUBCASE("a refusal without its error byte") {
        core::ByteWriter w;
        w.put(kMob).put(std::uint8_t{0});
        const auto parsed = net::parseLootResponse(w.data());
        REQUIRE(parsed);
        CHECK_FALSE(parsed->error.has_value());
    }
    SUBCASE("a refusal with one") {
        core::ByteWriter w;
        w.put(kMob).put(std::uint8_t{0}).put(std::uint8_t{0x0F});
        CHECK(net::parseLootResponse(w.data())->error == 0x0F);
    }
    SUBCASE("more than 18 items: the client reads 18 and ignores the rest") {
        auto bytes = lootResponse(kMob, net::lootKind::kCorpse, 0, 20);
        core::ByteWriter w;
        for (std::uint8_t i = 0; i < 20; ++i) {
            putItem(w, i, 100u + i, 1);
        }
        bytes.insert(bytes.end(), w.data().begin(), w.data().end());
        const auto parsed = net::parseLootResponse(bytes);
        REQUIRE(parsed);
        CHECK(parsed->items.size() == net::kMaxLootSlots);
    }
    SUBCASE("trailing bytes are kept, a short item list is refused") {
        auto bytes = twoItems(kMob);
        bytes.push_back(0xAA);
        CHECK(net::parseLootResponse(bytes));
        bytes.resize(bytes.size() - 5);
        CHECK_FALSE(net::parseLootResponse(bytes));
    }
}

TEST_CASE("net: the small loot packets") {
    core::ByteWriter release;
    release.put(kMob).put(std::uint8_t{1});
    CHECK(net::parseLootReleaseResponse(release.data())->closed == 1);
    CHECK(*net::parseLootRemoved(std::vector<std::uint8_t>{4}) == 4);
    core::ByteWriter money;
    money.put(std::uint32_t{250}).put(std::uint8_t{1});
    CHECK(net::parseLootMoneyNotify(money.data())->amount == 250);

    core::ByteWriter changed;
    changed.put(kMob).put(std::uint8_t{2});
    SUBCASE("slot changed for another loot: guid and slot only") {
        const auto parsed = net::parseLootSlotChanged(changed.data());
        REQUIRE(parsed);
        CHECK_FALSE(parsed->item.has_value());
    }
    SUBCASE("slot changed: itemId, displayId, suffix, property, count") {
        changed.put(std::uint32_t{2589}).put(std::uint32_t{1234}).put(std::uint32_t{0}).put(std::uint32_t{0});
        changed.put(std::uint32_t{5});
        const auto parsed = net::parseLootSlotChanged(changed.data());
        REQUIRE(parsed->item);
        CHECK(parsed->item->displayId == 1234);
        CHECK(parsed->item->count == 5);
    }
}

TEST_CASE("net: the roll packets") {
    core::ByteWriter start;
    start.put(kMob).put(std::uint32_t{0}).put(std::uint32_t{1}).put(std::uint32_t{117});
    start.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{1}).put(std::uint32_t{60000});
    start.put(std::uint8_t{0x0F});
    const auto roll = net::parseLootStartRoll(start.data());
    REQUIRE(roll);
    CHECK(roll->item.itemId == 117);
    CHECK(roll->countdownMs == 60000);
    CHECK(roll->voteMask == 0x0F);

    core::ByteWriter passed;
    passed.put(kMob).put(std::uint32_t{1}).put(std::uint32_t{117}).put(std::uint32_t{7}).put(std::uint32_t{9});
    const auto all = net::parseLootAllPassed(passed.data());
    REQUIRE(all);
    CHECK(all->randomPropertyId == 7); // property before suffix here, unlike the other roll packets
    CHECK(all->randomSuffix == 9);

    core::ByteWriter list;
    list.put(std::uint8_t{2}).put(std::uint64_t{1}).put(std::uint64_t{2});
    CHECK(net::parseLootMasterList(list.data())->size() == 2);
}

TEST_CASE("net: the loot and interact builders") {
    CHECK(net::buildLoot(kMob).size() == 8);
    CHECK(net::buildLootMoney().empty());
    CHECK(net::buildAutostoreLootItem(3) == std::vector<std::uint8_t>{3});
    // CMSG_LOOT_ROLL: u64 guid, u32 slot, u8 type (0x006FAFD0).
    CHECK(net::buildLootRoll(kMob, 1, 2) ==
          std::vector<std::uint8_t>{0x23, 0x01, 0x00, 0x2E, 0x0C, 0x00, 0x30, 0xF1, 1, 0, 0, 0, 2});
}

TEST_CASE("client: a game object's use range comes from its type handler's vtable (0x00714250)") {
    // GAMEOBJECT_BYTES_1's second byte is the type (0x0070F680). 0x00A33570 = 5, 0x00A33578 = 10, 0x00A3357C = 3.
    struct Pair {
        std::uint8_t type;
        float range;
    };
    for (const Pair p : {
             Pair{.type = 2, .range = 5.0f},
             Pair{.type = 4, .range = 10.0f},
             Pair{.type = 5, .range = 5.0f},
             Pair{.type = 7, .range = 3.0f},
             Pair{.type = 9, .range = 5.0f},
             Pair{.type = 13, .range = 5.0f},
             Pair{.type = 14, .range = 5.0f},
             Pair{.type = 0, .range = 0.0f},
             Pair{.type = 3, .range = 0.0f},
         }) {
        ow::test::SessionFixture f;
        constexpr std::uint64_t kChest = 0xF110000000000042ULL;
        f.createStill(kChest, net::ObjectTypeId::GameObject,
                      {{uf::GAMEOBJECT_BYTES_1, static_cast<std::uint32_t>(p.type) << 8}});
        CHECK(client::gameObjectUseRange(*f.session().objects().find(kChest)) == doctest::Approx(p.range));
    }
}

TEST_CASE("client: using a game object sends the use and the report-use (0x0070F680)") {
    ow::test::SessionFixture f;
    constexpr std::uint64_t kChest = 0xF110000000000042ULL;
    f.createStill(kChest, net::ObjectTypeId::GameObject, {{uf::GAMEOBJECT_BYTES_1, 4u << 8}});
    auto& s = f.session();
    REQUIRE(s.interact(kChest, client::Interaction::UseGameObject));
    const auto use = f.sent(net::opcode::CMSG_GAMEOBJ_USE);
    const auto report = f.sent(net::opcode::CMSG_GAMEOBJ_REPORT_USE);
    REQUIRE(use.size() == 1);
    REQUIRE(report.size() == 1);
    const std::vector<std::uint8_t> guidBytes{0x42, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0xF1};
    CHECK(use.front() == guidBytes);
    CHECK(report.front() == guidBytes);
}

TEST_CASE("client: right-clicking a unit decides as 0x00731260 does") {
    ow::test::SessionFixture f;
    const auto& objects = f.session().objects();
    const auto& self = *objects.find(ow::test::SessionFixture::kSelf);

    f.create(kMob, net::ObjectTypeId::Unit, deadLootableMob());
    CHECK(client::unitInteraction(self, *objects.find(kMob), false, 0) == client::Interaction::Loot);

    f.setValues(kMob, {{uf::UNIT_DYNAMIC_FLAGS, 0}, {uf::UNIT_FIELD_FLAGS, client::kUnitFlagSkinnable}});
    CHECK(client::unitInteraction(self, *objects.find(kMob), false, 0) == client::Interaction::Skin);

    // A feigning (dead-flagged) unit is not looted: it falls through to the NPC test, then an attack.
    f.setValues(kMob, {{uf::UNIT_DYNAMIC_FLAGS, object::kDynamicFlagDead | client::kDynamicFlagLootable}});
    CHECK(client::unitInteraction(self, *objects.find(kMob), false, 0) == client::Interaction::Attack);

    constexpr std::uint64_t kNpc = 0xF130000000000777ULL;
    f.create(kNpc, net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_HEALTH, 50}, {uf::UNIT_NPC_FLAGS, 0x3}});
    const auto& npc = *objects.find(kNpc);
    CHECK(client::unitInteraction(self, npc, true, 0) == client::Interaction::Gossip);
    CHECK(client::unitInteraction(self, npc, false, 0) == client::Interaction::Attack);
    f.setValues(kNpc, {{uf::UNIT_NPC_FLAGS, 0x2}});
    CHECK(client::unitInteraction(self, npc, true, 2) == client::Interaction::QuestGiver);
    CHECK(client::unitInteraction(self, npc, true, 1) == client::Interaction::OtherNpc); // unavailable
    // The vendor branch (0x80, CMSG_LIST_INVENTORY), even for an enemy that allows it.
    f.setValues(kNpc, {{uf::UNIT_NPC_FLAGS, 0x80}, {uf::UNIT_FIELD_FLAGS_2, client::kUnitFlag2AllowEnemyInteract}});
    CHECK(client::unitInteraction(self, npc, false, 0) == client::Interaction::Vendor);
    // 0x006DDBB0's order: the flight master (0x2000) before the vendor, the vendor before the trainer (0x10).
    f.setValues(kNpc, {{uf::UNIT_NPC_FLAGS, 0x2090}});
    CHECK(client::unitInteraction(self, npc, true, 0) == client::Interaction::OtherNpc);
    f.setValues(kNpc, {{uf::UNIT_NPC_FLAGS, 0x90}});
    CHECK(client::unitInteraction(self, npc, true, 0) == client::Interaction::Vendor);
    f.setValues(kNpc, {{uf::UNIT_NPC_FLAGS, 0x10}});
    CHECK(client::unitInteraction(self, npc, true, 0) == client::Interaction::Trainer);
}

TEST_CASE("client: FLAGS_2 0x1000 spell click needs a group member (orig 0x0071C570)") {
    ow::test::SessionFixture f;
    constexpr std::uint64_t kNpc = 0xF130000000000778ULL;
    f.create(kNpc, net::ObjectTypeId::Unit,
             {
                 {uf::UNIT_FIELD_HEALTH, 50},
                 {uf::UNIT_NPC_FLAGS, client::kNpcFlagSpellClick},
                 {uf::UNIT_FIELD_FLAGS_2, client::kUnitFlag2SpellClickInGroup},
             });
    const auto& self = *f.session().objects().find(ow::test::SessionFixture::kSelf);
    const auto& npc = *f.session().objects().find(kNpc);
    CHECK(client::unitInteraction(self, npc, true, 0, false) == client::Interaction::OtherNpc);
    CHECK(client::unitInteraction(self, npc, true, 0, true) == client::Interaction::SpellClick);
    f.setValues(kNpc, {{uf::UNIT_FIELD_FLAGS_2, client::kUnitFlag2SpellClickInGroup | client::kUnitFlag2NoSpellClick}});
    CHECK(client::unitInteraction(self, npc, true, 0, true) == client::Interaction::OtherNpc);
}

TEST_CASE("client: a dead player's right-click does nothing; skinning's kind and skill (0x00731260)") {
    ow::test::SessionFixture f({{uf::UNIT_FIELD_HEALTH, 100}});
    const auto& objects = f.session().objects();
    const auto& self = *objects.find(ow::test::SessionFixture::kSelf);
    f.create(kMob, net::ObjectTypeId::Unit, deadLootableMob());
    CHECK(client::unitInteraction(self, *objects.find(kMob), false, 0) == client::Interaction::Loot);
    f.setValues(ow::test::SessionFixture::kSelf, {{uf::UNIT_FIELD_HEALTH, 0}});
    CHECK(client::unitInteraction(self, *objects.find(kMob), false, 0) == client::Interaction::None);
    f.setValues(ow::test::SessionFixture::kSelf, {{uf::UNIT_FIELD_HEALTH, 1}}); // a ghost
    CHECK(client::unitInteraction(self, *objects.find(kMob), false, 0) == client::Interaction::Loot);

    // 0x00715E50: the creature type flags, in this order.
    CHECK(client::skinKind(0) == 0);
    CHECK(client::skinKind(0x100) == 1);
    CHECK(client::skinKind(0x300) == 1);
    CHECK(client::skinKind(0x200) == 2);
    CHECK(client::skinKind(0x8200) == 2);
    CHECK(client::skinKind(0x8000) == 3);
    // The skill by the creature's level: 1 below 11, (level * 5 - 50) * 2 below 20, level * 5 from there.
    CHECK(client::skinningSkillNeeded(1) == 1);
    CHECK(client::skinningSkillNeeded(10) == 1);
    CHECK(client::skinningSkillNeeded(11) == 10);
    CHECK(client::skinningSkillNeeded(19) == 90);
    CHECK(client::skinningSkillNeeded(20) == 100);
    CHECK(client::skinningSkillNeeded(80) == 400);

    // PLAYER_SKILL_INFO: Skinning (393) in slot 2 at 70 of 75, +5 permanent, -3 temporary (0x006DC2C0).
    const auto slot = static_cast<std::uint16_t>(uf::PLAYER_SKILL_INFO_1_1 + (2 * 3));
    f.setValues(ow::test::SessionFixture::kSelf, {
                                                     {slot, 393 | (1u << 16)},
                                                     {static_cast<std::uint16_t>(slot + 1), 70 | (75u << 16)},
                                                     {static_cast<std::uint16_t>(slot + 2), 0xFFFDu | (5u << 16)},
                                                 });
    CHECK(object::skillSlot(self, 393) == 2);
    CHECK(object::skillValue(self, 2) == 75);
    CHECK(object::skillWithBonuses(self, 393) == 72);
    CHECK(object::skillWithBonuses(self, 186) == 0); // not learned
}

TEST_CASE("client: loot range is the melee range, the NPC range combat reach + 4") {
    ow::test::SessionFixture f({{uf::UNIT_FIELD_HEALTH, 100}, {uf::UNIT_FIELD_COMBATREACH, floatBits(1.5f)}});
    f.create(kMob, net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_COMBATREACH, floatBits(1.5f)}});
    const auto& self = *f.session().objects().find(ow::test::SessionFixture::kSelf);
    const auto& mob = *f.session().objects().find(kMob);
    CHECK(client::lootRange(self, mob) == doctest::Approx(5.0f)); // 1.5 + 1.5 + 4/3 < 5
    f.setValues(kMob, {{uf::UNIT_FIELD_COMBATREACH, floatBits(4.0f)}});
    CHECK(client::lootRange(self, mob) == doctest::Approx(1.5f + 4.0f + 4.0f / 3.0f));
    CHECK(client::npcInteractRange(mob) == doctest::Approx(8.0f));
}

TEST_CASE("client: the session's loot window follows the client's handlers") {
    ow::test::SessionFixture f;
    f.create(kMob, net::ObjectTypeId::Unit, deadLootableMob());
    auto& s = f.session();

    SUBCASE("an answer we did not ask for is released") {
        f.deliver(SMSG_LOOT_RESPONSE, twoItems(kMob));
        CHECK_FALSE(s.lootWindow());
        CHECK(f.sent(net::opcode::CMSG_LOOT_RELEASE).size() == 1);
    }
    SUBCASE("loot, take, close") {
        REQUIRE(s.interact(kMob, client::Interaction::Loot));
        CHECK(s.lootGuid() == kMob);
        REQUIRE(f.sent(net::opcode::CMSG_LOOT).size() == 1);
        f.deliver(SMSG_LOOT_RESPONSE, twoItems(kMob));
        REQUIRE(s.lootWindow());
        CHECK(s.lootWindow()->money == 57);
        CHECK(s.lootWindow()->slots[0]->itemId == 2589);
        CHECK(s.lootWindow()->slots[3]->slotType == 1);

        CHECK_FALSE(s.lootItem(3)); // a roll item is not ours to take
        CHECK(s.lootItem(0));
        CHECK(f.sent(net::opcode::CMSG_AUTOSTORE_LOOT_ITEM) == std::vector<std::vector<std::uint8_t>>{{0}});
        CHECK(s.lootWindow()->slots[0].has_value()); // until the server says it is gone
        f.deliver(net::opcode::SMSG_LOOT_REMOVED, {0});
        CHECK_FALSE(s.lootWindow()->slots[0].has_value());

        CHECK(s.lootMoney());
        CHECK(s.lootWindow()->money == 0);
        CHECK(s.lootWindow().has_value()); // the roll item is still there

        s.closeLoot();
        CHECK_FALSE(s.lootWindow());
        CHECK(s.lootGuid() == kMob); // until the release response
        core::ByteWriter release;
        release.put(kMob).put(std::uint8_t{1});
        f.deliver(net::opcode::SMSG_LOOT_RELEASE_RESPONSE, std::move(release).data());
        CHECK(s.lootGuid() == 0);
    }
    SUBCASE("no loot while we move, and a window that arrives then is closed (0xC010FF, 0xC000FF)") {
        client::MoverState mover;
        mover.forward = true;
        s.updateMover(mover);
        CHECK_FALSE(s.interact(kMob, client::Interaction::Loot));
        CHECK(f.sent(net::opcode::CMSG_LOOT).empty());
        mover.forward = false;
        mover.airborne = true; // falling: no loot request either
        s.updateMover(mover);
        CHECK_FALSE(s.interact(kMob, client::Interaction::Loot));
        mover.airborne = false;
        s.updateMover(mover);
        REQUIRE(s.interact(kMob, client::Interaction::Loot));

        mover.turnLeft = true; // turning when the answer comes
        s.updateMover(mover);
        f.deliver(SMSG_LOOT_RESPONSE, twoItems(kMob));
        CHECK_FALSE(s.lootWindow());
        CHECK(f.sent(net::opcode::CMSG_LOOT_RELEASE).size() == 1);
    }
    SUBCASE("starting to walk closes the window, turning with the mouse does not") {
        REQUIRE(s.interact(kMob, client::Interaction::Loot));
        f.deliver(SMSG_LOOT_RESPONSE, twoItems(kMob));
        REQUIRE(s.lootWindow());
        client::MoverState mover;
        mover.orientation = 1.0f; // 0x0072EA50: set facing leaves it open
        s.updateMover(mover);
        CHECK(s.lootWindow());
        mover.forward = true;
        s.updateMover(mover);
        CHECK_FALSE(s.lootWindow());
        CHECK(f.sent(net::opcode::CMSG_LOOT_RELEASE).size() == 1);
    }
    SUBCASE("taking the last thing closes the window") {
        s.interact(kMob, client::Interaction::Loot);
        f.deliver(SMSG_LOOT_RESPONSE, lootResponse(kMob, net::lootKind::kCorpse, 12, 0));
        REQUIRE(s.lootWindow());
        f.deliver(net::opcode::SMSG_LOOT_CLEAR_MONEY, {});
        CHECK_FALSE(s.lootWindow());
        CHECK(f.sent(net::opcode::CMSG_LOOT_RELEASE).size() == 1);
    }
    SUBCASE("a refusal clears the request") {
        s.interact(kMob, client::Interaction::Loot);
        core::ByteWriter w;
        w.put(kMob).put(std::uint8_t{0}).put(std::uint8_t{4});
        f.deliver(SMSG_LOOT_RESPONSE, std::move(w).data());
        CHECK_FALSE(s.lootWindow());
        CHECK(s.lootGuid() == 0);
    }
    SUBCASE("some refusals keep the request (0x006D53B0's early returns)") {
        s.interact(kMob, client::Interaction::Loot);
        core::ByteWriter w;
        w.put(kMob).put(std::uint8_t{0}).put(std::uint8_t{0xA});
        f.deliver(SMSG_LOOT_RESPONSE, std::move(w).data());
        CHECK(s.lootGuid() == kMob);
    }
    SUBCASE("fishing opens without a request") {
        f.deliver(SMSG_LOOT_RESPONSE, lootResponse(kMob, net::lootKind::kFishing, 0, 0));
        CHECK(s.lootWindow());
        CHECK(s.lootGuid() == kMob);
    }
}
