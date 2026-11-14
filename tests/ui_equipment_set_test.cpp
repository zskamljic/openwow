/// @file ui_equipment_set_test.cpp
/// The equipment manager's Lua functions (T-0434; the client's table 0x00ACFB78, EquipmentManager.cpp) and the
/// action slots of type 0x20. docs/re/equipment-sets.md.
#include "ui_fixture.hpp"

#include "ow/core/cvar.hpp"
#include "ow/net/equipment_set.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/interface.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <map>
#include <string>
#include <vector>

using ow::test::UiFixture;

namespace {

constexpr std::uint64_t kPlayer = 0x11;
constexpr std::uint64_t kHelm = 0x4000000000000101ULL;
constexpr std::uint64_t kSword = 0x4000000000000102ULL;
constexpr std::uint64_t kShield = 0x4000000000000103ULL; // in the backpack's third slot
constexpr std::uint64_t kGone = 0x4000000000000199ULL;   // no object
using Items = std::array<std::uint64_t, ow::net::kEquipmentSetSlots>;

struct SetWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::array<std::uint32_t, 144> bar{};
    std::vector<ow::net::EquipmentSetRecord> sets;
    bool received = true, pending = false;
    std::vector<std::string> done;
    std::vector<ow::ui::ChatLineView> posted;
    std::array<ow::net::EquipmentSetUseSlot, 19> used{};
    std::map<std::uint32_t, std::string> displayIcons{{7, "INV_Helmet_01"}};
    std::map<std::uint32_t, ow::net::ItemStats> cache;

