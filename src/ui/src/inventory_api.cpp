/// @file inventory_api.cpp
/// The container, inventory and cursor functions the bag frames, the character frame and the action bars call
/// (T-0332), over the objects (inventory.hpp) and FrameScript::Environment::cursor. docs/re/ui.md "Bags".

#include "lua_helpers.hpp"
#include "trainer_rules.hpp"

#include "ow/core/cvar.hpp"
#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/inventory.hpp"
#include "ow/net/spell.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/currency_list.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/merchant_frame.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ow::ui {

namespace {

namespace uf = net::uf;
using lua::owner;

void pushNils(lua_State* L, int count) {
    for (int i = 0; i < count; ++i) {
        lua_pushnil(L);
    }
}

/// (bag, slot) of a container function, the slot made 0-based; nullopt for no such slot.
std::optional<ItemPlace> containerArgs(lua_State* L, const char* usage) {
    const int bag = lua::roundedArg(L, 1, usage);
    const int slot = lua::roundedArg(L, 2, usage) - 1;
    const GameWorld* world = lua::worldOf(L);
    return world != nullptr ? containerPlace(*world, bag, slot) : std::nullopt;
}

/// The inventory functions' (unit, slot): the player's own slot (0-based); nullopt for another unit (its equipment
/// is the inspect frame's, not kept yet) or a slot past the inventory.
std::optional<ItemPlace> inventoryArgs(lua_State* L, const char* usage) {
    if (lua_isstring(L, 1) == 0) {
        lua::raise(L, "{}", usage);
    }
    const int slot = lua::roundedArg(L, 2, usage) - 1;
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr || slot < 0 || slot >= invslot::kCount) {
        return std::nullopt;
    }
    const UnitToken unit = resolveUnit(*world, lua_tostring(L, 1));
    if (!unit.valid || unit.guid != world->player()) {
        return std::nullopt;
    }
    return ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)};
}

/// The item at `place` and its cache record (asked for the first time).
struct Held {
    const object::Object* item = nullptr;
    const net::ItemStats* stats = nullptr;
};
Held held(lua_State* L, std::optional<ItemPlace> place) {
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr || !place) {
        return {};
    }
    Held h{.item = itemAt(*world, *place)};
    if (h.item != nullptr) {
        h.stats = world->item(h.item->u32(uf::OBJECT_FIELD_ENTRY));
    }
    return h;
}

std::string iconOf(lua_State* L, const Held& h) {
    const std::string icon = h.stats != nullptr ? lua::worldOf(L)->itemIcon(h.stats->displayId) : std::string();
    return std::format("Interface\\Icons\\{}", icon);
}

int pushLink(lua_State* L, const Held& h) {
    if (h.item == nullptr || h.stats == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    std::uint32_t level = 0;
    if (const auto* self = lua::worldOf(L)->objects().find(lua::worldOf(L)->player())) {
        level = self->u32(uf::UNIT_FIELD_LEVEL);
    }
    const std::string link =
        itemLink(*h.stats, h.item->u32(uf::OBJECT_FIELD_ENTRY), h.item->u32(uf::ITEM_FIELD_ENCHANTMENT_1_1),
                 static_cast<std::int32_t>(h.item->u32(uf::ITEM_FIELD_RANDOM_PROPERTIES_ID)),
                 static_cast<std::int32_t>(h.item->u32(uf::ITEM_FIELD_PROPERTY_SEED)), level);
    lua_pushlstring(L, link.data(), link.size());
    return 1;
}

void lockAt(lua_State* L, ItemPlace place, bool lockedNow);

/// Locked: on the cursor, or in flight from a pick-up, auto-equip, sale, opening or trade (the client's item
/// +0x394 bit 0, set by Item_LockByGuid 0x00513740; T-0368).
bool locked(lua_State* L, std::optional<ItemPlace> place) {
    if (!place) {
        return false;
    }
    const auto& cursor = owner(L).environment().cursor.item;
    if (cursor && *cursor == *place) {
        return true;
    }
    const GameWorld* world = lua::worldOf(L);
    const auto* item = world != nullptr ? itemAt(*world, *place) : nullptr;
    return item != nullptr && world->itemLocked(item->guid());
}

// --- containers --------------------------------------------------------------------------------------

// GetContainerNumSlots(bag) (orig: 0x005D74A0).
int getContainerNumSlots(lua_State* L) {
    const int bag = lua::roundedArg(L, 1, "Usage: GetContainerNumSlots(index)");
    const GameWorld* world = lua::worldOf(L);
    lua_pushnumber(L, world != nullptr ? containerSize(*world, bag) : 0);
    return 1;
}

// GetContainerItemInfo(bag, slot) (orig: 0x005D7A90): texture, count, locked, quality (-1 while the cache lacks
// it), readable, lootable, link; nothing for an empty slot. Readable is ITEM_FIELD_FLAGS 0x200 (the client also asks
// the item's page text); lootable the cache's flag 0x4 (the client asks a virtual we read as that, not confirmed).
int getContainerItemInfo(lua_State* L) {
    const auto place = containerArgs(L, "Usage: GetContainerItemInfo(index, slot)");
    const Held h = held(L, place);
    if (h.item == nullptr) {
        return 0;
    }
    lua_pushstring(L, iconOf(L, h).c_str());
    lua_pushnumber(L, h.item->u32(uf::ITEM_FIELD_STACK_COUNT));
    lua::pushFlag(L, locked(L, place));
    lua_pushnumber(L, h.stats != nullptr ? static_cast<double>(h.stats->quality) : -1.0);
    lua::pushFlag(L, (h.item->u32(uf::ITEM_FIELD_FLAGS) & net::item_flag::Readable) != 0);
    lua::pushFlag(L, h.stats != nullptr && (h.stats->flags & net::item_flag::Lootable) != 0);
    pushLink(L, h);
    return 7;
}

// GetContainerItemLink(bag, slot) (orig: 0x005D7C80) and GetContainerItemID(bag, slot) (orig: 0x005D7D00).
int getContainerItemLink(lua_State* L) {
    return pushLink(L, held(L, containerArgs(L, "Usage: GetContainerItemLink(index, slot)")));
}
int getContainerItemID(lua_State* L) {
    const Held h = held(L, containerArgs(L, "Usage: GetContainerItemID(index, slot)"));
    if (h.item == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, h.item->u32(uf::OBJECT_FIELD_ENTRY));
    }
    return 1;
}

// GetContainerNumFreeSlots(bag) (orig: 0x005D7590): the empty slots and the bag's family (0: anything goes).
int getContainerNumFreeSlots(lua_State* L) {
    const int bag = lua::roundedArg(L, 1, "Usage: GetContainerFreeSlots(index)");
    const GameWorld* world = lua::worldOf(L);
    int free = 0;
    const int size = world != nullptr ? containerSize(*world, bag) : 0;
    for (int slot = 0; slot < size; ++slot) {
        const auto place = containerPlace(*world, bag, slot);
        free += place && itemAt(*world, *place) == nullptr ? 1 : 0;
    }
    lua_pushnumber(L, free);
    lua_pushnumber(L, 0);
    return 2;
}

// GetContainerItemQuestInfo(bag, slot) (orig: 0x005D9400): a quest item (bonding 4), the quest it starts (or nil),
// and whether that quest is in the log - there is no quest log yet (T-0335), so never.
int getContainerItemQuestInfo(lua_State* L) {
    const Held h = held(L, containerArgs(L, "Usage: GetContainerItemQuestInfo(index, slot)"));
    if (h.stats == nullptr) {
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnil(L);
        return 3;
    }
    lua::pushBoolean(L, h.stats->bonding == 4 ? 1 : 0);
    if (h.stats->startQuest != 0) {
        lua_pushnumber(L, h.stats->startQuest);
        lua::pushBoolean(L, 0);
    } else {
        lua_pushnil(L);
        lua_pushnil(L);
    }
    return 3;
}
/// The charges of an item's use spell - the first of its ItemStats spells with an id and the ON_USE trigger: what
/// the item's record gives it (orig: 0x00706F40; negative for an item used up with its last one) and what the item
/// has left (orig: 0x00707DC0, ITEM_FIELD_SPELL_CHARGES of that spell's index). Zeros without such a spell. The
/// client asks the item's use-spell enchantment first: not kept.
struct Charges {
    bool useSpell = false;
    std::int32_t record = 0, left = 0;
};
Charges chargesOf(const Held& h) {
    if (h.item == nullptr || h.stats == nullptr) {
        return {};
    }
    for (std::size_t i = 0; i < h.stats->spells.size(); ++i) {
        const auto& spell = h.stats->spells[i];
        if (spell.id != 0 && spell.trigger == 0) {
            const auto field = static_cast<std::uint16_t>(uf::ITEM_FIELD_SPELL_CHARGES + i);
            return {.useSpell = true, .record = spell.charges, .left = static_cast<std::int32_t>(h.item->u32(field))};
        }
    }
    return {};
}

