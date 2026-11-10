/// @file merchant_frame.cpp
/// The client's MerchantFrame.cpp and the vendor handlers of Player_C.cpp (T-0336; docs/re/merchant.md).

#include "ow/ui/merchant_frame.hpp"

#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"
#include "ow/ui/gossip_frame.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ow::ui {

namespace {

namespace uf = net::uf;

MerchantFrame::Event event(std::string name) { return {.name = std::move(name), .args = {}}; }

/// A game error of the error table 0x00AC8AF0's kind 2 (UI_ERROR_MESSAGE), as GameError_Show (0x005216F0) shows it.
void gameError(GameWorld& world, std::string key) {
    ChatLineView line;
    line.origin = ChatLineView::Origin::ChatError;
    line.notice = std::move(key);
    line.noticeArgs.emplace_back();
    line.errorInChat = false;
    world.postChatLine(line);
}

/// SMSG_BUY_FAILED's errors (orig: 0x006CDBA0): 6 shows nothing.
const char* buyError(std::uint8_t error) {
    switch (error) {
    case 1:
    case 7: return "ERR_VENDOR_SOLD_OUT";  // 0x25
    case 2: return "ERR_NOT_ENOUGH_MONEY"; // 0x28
    case 4: return "ERR_VENDOR_HATES_YOU"; // 0x24
    case 5: return "ERR_VENDOR_TOO_FAR";   // 0x26
    case 6: return nullptr;
    case 8: return "ERR_ITEM_MAX_COUNT";         // 0x14
    case 11: return "ERR_CANT_EQUIP_RANK";       // 5
    case 12: return "ERR_CANT_EQUIP_REPUTATION"; // 7
    default: return "ERR_ITEM_NOT_FOUND";        // 0x19
    }
}

/// SMSG_SELL_ITEM's errors (orig: 0x006D1540): 0 and 5 and past 9 show nothing.
const char* sellError(std::uint8_t error) {
    switch (error) {
    case 1: return "ERR_ITEM_NOT_FOUND";         // 0x19
    case 2: return "ERR_VENDOR_NOT_INTERESTED";  // 0x23
    case 3: return "ERR_VENDOR_HATES_YOU";       // 0x24
    case 4: return "ERR_NOT_OWNER";              // 0x1D
    case 6: return "ERR_DESTROY_NONEMPTY_BAG";   // 0xD
    case 7: return "ERR_VENDOR_DOESNT_BUY";      // 0x27
    case 8: return "ERR_MUST_REPAIR_DURABILITY"; // 0x1B4
    case 9: return "ERR_INTERNAL_BAG_ERROR";     // 0xC
    default: return nullptr;
    }
}

/// SMSG_LIST_INVENTORY's error lines with no rows (orig: 0x006D9960, console lines 0x00765270).
const char* listError(std::uint8_t error) {
    switch (error) {
    case 0: return "Vendor has no inventory";
    case 1: return "I don't think he likes you very much";
    case 2: return "You are too far away";
    case 3: return "Vendor is dead";
    case 4: return "You can't shop while dead.";
    default: return nullptr;
    }
}

} // namespace

std::vector<MerchantFrame::Event> MerchantFrame::sync(GameWorld& world, GossipFrame& gossip) {
    std::vector<Event> events;
    for (const auto& packet : world.takeMerchant()) {
        if (const auto* list = std::get_if<net::ListInventory>(&packet)) {
            onList(world, gossip, *list, events);
        } else if (const auto* buy = std::get_if<net::BuyItem>(&packet)) {
            // orig: 0x006CDD10
            if (buy->vendor == m_listVendor) {
                setStock(buy->vendor, buy->slot, buy->stock, events);
            }
        } else if (const auto* failed = std::get_if<net::BuyFailed>(&packet)) {
            onBuyFailed(world, *failed, events);
        } else if (const auto* sold = std::get_if<net::SellItem>(&packet)) {
            onSold(world, *sold);
        }
    }
    // The itemcache callbacks (0x005844C0): each answered lookup counts down; the last fires MERCHANT_UPDATE.
    const auto answered = std::erase_if(m_pending, [&](std::uint32_t entry) { return world.item(entry) != nullptr; });
    if (answered > 0 && m_pending.empty() && m_vendor != 0) {
        events.push_back(event("MERCHANT_UPDATE"));
    }
    syncBuyback(world, events);
    if (m_vendor != 0) {
        if (world.npcUnit() != m_vendor) {
            // Another window took the "npc" unit (0x0051FCE0 -> 0x00512E60 -> 0x00584600).
            closed(events);
        } else if (!world.npcInteractionHolds(m_vendor)) {
            // 0x0051FDE0: gone, no longer one we may talk to, or out of reach - the release closes the window.
            log::debug("merchant: {:#x} out of reach", m_vendor);
            world.setNpcUnit(0);
            closed(events);
        }
    }
    m_held = m_vendor;
    return events;
}

