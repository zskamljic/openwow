/// @file ui_loot_test.cpp
/// The loot window LootFrame reads (T-0331): the client's packed rows with the money as row 1 (0x005896B0),
/// the Lua answers (0x00588190, 0x00588570, 0x0061E290) and the events with their row numbers. docs/re/ui.md "Loot".
#include "ui_fixture.hpp"

#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"

#include <doctest/doctest.h>

#include <format>
#include <map>
#include <string>
#include <vector>

using ow::test::UiFixture;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kPlayer = 0x11;
constexpr std::uint64_t kCorpse = 0xF130000299000022ull;

ow::net::LootItem makeItem(std::uint8_t slot, std::uint32_t id, std::uint32_t count, std::uint8_t type = 0) {
    ow::net::LootItem item;
    item.slot = slot;
    item.itemId = id;
    item.count = count;
    item.displayId = id + 1000;
    item.slotType = type;
    return item;
}

// A dead wolf with 125 copper, a pelt in table slot 2 and a fang in slot 5; the server's side of the window.
struct LootWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::optional<Loot> window;
    std::map<std::uint32_t, ow::net::ItemStats> cache;
    std::vector<std::string> sent;
    bool autoLootFlag = false;

    LootWorld() {
        for (const auto& [guid, type] :
             {std::pair{kPlayer, ow::net::ObjectTypeId::Player}, std::pair{kCorpse, ow::net::ObjectTypeId::Unit}}) {
            ow::net::UpdateBlock create;
            create.type = ow::net::UpdateType::CreateObject2;
            create.guid = guid;
            create.objectType = type;
            manager.apply(create);
        }
        manager.find(kPlayer)->setField(uf::UNIT_FIELD_LEVEL, 12);
        Loot loot{.guid = kCorpse, .type = 1, .money = 125};
        loot.slots[2] = makeItem(2, 4865, 1);
        loot.slots[5] = makeItem(5, 3300, 2);
        window = loot;
    }
    void removeSlot(std::size_t slot) { // SMSG_LOOT_REMOVED
        if (window.has_value()) {
            window->slots[slot].reset();
        }
    }
    void cacheItem(std::uint32_t id, std::string name, std::uint32_t quality) {
        ow::net::ItemStats stats;
        stats.entry = id;
        stats.name = std::move(name);
        stats.quality = quality;
        cache[id] = stats;
    }

    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kPlayer; }
    std::uint64_t target() const override { return 0; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& /*unit*/) const override { return {}; }
    int reaction(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override { return 3; }
    bool canAttack(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override {
        return false;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }
    std::optional<Loot> loot() const override { return window; }
    bool autoLoot() const override { return autoLootFlag; }
    const ow::net::ItemStats* item(std::uint32_t entry) const override {
        const auto it = cache.find(entry);
        return it != cache.end() ? &it->second : nullptr;
    }
    std::string itemIcon(std::uint32_t displayId) const override { return "Icon" + std::to_string(displayId); }
    std::string_view itemRandomSuffix(std::uint32_t propertyId, std::uint32_t suffixId) const override {
        if (propertyId == 7) {
            return "of the Bear";
        }
        if (suffixId == 9) {
            return "of the Fox";
        }
        return {};
    }
    bool lootMoney() override {
        sent.emplace_back("money");
        if (window.has_value()) {
            window->money = 0;
        }
        return true;
    }
    bool lootItem(std::uint8_t slot) override {
        sent.push_back("item " + std::to_string(slot));
        return true;
    }
    void closeLoot() override {
        sent.emplace_back("release");
        window.reset();
    }
    // Group loot (T-0338): one roll, id 7, of item 4865 (need and greed allowed); two master loot candidates.
    std::optional<LootRollView> lootRoll(std::int32_t id) const override {
        if (id == 8) {
            return LootRollView{.itemId = 4865, .randomPropertyId = 7, .count = 1, .voteMask = 0x07, .msLeft = -1000};
        }
        if (id != 7) {
            return std::nullopt;
        }
        return LootRollView{.itemId = 4865, .count = 1, .voteMask = 0x07, .msLeft = -1000};
    }
    RollAnswer rollOnLoot(std::int32_t id, std::int32_t type, bool confirmed) override {
        sent.push_back(std::format("roll {} {} {}", id, type, confirmed));
        return confirmed || type == 0 ? RollAnswer::Sent : RollAnswer::ConfirmBind;
    }
    std::uint64_t masterLootCandidate(std::size_t index) const override { return index < 2 ? 0x100 + index : 0; }
    std::string_view masterLootCandidateName(std::size_t index) override {
        return index == 0 ? "Owtwo" : std::string_view{}; // the second's name not cached yet
    }
    bool giveMasterLoot(std::uint8_t slot, std::uint64_t target) override {
        sent.push_back(std::format("give {} {:#x}", slot, target));
        return true;
    }
};

struct LootUi : UiFixture {
    LootWorld world;
    std::vector<std::string> events;
    LootUi() {
        script->registerGameApi();
        script->environment().world = &world;
        // Every event the frames could see, with arg1 (a frame needs the loader's factory: a TOC).
        files["T.toc"] = "A.lua\n";
        files["A.lua"] = R"(
seen = ""
local f = CreateFrame("Frame")
for _, e in ipairs({"LOOT_OPENED", "LOOT_SLOT_CLEARED", "LOOT_SLOT_CHANGED", "LOOT_CLOSED", "LOOT_BIND_CONFIRM",
                    "UI_ERROR_MESSAGE"}) do
    f:RegisterEvent(e)
end
f:SetScript("OnEvent", function(self, event, a) seen = seen .. event .. "(" .. tostring(a) .. ") " end)
GOLD_AMOUNT = "%d Gold" SILVER_AMOUNT = "%d Silver" COPPER_AMOUNT = "%d Copper"
ITEM_SUFFIX_TEMPLATE = "%s %s"
ERR_LOOT_ROLL_PENDING = "That item is still being rolled for."
ERR_LOOT_CANT_LOOT_THAT = "You don't meet the requirements to loot that item"
ERR_LOOT_NO_UI = "You can't loot right now."
)";
        load("T.toc");
        CHECK(vm.errors().empty());
    }
    std::string sync() {
        for (const auto& e : script->environment().loot.sync(world)) {
            script->fireEvent(e.name, std::span<const ow::ui::EventArg>(e.args));
        }
        std::string seen = global("seen");
        CHECK(vm.run("seen = ''", "reset"));
        return seen;
    }
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
};

} // namespace

