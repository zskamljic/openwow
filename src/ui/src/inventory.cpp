/// @file inventory.cpp
/// The player's bags and equipment from the objects, and the inventory events (inventory.hpp; docs/re/ui.md "Bags").

#include "ow/ui/inventory.hpp"

#include "trainer_rules.hpp"

#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

#include "ow/net/inventory.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/item.hpp"

#include <algorithm>
#include <functional>
#include <optional>
#include <string>

namespace ow::ui {

namespace {

namespace uf = net::uf;

constexpr int kBackpackSize = 16, kBankSize = 28, kKeyringSize = 32; // 0x009F1950, 0x00A1ADD8, 0x00A1ADD0

const object::Object* self(const GameWorld& world) { return world.objects().find(world.player()); }

std::uint64_t slotGuid(const object::Object& player, int slot) {
    return player.u64(static_cast<std::uint16_t>(uf::PLAYER_FIELD_INV_SLOT_HEAD + (2 * slot)));
}

/// The inventory slot holding bag 1..11 (orig: ContainerIDToInventoryID's numbers, 0-based).
int bagSlot(int bag) { return bag <= 4 ? invslot::kBagsStart + bag - 1 : invslot::kBankBags + bag - 5; }

std::uint64_t containerSlotGuid(const object::Object& bag, int slot) {
    return bag.u64(static_cast<std::uint16_t>(uf::CONTAINER_FIELD_SLOT_1 + (2 * slot)));
}

} // namespace

std::uint64_t bagItem(const GameWorld& world, int bag) {
    const auto* player = self(world);
    // The bank's bags (5..11) only while a bank is open (orig: 0x005D6F20 tests the banker 0x00BEB9A0).
    if (player == nullptr || bag < 1 || bag > 11 || (bag > 4 && world.banker() == 0)) {
        return 0;
    }
    return slotGuid(*player, bagSlot(bag));
}

std::vector<EventArg> itemEventArgs(const GameWorld& world, std::uint64_t guid) {
    const auto* player = self(world);
    if (guid == 0 || player == nullptr) {
        return {};
    }
    for (int slot = 0; slot < invslot::kCount; ++slot) {
        if (slotGuid(*player, slot) != guid) {
            continue;
        }
        if (slot < invslot::kPackStart) {
            return {static_cast<double>(slot + 1)};
        }
        if (slot < invslot::kBankStart) {
            return {0.0, static_cast<double>(slot - invslot::kPackStart + 1)};
        }
        if (slot < invslot::kBankBags) {
            return {-1.0, static_cast<double>(slot - invslot::kBankStart + 1)};
        }
        if (slot < invslot::kKeyring) {
            return {-1.0, static_cast<double>(slot - invslot::kBankStart + 1)};
        }
        return {-2.0, static_cast<double>(slot - invslot::kKeyring + 1)};
    }
    for (int bag = 1; bag <= 11; ++bag) {
        const auto* container = world.objects().find(bagItem(world, bag));
        if (container == nullptr) {
            continue;
        }
        const int size = static_cast<int>(container->u32(uf::CONTAINER_FIELD_NUM_SLOTS));
        for (int slot = 0; slot < size; ++slot) {
            if (containerSlotGuid(*container, slot) == guid) {
                return {static_cast<double>(bag), static_cast<double>(slot + 1)};
            }
        }
    }
    return {};
}

int containerSize(const GameWorld& world, int bag) {
    if (self(world) == nullptr) {
        return 0;
    }
    switch (bag) {
    case 0: return kBackpackSize;
    case -1: return kBankSize; // orig: Script_GetContainerNumSlots 0x005D74A0 answers the constant, bank open or not
    case -2: return kKeyringSize;
    default: break;
    }
    const auto* item = world.objects().find(bagItem(world, bag));
    return item != nullptr && item->type() == net::ObjectTypeId::Container
               ? static_cast<int>(item->u32(uf::CONTAINER_FIELD_NUM_SLOTS))
               : 0;
}

std::uint32_t itemByName(const GameWorld& world, std::string_view text) {
    if (const auto at = text.find("item:"); at != std::string_view::npos) {
        std::uint32_t entry = 0; // the digits after "item:", 0 without any (the client's 0x0076F0D0)
        for (const char c : text.substr(at + 5)) {
            if (c < '0' || c > '9') {
                break;
            }
            entry = (entry * 10) + static_cast<std::uint32_t>(c - '0');
        }
        return entry;
    }
    std::uint32_t found = 0;
    world.objects().forEach([&](const object::Object& o) {
        const bool item = o.type() == net::ObjectTypeId::Item || o.type() == net::ObjectTypeId::Container;
        if (found != 0 || !item) {
            return;
        }
        const std::uint32_t entry = o.u32(uf::OBJECT_FIELD_ENTRY);
        const net::ItemStats* stats = world.cachedItem(entry);
        if (stats != nullptr && core::iequals(stats->name, text)) {
            found = entry;
        }
    });
    return found;
}

const object::Object* carriedItem(const GameWorld& world, std::uint32_t entry) {
    const auto matches = [&](std::optional<ItemPlace> place) -> const object::Object* {
        const auto* item = place ? itemAt(world, *place) : nullptr;
        return item != nullptr && item->u32(uf::OBJECT_FIELD_ENTRY) == entry ? item : nullptr;
    };
    for (int slot = 0; slot < invslot::kPackStart; ++slot) {
        if (const auto* item = matches(ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)})) {
            return item;
        }
    }
    for (const int bag : {0, 1, 2, 3, 4, -2}) {
        for (int slot = 0, size = containerSize(world, bag); slot < size; ++slot) {
            if (const auto* item = matches(containerPlace(world, bag, slot))) {
                return item;
            }
        }
    }
    return nullptr;
}

