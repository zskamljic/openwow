/// @file ui_inventory_test.cpp
/// Bags, equipment and the cursor from the objects (T-0332): the client's container ids (0x005D7380), what
/// GetContainerItemInfo answers (0x005D7A90), the move packets a pick-up and a put-down send (0x006DF890) and the
/// inventory events (0x005D7070, 0x006DEDD0). docs/re/ui.md "Bags".
#include "ui_fixture.hpp"

#include "ow/core/cvar.hpp"

#include "ow/db/database.hpp"
#include "ow/net/update_fields.hpp"
#include "test_env.hpp"

#include "ow/ui/game_world.hpp"
#include "ow/ui/interface.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/load_log.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <array>
#include <format>
#include <map>
#include <string>
#include <vector>

using ow::test::UiFixture;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kPlayer = 0x11;
constexpr std::uint64_t kSword = 0x4000000000000101ull;   // equipped, main hand (slot 15)
constexpr std::uint64_t kPotions = 0x4000000000000102ull; // backpack slot 3 (inventory 26), 5 of them
constexpr std::uint64_t kBag = 0x4000000000000103ull;     // bag 1 (inventory 19), 6 slots
constexpr std::uint64_t kPelt = 0x4000000000000104ull;    // in the bag, slot 2

struct BagWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::map<std::uint32_t, ow::net::ItemStats> cache;
    std::vector<std::string> sent;

    BagWorld() {
        add(kPlayer, ow::net::ObjectTypeId::Player);
        set(kPlayer, uf::UNIT_FIELD_LEVEL, 20);
        set(kPlayer, uf::PLAYER_FIELD_COINAGE, 1234);
        item(kSword, 25, 1);
        item(kPotions, 118, 5);
        add(kBag, ow::net::ObjectTypeId::Container);
        set(kBag, uf::OBJECT_FIELD_ENTRY, 4496);
        set(kBag, uf::ITEM_FIELD_STACK_COUNT, 1);
        set(kBag, uf::CONTAINER_FIELD_NUM_SLOTS, 6);
        item(kPelt, 2318, 2);
        place(15, kSword);
        place(26, kPotions);
        place(19, kBag);
        setGuid(kBag, static_cast<std::uint16_t>(uf::CONTAINER_FIELD_SLOT_1 + 4), kPelt);
        stats(25, "Worn Shortsword", 1, 13);
        stats(118, "Minor Healing Potion", 1, 0);
    }
    void add(std::uint64_t guid, ow::net::ObjectTypeId type) {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = guid;
        create.objectType = type;
        manager.apply(create);
    }
    void set(std::uint64_t guid, std::uint16_t field, std::uint32_t value) {
        manager.find(guid)->setField(field, value);
    }
    void setGuid(std::uint64_t object, std::uint16_t field, std::uint64_t value) {
        set(object, field, static_cast<std::uint32_t>(value));
        set(object, static_cast<std::uint16_t>(field + 1), static_cast<std::uint32_t>(value >> 32));
    }
    void item(std::uint64_t guid, std::uint32_t entry, std::uint32_t count) {
        add(guid, ow::net::ObjectTypeId::Item);
        set(guid, uf::OBJECT_FIELD_ENTRY, entry);
        set(guid, uf::ITEM_FIELD_STACK_COUNT, count);
    }
    void place(int slot, std::uint64_t item) {
        setGuid(kPlayer, static_cast<std::uint16_t>(uf::PLAYER_FIELD_INV_SLOT_HEAD + (2 * slot)), item);
    }
    void stats(std::uint32_t entry, std::string name, std::uint32_t quality, std::uint32_t inventoryType) {
        ow::net::ItemStats s;
        s.entry = entry;
        s.found = true;
        s.name = std::move(name);
        s.quality = quality;
        s.displayId = entry + 100;
        s.inventoryType = inventoryType;
        cache[entry] = s;
    }

    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kPlayer; }
    std::uint64_t target() const override { return 0; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& /*unit*/) const override { return {}; }
    int reaction(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override { return 4; }
    bool canAttack(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override {
        return false;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }
    const ow::net::ItemStats* item(std::uint32_t entry) const override {
        const auto it = cache.find(entry);
        return it != cache.end() ? &it->second : nullptr;
    }
    std::string itemIcon(std::uint32_t displayId) const override { return "Icon" + std::to_string(displayId); }
    void swapInvItem(std::uint8_t dst, std::uint8_t src) override {
        sent.push_back(std::format("swapinv {} {}", dst, src));
    }
    void swapItem(std::uint8_t dstBag, std::uint8_t dstSlot, std::uint8_t srcBag, std::uint8_t srcSlot) override {
        sent.push_back(std::format("swap {}/{} <- {}/{}", dstBag, dstSlot, srcBag, srcSlot));
    }
    void autoEquipItem(std::uint8_t bag, std::uint8_t slot) override {
        sent.push_back(std::format("equip {}/{}", bag, slot));
    }
    void setAmmo(std::uint32_t entry) override { sent.push_back(std::format("ammo {}", entry)); }
    void useItem(std::uint64_t item, std::uint8_t bag, std::uint8_t slot) override {
        sent.push_back(std::format("use {:#x} {}/{}", item, bag, slot));
    }
    // A spell waiting for its target (the item spell of T-0522 when `wantsItem`).
    bool waiting = false, wantsItem = false;
    bool spellTargeting() const override { return waiting; }
    bool spellCanTargetItem() const override { return waiting && wantsItem; }
    void spellTargetItem(std::uint64_t item) override { sent.push_back(std::format("target item {:#x}", item)); }
    bool stopTargeting() override {
        sent.emplace_back("stop targeting");
        return std::exchange(waiting, false);
    }
    std::map<std::uint32_t, ow::ui::SpellCooldown> cooldowns;
    ow::ui::SpellCooldown itemCooldown(std::uint32_t entry) const override {
        const auto it = cooldowns.find(entry);
        return it != cooldowns.end() ? it->second : ow::ui::SpellCooldown{};
    }
    std::map<std::uint8_t, std::uint32_t> proficiencies;
    std::uint32_t proficiency(std::uint8_t itemClass) const override {
        const auto it = proficiencies.find(itemClass);
        return it != proficiencies.end() ? it->second : 0;
    }
    const ow::net::ItemStats* cachedItem(std::uint32_t entry) const override { return item(entry); }
    std::array<std::uint32_t, 144> bar{};
    std::uint32_t action(std::size_t slot) const override { return slot < bar.size() ? bar[slot] : 0; }
    void setAction(std::size_t slot, std::uint32_t action) override { bar.at(slot) = action; }
    const ow::db::Database* db = nullptr;
    const ow::db::Database* database() const override { return db; }
    // The item text/bank answers (T-0368). The world keeps the state; the app owns the session's packets.
    std::vector<std::uint64_t> textQueries;
    [[nodiscard]] std::vector<ow::ui::EventArg> itemLocation(std::uint64_t guid) const override {
        return ow::ui::itemEventArgs(*this, guid);
    }
    void sendItemTextQuery(std::uint64_t guid) override { textQueries.push_back(guid); }
    [[nodiscard]] std::uint32_t itemEntryOf(std::uint64_t guid) const override {
        const auto* object = manager.find(guid);
        return object != nullptr ? object->u32(uf::OBJECT_FIELD_ENTRY) : 0;
    }
};

struct BagUi : UiFixture {
    BagWorld world;
    BagUi() {
        script->registerGameApi();
        script->environment().world = &world;
    }
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
};

} // namespace

