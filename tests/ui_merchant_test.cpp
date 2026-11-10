/// @file ui_merchant_test.cpp
/// The vendor window MerchantFrame reads and the trainer Blizzard_TrainerUI reads (T-0336): the packets' handlers
/// (0x006D9960 .. 0x006D12C0), the buyback list (0x00584BB0), the trainer's groups, filters and order (0x00596450,
/// 0x00594BA0), its state refresh (0x00596B00), the Lua answers and the events. docs/re/merchant.md.
#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/db/database.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <format>
#include <map>
#include <set>
#include <string>
#include <vector>

using ow::test::UiFixture;
namespace uf = ow::net::uf;
namespace net = ow::net;

namespace {

constexpr std::uint64_t kPlayer = 0x11;
constexpr std::uint64_t kVendor = 0xF130000337000325ull;
constexpr std::uint64_t kOther = 0xF130000337000326ull;
constexpr std::uint64_t kBagItem = 0x4000000000000100ull;
constexpr std::uint64_t kSoldA = 0x4000000000000200ull;
constexpr std::uint64_t kSoldB = 0x4000000000000201ull;

struct MerchantWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::vector<net::MerchantPacket> merchantInbox;
    std::vector<net::TrainerPacket> trainerInbox;
    std::map<std::uint32_t, net::ItemStats> items;
    std::vector<std::string> sent;
    std::vector<std::string> errors;
    std::set<std::uint32_t> known;
    std::map<std::uint32_t, std::uint32_t> skillLines;
    ow::ui::SpellBook book;
    const ow::db::Database* db = nullptr;
    std::uint64_t npcGuid = 0;
    std::uint64_t asked = 0;
    std::uint32_t asks = 0;
    bool holds = true;

    void create(std::uint64_t guid, net::ObjectTypeId type) {
        net::UpdateBlock block;
        block.type = net::UpdateType::CreateObject2;
        block.guid = guid;
        block.objectType = type;
        manager.apply(block);
    }
    MerchantWorld() {
        create(kPlayer, net::ObjectTypeId::Player);
        create(kVendor, net::ObjectTypeId::Unit);
        create(kOther, net::ObjectTypeId::Unit);
        for (const auto guid : {kBagItem, kSoldA, kSoldB}) {
            create(guid, net::ObjectTypeId::Item);
            manager.find(guid)->setField(uf::OBJECT_FIELD_ENTRY, 2500);
            manager.find(guid)->setField(uf::ITEM_FIELD_STACK_COUNT, 1);
        }
        auto* self = manager.find(kPlayer);
        self->setField(uf::UNIT_FIELD_LEVEL, 10);
        self->setField(uf::PLAYER_FIELD_COINAGE, 500);
        // The backpack's first slot (inventory slot 23) holds kBagItem.
        self->setField(static_cast<std::uint16_t>(uf::PLAYER_FIELD_INV_SLOT_HEAD + (2 * 23)), 0x100);
        self->setField(static_cast<std::uint16_t>(uf::PLAYER_FIELD_INV_SLOT_HEAD + (2 * 23) + 1), 0x40000000);
        manager.find(kVendor)->setField(uf::UNIT_NPC_FLAGS, 0x1081); // gossip, vendor, repairs
        items[2500] = net::ItemStats{};
        items[2500].name = "Tough Jerky";
        items[2500].displayId = 7;
        items[2500].stackable = 20;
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
    const net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }
    const net::ItemStats* item(std::uint32_t entry) const override {
        const auto it = items.find(entry);
        return it != items.end() ? &it->second : nullptr;
    }
    std::string itemIcon(std::uint32_t displayId) const override { return std::format("Icon{}", displayId); }
    std::uint64_t npcUnit() const override { return npcGuid; }
    void setNpcUnit(std::uint64_t guid) override { npcGuid = guid; }
    bool npcInteractionHolds(std::uint64_t npc) const override { return holds && manager.find(npc) != nullptr; }
    void postChatLine(const ow::ui::ChatLineView& line) override { errors.push_back(line.notice); }
    const ow::db::Database* database() const override { return db; }

