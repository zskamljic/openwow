/// @file ui_loot_test.cpp
/// The loot window LootFrame reads (T-0331): the client's packed rows with the money as row 1 (0x005896B0),
/// the Lua answers (0x00588190, 0x00588570, 0x0061E290) and the events with their row numbers. docs/re/ui.md "Loot".
#include "ui_fixture.hpp"

#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"

#include <doctest/doctest.h>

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
};

struct LootUi : UiFixture {
    LootWorld world;
    std::vector<std::string> events;
    LootUi() {
        script->registerGameApi();
        script->environment.world = &world;
        // Every event the frames could see, with arg1 (a frame needs the loader's factory: a TOC).
        files["T.toc"] = "A.lua\n";
        files["A.lua"] = R"(
seen = ""
local f = CreateFrame("Frame")
for _, e in ipairs({"LOOT_OPENED", "LOOT_SLOT_CLEARED", "LOOT_SLOT_CHANGED", "LOOT_CLOSED", "LOOT_BIND_CONFIRM"}) do
    f:RegisterEvent(e)
end
f:SetScript("OnEvent", function(self, event, a) seen = seen .. event .. "(" .. tostring(a) .. ") " end)
GOLD_AMOUNT = "%d Gold" SILVER_AMOUNT = "%d Silver" COPPER_AMOUNT = "%d Copper"
)";
        load("T.toc");
        CHECK(vm.errors().empty());
    }
    std::string sync() {
        for (const auto& e : script->environment.loot.sync(world)) {
            if (e.arg.empty()) {
                script->fireEvent(e.name);
            } else {
                script->fireEvent(e.name, std::span(&e.arg, 1));
            }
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