const net::MerchantItem* MerchantFrame::item(int index) const {
    if (index < 0 || index >= itemCount() || m_vendor == 0) {
        return nullptr;
    }
    const auto& row = m_items[static_cast<std::size_t>(index)];
    return row.item != 0 ? &row : nullptr;
}

const net::ItemStats* MerchantFrame::lookup(const GameWorld& world, std::uint32_t entry) {
    if (entry == 0) {
        return nullptr;
    }
    const auto* stats = world.item(entry);
    if (stats == nullptr) {
        m_pending.push_back(entry); // 0x00584680: one more lookup out, with its callback
    }
    return stats;
}

std::vector<MerchantFrame::Event> MerchantFrame::close(GameWorld& world) {
    std::vector<Event> events;
    if (m_vendor == 0) {
        return events;
    }
    // orig: 0x00584600 - GameUI_ReleaseNpcUnit (0x00518D50) only releases the unit when it is ours.
    if (world.npcUnit() == m_vendor) {
        world.setNpcUnit(0);
    }
    closed(events);
    return events;
}

void MerchantFrame::closed(std::vector<Event>& events) {
    // orig: 0x00584600 - the rows stay (only the count is cleared); a merchant item on the cursor and the repair
    // cursor are reset (neither exists in openwow's cursor yet).
    m_vendor = 0;
    m_held = 0;
    m_items.clear();
    events.push_back(event("MERCHANT_CLOSED"));
}

void MerchantFrame::onList(GameWorld& world, GossipFrame& gossip, const net::ListInventory& list,
                           std::vector<Event>& events) {
    // orig: 0x006D9960
    m_listVendor = list.vendor;
    m_listRows = list.items;
    if (list.items.empty()) {
        if (const char* line = listError(list.error)) {
            log::info("merchant: {}", line);
        }
    }
    if (!list.items.empty() || list.error == 0) {
        show(world, gossip, list, events);
    }
}

void MerchantFrame::onBuyFailed(GameWorld& world, const net::BuyFailed& failed, std::vector<Event>& events) {
    // orig: 0x006CDBA0 - sold out: the last list's rows whose slot is the packet's value lose their stock (the client
    // compares the value with the slot; AzerothCore sends the item there).
    if (failed.error == 1 && failed.vendor == m_listVendor) {
        for (auto& row : m_listRows) {
            if (row.slot == failed.item) {
                row.stock = 0;
                setStock(failed.vendor, failed.item, 0, events);
            }
        }
    }
    if (const char* key = buyError(failed.error)) {
        gameError(world, key);
    }
}

void MerchantFrame::onSold(GameWorld& world, const net::SellItem& sold) {
    // orig: 0x006D1540 - the error shown when the vendor is still there; the item's lock is lifted (the client
    // locks a sold item until the answer, openwow does not lock it).
    const char* key = sellError(sold.error);
    const auto* npc = world.objects().find(sold.vendor);
    if (key != nullptr && npc != nullptr && object::isUnit(*npc)) {
        gameError(world, key);
    }
}