TEST_CASE("bags: the client's container ids and slots") {
    const BagWorld w;
    CHECK(ow::ui::containerSize(w, 0) == 16);
    CHECK(ow::ui::containerSize(w, -1) == 28);
    CHECK(ow::ui::containerSize(w, -2) == 32);
    CHECK(ow::ui::containerSize(w, 1) == 6);
    CHECK(ow::ui::containerSize(w, 2) == 0); // no bag in slot 20
    CHECK(ow::ui::containerSize(w, 5) == 0); // the bank's bags: no bank open
    const auto potions = ow::ui::containerPlace(w, 0, 3).value_or(ow::ui::ItemPlace{});
    CHECK(potions == ow::ui::ItemPlace{.bag = 255, .slot = 26});
    CHECK(ow::ui::itemAt(w, potions)->guid() == kPotions);
    const auto pelt = ow::ui::containerPlace(w, 1, 2).value_or(ow::ui::ItemPlace{});
    CHECK(pelt == ow::ui::ItemPlace{.bag = 19, .slot = 2}); // the bag's inventory slot
    CHECK(ow::ui::itemAt(w, pelt)->guid() == kPelt);
    CHECK_FALSE(ow::ui::containerPlace(w, 1, 6).has_value()); // past the bag
}

TEST_CASE("bags: the Lua answers") {
    BagUi ui;
    CHECK(ui.eval("out = GetContainerNumSlots(0) .. ' ' .. GetContainerNumSlots(1)") == "16 6");
    CHECK(ui.eval("local t, c, l, q, r, o, link = GetContainerItemInfo(0, 4) "
                  "out = t .. '|' .. c .. tostring(l) .. q .. tostring(r) .. tostring(o)") ==
          "Interface\\Icons\\Icon218|5nil1nilnil");
    CHECK(ui.eval("out = select('#', GetContainerItemInfo(0, 1))") == "0");                // empty
    CHECK(ui.eval("local _, c, _, q = GetContainerItemInfo(1, 3) out = c .. q") == "2-1"); // the pelt is not cached
    CHECK(ui.eval("out = GetContainerItemLink(0, 4)") ==
          "|cffffffff|Hitem:118:0:0:0:0:0:0:0:20|h[Minor Healing Potion]|h|r");
    CHECK(ui.eval("local f, t = GetContainerNumFreeSlots(0) out = f .. t") == "150");
    CHECK(ui.eval("out = ContainerIDToInventoryID(1) .. ' ' .. ContainerIDToInventoryID(5)") == "20 68");
    CHECK(ui.eval("out = GetInventoryItemTexture('player', 16) .. GetInventoryItemID('player', 16)") ==
          "Interface\\Icons\\Icon12525");
    CHECK(ui.eval("out = tostring(GetInventoryItemTexture('player', 1)) .. tostring(GetInventoryItemTexture('target', "
                  "16))") == "nilnil");
    CHECK(ui.eval("out = GetMoney()") == "1234");
}

TEST_CASE("bags: picking up and putting down sends the client's move packets") {
    BagUi ui;
    // A potion from the backpack into the bag: CMSG_SWAP_ITEM, the bag being inventory slot 19.
    CHECK(ui.eval("PickupContainerItem(0, 4) out = tostring(CursorHasItem()) .. select(2, GetCursorInfo())") == "1118");
    CHECK(ui.eval("local _, _, locked = GetContainerItemInfo(0, 4) out = tostring(locked)") == "1");
    CHECK(ui.eval("PickupContainerItem(1, 1) out = tostring(CursorHasItem())") == "nil");
    CHECK(ui.world.sent.back() == "swap 19/0 <- 255/26");
    // Between two of the player's own slots: CMSG_SWAP_INV_ITEM.
    CHECK(ui.eval("PickupContainerItem(0, 4) PickupContainerItem(0, 1) out = ''") == "");
    CHECK(ui.world.sent.back() == "swapinv 23 26");
    // Back where it came from: nothing sent.
    const auto before = ui.world.sent.size();
    CHECK(ui.eval("PickupContainerItem(0, 4) PickupContainerItem(0, 4) out = ''") == "");
    CHECK(ui.world.sent.size() == before);
    // The sword off and on again; using a sword puts it on.
    CHECK(ui.eval("PickupInventoryItem(16) EquipCursorItem(16) out = ''") == "");
    CHECK(ui.world.sent.size() == before);
    CHECK(ui.eval("PickupContainerItem(0, 4) AutoEquipCursorItem() out = ''") == "");
    CHECK(ui.world.sent.back() == "equip 255/26");
    ui.world.place(27, kSword);
    CHECK(ui.eval("UseContainerItem(0, 5) out = ''") == "");
    CHECK(ui.world.sent.back() == "equip 255/27");
}