int pushCooldown(lua_State* L, const SpellCooldown& cd) {
    lua_pushnumber(L, cd.start);
    lua_pushnumber(L, cd.duration);
    lua_pushnumber(L, cd.enabled ? 1 : 0);
    return 3;
}
int pushNoCooldown(lua_State* L) {
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 0);
    return 3;
}

// GetContainerItemCooldown(bag, slot) (orig: 0x005D7D90): start, duration, enable of the item's cooldown
// (0x008090C0); three zeros for an empty slot and for an item whose record gives it charges and which has none
// left.
int getContainerItemCooldown(lua_State* L) {
    const Held h = held(L, containerArgs(L, "Usage: GetContainerItemCooldown(index, slot)"));
    if (h.item == nullptr) {
        return pushNoCooldown(L);
    }
    if (const Charges c = chargesOf(h); c.record > 0 && c.left == 0) {
        return pushNoCooldown(L);
    }
    return pushCooldown(L, lua::worldOf(L)->itemCooldown(h.item->u32(uf::OBJECT_FIELD_ENTRY)));
}

// GetBagName(bag) (orig: 0x005D8C70): the backpack's BACKPACK_TOOLTIP (a global string), a bag item's cached name;
// nil otherwise (or while the cache has not answered).
int getBagName(lua_State* L) {
    const int bag = lua::roundedArg(L, 1, "Usage: GetBagName(index)");
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr || world->objects().find(world->player()) == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    if (bag == 0) {
        lua_getglobal(L, "BACKPACK_TOOLTIP");
        return 1;
    }
    const auto* item = world->objects().find(bagItem(*world, bag));
    const auto* stats = item != nullptr ? world->item(item->u32(uf::OBJECT_FIELD_ENTRY)) : nullptr;
    if (stats == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushstring(L, stats->name.c_str());
    }
    return 1;
}

// SetBagPortraitTexture(texture, bag) (orig: 0x005D7180): the bag item's icon on `texture`, made round there
// (0x00619330, SetPortraitToTexture's - not round here yet); the backpack (0) is left alone, an empty bag slot clears
// it.
int setBagPortraitTexture(lua_State* L) {
    const int bag = lua::roundedArg(L, 2, "Usage: SetBagPortraitTexture(texture, slot)");
    if (bag < 1) {
        return 0;
    }
    if (bag > 11) {
        return lua::raise(L, "Invalid slot in SetBagPortraitTexture");
    }
    auto* region = dynamic_cast<Region*>(FrameScript::toObject(L, 1));
    const GameWorld* world = lua::worldOf(L);
    if (region == nullptr || world == nullptr) {
        return 0;
    }
    region->solidColor.reset();
    owner(L).setTexture(*region, "");
    const auto* item = world->objects().find(bagItem(*world, bag));
    const auto* stats = item != nullptr ? world->item(item->u32(uf::OBJECT_FIELD_ENTRY)) : nullptr;
    if (stats != nullptr) {
        owner(L).setTexture(*region, std::format("Interface\\Icons\\{}", world->itemIcon(stats->displayId)));
    }
    return 0;
}

// ContainerIDToInventoryID(bag) (orig: 0x005D6F60): bags 1..4 are inventory 20..23, 5..11 are 68..74.
int containerIDToInventoryID(lua_State* L) {
    const int bag = lua::roundedArg(L, 1, "Usage: ContainerIDToInventoryID(containerID)");
    if (bag < 1 || bag > 11) {
        return lua::raise(L, "ContainerIDToInventoryID(): invalid container ID");
    }
    lua_pushnumber(L, bag <= 4 ? bag + 19 : bag + 63);
    return 1;
}

// GetContainerItemDurability(bag, slot) (orig: 0x005D7EF0) and GetInventoryItemDurability(slot) (orig: 0x005EA170):
// current and maximum; nil, nil for an item without durability.
int pushDurability(lua_State* L, const Held& h) {
    if (h.item == nullptr || h.item->u32(uf::ITEM_FIELD_MAXDURABILITY) == 0) {
        lua_pushnil(L);
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, h.item->u32(uf::ITEM_FIELD_DURABILITY));
        lua_pushnumber(L, h.item->u32(uf::ITEM_FIELD_MAXDURABILITY));
    }
    return 2;
}
int getContainerItemDurability(lua_State* L) {
    return pushDurability(L, held(L, containerArgs(L, "Usage: GetContainerItemDurability(index, slot)")));
}

// --- the player's inventory ---------------------------------------------------------------------------

// GetInventoryItemTexture(unit, slot) (orig: 0x005E9BC0): nil for an empty slot.
int getInventoryItemTexture(lua_State* L) {
    const Held h = held(L, inventoryArgs(L, R"(Usage: GetInventoryItemTexture("unit", slotID))"));
    if (h.item == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushstring(L, iconOf(L, h).c_str());
    }
    return 1;
}
/// Whether ItemSubClass.dbc's row for the class and subclass has display flag 0x4 (soul bags, quivers, ammo
/// pouches; orig: 0x005E9E40's walk of the table 0x00AD3F4C, record +0x14).
bool countsContents(const GameWorld& world, const ItemKind& kind) {
    const db::Database* db = world.database();
    const auto table = db != nullptr ? db->table<db::schema::ItemSubClass>() : std::unexpected(std::string());
    if (!table) {
        return false;
    }
    for (const auto& row : table->get()) {
        if (row.getUInt32(db::schema::ItemSubClass::kClassId) == kind.itemClass &&
            row.getUInt32(db::schema::ItemSubClass::kSubClassId) == kind.subClass) {
            return (row.getUInt32(db::schema::ItemSubClass::kDisplayFlags) & 0x4) != 0;
        }
    }
    return false;
}