void MerchantFrame::show(GameWorld& world, GossipFrame& gossip, const net::ListInventory& list,
                         std::vector<Event>& events) {
    // orig: 0x00584500 - the vendor becomes the "npc" unit (0x0051FCE0), which first releases the old one: the
    // window holding it closes (0x00512E60 closes the first of loot, gossip, quest, merchant, trainer, ... whose
    // NPC it was), so a gossip on the same NPC or this window for an earlier list close before MERCHANT_SHOW.
    if (const std::uint64_t old = world.npcUnit(); old != 0) {
        if (gossip.npc() == old) {
            for (auto& e : gossip.released()) {
                events.push_back({.name = std::move(e.name), .args = std::move(e.args)});
            }
        } else if (m_vendor == old) {
            closed(events);
        }
    }
    world.setNpcUnit(list.vendor);
    m_vendor = list.vendor;
    m_held = list.vendor;
    m_items = list.items;
    m_pending.clear();
    events.push_back(event("MERCHANT_SHOW"));
}

void MerchantFrame::setStock(std::uint64_t vendor, std::uint32_t slot, std::uint32_t stock,
                             std::vector<Event>& events) {
    // orig: 0x005840E0 - MERCHANT_UPDATE for the open vendor whether or not a row has the slot.
    if (vendor != m_vendor) {
        return;
    }
    if (const auto it = std::ranges::find(m_items, slot, &net::MerchantItem::slot); it != m_items.end()) {
        it->stock = stock;
    }
    events.push_back(event("MERCHANT_UPDATE"));
}

void MerchantFrame::syncBuyback(const GameWorld& world, std::vector<Event>& events) {
    const auto* self = world.objects().find(world.player());
    if (self == nullptr) {
        m_buybackFields.reset();
        m_buyback.clear();
        return;
    }
    std::array<std::uint32_t, kBuybackFields> fields{};
    for (std::size_t i = 0; i < fields.size(); ++i) {
        fields[i] = self->u32(static_cast<std::uint16_t>(uf::PLAYER_FIELD_BUYBACK_PRICE_1 + i));
    }
    // The field callback on the prices and times (0x00585F60): rebuilt and MERCHANT_UPDATE; the first build when
    // the player enters the world (0x00585F80) fires nothing.
    const bool first = !m_buybackFields.has_value();
    if (!first && *m_buybackFields == fields) {
        return;
    }
    m_buybackFields = fields;
    // orig: 0x00584BB0 - the slots holding an item with a price, by the time they were sold.
    std::vector<std::pair<std::uint32_t, int>> sold;
    for (int i = 0; i < kBuybackSlots; ++i) {
        const auto guidField = static_cast<std::uint16_t>(uf::PLAYER_FIELD_VENDORBUYBACK_SLOT_1 + (2 * i));
        const auto idx = static_cast<std::size_t>(i);
        if (self->u64(guidField) != 0 && fields[idx] != 0) {
            sold.emplace_back(fields[kBuybackSlots + idx], kFirstBuybackSlot + i);
        }
    }
    std::ranges::stable_sort(sold, {}, &std::pair<std::uint32_t, int>::first);
    m_buyback.clear();
    for (const auto& [time, slot] : sold) {
        m_buyback.push_back(slot);
    }
    if (!first) {
        events.push_back(event("MERCHANT_UPDATE"));
    }
}

bool canRepair(const GameWorld& world, std::uint64_t vendor) {
    const auto* npc = vendor != 0 ? world.objects().find(vendor) : nullptr;
    return npc != nullptr && object::isUnit(*npc) && (npc->u32(uf::UNIT_NPC_FLAGS) & kNpcFlagRepair) != 0;
}

bool repairable(const object::Object& item) {
    constexpr std::uint32_t kItemFlagNoRepair = 0x8; // ITEM_FIELD_FLAGS bit 3
    return (item.u32(uf::ITEM_FIELD_FLAGS) & kItemFlagNoRepair) == 0 && item.u32(uf::ITEM_FIELD_MAXDURABILITY) != 0;
}