    std::vector<net::MerchantPacket> takeMerchant() override { return std::exchange(merchantInbox, {}); }
    void buyItem(std::uint64_t vendor, std::uint32_t item, std::uint32_t slot, std::uint32_t count) override {
        sent.push_back(std::format("buy {:#x} {} {} {}", vendor, item, slot, count));
    }
    void sellItem(std::uint64_t vendor, std::uint64_t item, std::uint32_t count) override {
        sent.push_back(std::format("sell {:#x} {:#x} {}", vendor, item, count));
    }
    void buybackItem(std::uint64_t vendor, std::uint32_t slot) override {
        sent.push_back(std::format("buyback {:#x} {}", vendor, slot));
    }
    void repairItem(std::uint64_t vendor, std::uint64_t item, bool guildBank) override {
        sent.push_back(std::format("repair {:#x} {:#x} {}", vendor, item, guildBank));
    }
    std::vector<net::TrainerPacket> takeTrainer() override { return std::exchange(trainerInbox, {}); }
    void trainerList(std::uint64_t trainer) override {
        asked = trainer;
        ++asks;
        sent.push_back(std::format("trainer list {:#x}", trainer));
    }
    std::uint64_t trainerAsked() const override { return asked; }
    std::uint32_t trainerAsks() const override { return asks; }
    void trainerBuySpell(std::uint64_t trainer, std::uint32_t spell) override {
        sent.push_back(std::format("learn {:#x} {}", trainer, spell));
    }
    bool knowsSpell(std::uint32_t spell, bool /*orHigherRank*/) const override { return known.contains(spell); }
    std::uint32_t spellSkillLine(std::uint32_t spell) const override {
        const auto it = skillLines.find(spell);
        return it != skillLines.end() ? it->second : 0;
    }
    const ow::ui::SpellBook* spellBook() const override { return &book; }
};