// GetInventoryItemCount(unit, slot) (orig: 0x005E9E40): for the player's ammo slot (0) how many of PLAYER_AMMO_ID
// the player carries (0x00754D00), 1 without ammo; 1 for an empty slot; a container's: in the worn and bag slots
// (0..22) a soul bag's, quiver's or ammo pouch's total stack of what it holds, else 0 (so a bag button shows no
// number); any other item its stack count.
int getInventoryItemCount(lua_State* L) {
    constexpr const char* kUsage = R"(Usage: GetInventoryItemCount("unit", slotID))";
    const GameWorld* world = lua::worldOf(L);
    if (lua_isstring(L, 1) != 0 && lua::roundedArg(L, 2, kUsage) == 0 && world != nullptr) {
        const UnitToken unit = resolveUnit(*world, lua_tostring(L, 1));
        const auto* self = world->objects().find(world->player());
        const std::uint32_t ammo = self != nullptr ? self->u32(uf::PLAYER_AMMO_ID) : 0;
        lua_pushnumber(L, unit.valid && unit.guid == world->player() && ammo != 0 ? world->itemCount(ammo) : 1);
        return 1;
    }
    const auto place = inventoryArgs(L, kUsage);
    const Held h = held(L, place);
    if (h.item == nullptr) {
        lua_pushnumber(L, 1);
        return 1;
    }
    if (h.item->type() != net::ObjectTypeId::Container) {
        lua_pushnumber(L, h.item->u32(uf::ITEM_FIELD_STACK_COUNT));
        return 1;
    }
    std::uint32_t total = 0;
    if (place && place->slot < invslot::kPackStart &&
        countsContents(*world, itemKind(*world, h.item->u32(uf::OBJECT_FIELD_ENTRY)))) {
        const auto slots = std::min<std::uint32_t>(h.item->u32(uf::CONTAINER_FIELD_NUM_SLOTS), 36);
        for (std::uint32_t i = 0; i < slots; ++i) {
            const auto guid = h.item->u64(static_cast<std::uint16_t>(uf::CONTAINER_FIELD_SLOT_1 + (2 * i)));
            if (const auto* inside = guid != 0 ? world->objects().find(guid) : nullptr) {
                total += inside->u32(uf::ITEM_FIELD_STACK_COUNT);
            }
        }
    }
    lua_pushnumber(L, total);
    return 1;
}
int getInventoryItemLink(lua_State* L) {
    return pushLink(L, held(L, inventoryArgs(L, R"(Usage: GetInventoryItemLink("unit", slotID))")));
}
int getInventoryItemID(lua_State* L) {
    const Held h = held(L, inventoryArgs(L, R"(Usage: GetInventoryItemID("unit", slotID))"));
    if (h.item == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, h.item->u32(uf::OBJECT_FIELD_ENTRY));
    }
    return 1;
}
// GetInventoryItemQuality(unit, slot) (orig: 0x005EA040): nil for an empty slot or an item not cached.
int getInventoryItemQuality(lua_State* L) {
    const Held h = held(L, inventoryArgs(L, R"(Usage: GetInventoryItemQuality("unit", slotID))"));
    if (h.stats == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, h.stats->quality);
    }
    return 1;
}
// GetInventoryItemBroken(unit, slot) (orig: 0x005E9D80): 1 at no durability left.
int getInventoryItemBroken(lua_State* L) {
    const Held h = held(L, inventoryArgs(L, R"(Usage: GetInventoryItemBroken("unit", slotID))"));
    lua::pushFlag(L, h.item != nullptr && h.item->u32(uf::ITEM_FIELD_MAXDURABILITY) != 0 &&
                         h.item->u32(uf::ITEM_FIELD_DURABILITY) == 0);
    return 1;
}
int getInventoryItemDurability(lua_State* L) {
    const int slot = lua::roundedArg(L, 1, "Usage: GetInventoryItemDurability(slot)") - 1;
    if (slot < 0 || slot >= invslot::kCount) {
        return pushDurability(L, {});
    }
    return pushDurability(L, held(L, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)}));
}
// GetWeaponEnchantInfo() (orig: 0x005EACA0): three values per hand, main hand (slot 0xF) first, then off hand
// (0x10) - the two pushes of 0x00754390 at +0x5eacd1 and +0x5ead8f. A temporary enchant is ITEM_FIELD_ENCHANTMENT_2_1
// (item +0x4c); the client then reads the end clock at CGItem_C+0x3A8 (we do not keep it) and the charges as the
// low short of ENCHANTMENT_2_3 (+0x54, 0x005E82C0). Without a temp enchant every value is nil (BuffFrame.lua:400).
int getWeaponEnchantInfo(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    for (const int slot : {15, 16}) {
        const object::Object* item =
            world != nullptr
                ? itemAt(*world, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)})
                : nullptr;
        if (item == nullptr || item->u32(uf::ITEM_FIELD_ENCHANTMENT_2_1) == 0) {
            pushNils(L, 3);
            continue;
        }
        lua_pushnumber(L, 1);
        // orig: 0x00707120 for slot 1 (temporary), nil while the duration field is 0
        if (item->u32(static_cast<std::uint16_t>(uf::ITEM_FIELD_ENCHANTMENT_2_1 + 1)) != 0) {
            lua_pushnumber(L, world->enchantTimeLeft(item->guid(), 1));
        } else {
            lua_pushnil(L);
        }
        lua_pushnumber(L, static_cast<std::int16_t>(item->u32(uf::ITEM_FIELD_ENCHANTMENT_2_3) & 0xffffU));
    }
    return 6;
}
// GetInventoryItemCooldown(unit, slot) (orig: 0x005E7E60): start, duration, enable of the item's cooldown; three
// zeros for an empty slot, an item without a use spell (0x00707C60) and one whose charges are used up.
int getInventoryItemCooldown(lua_State* L) {
    const Held h = held(L, inventoryArgs(L, R"(Usage: GetInventoryItemCooldown("unit", slotID))"));
    const Charges c = chargesOf(h);
    if (h.item == nullptr || !c.useSpell || (c.record != 0 && c.left == 0)) {
        return pushNoCooldown(L);
    }
    return pushCooldown(L, lua::worldOf(L)->itemCooldown(h.item->u32(uf::OBJECT_FIELD_ENTRY)));
}
// IsInventoryItemLocked(slot) (orig: 0x005EA6E0).
int isInventoryItemLocked(lua_State* L) {
    const int slot = lua::roundedArg(L, 1, "Usage: IsInventoryItemLocked(slot)") - 1;
    lua::pushFlag(L, slot >= 0 && slot < invslot::kCount &&
                         locked(L, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)}));
    return 1;
}

// IsContainerItemLocked(bag, slot) (orig: 0x005D7A90's third return).
int isContainerItemLocked(lua_State* L) {
    lua::pushFlag(L, locked(L, containerArgs(L, "Usage: IsContainerItemLocked(index, slot)")));
    return 1;
}

// ItemTextFrame's API (orig: the registrations 0x00589B50..0x0058A400; docs/re/lua-api.md).
int itemTextGetItem(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const auto* stats = world != nullptr ? world->item(world->itemText().entry) : nullptr;
    lua_pushstring(L, stats != nullptr ? stats->name.c_str() : "");
    return 1;
}
int itemTextGetText(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const auto& text = world != nullptr ? world->itemText().text : std::string();
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}
int itemTextGetPage(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua_pushnumber(L, world != nullptr ? static_cast<double>(world->itemText().page + 1) : 1);
    return 1;
}
int itemTextHasNextPage(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua::pushFlag(L, world != nullptr && world->itemText().hasNext);
    return 1;
}
// The client checks PageText.dbc's next-page id and re-reads the page from its cache (0x0058A150,
// 0x00589E90; docs/re/ui.md "Item text pages"). Our 0x244 answer has no page ids, so no page is kept.
int itemTextNextPage(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->nextItemTextPage();
    }
    return 0;
}
int itemTextPrevPage(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->prevItemTextPage();
    }
    return 0;
}
int itemTextGetMaterial(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    // PageTextMaterial.dbc's material names, indexed by Item.dbc's PageMaterial; empty when unset (the frame
    // falls back to "Parchment"). The rest of the names are not in the client's tables we load yet.
    static constexpr std::array<const char*, 4> kMaterials{"", "Parchment", "Stone", "Metal"};
    const auto material = world != nullptr ? world->itemText().material : 0;
    if (material != 0 && material < kMaterials.size()) {
        const std::string_view name = kMaterials.at(material);
        if (!name.empty()) {
            lua_pushlstring(L, name.data(), name.size());
            return 1;
        }
    }
    lua_pushnil(L); // the frame falls back to "Parchment" (ItemTextFrame.lua, 0x00589C90)
    return 1;
}
int itemTextGetCreator(lua_State* L) {
    lua_pushnil(L); // no creator in the 0x244 answer; the client reads it from PageText.dbc
    return 1;
}
int closeItemText(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->closeItemText();
    }
    return 0;
}

// CloseBankFrame (orig: 0x0057B9C0): clears g_bankerGuid and fires BANKFRAME_CLOSED (0x154).
int closeBankFrame(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->setBanker(0);
    }
    return 0;
}

// ConfirmBindOnUse (orig: 0x00510DB0 -> 0x007093F0): the static popup's OK reuses the item at 0x00CA1138.
int confirmBindOnUse(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->confirmBindOnUse();
    }
    return 0;
}

// GetMoney() (orig: 0x0060FBA0): PLAYER_FIELD_COINAGE; 0 without the player.
int getMoney(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    lua_pushnumber(L, self != nullptr ? self->u32(uf::PLAYER_FIELD_COINAGE) : 0);
    return 1;
}

// --- the cursor ------------------------------------------------------------------------------------------

/// GetCursorInfo for an action (orig: 0x00515200, cases 3 and 8): "spell", book index + 1, "spell"; a companion's
/// "companion", its index + 1, its type (lua::pushCompanion); "macro" and the macro's id (the client: its index + 1,
/// 0x00564AB0; the UI has no macro list yet); "equipmentset" and the name.
int pushCursorAction(lua_State* L, std::uint32_t action) {
    if (net::isEquipmentSetAction(action)) {
        // orig: case 0xD: "equipmentset" and the set's name; nothing for a set gone (0x005AE5C0).
        const GameWorld* world = lua::worldOf(L);
        const auto sets = world != nullptr ? world->equipmentSets() : std::span<const net::EquipmentSetRecord>();
        const auto it = std::ranges::find(sets, net::equipmentSetIndex(action), &net::EquipmentSetRecord::index);
        if (it == sets.end()) {
            return 0;
        }
        lua_pushstring(L, "equipmentset");
        lua::pushString(L, it->name);
        return 2;
    }
    if (net::isMacroAction(action)) {
        lua_pushstring(L, "macro");
        lua_pushnumber(L, net::macroId(action));
        return 2;
    }
    if (lua::pushCompanion(L, action)) {
        return 3;
    }
    std::size_t index = 0;
    if (const GameWorld* world = lua::worldOf(L); world != nullptr && world->spellBook() != nullptr) {
        const auto& spells = world->spellBook()->spells;
        const auto it = std::ranges::find(spells, action);
        index = it == spells.end() ? 0 : static_cast<std::size_t>(it - spells.begin()) + 1;
    }
    lua_pushstring(L, "spell");
    lua_pushnumber(L, static_cast<double>(index));
    lua_pushstring(L, "spell");
    return 3;
}