TEST_CASE("bags: using an item, and its cooldown") {
    BagUi ui;
    // A potion is not worn: it is used where it lies, and the cursor is emptied first.
    CHECK(ui.eval("PickupInventoryItem(16) UseContainerItem(0, 4) out = tostring(CursorHasItem())") == "nil");
    CHECK(ui.world.sent.back() == "use 0x4000000000000102 255/26");
    CHECK(ui.eval("UseInventoryItem(16) out = ''") == "");
    CHECK(ui.world.sent.back() == "use 0x4000000000000101 255/15");
    const auto before = ui.world.sent.size();
    CHECK(ui.eval("UseContainerItem(0, 9) UseInventoryItem(1) out = ''") == ""); // empty slots
    CHECK(ui.world.sent.size() == before);

    const std::string container = "out = strjoin(' ', GetContainerItemCooldown(0, 4))";
    CHECK(ui.eval(container) == "0 0 1"); // none running: start 0, duration 0, enabled
    ui.world.cooldowns[118] = {.start = 10.0, .duration = 60.0, .enabled = true};
    CHECK(ui.eval(container) == "10 60 1");
    CHECK(ui.eval("out = strjoin(' ', GetContainerItemCooldown(0, 9))") == "0 0 0"); // an empty slot
    CHECK(ui.eval("out = strjoin(' ', GetItemCooldown(118))") == "10 60 1");
    CHECK(ui.eval("out = strjoin(' ', GetItemCooldown('|Hitem:118:0:0|h[x]|h'))") == "10 60 1");
    // By name (0x00709DE0): the name table 0x00CA1168 holds the item objects' names (0x0070AA40); the potions are one.
    CHECK(ui.eval("out = strjoin(' ', GetItemCooldown('minor healing potion'))") == "10 60 1");
    CHECK(ui.eval("out = strjoin(' ', GetItemCooldown('Major Healing Potion'))") == "0 0 0");
    // The record gives the use spell charges: with none left the container answers three zeros (0x005D7D90),
    // unless the record's are negative (the item goes with its last charge and cannot be seen at 0).
    auto& spell = ui.world.cache[118].spells[0];
    spell = {.id = 439, .trigger = 0, .charges = 3};
    CHECK(ui.eval(container) == "0 0 0");
    ui.world.set(kPotions, uf::ITEM_FIELD_SPELL_CHARGES, 2);
    CHECK(ui.eval(container) == "10 60 1");
    ui.world.set(kPotions, uf::ITEM_FIELD_SPELL_CHARGES, 0);
    spell.charges = -1;
    CHECK(ui.eval(container) == "10 60 1");
    // A worn item: three zeros without a use spell (0x005E7E60), and with charges of either sign used up.
    const std::string worn = "out = strjoin(' ', GetInventoryItemCooldown('player', 16))";
    ui.world.cooldowns[25] = {.start = 5.0, .duration = 30.0, .enabled = true};
    CHECK(ui.eval(worn) == "0 0 0");
    ui.world.cache[25].spells[0] = {.id = 100, .trigger = 0, .charges = 0};
    CHECK(ui.eval(worn) == "5 30 1");
    ui.world.cache[25].spells[0].charges = -1;
    CHECK(ui.eval(worn) == "0 0 0");
}

TEST_CASE("bags: a spell waiting for an item takes the clicked one (0x005210D0)") {
    BagUi ui;
    CHECK(ui.eval("out = tostring(SpellIsTargeting()) .. ' ' .. tostring(SpellCanTargetItem())") == "nil nil");
    ui.world.waiting = true;
    ui.world.wantsItem = true;
    CHECK(ui.eval("out = tostring(SpellIsTargeting()) .. ' ' .. tostring(SpellCanTargetItem())") == "1 1");
    // UseContainerItem (0x005D8650) and PickupInventoryItem (0x005E85D0) give it the item instead of using or taking
    // it; the cursor stays empty.
    CHECK(ui.eval("UseContainerItem(0, 4) out = tostring(CursorHasItem())") == "nil");
    CHECK(ui.world.sent.back() == "target item 0x4000000000000102");
    CHECK(ui.eval("PickupInventoryItem(16) out = tostring(CursorHasItem())") == "nil");
    CHECK(ui.world.sent.back() == "target item 0x4000000000000101");
    // A spell that waits for something else is dropped (0x00809A60) and the item is used as usual.
    ui.world.wantsItem = false;
    CHECK(ui.eval("UseContainerItem(0, 4) out = ''") == "");
    REQUIRE(ui.world.sent.size() >= 2);
    CHECK(ui.world.sent[ui.world.sent.size() - 2] == "stop targeting");
    CHECK(ui.world.sent.back() == "use 0x4000000000000102 255/26");
    // PickupContainerItem drops any waiting spell, then takes the item (0x005D7FF0).
    ui.world.waiting = true;
    ui.world.wantsItem = true;
    CHECK(ui.eval("PickupContainerItem(0, 4) out = tostring(CursorHasItem())") == "1");
    CHECK(ui.world.sent.back() == "stop targeting");
}