std::optional<ItemPlace> containerPlace(const GameWorld& world, int bag, int slot) {
    if (slot < 0 || slot >= containerSize(world, bag)) {
        return std::nullopt;
    }
    switch (bag) {
    case 0: return ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(invslot::kPackStart + slot)};
    case -1: return ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(invslot::kBankStart + slot)};
    case -2: return ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(invslot::kKeyring + slot)};
    default: break;
    }
    if (bag < 1 || bag > 11) {
        return std::nullopt; // -3, -4 and the rest: no such container here
    }
    return ItemPlace{.bag = static_cast<std::uint8_t>(bagSlot(bag)), .slot = static_cast<std::uint8_t>(slot)};
}

ItemKind itemKind(const GameWorld& world, std::uint32_t entry) {
    const db::Database* db = world.database();
    if (const auto items = db != nullptr ? db->table<db::schema::Item>() : std::unexpected(std::string())) {
        const auto row = items->get().find(entry);
        return row ? ItemKind{.itemClass = row->getUInt32(db::schema::Item::kClass),
                              .subClass = row->getUInt32(db::schema::Item::kSubclass),
                              .displayId = row->getUInt32(db::schema::Item::kDisplayInfoId),
                              .inventoryType = row->getUInt32(db::schema::Item::kInventoryType),}
                   : ItemKind{};
    }
    const net::ItemStats* stats = world.item(entry);
    return stats != nullptr ? ItemKind{.itemClass = stats->itemClass,
                                       .subClass = stats->subClass,
                                       .displayId = stats->displayId,
                                       .inventoryType = stats->inventoryType,}
                            : ItemKind{};
}

