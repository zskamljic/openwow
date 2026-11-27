// One full Item_IsSoulbound (0x00708520) shared by the UI's bag checks and the spell bar's enchant checks (T-0538).
// The DBC table is supplied as a callback so the same function is tested without a session or a client directory.

#include "ow/object/item.hpp"

#include "ow/app/spell_rules.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/query.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"

#include <doctest/doctest.h>

#include <cstdint>

namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kItem = 0x4000000000000101ull;
constexpr std::uint32_t kEnchant = 2468;

std::uint16_t slotField(std::uint32_t slot) {
    return static_cast<std::uint16_t>(uf::ITEM_FIELD_ENCHANTMENT_1_1 + (slot * 3));
}

} // namespace

TEST_CASE("item flags: the consolidated constants keep the client's values") {
    static_assert(ow::net::item_flag::Soulbound == 0x1);
    static_assert(ow::net::item_flag::BoundTradeable == 0x100);
    static_assert(ow::net::item_flag::Readable == 0x200);
    static_assert(ow::net::item_flag::Lootable == 0x4);
    static_assert(ow::net::item_flag::Wrapper == 0x200);
    static_assert(ow::net::item_flag::Charter == 0x2000);
    static_assert(ow::net::item_flag::Conjured == 0x2);
    static_assert(ow::net::item_flag::Prospectable == 0x40000);
    static_assert(ow::net::item_flag::Millable == 0x20000000);
    static_assert(ow::net::item_flag::NoSkillNeeded == 0x20040000);
    static_assert(ow::net::item_flag::EnchantBinds == 0x1);
    static_assert(ow::net::npc_flag::Gossip == 0x1);
    static_assert(ow::db::schema::ItemClass::kWeaponId == 2);
    static_assert(ow::app::kEffectEnchantItemTemporary == 54);
}

TEST_CASE("soulbound: the item field binds without an item cache or enchantment table") {
    ow::object::Object item(kItem, ow::net::ObjectTypeId::Item);
    item.applyValues({{uf::ITEM_FIELD_FLAGS, ow::net::item_flag::Soulbound}});
    CHECK(ow::object::isSoulbound(item, nullptr, [](std::uint32_t) { return std::uint32_t{0}; }));

    item.setField(uf::ITEM_FIELD_FLAGS, ow::net::item_flag::BoundTradeable);
    CHECK_FALSE(ow::object::isSoulbound(item, nullptr, [](std::uint32_t) { return std::uint32_t{0}; }));
}

TEST_CASE("soulbound: any of the 12 enchantments can bind, but a charter's cannot") {
    ow::object::Object item(kItem, ow::net::ObjectTypeId::Item);
    const auto binds = [](std::uint32_t id) -> std::uint32_t { return id == kEnchant ? 1 : 0; };
    item.setField(slotField(0), kEnchant);
    CHECK(ow::object::isSoulbound(item, nullptr, binds));
    CHECK_FALSE(ow::object::isSoulbound(item, nullptr, [](std::uint32_t) { return std::uint32_t{0}; }));

    // The last slot is read too, and the one past it is not.
    item.setField(slotField(0), 0);
    item.setField(slotField(11), kEnchant);
    CHECK(ow::object::isSoulbound(item, nullptr, binds));
    item.setField(slotField(11), 0);
    item.setField(slotField(12), kEnchant);
    CHECK_FALSE(ow::object::isSoulbound(item, nullptr, binds));

    ow::net::ItemStats charter;
    charter.flags = ow::net::item_flag::Charter;
    item.setField(slotField(0), kEnchant);
    CHECK_FALSE(ow::object::isSoulbound(item, &charter, binds));
    // The item's own flag still wins for a charter: the client tests it before the enchantments.
    item.setField(uf::ITEM_FIELD_FLAGS, ow::net::item_flag::Soulbound);
    CHECK(ow::object::isSoulbound(item, &charter, binds));
}