TEST_CASE("bags: a bind-on-equip item asks before it is put on") {
    constexpr std::uint64_t kRing = 0x4000000000000105ull;
    BagUi ui;
    ui.world.set(kPlayer, uf::UNIT_FIELD_BYTES_0, 0x00000101); // a human warrior
    ui.world.item(kRing, 3000, 1);
    ui.world.place(27, kRing); // backpack slot 5
    ui.world.stats(3000, "Band", 2, 11);
    auto& ring = ui.world.cache[3000];
    ring.bonding = 2;
    ring.allowableClass = ring.allowableRace = 0xFFFFFFFF;
    ui.files["T.toc"] = "A.lua\n";
    ui.files["A.lua"] = "got = '' local f = CreateFrame('Frame') f:RegisterEvent('EQUIP_BIND_CONFIRM') "
                        "f:RegisterEvent('AUTOEQUIP_BIND_CONFIRM') "
                        "f:SetScript('OnEvent', function(self, event, index) got = got .. event .. index end)";
    ui.load("T.toc");
    const auto before = ui.world.sent.size();
    // A right click: asked with the pending entry's index, nothing sent, the item stays on the cursor.
    CHECK(ui.eval("UseContainerItem(0, 5) out = got .. tostring(CursorHasItem())") == "AUTOEQUIP_BIND_CONFIRM01");
    CHECK(ui.world.sent.size() == before);
    CHECK(ui.eval("EquipPendingItem(0) out = tostring(CursorHasItem())") == "nil");
    CHECK(ui.world.sent.back() == "equip 255/27");
    CHECK(ui.eval("EquipPendingItem(0) EquipPendingItem(7) CancelPendingEquip(7) out = ''") == ""); // freed, no entry
    CHECK(ui.world.sent.size() == before + 1);
    // Dragged onto a finger: asked, then moved without asking again; a cancelled one is forgotten.
    CHECK(ui.eval("got = '' ClearCursor() PickupContainerItem(0, 5) PickupInventoryItem(11) out = got") ==
          "EQUIP_BIND_CONFIRM0");
    CHECK(ui.world.sent.size() == before + 1);
    CHECK(ui.eval("CancelPendingEquip(0) EquipPendingItem(0) out = ''") == "");
    CHECK(ui.world.sent.size() == before + 1);
    CHECK(ui.eval("got = '' ClearCursor() PickupContainerItem(0, 5) PickupInventoryItem(11) EquipPendingItem(0) "
                  "out = got .. tostring(CursorHasItem())") == "EQUIP_BIND_CONFIRM0nil");
    CHECK(ui.world.sent.back() == "swapinv 10 27");
    // Not asked: an item already bound, and one the player may not wear (the server refuses that one).
    ui.world.set(kRing, uf::ITEM_FIELD_FLAGS, 1);
    CHECK(ui.eval("got = '' UseContainerItem(0, 5) out = got") == "");
    CHECK(ui.world.sent.back() == "equip 255/27");
    ui.world.set(kRing, uf::ITEM_FIELD_FLAGS, 0);
    ring.requiredLevel = 60;
    CHECK(ui.eval("got = '' UseContainerItem(0, 5) out = got") == "");
    CHECK(ui.world.sent.size() == before + 4);
}

TEST_CASE("bags: who may use an item (0x006DC3F0)") {
    BagWorld w;
    w.set(kPlayer, uf::UNIT_FIELD_BYTES_0, 0x00000801); // a human mage: race 1, class 8
    ow::net::ItemStats item;
    item.allowableClass = item.allowableRace = 0xFFFFFFFF;
    item.itemClass = 4;
    item.subClass = 3; // mail
    CHECK(ow::ui::itemUseError(w, item).empty());
    item.requiredLevel = 21; // the player is 20
    CHECK(ow::ui::itemUseError(w, item) == "ERR_CANT_USE_ITEM");
    item.requiredLevel = 20;
    item.allowableClass = 0x1; // warriors
    CHECK(ow::ui::itemUseError(w, item) == "ERR_CANT_USE_ITEM");
    item.allowableClass = 0x80; // mages
    item.allowableRace = 0x2;   // orcs
    CHECK(ow::ui::itemUseError(w, item) == "ERR_CANT_USE_ITEM");
    item.allowableRace = 0x1;
    CHECK(ow::ui::itemUseError(w, item).empty()); // no proficiency told for armour: not checked
    w.proficiencies[4] = 0x3;                     // none and cloth
    CHECK(ow::ui::itemUseError(w, item) == "ERR_PROFICIENCY_NEEDED");
    item.subClass = 1;
    CHECK(ow::ui::itemUseError(w, item).empty());
    item.requiredSkill = 197; // tailoring, which the player lacks
    CHECK(ow::ui::itemUseError(w, item) == "ERR_CANT_USE_ITEM");
    w.set(kPlayer, uf::PLAYER_SKILL_INFO_1_1, 197);
    w.set(kPlayer, static_cast<std::uint16_t>(uf::PLAYER_SKILL_INFO_1_1 + 1), 50 | (75u << 16));
    item.requiredSkillRank = 50;
    CHECK(ow::ui::itemUseError(w, item).empty());
    item.requiredSkillRank = 51;
    CHECK(ow::ui::itemUseError(w, item) == "ERR_CANT_USE_ITEM");
    item.flags = 0x00040000; // the flag that waives the skill
    CHECK(ow::ui::itemUseError(w, item).empty());
    item.requiredSpell = 3908; // not known (the test world knows none)
    CHECK(ow::ui::itemUseError(w, item) == "ERR_CANT_USE_ITEM");
}

TEST_CASE("bags: GetItemInfo answers from the cache only, by an item object's name too") {
    BagUi ui;
    auto& potion = ui.world.cache[118];
    potion.itemLevel = 5;
    potion.requiredLevel = 1;
    potion.stackable = 5;
    potion.sellPrice = 5;
    CHECK(ui.eval("out = strjoin('|', GetItemInfo(118))") ==
          "Minor Healing Potion||cffffffff|Hitem:118:0:0:0:0:0:0:0:20|h[Minor Healing Potion]|h|r|1|5|1|||5||"
          "Interface\\Icons\\Icon218|5");
    CHECK(ui.eval("out = select(9, GetItemInfo('item:25:0:0'))") == "INVTYPE_WEAPON");
    // The sword is an item object the player wears, so its name finds it (0x00709DE0 -> the name table 0x00CA1168);
    // a name no item object has finds nothing.
    CHECK(ui.eval("out = select('#', GetItemInfo(999)) .. select('#', GetItemInfo('Worn Shortsword'))") == "011");
    CHECK(ui.eval("out = select('#', GetItemInfo('Worn Longsword'))") == "0");
    CHECK(ui.eval("out = tostring(pcall(GetItemInfo))").starts_with("false"));
}

TEST_CASE("bags: the inventory events") {
    BagWorld w;
    ow::ui::InventoryWatch watch;
    // The first look takes things as they are, but each bag there signals BAG_UPDATE n once (the original at world
    // entry: Owdk's four bags 1..4, Owhunt's quiver 1; not the player's 0/-2/-4).
    const auto first = watch.poll(w);
    REQUIRE(first.size() == 1);
    CHECK(first[0].name == "BAG_UPDATE");
    CHECK(first[0].args == std::vector<ow::ui::EventArg>{1.0});
    CHECK(watch.poll(w).empty()); // nothing changed since
    w.place(26, 0);
    w.place(30, kPotions); // moved within the backpack
    auto events = watch.poll(w);
    REQUIRE(events.size() == 3);
    CHECK(events[0].name == "BAG_UPDATE");
    CHECK(events[0].args == std::vector<ow::ui::EventArg>{0.0});
    CHECK(events[2].args == std::vector<ow::ui::EventArg>{-4.0});
    w.set(kPelt, uf::ITEM_FIELD_STACK_COUNT, 3); // a stack in bag 1 grew
    events = watch.poll(w);
    REQUIRE(events.size() == 1);
    CHECK(events[0].args == std::vector<ow::ui::EventArg>{1.0});
    w.place(15, 0); // the sword taken off
    w.set(kPlayer, uf::PLAYER_FIELD_COINAGE, 2000);
    events = watch.poll(w);
    REQUIRE(events.size() == 2);
    CHECK(events[0].name == "PLAYER_EQUIPMENT_CHANGED");
    CHECK(events[0].args == std::vector<ow::ui::EventArg>{16.0});
    CHECK(events[1].name == "PLAYER_MONEY");
}