// CursorHasItem() (orig: 0x00515100) and GetCursorInfo() (orig: 0x00515200: "item", id, link).
int cursorHasItem(lua_State* L) {
    lua::pushFlag(L, owner(L).environment().cursor.item.has_value());
    return 1;
}
int getCursorInfo(lua_State* L) {
    if (const std::uint32_t action = owner(L).environment().cursor.action; action != 0) {
        return pushCursorAction(L, action);
    }
    const auto& cursor = owner(L).environment().cursor.item;
    const Held h = held(L, cursor);
    if (h.item == nullptr) {
        return 0;
    }
    lua_pushstring(L, "item");
    lua_pushnumber(L, h.item->u32(uf::OBJECT_FIELD_ENTRY));
    pushLink(L, h);
    return 3;
}
// ClearCursor() (orig: 0x0051A3B0): the item goes back where it was; an action picked up is dropped.
int clearCursor(lua_State* L) {
    auto& cursor = owner(L).environment().cursor;
    if (cursor.item.has_value() || cursor.action != 0) {
        if (cursor.item) {
            lockAt(L, *cursor.item, false);
        }
        cursor.item.reset();
        cursor.action = 0;
        if (GameWorld* world = lua::worldOf(L); world != nullptr) {
            world->cancelBindOnUse(); // the original's cursor reset (0x00519280) gives up the pending use
        }
        lua::fireEvent(L, "CURSOR_UPDATE");
    }
    return 0;
}

/// A free entry of the pending equips filled (orig: 0x006DF850): its index, which the bind events carry.
double pend(lua_State* L, ItemPlace from, std::optional<ItemPlace> to) {
    auto& table = owner(L).environment().pendingEquips;
    auto it = std::ranges::find_if(table, [](const PendingEquip& p) { return !p.from.has_value(); });
    if (it == table.end()) {
        it = table.emplace(table.end());
    }
    *it = {.from = from, .to = to};
    return static_cast<double>(it - table.begin());
}

void fireIndexed(lua_State* L, const char* event, double index) {
    const std::array<EventArg, 1> args{index};
    owner(L).fireEvent(event, args);
}

/// What putting the item at `place` on does first (in 0x006DF890, 0x006DFC40): nothing for a soulbound one or a
/// confirmed move; Wait while the item cache lacks it (asked; the client runs the move again when it answers
/// - here the click has to be made again); Ask for a bind-on-equip item (bonding 2) the player may wear (0x006DC3F0).
enum class BindCheck : std::uint8_t { Go, Wait, Ask };
BindCheck bindCheck(lua_State* L, ItemPlace place, bool noConfirm) {
    const GameWorld* world = lua::worldOf(L);
    const auto* item = itemAt(*world, place);
    if (noConfirm || item == nullptr || soulbound(*world, *item)) {
        return BindCheck::Go;
    }
    const net::ItemStats* stats = world->item(item->u32(uf::OBJECT_FIELD_ENTRY));
    if (stats == nullptr) {
        return BindCheck::Wait;
    }
    constexpr std::uint32_t kBindOnEquip = 2;
    return stats->bonding == kBindOnEquip && itemUseError(*world, *stats).empty() ? BindCheck::Ask : BindCheck::Go;
}

/// The item at `from` put down at `to` (orig: Player_DropItem 0x006DF890): between two of the player's own slots
/// CMSG_SWAP_INV_ITEM, else CMSG_SWAP_ITEM; the server moves it and the cursor is empty at once. When one of the two
/// is a slot things are worn in (0..22, the bank's bag slots 67..73) and the other is not, the item coming out of
/// the other is about to be put on: a bind-on-equip one is asked about first (EQUIP_BIND_CONFIRM with the pending
/// entry's index; the cursor keeps the item) unless `noConfirm` (EquipPendingItem).
void move(lua_State* L, ItemPlace from, ItemPlace to, bool noConfirm) {
    GameWorld* world = lua::worldOf(L);
    const auto worn = [](ItemPlace p) {
        return p.bag == net::kPlayerBag &&
               (p.slot < invslot::kPackStart || (p.slot >= invslot::kBankBags && p.slot < invslot::kBankBags + 7));
    };
    if (worn(from) != worn(to)) {
        switch (bindCheck(L, worn(from) ? to : from, noConfirm)) {
        case BindCheck::Wait: return;
        case BindCheck::Ask: fireIndexed(L, "EQUIP_BIND_CONFIRM", pend(L, from, to)); return;
        case BindCheck::Go: break;
        }
    }
    owner(L).environment().cursor.item.reset();
    if (from != to) {
        if (from.bag == net::kPlayerBag && to.bag == net::kPlayerBag) {
            world->swapInvItem(to.slot, from.slot);
        } else {
            world->swapItem(to.bag, to.slot, from.bag, from.slot);
        }
    }
    lua::fireEvent(L, "CURSOR_UPDATE");
}

/// Puts the cursor's item down at `to`.
void drop(lua_State* L, ItemPlace to) {
    const auto& cursor = owner(L).environment().cursor.item;
    if (cursor && lua::worldOf(L) != nullptr) {
        move(L, *cursor, to, false);
    }
}

/// The repair cursor's click on an item (orig: in UseContainerItem 0x005D8650 and PickupContainerItem 0x005D7FF0):
/// at a vendor that repairs, CMSG_REPAIR_ITEM for it, or game error 0x28 when its cost is more than our money. False
/// when the cursor is not the repair cursor or the vendor does not repair (the click goes on as usual).
bool repairClick(lua_State* L, const object::Object& item) {
    GameWorld* world = lua::worldOf(L);
    const std::uint64_t vendor = owner(L).environment().merchant.vendor();
    if (!owner(L).environment().cursor.repair || !canRepair(*world, vendor)) {
        return false;
    }
    const auto* self = world->objects().find(world->player());
    if (self == nullptr || self->u32(uf::PLAYER_FIELD_COINAGE) < repairCost(*world, vendor, item)) {
        world->postChatLine(uiErrorLine("ERR_NOT_ENOUGH_MONEY"));
        return true;
    }
    world->repairItem(vendor, item.guid(), false); // the ITEM_REPAIR sound is not played (no sounds yet)
    return true;
}

/// What an empty cursor's click on an item does to a spell waiting for its target: PickupContainerItem drops it
/// (0x005D7FF0 -> 0x00809A60), PickupInventoryItem gives it the item when it takes one (0x005E85D0 -> 0x005210D0).
enum class WaitingSpell : std::uint8_t { Drop, TargetItem };

/// Item_LockByGuid (0x00513740) / Item_UnlockByGuid (0x00513770) for the item in `place`; the event's bag and
/// slot arguments are formatted from the inventory slot by 0x0060BFE0 when the lock changes (T-0368).
void lockAt(lua_State* L, ItemPlace place, bool lockedNow) {
    GameWorld* world = lua::worldOf(L);
    const auto* item = world != nullptr ? itemAt(*world, place) : nullptr;
    if (item == nullptr) {
        return;
    }
    if (lockedNow) {
        world->lockItem(item->guid());
    } else {
        world->unlockItem(item->guid());
    }
}

/// A click on a slot with the cursor (orig: PickupContainerItem 0x005D7FF0, PickupInventoryItem 0x005EA5F0): an
/// empty cursor takes the slot's item (or repairs it, with the repair cursor; a waiting spell first, `waiting`), a
/// full one is put down there. The bank's slots need an open bank (none yet).
void pickup(lua_State* L, std::optional<ItemPlace> place, WaitingSpell waiting) {
    if (!place || lua::worldOf(L) == nullptr) {
        return;
    }
    const bool bank =
        place->bag == net::kPlayerBag && place->slot >= invslot::kBankStart && place->slot < invslot::kBankBags + 7;
    if (bank) {
        return; // orig: refused while no banker is open (0x00BEB9A0)
    }
    auto& cursor = owner(L).environment().cursor.item;
    if (cursor) {
        drop(L, *place);
        return;
    }
    GameWorld* world = lua::worldOf(L);
    if (const auto* item = itemAt(*world, *place); item != nullptr) {
        if (waiting == WaitingSpell::TargetItem && world->spellCanTargetItem()) {
            world->spellTargetItem(item->guid());
            return;
        }
        if (waiting == WaitingSpell::Drop && world->spellTargeting()) {
            world->stopTargeting();
        }
        if (repairClick(L, *item)) {
            return;
        }
        cursor = place;
        lockAt(L, *place, true);
        lua::fireEvent(L, "CURSOR_UPDATE");
    }
}