// orig: 0x006DC3F0.
std::string_view itemUseError(const GameWorld& world, const net::ItemStats& item) {
    constexpr std::string_view kCantUse = "ERR_CANT_USE_ITEM";
    constexpr std::uint32_t kProficiencyClasses = 0x11;
    const auto* player = self(world);
    if (player == nullptr) {
        return kCantUse;
    }
    const std::uint32_t bytes0 = player->u32(uf::UNIT_FIELD_BYTES_0);
    const std::uint32_t race = bytes0 & 0xFF;
    const std::uint32_t playerClass = (bytes0 >> 8) & 0xFF;
    if (player->u32(uf::UNIT_FIELD_LEVEL) < item.requiredLevel ||
        (item.allowableClass & (1u << ((playerClass - 1) & 0x1F))) == 0 ||
        (item.allowableRace & (1u << ((race - 1) & 0x1F))) == 0) {
        return kCantUse;
    }
    if (item.itemClass < kProficiencyClasses) {
        const std::uint32_t mask = world.proficiency(static_cast<std::uint8_t>(item.itemClass));
        if (mask != 0 && (mask & (1u << (item.subClass & 0x1F))) == 0) {
            return "ERR_PROFICIENCY_NEEDED";
        }
    }
    if (item.requiredSkill != 0 && (item.flags & net::item_flag::NoSkillNeeded) == 0) {
        const auto slot = trainer::skillSlot(*player, item.requiredSkill);
        if (!slot || trainer::skillValue(*player, *slot) < static_cast<int>(item.requiredSkillRank)) {
            return kCantUse;
        }
    }
    if (item.requiredSpell != 0 && !world.knowsSpell(item.requiredSpell, true)) {
        return kCantUse;
    }
    return {};
}

bool soulbound(const GameWorld& world, const object::Object& item) {
    const auto* stats = world.item(item.u32(uf::OBJECT_FIELD_ENTRY));
    std::optional<std::reference_wrapper<const db::DbcStore<db::schema::SpellItemEnchantment>>> table;
    if (const auto* db = world.database(); db != nullptr) {
        if (const auto t = db->table<db::schema::SpellItemEnchantment>()) {
            table.emplace(t->get());
        }
    }
    return object::isSoulbound(item, stats, [&table](std::uint32_t id) -> std::uint32_t {
        if (id == 0 || !table) {
            return 0;
        }
        const auto row = table->get().find(id);
        return row ? row->getUInt32(db::schema::SpellItemEnchantment::kFlags) : 0;
    });
}

const object::Object* itemAt(const GameWorld& world, ItemPlace place) {
    const auto* player = self(world);
    if (player == nullptr) {
        return nullptr;
    }
    if (place.bag == net::kPlayerBag) {
        return place.slot < invslot::kCount ? world.objects().find(slotGuid(*player, place.slot)) : nullptr;
    }
    const auto* bag = world.objects().find(slotGuid(*player, place.bag));
    if (bag == nullptr || bag->type() != net::ObjectTypeId::Container ||
        place.slot >= bag->u32(uf::CONTAINER_FIELD_NUM_SLOTS)) {
        return nullptr;
    }
    return world.objects().find(containerSlotGuid(*bag, place.slot));
}

InventoryWatch::Snapshot InventoryWatch::snapshot(const GameWorld& world, const object::Object& player) {
    Snapshot now;
    for (int i = 0; i < invslot::kCount; ++i) {
        now.slots[static_cast<std::size_t>(i)] = slotGuid(player, i);
    }
    for (int b = 1; b <= 11; ++b) {
        const auto i = static_cast<std::size_t>(b - 1);
        now.bagItems[i] = bagItem(world, b);
        const auto* bag = world.objects().find(now.bagItems[i]);
        if (bag != nullptr && bag->type() == net::ObjectTypeId::Container) {
            const auto size = std::min<std::uint32_t>(bag->u32(uf::CONTAINER_FIELD_NUM_SLOTS), 36);
            for (std::uint32_t s = 0; s < size; ++s) {
                now.bags[i].push_back(containerSlotGuid(*bag, static_cast<int>(s)));
            }
        }
    }
    // Every item the containers hold, with its count: a stack growing or shrinking is a change of its container.
    const auto count = [&](std::uint64_t guid) {
        if (const auto* item = world.objects().find(guid); item != nullptr && guid != 0) {
            now.counts.emplace_back(guid, item->u32(uf::ITEM_FIELD_STACK_COUNT));
        }
    };
    std::ranges::for_each(now.slots, count);
    for (const auto& bag : now.bags) {
        std::ranges::for_each(bag, count);
    }
    std::ranges::sort(now.counts);
    now.money = player.u32(uf::PLAYER_FIELD_COINAGE);
    return now;
}