TEST_CASE("loot window: opens once the items are cached, rows packed after the money") {
    LootUi ui;
    ui.world.cacheItem(4865, "Ruined Pelt", 0);
    CHECK(ui.sync().empty()); // the fang is not in the item cache yet
    ui.world.cacheItem(3300, "Rabbit's Foot", 1);
    CHECK(ui.sync() == "LOOT_OPENED(0) ");
    CHECK(ui.eval("out = GetNumLootItems()") == "3");
    CHECK(ui.eval("local t, n, c, q, l = GetLootSlotInfo(1) out = t .. '|' .. n .. '|' .. c .. q .. tostring(l)") ==
          "Interface\\Icons\\INV_Misc_Coin_03|1 Silver\n25 Copper|00nil");
    CHECK(ui.eval("local t, n, c, q = GetLootSlotInfo(3) out = t .. '|' .. n .. '|' .. c .. q") ==
          "Interface\\Icons\\Icon4300|Rabbit's Foot|21");
    CHECK(ui.eval("out = tostring(LootSlotIsCoin(1)) .. tostring(LootSlotIsItem(1)) .. tostring(LootSlotIsItem(2))") ==
          "1nil1");
    CHECK(ui.eval("out = GetLootSlotLink(3)") == "|cffffffff|Hitem:3300:0:0:0:0:0:0:0:12|h[Rabbit's Foot]|h|r");
    CHECK(ui.eval("out = tostring(GetLootSlotLink(1))") == "nil");
}

// The money row's name (0x007E7D80 with "\n"): gold, silver and copper, zero parts left out (T-0606).
TEST_CASE("loot window: the money row's text") {
    for (const auto& [money, text] : {std::pair<std::uint32_t, const char*>{50000, "5 Gold"},
                                      std::pair<std::uint32_t, const char*>{10203, "1 Gold\n2 Silver\n3 Copper"},
                                      std::pair<std::uint32_t, const char*>{7, "7 Copper"}}) {
        CAPTURE(money);
        LootUi ui;
        ui.world.window->money = money;
        ui.world.cacheItem(4865, "Ruined Pelt", 0);
        ui.world.cacheItem(3300, "Rabbit's Foot", 1);
        CHECK(ui.sync() == "LOOT_OPENED(0) ");
        CHECK(ui.eval("local _, n = GetLootSlotInfo(1) out = n") == text);
    }
}