TEST_CASE("bags: an item is locked while in flight and unlocks on the answer (T-0368)") {
    BagUi ui;
    ui.files["T.toc"] = "A.lua\n";
    ui.files["A.lua"] =
        "seen = '' local f = CreateFrame('Frame') "
        "f:RegisterEvent('ITEM_LOCK_CHANGED') f:RegisterEvent('ITEM_LOCKED') f:RegisterEvent('ITEM_UNLOCKED') "
        "f:SetScript('OnEvent', function(_, e, a, b) seen = seen .. e .. ':' .. tostring(a) .. ',' .. "
        "tostring(b) .. ';' end)";
    ui.load("T.toc");
    CHECK(ui.eval("out = tostring(IsContainerItemLocked(0,4)) .. tostring(IsInventoryItemLocked(16))") == "nilnil");
    // PickupContainerItem sets the item's +0x394 bit and the events name the bag and 1-based slot.
    CHECK(ui.eval("PickupContainerItem(0,4) out = tostring(IsContainerItemLocked(0,4)) .. "
                  "tostring(CursorHasItem())") == "11");
    ui.script->update(0.0f);
    CHECK(ui.global("seen") == "ITEM_LOCK_CHANGED:0,4;ITEM_LOCKED:0,4;");
    CHECK(ui.eval("local t,c,l = GetContainerItemInfo(0,4) out = tostring(l)") == "1");
    // The server's answer names the guids it left alone; a worn item's event names its inventory slot.
    ui.world.lockItem(kSword);
    ui.eval("ClearCursor()");
    ui.world.unlockItem(kPotions);
    ui.world.unlockItem(kSword);
    ui.script->update(0.0f);
    CHECK(ui.eval("out = tostring(IsContainerItemLocked(0,4)) .. tostring(IsInventoryItemLocked(16))") == "nilnil");
    CHECK(ui.global("seen") == "ITEM_LOCK_CHANGED:0,4;ITEM_LOCKED:0,4;"
                               "ITEM_LOCK_CHANGED:16,nil;ITEM_LOCKED:16,nil;"
                               "ITEM_LOCK_CHANGED:0,4;ITEM_UNLOCKED:0,4;"
                               "ITEM_LOCK_CHANGED:16,nil;ITEM_UNLOCKED:16,nil;");
}

TEST_CASE("bags: a field change unlocks only the item that moved (T-0368)") {
    BagWorld w;
    w.lockItem(kPotions);
    w.lockItem(kSword);
    REQUIRE(w.lockedItems().size() == 2);
    w.place(26, 0);
    w.place(27, kPotions); // the potions move from slot 26 to 27; the sword stays where it is
    w.unlockMovedItems();
    CHECK_FALSE(w.itemLocked(kPotions));
    CHECK(w.itemLocked(kSword));
    CHECK(w.takeItemEvents().size() == 6); // two lock pairs, then the moved item's unlock pair
}

TEST_CASE("bags: a readable item opens the ItemTextFrame (T-0368)") {
    BagUi ui;
    ui.files["T.toc"] = "A.lua\n";
    ui.files["A.lua"] =
        "seen = '' local f = CreateFrame('Frame') "
        "f:RegisterEvent('ITEM_TEXT_BEGIN') f:RegisterEvent('ITEM_TEXT_READY') f:RegisterEvent('ITEM_TEXT_CLOSED') "
        "f:SetScript('OnEvent', function(_, e) seen = seen .. e .. ';' end)";
    ui.load("T.toc");
    ui.world.queryItemText(kPotions);
    REQUIRE(ui.world.textQueries == std::vector<std::uint64_t>{kPotions});
    ui.script->update(0.0f);
    CHECK(ui.global("seen") == "ITEM_TEXT_BEGIN;");
    CHECK(ui.eval("out = ItemTextGetItem() .. '|' .. tostring(ItemTextGetMaterial()) .. '|' .. "
                  "tostring(ItemTextGetCreator())") == "Minor Healing Potion|nil|nil");
    ui.world.receiveItemText(kPotions, "A page to read", false);
    ui.script->update(0.0f);
    CHECK(ui.global("seen") == "ITEM_TEXT_BEGIN;ITEM_TEXT_READY;");
    CHECK(ui.eval("out = ItemTextGetText() .. '|' .. ItemTextGetPage() .. '|' .. tostring(ItemTextHasNextPage())") ==
          "A page to read|1|nil");
    CHECK(ui.eval("ItemTextNextPage() ItemTextPrevPage() out = ItemTextGetPage()") == "1");
    CHECK(ui.eval("CloseItemText() out = ItemTextGetText()") == "");
    ui.script->update(0.0f);
    CHECK(ui.global("seen") == "ITEM_TEXT_BEGIN;ITEM_TEXT_READY;ITEM_TEXT_CLOSED;");
}

