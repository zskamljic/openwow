// Using an item from the action bar (T-0194): where the item is, which spell it casts, what a tome teaches, and
// CMSG_USE_ITEM's bytes.

#include "session_fixture.hpp"

#include "ow/app/spell_rules.hpp"
#include "ow/core/bytes.hpp"
#include "ow/db/dbc.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/db/dbc_store.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/query.hpp"
#include "ow/net/spell.hpp"
#include "ow/net/update_fields.hpp"

#include <doctest/doctest.h>

#include <cstring>
#include <span>
#include <vector>

using namespace ow;
using namespace ow::app;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kBag = 0x4000000000000100;
constexpr std::uint64_t kBread = 0x4000000000000101;     // in the bag
constexpr std::uint64_t kMoreBread = 0x4000000000000102; // in the backpack
constexpr std::uint64_t kStone = 0x4000000000000103;     // a hearthstone, in the backpack
constexpr std::uint64_t kTrinket = 0x4000000000000104;   // worn
constexpr std::uint32_t kBreadEntry = 4540, kStoneEntry = 6948, kTrinketEntry = 18820, kBagEntry = 4496;

// Two guid fields from one 64-bit guid.
void putGuid(test::Fields& f, std::uint16_t field, std::uint64_t guid) {
    f[field] = static_cast<std::uint32_t>(guid);
    f[static_cast<std::uint16_t>(field + 1)] = static_cast<std::uint32_t>(guid >> 32);
}

// One SpellItemEnchantment row: DBCache reads Effect/EffectArg from the raw row after the ID, which is
// +4/+0x28 in the DbcRecordView (docs/re/spell-rules.md "Cooldowns").
std::vector<std::uint8_t> enchantDbc(std::uint32_t id, std::uint32_t effect, std::uint32_t spell) {
    using S = db::schema::SpellItemEnchantment;
    const db::DbcHeader hdr{
        .magic = 0x43424457, // 'WDBC'
        .recordCount = 1,
        .fieldCount = S::kFieldCount,
        .recordSize = S::kRecordSize,
        .stringBlockSize = 1,
    };
    std::vector<std::uint8_t> buf(sizeof(hdr) + hdr.recordSize + hdr.stringBlockSize, 0);
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    const auto row = std::span{buf}.subspan(sizeof(hdr), hdr.recordSize);
    const auto put = [&](std::uint32_t offset, std::uint32_t value) {
        std::memcpy(row.subspan(offset, sizeof(value)).data(), &value, sizeof(value));
    };
    put(S::kId, id);
    put(S::kEffect0, effect);
    put(S::kEffectArg0, spell);
    return buf;
}

// Ourselves with a bag in the first bag slot (19), a trinket worn (slot 12), bread in the bag's third slot and in
// the backpack's fourth, a hearthstone in the backpack's first.
void dress(test::SessionFixture& f) {
    test::Fields self{{uf::UNIT_FIELD_HEALTH, 100}, {uf::UNIT_FIELD_MAXHEALTH, 100}};
    putGuid(self, uf::PLAYER_FIELD_INV_SLOT_HEAD + 2 * 12, kTrinket);
    putGuid(self, uf::PLAYER_FIELD_INV_SLOT_HEAD + 2 * 19, kBag);
    putGuid(self, uf::PLAYER_FIELD_PACK_SLOT_1 + 2 * 0, kStone);
    putGuid(self, uf::PLAYER_FIELD_PACK_SLOT_1 + 2 * 3, kMoreBread);
    f.setValues(test::SessionFixture::kSelf, self);
    test::Fields bag{{uf::OBJECT_FIELD_ENTRY, kBagEntry}, {uf::CONTAINER_FIELD_NUM_SLOTS, 6}};
    putGuid(bag, uf::CONTAINER_FIELD_SLOT_1 + 2 * 2, kBread);
    f.createStill(kBag, net::ObjectTypeId::Container, bag);
    f.createStill(kBread, net::ObjectTypeId::Item,
                  {{uf::OBJECT_FIELD_ENTRY, kBreadEntry}, {uf::ITEM_FIELD_STACK_COUNT, 5}});
    f.createStill(kMoreBread, net::ObjectTypeId::Item,
                  {{uf::OBJECT_FIELD_ENTRY, kBreadEntry}, {uf::ITEM_FIELD_STACK_COUNT, 20}});
    f.createStill(kStone, net::ObjectTypeId::Item, {{uf::OBJECT_FIELD_ENTRY, kStoneEntry}});
    f.createStill(kTrinket, net::ObjectTypeId::Item, {{uf::OBJECT_FIELD_ENTRY, kTrinketEntry}});
}

} // namespace