TEST_CASE("loot window: taking the money keeps its row; removed items clear their row; empty closes") {
    LootUi ui;
    ui.world.cacheItem(4865, "Ruined Pelt", 0);
    ui.world.cacheItem(3300, "Rabbit's Foot", 1);
    CHECK(ui.sync() == "LOOT_OPENED(0) ");
    CHECK(ui.eval("LootSlot(1) out = seen seen = ''") == "LOOT_SLOT_CLEARED(1) ");
    CHECK(ui.sync().find("LOOT_SLOT_CLEARED") == std::string::npos); // the session's money 0 is no second clear
    CHECK(ui.eval("out = GetNumLootItems() .. tostring(LootSlotIsCoin(1)) .. tostring(GetLootSlotInfo(1))") ==
          "3nilnil");
    CHECK(ui.eval("LootSlot(3) out = ''") == "");
    CHECK(ui.world.sent == std::vector<std::string>{"money", "item 5"}); // the fang's table slot
    REQUIRE(ui.world.window.has_value());
    ui.world.removeSlot(5); // SMSG_LOOT_REMOVED
    CHECK(ui.sync() == "LOOT_SLOT_CLEARED(3) ");
    ui.world.removeSlot(2);
    CHECK(ui.sync() == "LOOT_SLOT_CLEARED(2) LOOT_CLOSED(nil) ");
    CHECK(ui.world.sent.back() == "release");
    CHECK(ui.eval("out = GetNumLootItems()") == "0");
}

TEST_CASE("loot window: auto-loot takes everything; a bind-on-pickup item asks first") {
    LootUi ui;
    ui.world.autoLootFlag = true;
    ui.world.cacheItem(4865, "Ruined Pelt", 0);
    ui.world.cacheItem(3300, "Bound Fang", 3);
    ui.world.cache[3300].bonding = 1;
    CHECK(ui.sync() == "LOOT_BIND_CONFIRM(3) LOOT_OPENED(1) ");
    CHECK(ui.world.sent == std::vector<std::string>{"money", "item 2"});
    CHECK(ui.eval("ConfirmLootSlot(3) out = ''") == "");
    CHECK(ui.world.sent.back() == "item 5");
    CHECK(ui.eval("CloseLoot() out = seen") == "LOOT_CLOSED(nil) ");
    CHECK(ui.world.sent.back() == "release");
}