TEST_CASE("bags: the banker opens the bank bags and closing it clears them (T-0368)") {
    constexpr std::uint64_t kBankBag = 0x4000000000000106ull;
    BagUi ui;
    ui.files["T.toc"] = "A.lua\n";
    ui.files["A.lua"] = "seen = '' local f = CreateFrame('Frame') "
                        "f:RegisterEvent('BANKFRAME_OPENED') f:RegisterEvent('BANKFRAME_CLOSED') "
                        "f:SetScript('OnEvent', function(_, e) seen = seen .. e .. ';' end)";
    ui.load("T.toc");
    CHECK(ui.eval("out = GetContainerNumSlots(5)") == "0"); // Container_BagGuid 0x005D6F20 refuses it
    ui.world.setBanker(0xF130000000000123ull);
    ui.script->update(0.0f);
    CHECK(ui.global("seen") == "BANKFRAME_OPENED;");
    ui.world.add(kBankBag, ow::net::ObjectTypeId::Container);
    ui.world.set(kBankBag, uf::OBJECT_FIELD_ENTRY, 4496);
    ui.world.set(kBankBag, uf::ITEM_FIELD_STACK_COUNT, 1);
    ui.world.set(kBankBag, uf::CONTAINER_FIELD_NUM_SLOTS, 6);
    ui.world.place(67, kBankBag); // bank bag id 5 lives in inventory slot 67
    CHECK(ui.eval("out = GetContainerNumSlots(5)") == "6");
    CHECK(ui.eval("CloseBankFrame() out = GetContainerNumSlots(5)") == "0");
    ui.script->update(0.0f);
    CHECK(ui.global("seen") == "BANKFRAME_OPENED;BANKFRAME_CLOSED;");
}

// The client loads the add-ons that are not load-on-demand at start (0x005F84A0): of the shipped ones that is
// Blizzard_TokenUI, whose TokenFrame CharacterFrame shows and hides (checked live: loaded at login).
TEST_CASE("bags: FrameXML in the world has the start-up add-ons" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    auto created = ow::ui::Interface::create(
        fs, {.game = true, .screenWidth = 1228.8f, .screenHeight = 768.0f, .pixelHeight = 1200.0f});
    REQUIRE(created.has_value());
    ow::ui::Interface& ui = **created;
    ow::ui::LoadLog log;
    REQUIRE(ui.load("Interface\\FrameXML\\FrameXML.toc", log));
    CHECK(ui.registry().findFrame("TokenFrame") == nullptr);
    ui.enterWorld();
    CHECK(ui.registry().findFrame("TokenFrame") != nullptr);
}

// The item slots' queries (orig: 0x005A8470, 0x005A9360, 0x005A88B0): bar slot 1 holds the worn sword (entry 25),
// slot 2 the potions in the backpack (118), slot 3 an item nobody carries.
TEST_CASE("bags: IsStackableAction and IsConsumableAction read the item cache") {
    BagUi ui;
    ui.world.bar[0] = 0x80000000U | 25U;
    ui.world.bar[1] = 0x80000000U | 118U;
    ui.world.bar[2] = 0x80000000U | 4540U;
    ui.world.cache[118].stackable = 5;
    ui.world.cache[25].stackable = 1;
    CHECK(ui.eval("out = tostring(IsStackableAction(1)) .. tostring(IsStackableAction(2)) .. "
                  "tostring(IsStackableAction(3)) .. tostring(IsStackableAction(200))") == "nil1nilnil");
    // Consumable: negative charges (used up with the item), or ammunition and thrown (InventoryType 24, 25).
    ui.world.cache[118].spells[0] = {.id = 439, .trigger = 0, .charges = -1};
    CHECK(ui.eval("out = tostring(IsConsumableAction(1)) .. tostring(IsConsumableAction(2))") == "nil1");
    ui.world.cache[118].spells[0].charges = 0;
    ui.world.cache[25].inventoryType = 25;
    CHECK(ui.eval("out = tostring(IsConsumableAction(1)) .. tostring(IsConsumableAction(2))") == "1nil");
    // Without Item.dbc no item is one to wear: IsEquippedAction is nil.
    CHECK(ui.eval("out = tostring(IsEquippedAction(1))") == "nil");
    CHECK(ui.eval("out = select(2, pcall(IsStackableAction))") == "Usage: IsStackableAction(slot)");
}

TEST_CASE("bags: IsEquippedAction reads Item.dbc and the worn slots" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    BagUi ui;
    ui.world.db = &db;
    ui.world.bar[0] = 0x80000000U | 25U;  // Worn Shortsword, InventoryType 13, worn in slot 15
    ui.world.bar[1] = 0x80000000U | 118U; // Minor Healing Potion, InventoryType 0
    CHECK(ui.eval("out = tostring(IsEquippedAction(1)) .. tostring(IsEquippedAction(2))") == "1nil");
    ui.world.place(15, 0); // taken off
    CHECK(ui.eval("out = tostring(IsEquippedAction(1))") == "nil");
    // An item with charges counts only as a copy with charges left, or the worn one when no copy has any.
    ui.world.place(15, kSword);
    ui.world.cache[25].spells[0] = {.id = 100, .trigger = 0, .charges = 3};
    CHECK(ui.eval("out = tostring(IsEquippedAction(1))") == "1");
    ui.world.item(0x4000000000000099ULL, 25, 1);
    ui.world.set(0x4000000000000099ULL, uf::ITEM_FIELD_SPELL_CHARGES, 2);
    ui.world.place(24, 0x4000000000000099ULL); // a charged copy in the backpack
    CHECK(ui.eval("out = tostring(IsEquippedAction(1))") == "nil");
    ui.world.set(kSword, uf::ITEM_FIELD_SPELL_CHARGES, 1);
    CHECK(ui.eval("out = tostring(IsEquippedAction(1))") == "1");
    // The walk for a charged copy covers the keyring (0x00753A50 group 0x40), not the bank (group 8).
    ui.world.set(kSword, uf::ITEM_FIELD_SPELL_CHARGES, 0);
    ui.world.place(24, 0);
    ui.world.place(40, 0x4000000000000099ULL); // in the bank: not looked at, the worn one counts
    CHECK(ui.eval("out = tostring(IsEquippedAction(1))") == "1");
    ui.world.place(40, 0);
    ui.world.place(86, 0x4000000000000099ULL); // on the keyring
    CHECK(ui.eval("out = tostring(IsEquippedAction(1))") == "nil");
}

// PlaceAction with an item on the cursor (orig: 0x005AB120's item branch): an item with a use spell, or one to wear,
// becomes the slot's item action and goes back where it was; one with neither stays on the cursor.
TEST_CASE("bags: PlaceAction puts an item on the bar") {
    BagUi ui;
    CHECK(ui.eval("PickupContainerItem(0, 4) PlaceAction(5) out = tostring(CursorHasItem())") == "1"); // no use spell
    CHECK(ui.world.bar[4] == 0);
    ui.world.cache[118].spells[0] = {.id = 2330, .trigger = 0};
    CHECK(ui.eval("PlaceAction(5) out = tostring(CursorHasItem()) .. select('#', GetCursorInfo())") == "nil0");
    CHECK(ui.world.bar[4] == (0x80000000U | 118U));
    // The worn sword (InventoryType 13) through PickupAction, onto a slot holding a spell: the spell goes onto the
    // cursor.
    ui.world.bar[5] = 133;
    CHECK(ui.eval("PickupInventoryItem(16) PickupAction(6) out = tostring(CursorHasItem()) .. GetCursorInfo()") ==
          "nilspell");
    CHECK(ui.world.bar[5] == (0x80000000U | 25U));
}