int pickupContainerItem(lua_State* L) {
    pickup(L, containerArgs(L, "Usage: PickupContainerItem(index, slot)"), WaitingSpell::Drop);
    return 0;
}
int pickupInventoryItem(lua_State* L) {
    const int slot = lua::roundedArg(L, 1, "Usage: PickupInventoryItem(slot)") - 1;
    if (slot >= 0 && slot < invslot::kCount) {
        pickup(L, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)}, WaitingSpell::TargetItem);
    }
    return 0;
}
// EquipCursorItem(slot) (orig: 0x0051A3D0): the cursor's item put down in equipment slot `slot`.
int equipCursorItem(lua_State* L) {
    const int slot = lua::roundedArg(L, 1, "Usage: EquipCursorItem(slot)") - 1;
    if (slot >= 0 && slot < invslot::kEquipEnd) {
        drop(L, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)});
    }
    return 0;
}
// AutoEquipCursorItem() (orig: 0x0051A680): CMSG_AUTOEQUIP_ITEM for where the cursor's item came from.
int autoEquipCursorItem(lua_State* L) {
    auto& cursor = owner(L).environment().cursor.item;
    if (cursor && lua::worldOf(L) != nullptr) {
        lua::worldOf(L)->autoEquipItem(cursor->bag, cursor->slot);
        cursor.reset();
        lua::fireEvent(L, "CURSOR_UPDATE");
    }
    return 0;
}
/// The cursor's item put on (orig: 0x006DFC40): one already worn (the player's slots 0..22) only leaves the cursor;
/// a bind-on-equip one the player may wear is asked about first (AUTOEQUIP_BIND_CONFIRM with the pending entry's
/// index; the cursor keeps it) unless `noConfirm`; ammunition (Item.dbc class 6) is CMSG_SET_AMMO with its entry, the
/// rest CMSG_AUTOEQUIP_ITEM. The client also locks the item until the server answers (not kept, T-0368).
void autoEquipCursor(lua_State* L, bool noConfirm) {
    auto& cursor = owner(L).environment().cursor.item;
    GameWorld* world = lua::worldOf(L);
    if (!cursor) {
        return;
    }
    const ItemPlace place = *cursor;
    const auto leave = [&] {
        cursor.reset();
        lua::fireEvent(L, "CURSOR_UPDATE");
    };
    if (place.bag == net::kPlayerBag && place.slot < invslot::kPackStart) {
        leave();
        return;
    }
    const auto* item = itemAt(*world, place);
    if (item == nullptr) {
        return;
    }
    switch (bindCheck(L, place, noConfirm)) {
    case BindCheck::Wait: return;
    case BindCheck::Ask: fireIndexed(L, "AUTOEQUIP_BIND_CONFIRM", pend(L, place, std::nullopt)); return;
    case BindCheck::Go: break;
    }
    constexpr std::uint32_t kClassProjectile = 6;
    const std::uint32_t entry = item->u32(uf::OBJECT_FIELD_ENTRY);
    if (itemKind(*world, entry).itemClass == kClassProjectile) {
        world->setAmmo(entry);
    } else {
        world->autoEquipItem(place.bag, place.slot);
    }
    leave();
}

/// The item at `place` put on by a right click (orig: 0x006DFEE0): it goes on the cursor (0x00520770) and is equipped
/// from there. The client refuses one in the trade window (ERR_EQUIP_TRADE_ITEM): no trade window yet.
void autoEquip(lua_State* L, ItemPlace place, bool noConfirm) {
    if (itemAt(*lua::worldOf(L), place) == nullptr) {
        return;
    }
    auto& cursor = owner(L).environment().cursor;
    cursor.item = place;
    cursor.action = 0;
    lockAt(L, place, true); // orig: 0x00520770 puts the item on the cursor and locks it
    lua::fireEvent(L, "CURSOR_UPDATE");
    autoEquipCursor(L, noConfirm);
}

// EquipPendingItem(index) and CancelPendingEquip(index) (orig: 0x0051A530, 0x0051A5C0 -> 0x006E01A0): the bind
// dialog's answer for a pending equip. Accepted, the move is made without asking again; either way the entry is
// freed (an index past the table or a free entry does nothing). Cancelling unlocks the items (not kept, T-0368).
int equipPendingItem(lua_State* L) {
    const int index = lua::roundedArg(L, 1, "Usage: EquipPendingItem(index)");
    auto& table = owner(L).environment().pendingEquips;
    if (lua::worldOf(L) == nullptr || index < 0 || static_cast<std::size_t>(index) >= table.size()) {
        return 0;
    }
    const PendingEquip pending = std::exchange(table[static_cast<std::size_t>(index)], {});
    if (!pending.from) {
        return 0;
    }
    if (pending.to) {
        move(L, *pending.from, *pending.to, true);
    } else {
        autoEquip(L, *pending.from, true);
    }
    return 0;
}
int cancelPendingEquip(lua_State* L) {
    const int index = lua::roundedArg(L, 1, "Usage: CancelPendingEquip(index)");
    auto& table = owner(L).environment().pendingEquips;
    if (index >= 0 && static_cast<std::size_t>(index) < table.size()) {
        auto& pending = table[static_cast<std::size_t>(index)];
        if (pending.from.has_value()) {
            lockAt(L, pending.from.value(), false);
        }
        pending = {};
    }
    return 0;
}

/// The cursor emptied before an item is used (orig: 0x00519280(1, 1) at the top of both use functions).
void emptyCursor(lua_State* L) {
    auto& cursor = owner(L).environment().cursor;
    if (cursor.item) {
        lockAt(L, *cursor.item, false);
    }
    cursor.item.reset();
    cursor.action = 0;
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->cancelBindOnUse();
    }
    lua::fireEvent(L, "CURSOR_UPDATE");
}

// UseContainerItem(bag, slot[, target]) (orig: 0x005D8650): the cursor is emptied; a spell waiting for its target
// gets the item when it takes one (0x005210D0), else it is dropped first (0x00809A60); with the repair cursor the item
// is repaired; with a vendor open it is sold (CMSG_SELL_ITEM, the whole stack; the client also locks it until the
// answer); an item Item.dbc gives an inventory type, unless its record starts a quest, is put on (0x006DFEE0); the
// rest is used (Item_Use 0x00708C20). Not done: the bank, the mail, trade, auction and guild bank windows, the event
// 0x268 for an item of class 16 (a glyph), and `target` (the item's spell goes to the current target).
int useContainerItem(lua_State* L) {
    const auto place = containerArgs(L, "Usage: UseContainerItem(index, slot[, target])");
    GameWorld* world = lua::worldOf(L);
    if (world == nullptr || !place) {
        return 0;
    }
    emptyCursor(L);
    const Held h = held(L, place);
    if (h.item == nullptr) {
        return 0;
    }
    world->lockItem(h.item->guid()); // orig: the item is in flight until the server answers (T-0368)
    if (world->spellTargeting() && !world->spellCanTargetItem()) {
        world->stopTargeting();
    }
    if (world->spellCanTargetItem()) {
        world->spellTargetItem(h.item->guid());
        return 0;
    }
    if (repairClick(L, *h.item)) {
        return 0;
    }
    if (const std::uint64_t vendor = owner(L).environment().merchant.vendor(); vendor != 0) {
        world->sellItem(vendor, h.item->guid(), 0);
        return 0;
    }
    const std::uint32_t entry = h.item->u32(uf::OBJECT_FIELD_ENTRY);
    if (itemKind(*world, entry).inventoryType != 0 && (h.stats == nullptr || h.stats->startQuest == 0)) {
        autoEquip(L, *place, false);
    } else {
        world->useItem(h.item->guid(), place->bag, place->slot);
    }
    return 0;
}