namespace {

/// orig: 0x00708540 - the item's own cost.
std::uint32_t itemRepairCost(const GameWorld& world, const object::Object& item) {
    namespace schema = db::schema;
    constexpr std::uint32_t kWeapon = 2;
    constexpr std::uint32_t kArmor = 4;
    constexpr std::uint32_t kLastWeapon = 0x15;
    constexpr std::uint32_t kLastArmor = 8;
    const auto* stats = world.item(item.u32(uf::OBJECT_FIELD_ENTRY));
    const db::Database* db = world.database();
    const std::uint32_t durability = item.u32(uf::ITEM_FIELD_DURABILITY);
    const std::uint32_t maxDurability = item.u32(uf::ITEM_FIELD_MAXDURABILITY);
    if (stats == nullptr || db == nullptr || !repairable(item) || durability >= maxDurability) {
        return 0;
    }
    const auto costs = db->table<schema::DurabilityCosts>();
    const auto row = costs ? costs->get().find(stats->itemLevel) : std::nullopt;
    if (!row || (stats->itemClass != kWeapon && stats->itemClass != kArmor)) {
        return 0;
    }
    std::uint32_t column = 0;
    if (stats->itemClass == kWeapon) {
        if (stats->subClass > kLastWeapon) {
            return 0;
        }
        column = row->getUInt32(schema::DurabilityCosts::kWeapon0 + (4 * stats->subClass));
    } else {
        if (stats->subClass > kLastArmor) {
            return 0;
        }
        // Subclass 8 reads past the row in the client (the next row's item level); here it reads 0.
        column = row->getUInt32(schema::DurabilityCosts::kArmor0 + (4 * stats->subClass));
    }
    const auto qualities = db->table<schema::DurabilityQuality>();
    // The client takes row quality * 2 + 1 by index (0x004D8580): the row whose id is (quality + 1) * 2.
    const auto quality = qualities ? qualities->get().find((stats->quality + 1) * 2) : std::nullopt;
    if (!quality) {
        return 0;
    }
    const float cost = static_cast<float>(maxDurability - durability) *
                       quality->getFloat(schema::DurabilityQuality::kMultiplier) * static_cast<float>(column);
    // 0x005773B0: rounded half away from zero (AzerothCore truncates the cost it charges); 0 becomes 1.
    const auto rounded = cost > 0.0f ? static_cast<std::uint32_t>(std::lround(cost)) : 0U;
    return rounded == 0 ? 1 : rounded;
}

/// orig: 0x007279A0 - the vendor's reputation discount for us.
float discount(const GameWorld& world, const object::Object& vendor, const object::Object& self) {
    namespace schema = db::schema;
    const db::Database* db = world.database();
    const auto templates = db != nullptr ? db->table<schema::FactionTemplate>() : std::unexpected(std::string());
    const auto tmpl = templates ? templates->get().find(vendor.u32(uf::UNIT_FIELD_FACTIONTEMPLATE)) : std::nullopt;
    const auto factions = db != nullptr ? db->table<schema::Faction>() : std::unexpected(std::string());
    const auto faction =
        tmpl && factions ? factions->get().find(tmpl->getUInt32(schema::FactionTemplate::kFaction)) : std::nullopt;
    if (!faction || faction->getInt32(schema::Faction::kReputationIndex) < 0) {
        return 0.0f;
    }
    switch (world.reaction(vendor, self)) {
    case 4: return 0.05f; // 0x009F1958
    case 5: return 0.10f; // 0x00A349F0
    case 6: return 0.15f; // 0x009F23D4
    case 7: return 0.20f; // 0x009E8D84
    default: return 0.0f;
    }
}

} // namespace

std::uint32_t repairCost(const GameWorld& world, std::uint64_t vendor, const object::Object& item) {
    float factor = 1.0f;
    const auto* self = world.objects().find(world.player());
    const auto* npc = vendor != 0 ? world.objects().find(vendor) : nullptr;
    if (self != nullptr && npc != nullptr && object::isUnit(*npc)) {
        factor = 1.0f - discount(world, *npc, *self);
    }
    // orig: 0x00584B20 - the product stored as a float, then FISTP (round to nearest).
    const float cost = static_cast<float>(itemRepairCost(world, item)) * factor;
    return static_cast<std::uint32_t>(std::nearbyint(cost));
}

} // namespace ow::ui