// GetBackpackCurrencyInfo (orig: 0x005B0A90 over 0x005B0340): CurrencyTypes.dbc's rows in record order, those the
// player knows (PLAYER_FIELD_KNOWN_CURRENCIES) and currencyTokensBackpack1/2 show. OpenBackpack calls it through
// BackpackTokenFrame_Update; without it OpenAllBags stopped after the backpack (T-0472).
TEST_CASE("bags: GetBackpackCurrencyInfo lists the watched currencies" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    BagUi ui;
    ow::core::CVarRegistry cvars;
    ow::core::registerClientCVars(cvars, "enUS");
    ow::core::registerWorldCVars(cvars, "enUS");
    ui.script->environment().cvars = &cvars;
    ui.world.db = &db;
    const std::string all = "local t = {} for i = 1, 4 do local n, c, x, icon, id = GetBackpackCurrencyInfo(i) "
                            "t[i] = tostring(n) .. ',' .. tostring(c) .. ',' .. tostring(x) .. ',' .. tostring(icon) "
                            ".. ',' .. tostring(id) end out = table.concat(t, ' | ')";
    constexpr std::string_view kNone = "nil,nil,nil,nil,nil";
    CHECK(ui.eval(all) == std::format("{0} | {0} | {0} | {0}", kNone)); // nothing known, nothing watched

    // Known: bits 3 (Stone Keeper's Shard, 38644), 10 (Emblem of Heroism, 40752), 12 (Arena Points, 43307),
    // 13 (Honor Points, 43308). Watched: 10, 12, 13 and 14 (not known). Rows in the file: 103 (bit 12), 104 (13),
    // ..., 4 (bit 3), 101 (bit 10).
    ui.world.set(kPlayer, uf::PLAYER_FIELD_KNOWN_CURRENCIES, (1U << 2) | (1U << 9) | (1U << 11) | (1U << 12));
    cvars.find("currencyTokensBackpack1")->setRaw(std::to_string((1U << 9) | (1U << 11) | (1U << 12) | (1U << 13)));
    ui.world.set(kPlayer, uf::PLAYER_FIELD_ARENA_CURRENCY, 500);
    ui.world.set(kPlayer, uf::PLAYER_FIELD_HONOR_CURRENCY, 1234);
    ui.world.stats(43307, "Arena Points", 1, 0);
    ui.world.stats(43308, "Honor Points", 1, 0);
    ui.world.stats(40752, "Emblem of Heroism", 4, 0);
    constexpr std::uint64_t kEmblems = 0x4000000000000120ULL;
    ui.world.item(kEmblems, 40752, 3);
    ui.world.place(118, kEmblems); // the first currency token slot
    CHECK(ui.eval(all) == std::format("Arena Points,500,1,Interface\\Icons\\Icon43407,43307 | "
                                      "Honor Points,1234,2,Interface\\Icons\\Icon43408,43308 | "
                                      "Emblem of Heroism,3,0,Interface\\Icons\\Icon40852,40752 | {}",
                                      kNone));
    ui.world.cache.erase(43308); // not cached yet: five nils, the rest keep their places
    CHECK(ui.eval(all).starts_with(
        std::format("Arena Points,500,1,Interface\\Icons\\Icon43407,43307 | {} | Emblem", kNone)));
}