// UseInventoryItem(slot[, target]) (orig: 0x005EA630 -> 0x005E8A60): the cursor is emptied; with the repair cursor
// the item is repaired; else it is used (Item_Use 0x00708C20). Not done: the spell waiting for an item target, and
// `target`.
int useInventoryItem(lua_State* L) {
    const int slot = lua::roundedArg(L, 1, "Usage: UseInventoryItem(slot[, target])") - 1;
    GameWorld* world = lua::worldOf(L);
    if (world == nullptr || slot < 0 || slot >= invslot::kCount) {
        return 0;
    }
    emptyCursor(L);
    const ItemPlace place{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)};
    const Held h = held(L, place);
    if (h.item != nullptr && !repairClick(L, *h.item)) {
        world->lockItem(h.item->guid());
        world->useItem(h.item->guid(), place.bag, place.slot);
    }
    return 0;
}

/// The item an item function's first argument names: an entry number, or a string as itemByName reads it (orig:
/// 0x00709DE0: a link, or an item object's name).
std::uint32_t itemArg(lua_State* L, const char* usage, bool raise) {
    if (lua_type(L, 1) == LUA_TNUMBER) {
        return static_cast<std::uint32_t>(lua_tonumber(L, 1));
    }
    if (lua_isstring(L, 1) == 0) {
        if (raise) {
            lua::raise(L, "{}", usage);
        }
        return 0;
    }
    const GameWorld* world = lua::worldOf(L);
    return world != nullptr ? itemByName(*world, lua_tostring(L, 1)) : 0;
}

// GetItemCooldown(itemID | "name" | "itemlink") (orig: 0x00510FC0): start, duration, enable of the item's cooldown
// by its entry; three zeros for no item.
int getItemCooldown(lua_State* L) {
    const std::uint32_t entry = itemArg(L, "", false);
    const GameWorld* world = lua::worldOf(L);
    return entry != 0 && world != nullptr ? pushCooldown(L, world->itemCooldown(entry)) : pushNoCooldown(L);
}

// IsDressableItem (orig: Script_IsDressableItem 0x00517530): an item with an inventory type (the
// record's +0x28) is 1. Without one, the client walks the item's five spells: a LEARN_SPELL effect
// (36) whose taught spell has a CREATE_ITEM effect (24) also makes it dressable.
bool teachesDressableItem(const GameWorld& world, const net::ItemStats& stats) {
    for (const auto& spell : stats.spells) {
        if (spell.id == 0) {
            continue;
        }
        const auto first = trainer::spellRecord(world, spell.id);
        if (!first || trainer::effect(*first, 0) != 36) { // LEARN_SPELL
            continue;
        }
        std::uint32_t taught = trainer::triggerSpell(*first, 0);
        if (taught == 0) {
            // The client falls back to the item's spell whose trigger is 6 (ON_EQUIP).
            for (const auto& candidate : stats.spells) {
                if (candidate.trigger == 6) {
                    taught = candidate.id;
                    break;
                }
            }
        }
        const auto second = trainer::spellRecord(world, taught);
        if (second && trainer::effect(*second, 0) == 24) { // CREATE_ITEM
            return true;
        }
    }
    return false;
}
int isDressableItem(lua_State* L) {
    const std::uint32_t entry = itemArg(L, "", false);
    const GameWorld* world = lua::worldOf(L);
    const net::ItemStats* stats = entry != 0 && world != nullptr ? world->cachedItem(entry) : nullptr;
    const bool dressable = stats != nullptr && (stats->inventoryType != 0 || teachesDressableItem(*world, *stats));
    lua::pushFlag(L, dressable);
    return 1;
}

/// ItemClass.dbc's name for an item class, and ItemSubClass.dbc's for a subclass of it - the verbose one when it has
/// one, else the display name (in 0x00516C60); empty without the row or the tables.
std::string_view itemClassName(const GameWorld& world, std::uint32_t itemClass) {
    constexpr std::uint32_t kName = 12;
    const db::Database* db = world.database();
    const auto classes = db != nullptr ? db->table<db::schema::ItemClass>() : std::unexpected(std::string());
    const auto row = classes ? classes->get().find(itemClass) : std::nullopt;
    return row ? row->getLocString(kName) : std::string_view();
}
std::string_view itemSubClassName(const GameWorld& world, std::uint32_t itemClass, std::uint32_t subClass) {
    constexpr std::uint32_t kClass = 0;
    constexpr std::uint32_t kSubClass = 4;
    constexpr std::uint32_t kName = 40;
    constexpr std::uint32_t kVerboseName = 108;
    const db::Database* db = world.database();
    const auto subClasses = db != nullptr ? db->table<db::schema::ItemSubClass>() : std::unexpected(std::string());
    if (!subClasses) {
        return {};
    }
    for (const auto row : subClasses->get()) {
        if (row.getUInt32(kClass) == itemClass && row.getUInt32(kSubClass) == subClass) {
            const std::string_view verbose = row.getLocString(kVerboseName);
            return verbose.empty() ? row.getLocString(kName) : verbose;
        }
    }
    return {};
}

// GetItemInfo(itemID | "name" | "itemlink") (orig: 0x00516C60): name, link, quality, item level, required level,
// ItemClass.dbc's name, ItemSubClass.dbc's (the verbose one when it has one), the stack size, the equip location
// (the table 0x00AC7FD8 by inventory type), the icon and the sell price; nothing for an item the cache lacks (it
// is not asked for). A link's enchantment, suffix and gems do not reach the name or the link built here.
int getItemInfo(lua_State* L) {
    static constexpr std::array<const char*, 29> kEquipLocations{
        "",
        "INVTYPE_HEAD",
        "INVTYPE_NECK",
        "INVTYPE_SHOULDER",
        "INVTYPE_BODY",
        "INVTYPE_CHEST",
        "INVTYPE_WAIST",
        "INVTYPE_LEGS",
        "INVTYPE_FEET",
        "INVTYPE_WRIST",
        "INVTYPE_HAND",
        "INVTYPE_FINGER",
        "INVTYPE_TRINKET",
        "INVTYPE_WEAPON",
        "INVTYPE_SHIELD",
        "INVTYPE_RANGED",
        "INVTYPE_CLOAK",
        "INVTYPE_2HWEAPON",
        "INVTYPE_BAG",
        "INVTYPE_TABARD",
        "INVTYPE_ROBE",
        "INVTYPE_WEAPONMAINHAND",
        "INVTYPE_WEAPONOFFHAND",
        "INVTYPE_HOLDABLE",
        "INVTYPE_AMMO",
        "INVTYPE_THROWN",
        "INVTYPE_RANGEDRIGHT",
        "INVTYPE_QUIVER",
        "INVTYPE_RELIC",
    };
    const std::uint32_t entry = itemArg(L, R"(Usage: GetItemInfo(itemID|"name"|"itemlink"))", true);
    const GameWorld* world = lua::worldOf(L);
    const net::ItemStats* stats = world != nullptr && entry != 0 ? world->cachedItem(entry) : nullptr;
    if (stats == nullptr) {
        return 0;
    }
    std::uint32_t level = 0;
    if (const auto* self = world->objects().find(world->player())) {
        level = self->u32(uf::UNIT_FIELD_LEVEL);
    }
    const std::string link = itemLink(*stats, entry, 0, 0, 0, level);
    const std::string_view className = itemClassName(*world, stats->itemClass);
    const std::string_view subClassName = itemSubClassName(*world, stats->itemClass, stats->subClass);
    std::string icon = world->itemIcon(stats->displayId);
    if (icon.empty()) {
        icon = "INV_Misc_QuestionMark";
    }
    icon.insert(0, "Interface\\Icons\\");
    lua_pushlstring(L, stats->name.data(), stats->name.size());
    lua_pushlstring(L, link.data(), link.size());
    lua_pushnumber(L, stats->quality);
    lua_pushnumber(L, stats->itemLevel);
    lua_pushnumber(L, stats->requiredLevel);
    lua_pushlstring(L, className.data(), className.size());
    lua_pushlstring(L, subClassName.data(), subClassName.size());
    lua_pushnumber(L, stats->stackable);
    lua_pushstring(L, stats->inventoryType < kEquipLocations.size() ? kEquipLocations[stats->inventoryType] : "");
    lua_pushlstring(L, icon.data(), icon.size());
    lua_pushnumber(L, stats->sellPrice);
    return 11;
}

/// The cursor's item stored in a bag (orig: 0x006DBAE0, CMSG_AUTOSTORE_BAG_ITEM).
void store(lua_State* L, std::uint8_t dstBag) {
    auto& cursor = owner(L).environment().cursor.item;
    if (!cursor.has_value()) {
        return;
    }
    const ItemPlace from = *cursor;
    cursor.reset();
    lua::worldOf(L)->autoStoreBagItem(from.bag, from.slot, dstBag);
    lua::fireEvent(L, "CURSOR_UPDATE");
}