TEST_CASE("item use: the first carried item in the client's walk order, and the count") {
    test::SessionFixture f;
    dress(f);
    const auto& objects = f.session().objects();
    const auto self = test::SessionFixture::kSelf;

    // The bag (its slot 19) comes before the backpack (23..38): the bread in it is the one used.
    const auto bread = findItem(objects, self, kBreadEntry, false);
    REQUIRE(bread.has_value());
    CHECK(bread.value_or(net::ItemPlace{}).bag == 19);
    CHECK(bread.value_or(net::ItemPlace{}).slot == 2);
    CHECK(bread.value_or(net::ItemPlace{}).guid == kBread);
    CHECK(carriedCount(objects, self, kBreadEntry) == 25);

    // The backpack: bag 0xFF, slot 23 + its index.
    const auto stone = findItem(objects, self, kStoneEntry, false).value_or(net::ItemPlace{});
    CHECK(stone.bag == 0xFF);
    CHECK(stone.slot == 23);
    CHECK(stone.guid == kStone);
    CHECK(carriedCount(objects, self, kStoneEntry) == 1);

    // A worn item is found only when asked for worn ones, in its equipment slot; it does not count as carried.
    CHECK_FALSE(findItem(objects, self, kTrinketEntry, false).has_value());
    const auto trinket = findItem(objects, self, kTrinketEntry, true).value_or(net::ItemPlace{});
    CHECK(trinket.bag == 0xFF);
    CHECK(trinket.slot == 12);
    CHECK(carriedCount(objects, self, kTrinketEntry) == 0);

    CHECK_FALSE(findItem(objects, self, 999999, true).has_value());
}

TEST_CASE("item use: the spell an item casts and the one a tome teaches") {
    net::ItemStats stone;
    stone.spells[0] = {.id = 8690, .trigger = 0}; // Hearthstone: on use
    CHECK(useSpell(stone) == 8690);
    CHECK(learnedSpell(stone) == 0);

    net::ItemStats trinket;
    trinket.spells[0] = {.id = 9417, .trigger = 1}; // on equip: not a use
    trinket.spells[1] = {.id = 23723, .trigger = 0};
    CHECK(useSpell(trinket) == 23723);

    net::ItemStats tome; // a recipe: on use "Learning" (483), on learn the recipe's spell
    tome.spells[0] = {.id = 483, .trigger = 0};
    tome.spells[1] = {.id = 2538, .trigger = 6};
    CHECK(useSpell(tome) == 483);
    CHECK(learnedSpell(tome) == 2538);

    CHECK(useSpell(net::ItemStats{}) == 0);
}

TEST_CASE("item use: an on-use enchantment when the ItemStats spells have no use") {
    db::DbcStore<db::schema::SpellItemEnchantment> enchantments;
    REQUIRE(enchantments.load(enchantDbc(2468, 7, 55678)).has_value());
    // The enchant row's first effect must be type 7 (SPELL_EFFECT_SPELL) with a nonzero argument.
    db::DbcStore<db::schema::SpellItemEnchantment> empty;
    REQUIRE(empty.load(enchantDbc(2469, 7, 0)).has_value());

    test::SessionFixture f;
    f.createStill(kTrinket, net::ObjectTypeId::Item,
                  {{uf::OBJECT_FIELD_ENTRY, kTrinketEntry}, {uf::ITEM_FIELD_ENCHANTMENT_1_1, 2468}});
    const auto* object = f.session().objects().find(kTrinket);
    REQUIRE(object != nullptr);

    net::ItemStats item; // an equipment-only spell: Item_GetUseSpell falls through to the enchantment
    item.spells[0] = {.id = 9417, .trigger = 1};
    CHECK(useSpell(item) == 0);
    CHECK(useSpell(item, nullptr, &enchantments) == 0);
    CHECK(useSpell(item, object, nullptr) == 0);
    CHECK(useSpell(item, object, &empty) == 0);
    CHECK(useSpell(item, object, &enchantments) == 55678);

    // The trigger-0 ItemStats spell still wins (0x00707C60 checks it before the enchantment).
    item.spells[1] = {.id = 8690, .trigger = 0};
    CHECK(useSpell(item, object, &enchantments) == 8690);
}

TEST_CASE("item use: a tome's LEARN_SPELL with EffectTriggerSpell 0 teaches what the item names") {
    SpellInfo learning; // 483: SPELL_EFFECT_LEARN_SPELL, EffectTriggerSpell 0
    learning.effect = {36, 0, 0};
    const auto knows = [](std::uint32_t id) { return id == 2538; };
    const auto next = [](std::uint32_t) { return 0u; };
    CHECK_FALSE(alreadyKnown(learning, knows, next));
    CHECK(alreadyKnown(learning, knows, next, 2538) == 2538);
    CHECK_FALSE(alreadyKnown(learning, knows, next, 2539));
}

TEST_CASE("item use: an item with ITEM_FLAG_NO_REAGENT_COST casts without the reagents") {
    SpellInfo spell;
    spell.reagents[0] = 17031;
    spell.reagentCounts[0] = 1;
    CarriedItems items;
    const UnitState caster;
    CHECK(checkItems(spell, caster, items).has_value());
    items.reagentsFree = true;
    CHECK_FALSE(checkItems(spell, caster, items).has_value());
}

TEST_CASE("item use: CMSG_USE_ITEM as the client writes it") {
    const net::SpellTargets self;
    const auto packet = net::buildUseItem(3, 8690, net::ItemPlace{.bag = 0xFF, .slot = 23, .guid = kStone}, self);
    core::ByteWriter want;
    want.put(std::uint8_t{0xFF}).put(std::uint8_t{23}).put(std::uint8_t{3}).put(std::uint32_t{8690});
    want.put(kStone).put(std::uint32_t{0}).put(std::uint8_t{0}); // glyph index, cast flags
    want.put(std::uint32_t{0});                                  // the targets: none
    CHECK(packet == std::move(want).data());
}