// The currency tab's list (T-0617; orig: 0x005B0030 builds it, 0x005B0680 answers GetCurrencyListInfo):
// CurrencyCategory.dbc's headers by name with the flag-1 "Unused" last, each over its known currencies by item name;
// the last holds the ones currencyTokensUnused1/2 mark. Rows used (CurrencyTypes id, item, category, bit): 81 43016
// cat 1 bit 9, 101 40752 cat 22 bit 10, 102 40753 cat 22 bit 11, 103 43307 cat 2 bit 12, 104 43308 cat 2 bit 13.
// Categories: 1 Miscellaneous, 2 Player vs. Player, 22 Dungeon and Raid, 3 Unused (flags 3).
TEST_CASE("bags: the currency list's headers, entries and setters" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    BagUi ui;
    ow::core::CVarRegistry cvars;
    ow::core::registerClientCVars(cvars, "enUS");
    ow::core::registerWorldCVars(cvars, "enUS");
    ui.script->environment().cvars = &cvars;
    ui.world.db = &db;
    auto& list = ui.script->environment().currencies;
    const auto sync = [&] { return list.sync(ui.world, &cvars); };
    const std::string all = "local t = {} for i = 1, GetCurrencyListSize() do "
                            "local n, h, e, u, w, c, x, icon, id = GetCurrencyListInfo(i) "
                            "t[i] = table.concat({tostring(n), tostring(h), tostring(e), tostring(u), tostring(w), "
                            "tostring(c), tostring(x), tostring(icon), tostring(id)}, ',') end "
                            "out = table.concat(t, ' | ')";

    CHECK(sync()); // entering the world builds it, nothing known: empty
    CHECK(ui.eval("out = GetCurrencyListSize()") == "0");
    CHECK_FALSE(sync()); // nothing changed

    ui.world.set(kPlayer, uf::PLAYER_FIELD_KNOWN_CURRENCIES,
                 (1U << 8) | (1U << 9) | (1U << 10) | (1U << 11) | (1U << 12));
    cvars.find("currencyTokensUnused1")->setRaw(std::to_string(1U << 10));  // Emblem of Valor
    cvars.find("currencyTokensBackpack1")->setRaw(std::to_string(1U << 9)); // Emblem of Heroism
    ui.world.set(kPlayer, uf::PLAYER_FIELD_ARENA_CURRENCY, 1500);
    ui.world.stats(43307, "Arena Points", 1, 0);
    ui.world.stats(43308, "Honor Points", 1, 0);
    ui.world.stats(40752, "Emblem of Heroism", 4, 0);
    ui.world.stats(40753, "Emblem of Valor", 4, 0);
    // A known currency changing rebuilds nothing on its own (no callback on PLAYER_FIELD_KNOWN_CURRENCIES); a
    // setter does. 43016 (Dalaran Cooking Award) is not cached: no name, no icon, last of its header.
    CHECK_FALSE(sync());
    CHECK(ui.eval("ExpandCurrencyList(1, 1) out = GetCurrencyListSize()") == "9");
    CHECK(ui.eval(all) == "Dungeon and Raid,true,true,false,false,0,0,nil,0 | "
                          "Emblem of Heroism,false,false,false,true,0,0,Interface\\Icons\\Icon40852,40752 | "
                          "Miscellaneous,true,true,false,false,0,0,nil,0 | "
                          "nil,false,false,false,false,0,0,nil,43016 | "
                          "Player vs. Player,true,true,false,false,0,0,nil,0 | "
                          "Arena Points,false,false,false,false,1500,1,Interface\\Icons\\Icon43407,43307 | "
                          "Honor Points,false,false,false,false,0,2,Interface\\Icons\\Icon43408,43308 | "
                          "Unused,true,true,true,false,0,0,nil,0 | "
                          "Emblem of Valor,false,false,true,false,0,0,Interface\\Icons\\Icon40853,40753");
    CHECK(ui.eval("out = select('#', GetCurrencyListInfo(10)) .. tostring(GetCurrencyListInfo(10))") == "9nil");

    // The cooking award's record arriving rebuilds it (0x005B0660's callback).
    ui.world.stats(43016, "Dalaran Cooking Award", 1, 0);
    CHECK(sync());
    CHECK(ui.eval("out = GetCurrencyListInfo(4)") == "Dalaran Cooking Award");

    // Collapsing a header drops its entries; the header stays, not expanded.
    CHECK(ui.eval("ExpandCurrencyList(1, 0) out = GetCurrencyListSize() .. ',' .. "
                  "tostring(select(3, GetCurrencyListInfo(1)))") == "8,false");
    CHECK(ui.eval("ExpandCurrencyList(1, 1) out = GetCurrencyListSize()") == "9");

    // SetCurrencyUnused / SetCurrencyBackpack flip the CurrencyTypes bit in the CVars and rebuild: Heroism moves
    // under Unused, before Valor by name. Dungeon and Raid keeps its header with no entries: 0x005AFE30 shows a
    // header for any known currency of its category, unused or not.
    CHECK(ui.eval("SetCurrencyUnused(2, 1) out = GetCurrencyListSize() .. ',' .. GetCurrencyListInfo(2)") ==
          "9,Miscellaneous");
    CHECK(cvars.find("currencyTokensUnused1")->getInt() == static_cast<int>((1U << 9) | (1U << 10)));
    CHECK(ui.eval("out = GetCurrencyListInfo(7) .. ',' .. GetCurrencyListInfo(8) .. ',' .. GetCurrencyListInfo(9)") ==
          "Unused,Emblem of Heroism,Emblem of Valor");
    CHECK(ui.eval("SetCurrencyBackpack(9, 1) out = tostring(select(5, GetCurrencyListInfo(9)))") == "true");
    CHECK(cvars.find("currencyTokensBackpack1")->getInt() == static_cast<int>((1U << 9) | (1U << 10)));
    CHECK(ui.eval("SetCurrencyBackpack(1, 0) out = 'header: nothing'") == "header: nothing");
    CHECK(cvars.find("currencyTokensBackpack1")->getInt() == static_cast<int>((1U << 9) | (1U << 10)));
    CHECK(ui.eval("SetCurrencyUnused(8, 0) out = GetCurrencyListInfo(2)") == "Emblem of Heroism");
    CHECK(ui.eval("ExpandCurrencyList(1)").starts_with("error: "));

    // A currency token moving into a token slot, and its stack changing, rebuild it.
    ui.world.stats(40752, "Emblem of Heroism", 4, 0);
    ui.world.cache[40752].itemClass = 10;
    constexpr std::uint64_t kEmblems = 0x4000000000000120ULL;
    ui.world.item(kEmblems, 40752, 3);
    ui.world.setGuid(kEmblems, uf::ITEM_FIELD_OWNER, kPlayer);
    CHECK_FALSE(sync()); // our item, but in no slot of ours and no stack change yet
    ui.world.place(118, kEmblems);
    CHECK(sync());
    CHECK(ui.eval("out = select(6, GetCurrencyListInfo(2))") == "3");
    ui.world.set(kEmblems, uf::ITEM_FIELD_STACK_COUNT, 5);
    CHECK(sync());
    CHECK_FALSE(sync());
}

// GetInventoryItemCount (orig: 0x005E9E40): an ordinary bag counts 0, so its bag button shows no number; a soul bag,
// quiver or ammo pouch (ItemSubClass display flag 0x4) the stacks it holds; an empty slot 1; the ammo slot (0) the
// carried count of PLAYER_AMMO_ID, 1 without ammo (T-0477).
TEST_CASE("bags: GetInventoryItemCount for bags, quivers and the ammo slot" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    BagUi ui;
    ui.world.db = &db;
    const std::string counts =
        "out = GetInventoryItemCount('player', 20) .. ' ' .. GetInventoryItemCount('player', 21) "
        ".. ' ' .. GetInventoryItemCount('player', 16) .. ' ' .. GetInventoryItemCount('player', "
        "27) .. ' ' .. GetInventoryItemCount('player', 0)";
    // Small Brown Pouch (4496: Item.dbc class 1, subclass 0 "Bag"), a 2-pelt stack inside; slot 21 empty; the sword;
    // the potions; no ammo.
    CHECK(ui.eval(counts) == "0 1 1 5 1");
    ui.world.set(kBag, uf::OBJECT_FIELD_ENTRY, 2101); // Light Quiver: class 11, subclass 2 "Quiver"
    CHECK(ui.eval(counts) == "2 1 1 5 1");
    ui.world.set(kPlayer, uf::PLAYER_AMMO_ID, 2512); // Rough Arrow, none carried (BagWorld::itemCount is 0)
    CHECK(ui.eval(counts) == "2 1 1 5 0");
}