TEST_CASE("group loot: the roll and master looter functions (0x005889D0..0x00589600)") {
    LootUi ui;
    ui.world.cacheItem(4865, "Worn Sword", 2);
    ui.world.cache[4865].bonding = 1;
    ui.world.cache[4865].displayId = 8;
    ui.world.cache[4865].requiredDisenchantSkill = 0xFFFFFFFF;          // -1: cannot be disenchanted
    CHECK(ui.eval("out = select('#', GetLootRollItemInfo(9))") == "0"); // unknown roll: nothing
    CHECK(ui.eval("local t = {GetLootRollItemInfo(7)} out = '' for i = 1, 12 do out = out .. (i > 1 and ',' or '') "
                  ".. tostring(t[i]) end") == "Interface\\Icons\\Icon8,Worn Sword,1,2,1,1,1,nil,0,0,3,-1");
    CHECK(ui.eval("out = GetLootRollItemLink(7)") == "|cff1eff00|Hitem:4865:0:0:0:0:0:0:0:12|h[Worn Sword]|h|r");
    CHECK(ui.eval("out = GetLootRollTimeLeft(7) .. ' ' .. GetLootRollTimeLeft(1)") == "4294966296 0");

    // A bind-on-pickup need asks first (CONFIRM_LOOT_ROLL id, type); ConfirmLootRoll sends it.
    CHECK(ui.eval(R"(
out = ""
local f = CreateFrame("Frame")
f:RegisterEvent("CONFIRM_LOOT_ROLL")
f:SetScript("OnEvent", function(_, e, id, t) out = out .. e .. " " .. id .. " " .. t end)
RollOnLoot(7, 1)
ConfirmLootRoll(7, 1))") == "CONFIRM_LOOT_ROLL 7 1");
    CHECK(ui.eval("out = select(2, pcall(RollOnLoot, 7))") == "Usage: RollOnLoot(id, rollType)");

    CHECK(ui.eval("out = tostring(GetMasterLootCandidate(1)) .. ',' .. tostring(GetMasterLootCandidate(2))") ==
          "Owtwo,nil");
    // GiveMasterLoot(slot, index): the window's row (1 is the money) by its server slot, to the candidate.
    ui.sync();
    CHECK(ui.eval("GiveMasterLoot(2, 2) GiveMasterLoot(1, 1) GiveMasterLoot(3, 3) out = ''") == "");
    CHECK(ui.world.sent == std::vector<std::string>{"roll 7 1 false", "roll 7 1 true", "give 2 0x101"});
}

TEST_CASE("loot window: refused rows and CloseLoot's error are UI_ERROR_MESSAGE (T-0503)") {
    LootUi ui;
    ui.world.cacheItem(4865, "Ruined Pelt", 0);
    ui.world.cacheItem(3300, "Rabbit's Foot", 1);
    CHECK(ui.sync() == "LOOT_OPENED(0) ");

    // A roll row (slot type 1) and a locked one (3) show GameError 0x1BB / 0x252 and send nothing.
    ui.world.window->slots[2] = makeItem(2, 4865, 2, 1); // the count change refills the row as a roll
    ui.sync();
    CHECK(ui.eval("LootSlot(2) out = seen seen = ''") == "UI_ERROR_MESSAGE(That item is still being rolled for.) ");
    CHECK(ui.world.sent.empty());
    ui.world.window->slots[2] = makeItem(2, 4865, 3, 3); // locked
    ui.sync();
    CHECK(ui.eval("LootSlot(2) out = seen seen = ''") ==
          "UI_ERROR_MESSAGE(You don't meet the requirements to loot that item) ");
    CHECK(ui.world.sent.empty());

    // CloseLoot(1) shows ERR_LOOT_NO_UI (0x90) while the window is open; an unflagged CloseLoot does not.
    CHECK(ui.eval("CloseLoot(1) out = seen seen = ''") ==
          "UI_ERROR_MESSAGE(You can't loot right now.) LOOT_CLOSED(nil) ");
    CHECK(ui.world.sent.back() == "release");
    CHECK(ui.eval("CloseLoot() out = seen seen = ''") == "");
}

TEST_CASE("loot window: names and links carry the random property's suffix (T-0503)") {
    LootUi ui;
    ui.world.cacheItem(4865, "Ruined Pelt", 0);
    ui.world.cacheItem(3300, "Rabbit's Foot", 1);
    ui.world.window->slots[2]->randomPropertyId = 7; // ItemRandomProperties: "of the Bear"
    ui.world.window->slots[5]->randomSuffix = 9;     // ItemRandomSuffix: "of the Fox"
    CHECK(ui.sync() == "LOOT_OPENED(0) ");

    CHECK(ui.eval("out = select(2, GetLootSlotInfo(2))") == "Ruined Pelt of the Bear");
    CHECK(ui.eval("out = GetLootSlotLink(2)") ==
          "|cff9d9d9d|Hitem:4865:0:0:0:0:0:7:0:12|h[Ruined Pelt of the Bear]|h|r");
    CHECK(ui.eval("out = select(2, GetLootSlotInfo(3))") == "Rabbit's Foot of the Fox");
    CHECK(ui.eval("out = GetLootSlotLink(3)") ==
          "|cffffffff|Hitem:3300:0:0:0:0:0:0:9:12|h[Rabbit's Foot of the Fox]|h|r");

    // The roll item's name and link use the same helper (0x00706D70).
    CHECK(ui.eval("out = select(2, GetLootRollItemInfo(8))") == "Ruined Pelt of the Bear");
    CHECK(ui.eval("out = GetLootRollItemLink(8)") ==
          "|cff9d9d9d|Hitem:4865:0:0:0:0:0:7:0:12|h[Ruined Pelt of the Bear]|h|r");
}