// PutItemInBackpack() (orig: 0x005EA7F0 -> 0x005E8D30 with the player): the cursor's item into the backpack's first
// free slot, 1; nil with nothing on the cursor (the backpack button then opens the backpack).
int putItemInBackpack(lua_State* L) {
    if (!owner(L).environment().cursor.item || lua::worldOf(L) == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    store(L, net::kPlayerBag);
    lua_pushnumber(L, 1);
    return 1;
}
// PutItemInBag(inventoryId) (orig: 0x005EA780 -> 0x005E8D30): the cursor's item into the bag in that slot, or, the
// slot being empty, put down there (a bag going on). Nothing with an empty cursor.
int putItemInBag(lua_State* L) {
    const int slot = lua::roundedArg(L, 1, "Usage: PutItemInBag(slot)") - 1;
    const GameWorld* world = lua::worldOf(L);
    if (!owner(L).environment().cursor.item || world == nullptr || slot < invslot::kBagsStart ||
        slot >= invslot::kPackStart) {
        return 0;
    }
    const ItemPlace bag{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)};
    if (itemAt(*world, bag) != nullptr) {
        store(L, bag.slot);
    } else {
        drop(L, bag);
    }
    return 0;
}

// HasKey() (orig: 0x0051AE80 -> 0x00754AC0(0x100, 0x4F)): an item of the key family (the cache's bag family 0x100)
// anywhere the player carries things - the keyring button shows then. The search's scope mask 0x4F is not fully
// read: the equipment, the bags, the backpack and the keyring are searched here.
// The currency shown on the backpack at 0-based `index` (orig: 0x005B0340): CurrencyTypes.dbc's rows in order, those
// whose bit (1..64) the player knows (PLAYER_FIELD_KNOWN_CURRENCIES) and the CVars currencyTokensBackpack1 (bits
// 1..32) and currencyTokensBackpack2 (33..64) have set; the row's token item, 0 for none.
std::uint32_t backpackCurrency(lua_State* L, int index) {
    const GameWorld* world = lua::worldOf(L);
    const object::Object* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    const db::Database* db = world != nullptr ? world->database() : nullptr;
    const auto* cvars = owner(L).environment().cvars;
    if (index < 0 || self == nullptr || db == nullptr || cvars == nullptr) {
        return 0;
    }
    const auto types = db->table<db::schema::CurrencyTypes>();
    if (!types) {
        return 0;
    }
    const auto mask = [&](std::string_view name) {
        const core::CVar* cvar = cvars->find(name);
        return cvar != nullptr ? static_cast<std::uint32_t>(cvar->getInt()) : 0u;
    };
    const std::array<std::uint32_t, 2> known{
        self->u32(uf::PLAYER_FIELD_KNOWN_CURRENCIES),
        self->u32(uf::PLAYER_FIELD_KNOWN_CURRENCIES + 1),
    };
    const std::array<std::uint32_t, 2> shown{
        mask("currencyTokensBackpack1"),
        mask("currencyTokensBackpack2"),
    };
    int found = 0;
    for (const auto& row : types->get()) {
        const std::uint32_t bit = row.getUInt32(db::schema::CurrencyTypes::kBitIndex);
        if (bit < 1 || bit > 64) {
            continue;
        }
        const std::size_t word = (bit - 1) / 32;
        const std::uint32_t flag = 1u << ((bit - 1) % 32);
        if ((known.at(word) & shown.at(word) & flag) != 0 && found++ == index) {
            return row.getUInt32(db::schema::CurrencyTypes::kItemId);
        }
    }
    return 0;
}

constexpr std::uint32_t kArenaPoints = 43307; // 0xA92B
constexpr std::uint32_t kHonorPoints = 43308; // 0xA92C

/// A currency's count and extraCurrencyType (1 arena points, 2 honor, else 0), as 0x005B0A90 and 0x005B0680 read
/// them: arena points (item 43307) and honor (43308) count the player's fields, the rest the token's stack in the
/// currency slots 118..149. (The client's search of those slots is guarded by a player virtual, +0x28, not read;
/// it is our own player here.)
std::pair<std::uint32_t, int> currencyCount(const GameWorld& world, const object::Object& self, std::uint32_t entry) {
    constexpr int kTokensStart = 118; // 0x76..0x95: the currency token slots
    constexpr int kTokensEnd = invslot::kCount;
    if (entry == kArenaPoints) {
        return {self.u32(uf::PLAYER_FIELD_ARENA_CURRENCY), 1};
    }
    if (entry == kHonorPoints) {
        return {self.u32(uf::PLAYER_FIELD_HONOR_CURRENCY), 2};
    }
    for (int slot = kTokensStart; slot < kTokensEnd; ++slot) {
        const auto* token = itemAt(world, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)});
        if (token != nullptr && token->u32(uf::OBJECT_FIELD_ENTRY) == entry) {
            return {token->u32(uf::ITEM_FIELD_STACK_COUNT), 0};
        }
    }
    return {0, 0};
}

void pushCurrencyIcon(lua_State* L, const GameWorld& world, const net::ItemStats& stats) {
    lua::pushString(L, std::format("Interface\\Icons\\{}", world.itemIcon(stats.displayId)));
}

// GetBackpackCurrencyInfo(index) (orig: 0x005B0A90): name, count, extraCurrencyType, icon and item id of the
// index-th currency shown on the backpack; five nils without one or before the token's item is cached.
int getBackpackCurrencyInfo(lua_State* L) {
    const int index = lua::roundedArg(L, 1, "Usage: GetBackpackCurrencyInfo(index)") - 1;
    const std::uint32_t entry = backpackCurrency(L, index);
    const GameWorld* world = lua::worldOf(L);
    const net::ItemStats* stats = entry != 0 && world != nullptr ? world->item(entry) : nullptr;
    if (stats == nullptr) {
        for (int i = 0; i < 5; ++i) {
            lua_pushnil(L);
        }
        return 5;
    }
    if (stats->name.empty()) {
        lua_pushnil(L);
    } else {
        lua::pushString(L, stats->name);
    }
    if (const object::Object* self = world->objects().find(world->player()); self == nullptr) {
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
    } else {
        const auto [count, type] = currencyCount(*world, *self, entry);
        lua_pushnumber(L, static_cast<lua_Number>(static_cast<std::int32_t>(count)));
        lua_pushnumber(L, type);
    }
    pushCurrencyIcon(L, *world, *stats);
    lua_pushnumber(L, entry);
    return 5;
}

// --- the currency tab (T-0617): the list is CurrencyList (currency_list.hpp) ---------------------------------------

// GetCurrencyListSize() (orig: 0x005AFD10): the entries the list holds, headers included.
int getCurrencyListSize(lua_State* L) {
    lua_pushnumber(L, owner(L).environment().currencies.size());
    return 1;
}

// GetCurrencyListInfo(index) (orig: 0x005B0680): name, isHeader, isExpanded, isUnused, isWatched, count,
// extraCurrencyType, icon, itemID; nine nils past the list. Without the player the count is 0 and the type false;
// without the item's record (a header's item is 0) the icon is nil.
int getCurrencyListInfo(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetCurrencyListInfo(index)") - 1;
    const auto& env = owner(L).environment();
    const GameWorld* world = env.world;
    const CurrencyList::Entry* e = world != nullptr ? env.currencies.entry(index) : nullptr;
    if (e == nullptr) {
        for (int i = 0; i < 9; ++i) {
            lua_pushnil(L);
        }
        return 9;
    }
    if (e->name) {
        lua::pushString(L, *e->name);
    } else {
        lua_pushnil(L);
    }
    lua::pushBoolean(L, e->header);
    lua::pushBoolean(L, e->expanded);
    lua::pushBoolean(L, env.currencies.unused(index, *world, env.cvars));
    lua::pushBoolean(L, e->watched);
    if (const object::Object* self = world->objects().find(world->player()); self == nullptr) {
        lua_pushnumber(L, 0);
        lua::pushBoolean(L, false);
    } else {
        const auto [count, type] = currencyCount(*world, *self, e->itemId);
        lua_pushnumber(L, static_cast<lua_Number>(static_cast<std::int32_t>(count)));
        lua_pushnumber(L, type);
    }
    if (const net::ItemStats* stats = world->item(e->itemId); stats != nullptr && e->itemId != 0) {
        pushCurrencyIcon(L, *world, *stats);
    } else {
        lua_pushnil(L);
    }
    lua_pushnumber(L, e->itemId);
    return 9;
}