bool InventoryWatch::countChanged(const Snapshot& now, std::uint64_t guid) const {
    const auto countOf = [guid](const auto& list) {
        const auto it = std::ranges::lower_bound(list, std::pair{guid, 0U});
        return it != list.end() && it->first == guid ? std::optional(it->second) : std::nullopt;
    };
    return guid != 0 && countOf(now.counts) != countOf(m_last.counts);
}

void InventoryWatch::slotEvents(const Snapshot& now, std::vector<Event>& events) const {
    bool own = false; // the backpack's or the keyring's
    for (int i = 0; i < invslot::kCount; ++i) {
        const auto s = static_cast<std::size_t>(i);
        const bool moved = now.slots[s] != m_last.slots[s];
        if (!moved && !countChanged(now, now.slots[s])) {
            continue;
        }
        const bool pack = i >= invslot::kPackStart && i < invslot::kBankStart;
        const bool keyring = i >= invslot::kKeyring && i < invslot::kKeyring + kKeyringSize;
        if (i < invslot::kEquipEnd && moved) {
            Event e{.name = "PLAYER_EQUIPMENT_CHANGED", .args = {static_cast<double>(i + 1)}};
            if (now.slots[s] != 0) {
                e.args.emplace_back(1.0);
            }
            events.push_back(std::move(e));
        } else if (pack || keyring) {
            own = true;
        } else if (i >= invslot::kBankStart && i < invslot::kBankBags + 7 && moved) {
            events.push_back(
                {.name = "PLAYERBANKSLOTS_CHANGED", .args = {static_cast<double>(i - invslot::kBankStart + 1)}});
        }
    }
    if (own) {
        for (const double bag : {0.0, -2.0, -4.0}) {
            events.push_back({.name = "BAG_UPDATE", .args = {bag}});
        }
    }
}

std::vector<InventoryWatch::Event> InventoryWatch::poll(const GameWorld& world) {
    std::vector<Event> events;
    const auto* player = self(world);
    if (player == nullptr) {
        m_started = false;
        return events;
    }
    Snapshot now = snapshot(world, *player);
    if (!m_started) {
        // The first look takes things as they are (the client's watchers start with the objects), except that each
        // bag there signals BAG_UPDATE n once, in slot order, empty or not: the containers' callbacks
        // (0x005D9600, 0x005D7320 -> Container_SignalBagUpdate 0x005D7070) run as their objects come in. Observed in
        // the original after PLAYER_ENTERING_WORLD: Owdk's four bags 1, 2, 3, 4; Owhunt's quiver 1; the player's own
        // 0/-2/-4 not (T-0477). Without it a bag button kept the count it had before the bag's contents came.
        m_started = true;
        for (std::size_t b = 0; b < now.bagItems.size(); ++b) {
            if (now.bagItems[b] != 0 && world.objects().find(now.bagItems[b]) != nullptr) {
                events.push_back({.name = "BAG_UPDATE", .args = {static_cast<double>(b + 1)}});
            }
        }
        m_last = std::move(now);
        return events;
    }
    slotEvents(now, events);
    for (std::size_t b = 0; b < now.bags.size(); ++b) {
        const bool changed = now.bagItems[b] != m_last.bagItems[b] || now.bags[b] != m_last.bags[b] ||
                             std::ranges::any_of(now.bags[b], [&](std::uint64_t g) { return countChanged(now, g); });
        if (changed) {
            events.push_back({.name = "BAG_UPDATE", .args = {static_cast<double>(b + 1)}});
        }
    }
    if (now.money != m_last.money) {
        events.push_back({.name = "PLAYER_MONEY", .args = {}});
    }
    m_last = std::move(now);
    return events;
}

} // namespace ow::ui