struct MerchantUi : UiFixture {
    MerchantWorld world;
    std::uint32_t typeFilter = 3;
    MerchantUi() {
        script->registerGameApi();
        script->environment.world = &world;
        files["T.toc"] = "A.lua\n";
        files["A.lua"] = R"(
seen = ""
local f = CreateFrame("Frame")
for _, e in ipairs({"MERCHANT_SHOW", "MERCHANT_UPDATE", "MERCHANT_CLOSED", "GOSSIP_CLOSED", "TRAINER_SHOW",
                    "TRAINER_UPDATE", "TRAINER_CLOSED"}) do
    f:RegisterEvent(e)
end
f:SetScript("OnEvent", function(self, event) seen = seen .. event .. " " end)
)";
        load("T.toc");
        CHECK(vm.errors().empty());
    }
    std::string sync() {
        auto& env = script->environment;
        const auto who = [] {
            return ow::ui::QuestTextSubject{.name = "Owcastbar", .className = "Mage", .raceName = "Human", .sex = 0};
        };
        for (const auto& e : env.merchant.sync(world, env.gossip)) {
            script->fireEvent(e.name, std::span<const ow::ui::EventArg>(e.args));
        }
        for (const auto& e : env.trainer.sync(world, env.gossip, who, typeFilter)) {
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

net::ListInventory goods() {
    net::ListInventory list{.vendor = kVendor, .items = {}, .error = 0xFF};
    list.items.push_back({
        .slot = 1,
        .item = 2500,
        .displayId = 7,
        .stock = net::kUnlimitedStock,
        .price = 25,
        .durability = 0,
        .buyCount = 1,
        .extendedCost = 0,
    });
    list.items.push_back({
        .slot = 2,
        .item = 159,
        .displayId = 9,
        .stock = 3,
        .price = 5,
        .durability = 0,
        .buyCount = 5,
        .extendedCost = 0,
    });
    return list;
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("merchant: a list opens the window; the rows as MerchantFrame reads them") {
    MerchantUi ui;
    ui.world.merchantInbox.emplace_back(goods());
    // The first sync builds the buyback list (nothing fires for it) and opens the window.
    CHECK(ui.sync() == "MERCHANT_SHOW ");
    CHECK(ui.world.npcGuid == kVendor);
    CHECK(ui.eval("out = GetMerchantNumItems()") == "2");
    CHECK(ui.eval("local n, t, p, q, a, u, e = GetMerchantItemInfo(1) out = strjoin(',', n, t, p, q, a, tostring(u), "
                  "tostring(e))") == "Tough Jerky,Interface\\Icons\\Icon7,25,1,-1,1,nil");
    // An item the cache has not answered: no name, and MERCHANT_UPDATE once it comes.
    CHECK(ui.eval("local n, t, p, q, a = GetMerchantItemInfo(2) out = tostring(n) .. ',' .. q .. ',' .. a") ==
          "nil,5,3");
    CHECK(ui.sync().empty());
    ui.world.items[159].name = "Refreshing Spring Water";
    CHECK(ui.sync() == "MERCHANT_UPDATE ");
    CHECK(ui.eval("local n, t, p, q, a, u = GetMerchantItemInfo(3) out = strjoin(',', tostring(n), tostring(t), p, q, "
                  "a, u)") == "nil,nil,0,1,0,1");
    CHECK(ui.eval("out = GetMerchantItemMaxStack(1) .. GetMerchantItemMaxStack(2)") == "201");
    CHECK(ui.eval("out = GetMerchantItemLink(1)") == "|cff9d9d9d|Hitem:2500:0:0:0:0:0:0:0:10|h[Tough Jerky]|h|r");
}

TEST_CASE("merchant: buying, the stock it leaves and the errors") {
    MerchantUi ui;
    ui.world.merchantInbox.emplace_back(goods());
    CHECK(ui.sync() == "MERCHANT_SHOW ");
    CHECK(ui.eval("BuyMerchantItem(2, 3) BuyMerchantItem(1, 400) BuyMerchantItem(9) out = ''").empty());
    REQUIRE(ui.world.sent.size() == 2);
    CHECK(ui.world.sent[0] == "buy 0xf130000337000325 159 2 3");
    CHECK(ui.world.sent[1] == "buy 0xf130000337000325 2500 1 255"); // at most 255 purchases
    ui.world.merchantInbox.emplace_back(net::BuyItem{.vendor = kVendor, .slot = 2, .stock = 1, .count = 3});
    CHECK(ui.sync() == "MERCHANT_UPDATE ");
    CHECK(ui.eval("local n, t, p, q, a = GetMerchantItemInfo(2) out = a") == "1");
    // Sold out: the client looks the packet's value up as a slot; the row's stock goes to 0.
    ui.world.merchantInbox.emplace_back(net::BuyFailed{.vendor = kVendor, .item = 2, .error = 1});
    CHECK(ui.sync() == "MERCHANT_UPDATE ");
    CHECK(ui.eval("local n, t, p, q, a = GetMerchantItemInfo(2) out = a") == "0");
    ui.world.merchantInbox.emplace_back(net::BuyFailed{.vendor = kVendor, .item = 0, .error = 2});
    ui.world.merchantInbox.emplace_back(net::BuyFailed{.vendor = kVendor, .item = 0, .error = 6});
    ui.world.merchantInbox.emplace_back(net::SellItem{.vendor = kVendor, .item = kBagItem, .error = 2});
    CHECK(ui.sync().empty());
    CHECK(ui.world.errors ==
          std::vector<std::string>{"ERR_VENDOR_SOLD_OUT", "ERR_NOT_ENOUGH_MONEY", "ERR_VENDOR_NOT_INTERESTED"});
}

TEST_CASE("merchant: selling from the bags, closing, and the gossip it replaces") {
    MerchantUi ui;
    ui.world.merchantInbox.emplace_back(goods());
    CHECK(ui.sync() == "MERCHANT_SHOW ");
    CHECK(ui.eval("UseContainerItem(0, 1) out = ''").empty());
    REQUIRE(ui.world.sent.size() == 1);
    CHECK(ui.world.sent[0] == "sell 0xf130000337000325 0x4000000000000100 0");
    CHECK(ui.eval("CloseMerchant() out = GetMerchantNumItems()") == "0");
    CHECK(ui.world.npcGuid == 0);
    CHECK(ui.eval("CloseMerchant() out = ''").empty()); // nothing open: nothing more fires
    CHECK(ui.sync() == "MERCHANT_CLOSED ");
    // Out of reach (0x0051FDE0): the window closes.
    ui.world.merchantInbox.emplace_back(goods());
    CHECK(ui.sync() == "MERCHANT_SHOW ");
    ui.world.holds = false;
    CHECK(ui.sync() == "MERCHANT_CLOSED ");
    CHECK(ui.world.npcGuid == 0);
}

TEST_CASE("merchant: the buyback list is by the time sold, and changes fire MERCHANT_UPDATE") {
    MerchantUi ui;
    auto* self = ui.world.manager.find(kPlayer);
    const auto sellAt = [&](int i, std::uint64_t item, std::uint32_t price, std::uint32_t time) {
        const auto guid = static_cast<std::uint16_t>(uf::PLAYER_FIELD_VENDORBUYBACK_SLOT_1 + (2 * i));
        self->setField(guid, static_cast<std::uint32_t>(item));
        self->setField(static_cast<std::uint16_t>(guid + 1), static_cast<std::uint32_t>(item >> 32));
        self->setField(static_cast<std::uint16_t>(uf::PLAYER_FIELD_BUYBACK_PRICE_1 + i), price);
        self->setField(static_cast<std::uint16_t>(uf::PLAYER_FIELD_BUYBACK_TIMESTAMP_1 + i), time);
    };
    sellAt(0, kSoldA, 6, 2000);
    sellAt(1, kSoldB, 7, 1000);
    ui.world.merchantInbox.emplace_back(goods());
    CHECK(ui.sync() == "MERCHANT_SHOW ");
    CHECK(ui.eval("out = GetNumBuybackItems()") == "2");
    // The older sale first: slot 75 (time 1000), then 74.
    CHECK(ui.eval("local n, t, p, q = GetBuybackItemInfo(1) out = strjoin(',', n, t, p, q)") ==
          "Tough Jerky,Interface\\Icons\\Icon7,7,1");
    CHECK(ui.eval("BuybackItem(1) BuybackItem(5) out = ''").empty());
    REQUIRE(ui.world.sent.size() == 1);
    CHECK(ui.world.sent[0] == "buyback 0xf130000337000325 75");
    sellAt(1, 0, 0, 0); // bought back
    CHECK(ui.sync() == "MERCHANT_UPDATE ");
    CHECK(ui.eval("out = GetNumBuybackItems()") == "1");
    CHECK(ui.eval("local n, t, p = GetBuybackItemInfo(1) out = p") == "6");
}

TEST_CASE("merchant: the repair cursor and repairing everything") {
    MerchantUi ui;
    ui.world.merchantInbox.emplace_back(goods());
    CHECK(ui.sync() == "MERCHANT_SHOW ");
    CHECK(ui.eval("out = tostring(CanMerchantRepair()) .. tostring(InRepairMode())") == "1nil");
    CHECK(ui.eval("ShowRepairCursor() out = tostring(InRepairMode())") == "1");
    // Nothing to repair costs nothing (no durability lost): CMSG_REPAIR_ITEM for everything.
    CHECK(ui.eval("local cost, needed = GetRepairAllCost() out = cost .. tostring(needed)") == "0nil");
    CHECK(ui.eval("RepairAllItems() out = ''").empty());
    REQUIRE(ui.world.sent.size() == 1);
    CHECK(ui.world.sent[0] == "repair 0xf130000337000325 0x0 false");
    CHECK(ui.eval("HideRepairCursor() out = tostring(InRepairMode())") == "nil");
    ui.world.manager.find(kVendor)->setField(uf::UNIT_NPC_FLAGS, 0x81);
    CHECK(ui.eval("ShowRepairCursor() out = tostring(InRepairMode()) .. tostring(CanMerchantRepair())") == "nilnil");
}

namespace {

net::TrainerService service(std::uint32_t spell, std::uint8_t state, std::uint32_t skillValue = 0) {
    return {
        .spell = spell,
        .state = state,
        .cost = 10 * spell,
        .profDialog = 0,
        .profButton = 0,
        .level = 1,
        .skill = 0,
        .skillValue = skillValue,
        .abilities = {},
    };
}

} // namespace

TEST_CASE("trainer: a profession trainer's list, its filter, its order and buying") {
    MerchantUi ui;
    CHECK(ui.eval("OpenTrainer() out = ''").empty()); // asks the player itself
    CHECK(ui.world.sent.back() == "trainer list 0x11");
    ui.world.trainerList(kVendor);
    // Without Spell.dbc every service is a learned recipe (group 2): the header first, the services in the list's
    // order (0x005949A0 compares nothing more without their spell records), the hidden ones last.
    net::TrainerList list{.trainer = kVendor, .type = 2, .services = {}, .greeting = "Greetings, $N."};
    list.services = {service(3, 0, 50), service(1, 1, 10), service(2, 2, 0), service(4, 0, 20)};
    ui.world.trainerInbox.emplace_back(list);
    CHECK(ui.sync() == "TRAINER_SHOW ");
    CHECK(ui.world.npcGuid == kVendor);
    CHECK(ui.eval("out = GetTrainerGreetingText()") == "Greetings, Owcastbar.");
    CHECK(ui.eval("out = tostring(IsTradeskillTrainer())") == "1");
    // Available and unavailable shown: the header and three services; the used one is hidden.
    CHECK(ui.eval("out = GetNumTrainerServices()") == "4");
    CHECK(ui.eval("local n, s, t, e = GetTrainerServiceInfo(1) out = strjoin(',', n, s, t, tostring(e))") ==
          "TRADESKILL_SERVICE_LEARN,,header,1");
    CHECK(ui.eval("out = select(3, GetTrainerServiceInfo(2)) .. select(3, GetTrainerServiceInfo(3)) .. "
                  "select(3, GetTrainerServiceInfo(4)) .. select(3, GetTrainerServiceInfo(5))") ==
          "availableunavailableavailableused");
    CHECK(ui.eval("out = GetTrainerServiceCost(3)") == "10");
    // The selection: the first visible available service.
    CHECK(ui.eval("out = GetTrainerSelectionIndex()") == "2");
    CHECK(ui.eval("SetTrainerServiceTypeFilter('used', 1) out = GetNumTrainerServices()") == "5");
    CHECK(ui.global("seen") == "TRAINER_UPDATE ");
    CHECK(ui.eval("SetTrainerServiceTypeFilter('available', 1, 1) out = GetNumTrainerServices()") == "3");
    CHECK(ui.eval("local ok = pcall(SetTrainerServiceTypeFilter, 'nope', 1) out = tostring(ok)") == "false");
    // Collapsed: only the header.
    CHECK(ui.eval("CollapseTrainerSkillLine(1) out = GetNumTrainerServices() .. tostring(select(4, "
                  "GetTrainerServiceInfo(1)))") == "1nil");
    // (No serviceTypeFilter cvar here: the functions read the default, 3.)
    CHECK(ui.eval("ExpandTrainerSkillLine(0) out = GetNumTrainerServices()") == "4");
    CHECK(ui.eval("BuyTrainerService(2) BuyTrainerService(9) out = ''").empty());
    CHECK(ui.world.sent.back() == "learn 0xf130000337000325 3");
    ui.world.sent.clear();
    CHECK(ui.eval("BuyTrainerService(0) out = ''").empty()); // every visible available service
    CHECK(ui.world.sent == std::vector<std::string>{"learn 0xf130000337000325 3", "learn 0xf130000337000325 4"});
    CHECK(ui.eval("CloseTrainer() out = GetNumTrainerServices()") == "0");
    CHECK(ui.global("seen").ends_with("TRAINER_CLOSED "));
    CHECK(ui.world.npcGuid == 0);
}

TEST_CASE("trainer: a list nobody asked for is not taken; asking again closes the open one") {
    MerchantUi ui;
    net::TrainerList list{.trainer = kOther, .type = 2, .services = {service(1, 0)}, .greeting = {}};
    ui.world.trainerInbox.emplace_back(list);
    CHECK(ui.sync().empty());
    ui.world.trainerList(kOther);
    ui.world.trainerInbox.emplace_back(list);
    CHECK(ui.sync() == "TRAINER_SHOW ");
    ui.world.trainerList(kVendor);
    CHECK(ui.sync() == "TRAINER_CLOSED ");
    CHECK(ui.world.npcGuid == 0);
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers it at start-up
TEST_CASE("trainer: a class trainer groups by skill line and refreshes the states" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    MerchantUi ui;
    ui.world.db = &db;
    // Arcane Missiles (Arcane 237), Fireball rank 2 (Fire 8), Frostbolt rank 2 (Frost 6), Frost Armor rank 2.
    ui.world.skillLines = {{5143, 237}, {143, 8}, {205, 6}, {7300, 6}};
    ui.world.trainerList(kVendor);
    net::TrainerList list{.trainer = kVendor, .type = 0, .services = {}, .greeting = {}};
    list.services = {service(205, 0), service(5143, 0), service(143, 0), service(7300, 0)};
    list.services[0].level = 8;
    list.services[3].level = 10;
    list.services[1].abilities = {133, 0, 0};
    ui.world.trainerInbox.emplace_back(list);
    CHECK(ui.sync() == "TRAINER_SHOW ");
    // Groups by name: Arcane, Fire, Frost; in a group by level, then name.
    CHECK(ui.eval("out = strjoin(',', GetTrainerSkillLines())") == "Arcane,Fire,Frost");
    std::string rows;
    for (int i = 1; i <= 7; ++i) {
        rows += ui.eval(std::format("local n, s, t = GetTrainerServiceInfo({}) out = n .. '/' .. t", i)) + ";";
    }
    CHECK(rows == "Arcane/header;Arcane Missiles/available;Fire/header;Fireball/available;Frost/header;"
                  "Frostbolt/available;Frost Armor/available;");
    CHECK(ui.eval("out = GetTrainerServiceSkillLine(2)") == "Arcane");
    CHECK(ui.eval("local n, has = GetTrainerServiceAbilityReq(2, 1) out = n .. tostring(has)") ==
          "Fireball (Rank 1)nil");
    // Learning Frostbolt (the spellbook changes): it is used now, Arcane Missiles is unavailable (no Fireball 1).
    ui.world.known.insert(205);
    ui.world.book.spells.push_back(205);
    CHECK(ui.sync() == "TRAINER_UPDATE ");
    CHECK(ui.eval("out = select(3, GetTrainerServiceInfo(2))") == "unavailable");
    CHECK(ui.eval("out = GetNumTrainerServices()") == "6"); // Frostbolt is used: hidden
}
// NOLINTEND(readability-function-cognitive-complexity)