/// The two numbers ExpandCurrencyList, SetCurrencyUnused and SetCurrencyBackpack take, truncated: the zero-based
/// index and the flag; a usage error unless both are numbers.
std::pair<int, int> currencyArgs(lua_State* L, const char* usage) {
    if (lua_isnumber(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        lua::raise(L, "{}", usage);
    }
    return {lua::truncatedArg(L, 1, usage) - 1, lua::truncatedArg(L, 2, usage)};
}

/// Flip entry `index`'s CurrencyTypes bit in CVar `first`/`second` (orig: 0x005B0440, 0x005B0590), then rebuild.
void setCurrencyFlag(lua_State* L, int index, bool on, std::string_view first, std::string_view second) {
    auto& env = owner(L).environment();
    if (env.world == nullptr) {
        return;
    }
    const auto bit = env.currencies.currencyBit(index, *env.world);
    if (const auto b = bit ? currencyBitMask(*bit) : std::nullopt; b && env.cvars != nullptr) {
        const std::string_view name = b->first == 0 ? first : second;
        const core::CVar* cvar = env.cvars->find(name);
        const auto value = cvar != nullptr ? static_cast<std::uint32_t>(cvar->getInt()) : 0u;
        env.cvars->setInt(name, static_cast<std::int32_t>(on ? (value | b->second) : (value & ~b->second)));
    }
    env.currencies.rebuild(*env.world, env.cvars);
}

// ExpandCurrencyList(index, expand) (orig: 0x005B0940): a header's category, then a rebuild (no event).
int expandCurrencyList(lua_State* L) {
    const auto [index, expand] = currencyArgs(L, "Usage: ExpandCurrencyList(index,expand)");
    auto& env = owner(L).environment();
    if (env.world != nullptr) {
        env.currencies.setExpanded(index, expand != 0);
        env.currencies.rebuild(*env.world, env.cvars);
    }
    return 0;
}

// SetCurrencyUnused(index, unused) (orig: 0x005B09B0): the currency's bit in currencyTokensUnused1/2.
int setCurrencyUnused(lua_State* L) {
    const auto [index, unused] = currencyArgs(L, "Usage: SetCurrencyUnused(index,unused)");
    setCurrencyFlag(L, index, unused != 0, "currencyTokensUnused1", "currencyTokensUnused2");
    return 0;
}

// SetCurrencyBackpack(index, backpack) (orig: 0x005B0A20): the currency's bit in currencyTokensBackpack1/2.
int setCurrencyBackpack(lua_State* L) {
    const auto [index, backpack] = currencyArgs(L, "Usage: SetCurrencyBackpack(index,backpack)");
    setCurrencyFlag(L, index, backpack != 0, "currencyTokensBackpack1", "currencyTokensBackpack2");
    return 0;
}

int hasKey(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    if (world == nullptr || world->objects().find(world->player()) == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    const auto isKey = [&](ItemPlace place) {
        const auto* item = itemAt(*world, place);
        const auto* stats = item != nullptr ? world->item(item->u32(uf::OBJECT_FIELD_ENTRY)) : nullptr;
        return stats != nullptr && (stats->bagFamily & 0x100) != 0;
    };
    bool found = false;
    for (const auto& [first, last] :
         {std::pair{0, invslot::kBankStart}, std::pair{invslot::kKeyring, invslot::kKeyring + 32}}) {
        for (int slot = first; slot < last && !found; ++slot) {
            found = isKey(ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)});
        }
    }
    for (int bag = 1; bag <= 4 && !found; ++bag) {
        for (int slot = 0; slot < containerSize(*world, bag) && !found; ++slot) {
            const auto place = containerPlace(*world, bag, slot);
            found = place.has_value() && isKey(*place);
        }
    }
    lua::pushFlag(L, found);
    return 1;
}

// SpellCanTargetItem() (orig: 0x007FDD10): 1 while a cast waits for an item (g_spellPendingCast with target bits
// 0x4010), else nil.
int spellCanTargetItem(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua::pushFlag(L, world != nullptr && world->spellCanTargetItem());
    return 1;
}

constexpr auto kInventoryGlobals = std::to_array<luaL_Reg>({
    {.name = "GetContainerNumSlots", .func = getContainerNumSlots},
    {.name = "GetContainerItemInfo", .func = getContainerItemInfo},
    {.name = "GetContainerItemLink", .func = getContainerItemLink},
    {.name = "GetContainerItemID", .func = getContainerItemID},
    {.name = "GetContainerNumFreeSlots", .func = getContainerNumFreeSlots},
    {.name = "GetContainerItemDurability", .func = getContainerItemDurability},
    {.name = "ContainerIDToInventoryID", .func = containerIDToInventoryID},
    {.name = "GetBagName", .func = getBagName},
    {.name = "GetContainerItemQuestInfo", .func = getContainerItemQuestInfo},
    {.name = "GetContainerItemCooldown", .func = getContainerItemCooldown},
    {.name = "SetBagPortraitTexture", .func = setBagPortraitTexture},
    {.name = "GetWeaponEnchantInfo", .func = getWeaponEnchantInfo}, // orig: 0x005EACA0
    {.name = "GetInventoryItemTexture", .func = getInventoryItemTexture},
    {.name = "GetInventoryItemCount", .func = getInventoryItemCount},
    {.name = "GetInventoryItemLink", .func = getInventoryItemLink},
    {.name = "GetInventoryItemID", .func = getInventoryItemID},
    {.name = "GetInventoryItemQuality", .func = getInventoryItemQuality},
    {.name = "GetInventoryItemBroken", .func = getInventoryItemBroken},
    {.name = "GetInventoryItemDurability", .func = getInventoryItemDurability},
    {.name = "IsInventoryItemLocked", .func = isInventoryItemLocked},
    {.name = "IsContainerItemLocked", .func = isContainerItemLocked},
    {.name = "GetInventoryItemCooldown", .func = getInventoryItemCooldown},
    {.name = "GetMoney", .func = getMoney},
    {.name = "CursorHasItem", .func = cursorHasItem},
    {.name = "GetCursorInfo", .func = getCursorInfo},
    {.name = "ClearCursor", .func = clearCursor},
    {.name = "PickupContainerItem", .func = pickupContainerItem},
    {.name = "PickupInventoryItem", .func = pickupInventoryItem},
    {.name = "EquipCursorItem", .func = equipCursorItem},
    {.name = "AutoEquipCursorItem", .func = autoEquipCursorItem},
    {.name = "UseContainerItem", .func = useContainerItem},
    {.name = "UseInventoryItem", .func = useInventoryItem},
    {.name = "EquipPendingItem", .func = equipPendingItem},
    {.name = "CancelPendingEquip", .func = cancelPendingEquip},
    {.name = "GetItemCooldown", .func = getItemCooldown},
    {.name = "IsDressableItem", .func = isDressableItem}, // orig: 0x00517530
    {.name = "GetItemInfo", .func = getItemInfo},
    {.name = "PutItemInBackpack", .func = putItemInBackpack},
    {.name = "PutItemInBag", .func = putItemInBag},
    {.name = "GetBackpackCurrencyInfo", .func = getBackpackCurrencyInfo},
    {.name = "GetCurrencyListSize", .func = getCurrencyListSize},
    {.name = "GetCurrencyListInfo", .func = getCurrencyListInfo},
    {.name = "ExpandCurrencyList", .func = expandCurrencyList},
    {.name = "SetCurrencyUnused", .func = setCurrencyUnused},
    {.name = "SetCurrencyBackpack", .func = setCurrencyBackpack},
    {.name = "SpellCanTargetItem", .func = spellCanTargetItem},
    {.name = "HasKey", .func = hasKey},
    {.name = "ConfirmBindOnUse", .func = confirmBindOnUse},
    {.name = "CloseBankFrame", .func = closeBankFrame},
    {.name = "ItemTextGetItem", .func = itemTextGetItem},
    {.name = "ItemTextGetText", .func = itemTextGetText},
    {.name = "ItemTextGetPage", .func = itemTextGetPage},
    {.name = "ItemTextHasNextPage", .func = itemTextHasNextPage},
    {.name = "ItemTextNextPage", .func = itemTextNextPage},
    {.name = "ItemTextPrevPage", .func = itemTextPrevPage},
    {.name = "ItemTextGetMaterial", .func = itemTextGetMaterial},
    {.name = "ItemTextGetCreator", .func = itemTextGetCreator},
    {.name = "CloseItemText", .func = closeItemText},
});

} // namespace

void FrameScript::registerInventoryApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kInventoryGlobals); }

} // namespace ow::ui