    SetWorld() {
        create(kPlayer, ow::net::ObjectTypeId::Player);
        give(0, kHelm, 1000, 7);
        give(15, kSword, 1001, 8);
        give(25, kShield, 1002, 9);
        ow::net::EquipmentSetRecord tank;
        tank.guid = 0x30;
        tank.index = 4;
        tank.name = "Tank";
        tank.icon = "INV_Shield_06";
        tank.items[0] = kHelm;
        tank.items[1] = ow::net::kIgnoredSlot;
        tank.items[15] = kSword;
        tank.items[16] = kShield;
        tank.items[17] = kGone;
        sets.push_back(tank);
    }
    void create(std::uint64_t guid, ow::net::ObjectTypeId type) {
        ow::net::UpdateBlock block;
        block.type = ow::net::UpdateType::CreateObject2;
        block.guid = guid;
        block.objectType = type;
        manager.apply(block);
    }
    void give(std::uint8_t slot, std::uint64_t guid, std::uint32_t entry, std::uint32_t display) {
        create(guid, ow::net::ObjectTypeId::Item);
        manager.find(guid)->setField(ow::net::uf::OBJECT_FIELD_ENTRY, entry);
        const auto field = static_cast<std::uint16_t>(ow::net::uf::PLAYER_FIELD_INV_SLOT_HEAD + (2 * slot));
        manager.find(kPlayer)->setField(field, static_cast<std::uint32_t>(guid));
        manager.find(kPlayer)->setField(static_cast<std::uint16_t>(field + 1), static_cast<std::uint32_t>(guid >> 32));
        ow::net::ItemStats st;
        st.entry = entry;
        st.found = true;
        st.displayId = display;
        cache[entry] = st;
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
    const ow::net::ItemStats* cachedItem(std::uint32_t entry) const override { return item(entry); }
    std::string itemIcon(std::uint32_t displayId) const override {
        const auto it = displayIcons.find(displayId);
        return it != displayIcons.end() ? it->second : std::string();
    }
    void postChatLine(const ow::ui::ChatLineView& line) override { posted.push_back(line); }
    std::uint32_t action(std::size_t slot) const override { return slot < bar.size() ? bar[slot] : 0; }
    void setAction(std::size_t slot, std::uint32_t value) override { bar.at(slot) = value; }
    void useAction(std::size_t slot) override { done.push_back("use " + std::to_string(slot)); }

    std::span<const ow::net::EquipmentSetRecord> equipmentSets() const override { return sets; }
    bool equipmentSetsReceived() const override { return received; }
    bool equipmentSetUsePending() const override { return pending; }
    ow::ui::EquipmentSetSave saveEquipmentSet(std::string_view name, std::string_view icon,
                                              const Items& items) override {
        done.push_back("save " + std::string(name) + " " + std::string(icon));
        auto it = std::ranges::find(sets, name, &ow::net::EquipmentSetRecord::name);
        if (it == sets.end()) {
            if (sets.size() >= 10) {
                return ow::ui::EquipmentSetSave::Refused;
            }
            it = sets.insert(sets.end(), ow::net::EquipmentSetRecord{});
            it->name = name;
            it->index = 0;
        }
        it->icon = icon;
        it->items = items;
        return ow::ui::EquipmentSetSave::Sent;
    }
    bool deleteEquipmentSet(std::string_view name) override {
        done.push_back("delete " + std::string(name));
        return std::erase_if(sets, [&](const auto& s) { return s.name == name; }) != 0;
    }
    void useEquipmentSet(std::uint32_t index, const std::array<ow::net::EquipmentSetUseSlot, 19>& slots) override {
        done.push_back("use set " + std::to_string(index));
        used = slots;
    }
};

struct SetUi : UiFixture {
    SetWorld world;
    ow::core::CVarRegistry cvars;
    std::vector<std::string> events;
    SetUi() : UiFixture(ow::ui::kGameFrameTypes) {
        ow::core::registerClientCVars(cvars, "enUS");
        ow::core::registerWorldCVars(cvars, "enUS");
        script->environment().cvars = &cvars;
        script->registerGameApi();
        script->environment().world = &world;
        files["Empty.toc"] = "";
        (void)load("Empty.toc"); // a loader, which CreateFrame needs
        eval("local f = CreateFrame('Frame') "
             "for _, e in ipairs({'EQUIPMENT_SETS_CHANGED', 'EQUIPMENT_SWAP_PENDING', 'WEAR_EQUIPMENT_SET', "
             "'CURSOR_UPDATE', 'ACTIONBAR_SLOT_CHANGED'}) do f:RegisterEvent(e) end "
             "seen = {} f:SetScript('OnEvent', function(_, e, a) seen[#seen + 1] = e .. (a and ('=' .. tostring(a)) "
             "or '') end)");
    }
    std::string eval(const std::string& code) {
        if (!vm.run("out = nil " + code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
    std::string seen() { return eval("out = table.concat(seen, ' ') seen = {}"); }
};

} // namespace

TEST_CASE("equipment sets: the list") {
    SetUi ui;
    CHECK(ui.eval("out = GetNumEquipmentSets()") == "1");
    CHECK(ui.eval("local n, i, id = GetEquipmentSetInfo(1) out = n .. ' ' .. i .. ' ' .. id") ==
          "Tank Interface\\Icons\\INV_Shield_06 4");
    CHECK(ui.eval("out = select('#', GetEquipmentSetInfo(2))") == "0");
    CHECK(ui.eval("GetEquipmentSetInfo(11)").starts_with("error: "));
    CHECK(ui.eval("local i, id = GetEquipmentSetInfoByName('Tank') out = i .. ' ' .. id") == "INV_Shield_06 4");
    CHECK(ui.eval("out = select('#', GetEquipmentSetInfoByName('tank'))") == "0"); // the case counts
    // 0 empty, 1 ignored, the entry, -1 for an item with no object.
    CHECK(ui.eval("local t = GetEquipmentSetItemIDs('Tank') out = t[1] .. ' ' .. t[2] .. ' ' .. t[3] .. ' ' .. t[16] "
                  ".. ' ' .. t[18] .. ' ' .. #t") == "1000 1 0 1001 -1 19");
    // Worn: PLAYER | slot + 1; the backpack's third slot: PLAYER | BAGS | bag 0 << 8 | 3; not found -1.
    CHECK(ui.eval("local t = GetEquipmentSetLocations('Tank') out = t[1] .. ' ' .. t[2] .. ' ' .. t[3] .. ' ' .. "
                  "t[16] .. ' ' .. t[17] .. ' ' .. t[18]") ==
          std::format("{} 1 0 {} {} -1", 0x100001, 0x100010, 0x300003));
    CHECK(ui.eval("local mine = {} local t = GetEquipmentSetItemIDs('Tank', mine) out = tostring(t == mine)") ==
          "true");
}

TEST_CASE("equipment sets: CanUseEquipmentSets and UseEquipmentSet (0x005ADA20)") {
    SetUi ui;
    CHECK(ui.eval("out = CanUseEquipmentSets()") == "0"); // the CVar is off by default
    CHECK(ui.eval("out = tostring(UseEquipmentSet('Tank'))") == "nil");
    REQUIRE(ui.world.posted.size() == 1);
    CHECK(ui.world.posted[0].notice == "EQUIPMENT_MANAGER_IS_DISABLED");
    ui.world.posted.clear();

    ui.cvars.find("equipmentManager")->setRaw("1");
    CHECK(ui.eval("out = CanUseEquipmentSets()") == "1");
    CHECK(ui.eval("out = tostring(UseEquipmentSet('Tank'))") == "true");
    CHECK(ui.seen() == "EQUIPMENT_SWAP_PENDING");
    REQUIRE(ui.world.done.size() == 1);
    CHECK(ui.world.done[0] == "use set 4");
    const auto& u = ui.world.used;
    CHECK((u[0].item == kHelm && u[0].bag == 255 && u[0].slot == 0));
    CHECK(u[1].item == ow::net::kIgnoredSlot);
    CHECK((u[2].item == 0 && u[2].bag == 0 && u[2].slot == 0)); // the set leaves it empty
    CHECK((u[16].item == kShield && u[16].bag == 255 && u[16].slot == 25));
    CHECK(u[17].item == ow::net::kIgnoredSlot); // no object: sent as ignored, with the error once
    REQUIRE(ui.world.posted.size() == 1);
    CHECK(ui.world.posted[0].notice == "EQUIPMENT_MANAGER_MISSING_ITEM");
    CHECK(ui.world.posted[0].noticeArg == "Tank");

    // A use pending: refused without a word.
    ui.world.pending = true;
    ui.world.posted.clear();
    CHECK(ui.eval("out = tostring(UseEquipmentSet('Tank'))") == "nil");
    CHECK(ui.eval("out = CanUseEquipmentSets()") == "0");
    CHECK(ui.world.posted.empty());

    // In combat only the weapons go; a different item elsewhere is the combat-swap error.
    ui.world.pending = false;
    ui.world.posted.clear();
    ui.world.manager.find(kPlayer)->setField(ow::net::uf::UNIT_FIELD_FLAGS, 0x80000U);
    ui.world.sets[0].items[3] = kHelm;
    CHECK(ui.eval("out = tostring(UseEquipmentSet('Tank'))") == "true");
    CHECK(ui.world.used[0].item == ow::net::kIgnoredSlot);
    CHECK(ui.world.used[15].item == kSword);
    REQUIRE(ui.world.posted.size() == 2);
    CHECK(ui.world.posted[0].notice == "EQUIPMENT_MANAGER_COMBAT_SWAP");
}

TEST_CASE("equipment sets: SaveEquipmentSet, the ignored slots and DeleteEquipmentSet") {
    SetUi ui;
    ui.world.received = false;
    ui.eval("SaveEquipmentSet('PvP', -1)");
    CHECK(ui.world.done.empty()); // no list yet: nothing
    ui.world.received = true;

    ui.eval("EquipmentManagerIgnoreSlotForSave(16)");
    CHECK(ui.eval("out = tostring(EquipmentManagerIsSlotIgnoredForSave(16))") == "true");
    CHECK(ui.eval("SaveEquipmentSet('PvP', -1)") == "<nil>");
    REQUIRE(ui.world.done.size() == 1);
    CHECK(ui.world.done[0] == "save PvP INV_Helmet_01"); // the icon of the item worn in slot 1
    CHECK(ui.world.sets[1].items[0] == kHelm);
    CHECK(ui.world.sets[1].items[15] == ow::net::kIgnoredSlot);
    CHECK(ui.world.sets[1].items[1] == 0);
    CHECK(ui.seen() == "EQUIPMENT_SETS_CHANGED");
    ui.eval("EquipmentManagerClearIgnoredSlotsForSave()");
    CHECK(ui.eval("out = tostring(EquipmentManagerIsSlotIgnoredForSave(16))") == "false");

    // A positive icon index is the macro icon list's, not built yet: the question mark.
    ui.eval("SaveEquipmentSet('Fish', 3)");
    CHECK(ui.world.done.back() == "save Fish INV_Misc_QuestionMark");
    CHECK(ui.eval("SaveEquipmentSet('a\\\\nb', 1)").ends_with("Invalid string for setName")); // a backslash-n
    ui.eval("SaveEquipmentSet('a|nb', 1)"); // the '|'s go first (0x007E17F0), so this is "anb"
    CHECK(ui.world.done.back() == "save anb INV_Misc_QuestionMark");
    CHECK(ui.eval("SaveEquipmentSet(string.rep('x', 32), 1)").ends_with("Invalid string for setName"));
    ui.seen();

    ui.world.bar[5] = 0x20000004;
    ui.eval("DeleteEquipmentSet('Tank')");
    CHECK(ui.world.done.back() == "delete Tank");
    CHECK(ui.seen() == "EQUIPMENT_SETS_CHANGED");
}

TEST_CASE("equipment sets: action slots and the cursor") {
    SetUi ui;
    ui.world.bar[5] = 0x20000004;
    CHECK(ui.eval("local k, n = GetActionInfo(6) out = k .. ' ' .. n") == "equipmentset Tank");
    CHECK(ui.eval("out = GetActionText(6)") == "Tank");
    CHECK(ui.eval("out = GetActionTexture(6)") == "Interface\\Icons\\INV_Shield_06");
    ui.eval("UseAction(6)");
    CHECK(ui.seen() == "WEAR_EQUIPMENT_SET=Tank");
    CHECK(ui.world.done.empty());

    // A slot whose set is gone: no info, an empty texture.
    ui.world.bar[6] = 0x20000007;
    CHECK(ui.eval("out = select('#', GetActionInfo(7))") == "0");
    CHECK(ui.eval("out = '[' .. GetActionTexture(7) .. ']'") == "[]");

    // Picked up: the cursor holds the set; put down on the slot that has it, the cursor just clears.
    ui.eval("PickupEquipmentSetByName('Tank')");
    CHECK(ui.eval("local k, n = GetCursorInfo() out = k .. ' ' .. n") == "equipmentset Tank");
    ui.eval("PlaceAction(6)");
    CHECK(ui.eval("out = select('#', GetCursorInfo())") == "0");
    CHECK(ui.world.bar[5] == 0x20000004);
    // Put on an empty slot; picking up the gone set's slot leaves the cursor empty.
    ui.eval("PickupEquipmentSet(1) PlaceAction(9)");
    CHECK(ui.world.bar[8] == 0x20000004);
    ui.eval("ClearCursor() PickupAction(7)");
    CHECK(ui.world.bar[6] == 0);
    CHECK(ui.eval("out = select('#', GetCursorInfo())") == "0");
}
