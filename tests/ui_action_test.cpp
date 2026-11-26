/// @file ui_action_test.cpp
/// The action bar, spellbook and casting functions and events (T-0328): what ActionButton.lua, SpellBookFrame.lua and
/// CastingBarFrame.lua ask (the client's tables 0x00ACF9E0 and 0x00ACCCE0), the UNIT_SPELLCAST_* order of 0x007FECC0,
/// and the action keys through Bindings.xml. docs/re/action-bar.md "The Lua API".
#include "ui_fixture.hpp"

#include "test_env.hpp"

#include "ow/net/spell.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/actions.hpp"
#include "ow/ui/bindings.hpp"
#include "ow/ui/frame_draw.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/interface.hpp"
#include "ow/ui/load_log.hpp"
#include "ow/vfs/filesystem.hpp"

#include <cmath>
#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <format>
#include <map>
#include <set>
#include <string>
#include <vector>

using ow::test::UiFixture;
using ow::ui::EventArg;

namespace {

constexpr std::uint64_t kPlayer = 0x11;
constexpr std::uint32_t kFireball1 = 133;
constexpr std::uint32_t kFireball2 = 143;
constexpr std::uint32_t kAttack = 6603;
constexpr std::uint32_t kArmor = 168; // Frost Armor: General would not have it, but the test only needs a second name
constexpr std::uint32_t kPassive = 9999;
constexpr std::uint32_t kBear = 5487;
constexpr std::uint32_t kCat = 768;
constexpr std::uint32_t kDevotion = 465;

struct ActionWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::array<std::uint32_t, 144> bar{};
    std::array<std::uint32_t, 10> petActions{}; // SMSG_PET_SPELLS' ten action words
    std::map<std::uint32_t, ow::ui::SpellView> spells;
    ow::ui::SpellBook book;
    std::map<std::size_t, ow::ui::ActionState> states;
    std::optional<ow::ui::UnitCastView> casting, channelling;
    std::vector<ow::ui::CastEvent> events;
    std::vector<std::string> done;
    std::vector<ow::ui::ChatLineView> posted;
    std::map<std::uint32_t, ow::ui::SpellNumbers> numbers;
    std::map<std::uint32_t, ow::net::ItemStats> cache;
    std::map<std::uint32_t, std::string> displayIcons;
    std::map<std::pair<std::uint32_t, std::uint64_t>, bool> reach; // (spell, unit): in range
    std::uint32_t shooting = 0;                                    // the auto-repeat spell
    std::map<std::uint32_t, ow::ui::MacroView> macros;
    std::array<std::vector<std::uint32_t>, 2> companionLists;
    std::vector<std::uint32_t> on;                  // spellOn's answer
    std::map<std::uint32_t, std::string> creatures; // creatureName's
    std::span<const std::uint32_t> companions(ow::ui::CompanionType type) const override {
        return type == ow::ui::CompanionType::Unknown ? std::span<const std::uint32_t>()
                                                      : companionLists.at(static_cast<std::size_t>(type));
    }
    bool spellOn(std::uint32_t spellId) const override { return std::ranges::contains(on, spellId); }
    void turnSpellOff(std::uint32_t spellId, int slot, bool tainted) override {
        done.push_back(std::format("off {} slot {} taint {}", spellId, slot, tainted ? 1 : 0));
    }
    void cancelShapeshiftForm(bool tainted) override {
        done.push_back(std::format("cancel form taint {}", tainted ? 1 : 0));
    }
    std::string_view creatureName(std::uint32_t entry) const override {
        const auto it = creatures.find(entry);
        return it != creatures.end() ? std::string_view(it->second) : std::string_view();
    }
    std::optional<ow::ui::MacroView> macro(std::uint32_t id) const override {
        const auto it = macros.find(id);
        return it != macros.end() ? std::optional(it->second) : std::nullopt;
    }
    std::uint32_t autoRepeatSpell() const override { return shooting; }
    std::uint32_t pending = 0; // the auto-ranged switch's
    std::uint32_t autoRangedPending() const override { return pending; }
    std::optional<bool> spellInRange(std::uint32_t spell, std::uint64_t unit) const override {
        const auto it = reach.find({spell, unit});
        return it != reach.end() ? std::optional(it->second) : std::nullopt;
    }
    int page = 1, bonus = 0;
    void postChatLine(const ow::ui::ChatLineView& line) override { posted.push_back(line); }
    std::optional<ow::ui::SpellNumbers> spellNumbers(std::uint32_t id) const override {
        const auto it = numbers.find(id);
        return it != numbers.end() ? std::optional(it->second) : std::nullopt;
    }
    const ow::net::ItemStats* item(std::uint32_t entry) const override {
        const auto it = cache.find(entry);
        return it != cache.end() ? &it->second : nullptr;
    }
    const ow::net::ItemStats* cachedItem(std::uint32_t entry) const override { return item(entry); }
    std::set<std::uint32_t> cancelable; // the player's cancelable auras' spells
    bool hasCancelableAura(std::uint64_t unit, std::uint32_t spellId) const override {
        return unit == kPlayer && cancelable.contains(spellId);
    }
    std::string itemIcon(std::uint32_t displayId) const override {
        const auto it = displayIcons.find(displayId);
        return it != displayIcons.end() ? it->second : std::string();
    }
    // An item object of `entry` (class, subclass and display in the cache: no Item.dbc here) in inventory `slot`.
    void wear(std::uint8_t slot, std::uint64_t guid, std::uint32_t entry, std::uint32_t itemClass,
              std::uint32_t subClass, std::uint32_t display) {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = guid;
        create.objectType = ow::net::ObjectTypeId::Item;
        manager.apply(create);
        manager.find(guid)->setField(ow::net::uf::OBJECT_FIELD_ENTRY, entry);
        const auto field = static_cast<std::uint16_t>(ow::net::uf::PLAYER_FIELD_INV_SLOT_HEAD + (2 * slot));
        manager.find(kPlayer)->setField(field, static_cast<std::uint32_t>(guid));
        manager.find(kPlayer)->setField(static_cast<std::uint16_t>(field + 1), static_cast<std::uint32_t>(guid >> 32));
        ow::net::ItemStats st;
        st.entry = entry;
        st.found = true;
        st.itemClass = itemClass;
        st.subClass = subClass;
        st.displayId = display;
        cache[entry] = st;
    }

    ActionWorld() {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = kPlayer;
        create.objectType = ow::net::ObjectTypeId::Player;
        manager.apply(create);
        spell(kFireball1, "Fireball", "Rank 1", "Interface\\Icons\\Spell_Fire_FlameBolt");
        spell(kFireball2, "Fireball", "Rank 2", "Interface\\Icons\\Spell_Fire_FlameBolt");
        spell(kAttack, "Attack", "", "Interface\\Icons\\INV_Sword_04").attack = true;
        spell(kArmor, "Frost Armor", "Rank 1", "Interface\\Icons\\Spell_Frost_FrostArmor");
        spell(kPassive, "Dodge", "Passive", "").passive = true;
        // General: Attack, Dodge; Fire: Fireball 1, 2 (highest: Fireball 2); Frost: Frost Armor.
        book.spells = {kAttack, kPassive, kFireball1, kFireball2, kArmor};
        book.highest = {kAttack, kPassive, kFireball2, kArmor};
        book.tabs = {
            {.name = "General", .icon = "Interface\\Icons\\Ability_Kick", .count = 2, .highestCount = 2},
            {.name = "Fire", .icon = "Interface\\Icons\\Spell_Fire_FireBolt02", .count = 2, .highestCount = 1},
            {.name = "Frost", .icon = "", .count = 1, .highestCount = 1},
        };
        bar[0] = kFireball2;
        bar[1] = kAttack;
        bar[11] = 0x40000001; // a macro
        bar[99] = kArmor;     // a spell with reagents
        spells[kArmor].reagents = true;
        auto& fireball = states[0];
        fireball.usable = true;
        fireball.noMana = true;
        fireball.inRange = false;
        fireball.cooldownStart = 100.0;
        fireball.cooldownDuration = 1.5;
        auto& attack = states[1];
        attack.usable = true;
        attack.current = true;
        attack.attack = true;
    }
    ow::ui::SpellView& spell(std::uint32_t id, std::string name, std::string rank, std::string icon) {
        auto& s = spells[id];
        s = {
            .id = id,
            .name = std::move(name),
            .rank = std::move(rank),
            .icon = std::move(icon),
            .activeIcon = {},
            .castTime = 2500,
            .companion = std::nullopt,
        };
        return s;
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

    std::optional<ow::ui::SpellView> spell(std::uint32_t id) const override {
        const auto it = spells.find(id);
        return it != spells.end() ? std::optional(it->second) : std::nullopt;
    }
    const ow::ui::SpellBook* spellBook() const override { return &book; }
    std::map<std::uint32_t, std::string> trades;
    std::string tradeLink(std::uint32_t id) const override {
        const auto it = trades.find(id);
        return it != trades.end() ? it->second : std::string();
    }
    std::vector<ow::ui::ShapeshiftFormState> forms;
    ow::ui::ShapeshiftFormState shapeshiftFormState(std::size_t index) const override {
        return index < forms.size() ? forms[index] : ow::ui::ShapeshiftFormState{};
    }
    void setForm(std::uint8_t form) {
        manager.find(kPlayer)->setField(ow::net::uf::UNIT_FIELD_BYTES_2, static_cast<std::uint32_t>(form) << 24U);
    }
    // A druid's Bear Form and Cat Form, and a paladin's Devotion Aura (no MOD_SHAPESHIFT) on the forms bar.
    void druid() {
        spell(kBear, "Bear Form", "Shapeshift", "Interface\\Icons\\Ability_Racial_BearForm").activeIcon =
            "Interface\\Icons\\Spell_Nature_WispSplode";
        spell(kCat, "Cat Form", "Shapeshift", "Interface\\Icons\\Ability_Druid_CatForm");
        spell(kDevotion, "Devotion Aura", "Rank 1", "Interface\\Icons\\Spell_Holy_DevotionAura");
        book.forms = {kBear, kCat, kDevotion};
        forms = {
            {.usable = true, .noPower = false, .active = false, .shapeshift = true},
            {.usable = true, .noPower = true, .active = false, .shapeshift = true},
            {.usable = false, .noPower = false, .active = false, .shapeshift = false},
        };
    }
    std::uint32_t action(std::size_t slot) const override { return slot < bar.size() ? bar[slot] : 0; }
    std::uint32_t petActionWord(std::size_t index) const override {
        return index < petActions.size() ? petActions[index] : 0;
    }
    ow::ui::ActionState actionState(std::size_t slot) const override {
        const auto it = states.find(slot);
        return it != states.end() ? it->second : ow::ui::ActionState{};
    }
    ow::ui::SpellCooldown spellCooldown(std::uint32_t spellId) const override {
        return spellId == kFireball2 ? ow::ui::SpellCooldown{.start = 100.0, .duration = 1.5} : ow::ui::SpellCooldown{};
    }
    int actionPage() const override { return page; }
    int bonusBarOffset() const override { return bonus; }
    void setActionPage(int p) override { page = p; }
    void useAction(std::size_t slot) override { done.push_back("use " + std::to_string(slot)); }
    void castSpell(std::uint32_t spellId) override { done.push_back("cast " + std::to_string(spellId)); }
    void setAction(std::size_t slot, std::uint32_t value) override {
        bar.at(slot) = value;
        done.push_back("set " + std::to_string(slot) + " " + std::to_string(value));
    }
    std::optional<ow::ui::UnitCastView> cast(std::uint64_t caster) const override {
        return caster == kPlayer ? casting : std::nullopt;
    }
    std::optional<ow::ui::UnitCastView> channel(std::uint64_t caster) const override {
        return caster == kPlayer ? channelling : std::nullopt;
    }
    std::span<const ow::ui::CastEvent> castEvents() const override { return events; }
};

struct ActionUi : UiFixture {
    ActionWorld world;
    ActionUi() : UiFixture(ow::ui::kGameFrameTypes) {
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

std::vector<std::string> names(const std::vector<ow::ui::ActionWatch::Event>& events) {
    std::vector<std::string> out;
    out.reserve(events.size());
    for (const auto& e : events) {
        out.push_back(e.name);
    }
    return out;
}

} // namespace

// orig: Macro_GetIcon 0x00566AC0 over 0x005650C0 (T-0433): the question mark shows what the macro's lines name.
TEST_CASE("actions: a macro's question-mark icon") {
    ActionUi ui;
    ui.eval("SLASH_CAST1 = '/cast' SLASH_USE1 = '/use' SLASH_USE2 = '/u' SLASH_EQUIP_TO_SLOT1 = '/equipslot'");
    ui.world.bar[11] = 0x40000001;
    ui.world.macros[1] = {
        .name = "M",
        .icon = "INV_Misc_QuestionMark",
        .index = 0,
        .body = "#showtooltip\n/cast Fireball",
    };
    CHECK(ui.eval("out = GetActionTexture(12)") == "Interface\\Icons\\Spell_Fire_FlameBolt");
    CHECK(ui.eval("out = IsActionInRange(12, 'player') or 'nil'") == "nil"); // the spell is the highest Fireball
    ui.world.reach[{kFireball2, kPlayer}] = true;
    CHECK(ui.eval("out = IsActionInRange(12, 'player')") == "1");
    // A spell with an active icon shows it while the player has a cancelable aura of it.
    ui.world.druid();
    ui.world.book.spells.push_back(kBear);
    ui.world.macros[1].body = "/cast Bear Form";
    CHECK(ui.eval("out = GetActionTexture(12)") == "Interface\\Icons\\Ability_Racial_BearForm");
    ui.world.cancelable.insert(kBear);
    CHECK(ui.eval("out = GetActionTexture(12)") == "Interface\\Icons\\Spell_Nature_WispSplode");
    // An item by an inventory slot, or by an item object's name (compared without case).
    ui.world.displayIcons = {{8100, "INV_Axe_11"}};
    ui.world.wear(15, 0x4000000000000001ULL, 37, 2, 0, 8100);
    ui.world.cache[37].name = "Worn Axe";
    ui.world.macros[1].body = "/u 16";
    CHECK(ui.eval("out = GetActionTexture(12)") == "Interface\\Icons\\INV_Axe_11");
    ui.world.macros[1].body = "/use worn axe";
    CHECK(ui.eval("out = GetActionTexture(12)") == "Interface\\Icons\\INV_Axe_11");
    // Nothing it names, a command not in the globals, or conditions not evaluated: the question mark.
    for (const char* body : {"/cast Nothing", "/castrandom Fireball", "/cast [combat] Fireball", "/say hi"}) {
        ui.world.macros[1].body = body;
        CHECK(ui.eval("out = GetActionTexture(12)") == "Interface\\Icons\\INV_Misc_QuestionMark");
    }
    // Its own icon wins.
    ui.world.macros[1] = {.name = "M", .icon = "Ability_Hunter_Pet_Wolf", .index = 0, .body = "/cast Fireball"};
    CHECK(ui.eval("out = GetActionTexture(12)") == "Interface\\Icons\\Ability_Hunter_Pet_Wolf");
}

TEST_CASE("actions: what a slot holds") {
    ActionUi ui;
    CHECK(ui.eval("out = tostring(HasAction(1)) .. tostring(HasAction(3)) .. tostring(HasAction(200))") == "1nilnil");
    CHECK(ui.eval("out = GetActionTexture(1) .. tostring(GetActionTexture(3))") ==
          "Interface\\Icons\\Spell_Fire_FlameBolt"
          "nil");
    // orig 0x005A8F10: "spell", the book index (1-based), "spell", the id.
    CHECK(ui.eval("local t, i, b, id = GetActionInfo(1) out = t .. i .. b .. id") == "spell4spell143");
    CHECK(ui.eval("local t, i = GetActionInfo(12) out = t .. i") == "macro0"); // a macro we don't have (0x00564AB0: -1)
    // The macro's place in the client's list + 1 (the character's second: 36 + 1), its name and its icon.
    ui.world.macros[1] = {.name = "Pull", .icon = "Ability_Hunter_Pet_Wolf", .index = 37, .body = {}};
    CHECK(ui.eval("local t, i = GetActionInfo(12) out = t .. i .. GetActionText(12) .. GetActionTexture(12)") ==
          "macro38PullInterface\\Icons\\Ability_Hunter_Pet_Wolf");
    CHECK(ui.eval("out = tostring(GetActionText(1))") == "nil");
    CHECK(ui.eval("out = select('#', GetActionInfo(3))") == "0");
    // The vehicle bar's type-0x10 words (0x005AB800): GetActionInfo reads the pet action's spell id (0 when the
    // slot is empty), answering four values as the original did on Stampy in T-0505.
    ui.world.bar[120] = ow::net::petBarAction(0);
    CHECK(ui.eval("local t, i, k, id = GetActionInfo(121) out = t .. i .. k .. id") == "spell0pet0");
    CHECK(ui.eval("out = tostring(HasAction(121))") == "1");
    ui.world.petActions[0] = 0x01000000 | kFireball2;
    CHECK(ui.eval("local t, i, k, id = GetActionInfo(121) out = t .. i .. k .. id") ==
          "spell4pet" + std::to_string(kFireball2));
    // IsUsableAction: nil, 1 when only the power is short (orig 0x005A7E60).
    CHECK(ui.eval("local u, m = IsUsableAction(1) out = tostring(u) .. tostring(m)") == "nil1");
    CHECK(ui.eval("local u, m = IsUsableAction(2) out = tostring(u) .. tostring(m)") == "1nil");
    CHECK(ui.eval("local u, m = IsUsableAction(3) out = tostring(u) .. tostring(m)") == "nilnil");
    CHECK(ui.eval("out = IsActionInRange(1) .. tostring(IsActionInRange(2))") == "0nil");
    // With a unit, the spell's range to that unit (orig: 0x005A94C0 with the resolved guid); a token that names no
    // unit asks about the target as without one.
    ui.world.reach[{kFireball2, kPlayer}] = true;
    CHECK(ui.eval("out = IsActionInRange(1, 'player') .. tostring(IsActionInRange(2, 'player')) .. "
                  "IsActionInRange(1, 'nosuchtoken')") == "1nil0");
    CHECK(ui.eval("local s, d, e = GetActionCooldown(1) out = s .. ' ' .. d .. ' ' .. e") == "100 1.5 1");
    CHECK(ui.eval("local s, d = GetActionCooldown(2) out = s .. d") == "00");
    CHECK(ui.eval("out = tostring(IsAttackAction(2)) .. tostring(IsCurrentAction(2)) .. tostring(IsAttackAction(1))") ==
          "11nil");
    CHECK(ui.eval("out = GetActionCount(1) .. GetActionCount(500)") == "00");
    // IsConsumableAction (orig 0x005A9360): a spell that uses reagents; GetActionText: a macro's name only.
    CHECK(ui.eval("out = tostring(IsConsumableAction(100)) .. tostring(IsConsumableAction(1))") == "1nil");
    CHECK(ui.eval("out = tostring(GetActionText(12)) .. tostring(GetActionText(1))") == "Pullnil");
    CHECK(ui.eval("out = select(2, pcall(HasAction))") == "Usage: HasAction(slot)");
}

// T-0435 (docs/re/companions.md): the companion functions over the lists, and what the action and cursor
// functions say of a companion (0x005A8F10, 0x00515200).
TEST_CASE("actions: companions") {
    ActionUi ui;
    constexpr std::uint32_t kBombay = 10673;
    constexpr std::uint32_t kRex = 10674;
    constexpr std::uint32_t kHorse = 458;
    auto& cat = ui.world.spell(kBombay, "Bombay Cat", "", "Interface\\Icons\\INV_Box_PetCarrier_01");
    cat.companion = ow::ui::CompanionType::Critter;
    cat.creature = 7385;
    ui.world.spell(kRex, "Cornish Rex Cat", "", "").companion = ow::ui::CompanionType::Critter;
    auto& horse = ui.world.spell(kHorse, "Brown Horse", "", "Interface\\Icons\\Ability_Mount_RidingHorse");
    horse.companion = ow::ui::CompanionType::Mount;
    horse.creature = 284;
    horse.activeIcon = "Interface\\Icons\\Active";
    horse.activeIconId = 1;
    ui.world.companionLists = {std::vector<std::uint32_t>{kRex, kBombay}, std::vector<std::uint32_t>{kHorse}};
    ui.world.creatures[7385] = "Bombay Cat";

    CHECK(
        ui.eval(
            "out = GetNumCompanions('CRITTER') .. GetNumCompanions('mount') .. GetNumCompanions(1 == 1 and 'Mount')") ==
        "211");
    CHECK(ui.eval("out = select(2, pcall(GetNumCompanions, 'PET'))") == "Usage: GetNumCompanions(type)");
    // creature, its name (nil while not cached), spell, icon, on (1 or nil); nothing past the end.
    CHECK(ui.eval("local c, n, s, i, a = GetCompanionInfo('CRITTER', 2) out = c .. n .. s .. i .. tostring(a)") ==
          "7385Bombay Cat10673Interface\\Icons\\INV_Box_PetCarrier_01nil");
    CHECK(ui.eval("local c, n, s, i = GetCompanionInfo('CRITTER', 1) out = c .. tostring(n) .. s .. tostring(i)") ==
          "0nil10674nil");
    CHECK(ui.eval("out = select('#', GetCompanionInfo('CRITTER', 3)) .. select('#', GetCompanionInfo('MOUNT', -1))") ==
          "00");
    CHECK(ui.eval("out = select(2, pcall(GetCompanionInfo, 'CRITTER', 0))") == "Usage: GetCompanionInfo(type, index)");
    // While it is on, the active icon (it has an activeIconID) and 1.
    ui.world.on = {kHorse};
    CHECK(ui.eval("local _, _, _, i, a = GetCompanionInfo('MOUNT', 1) out = i .. a") == "Interface\\Icons\\Active1");

    // CallCompanion casts it; DismissCompanion turns off the type's that are on.
    CHECK(ui.eval("CallCompanion('CRITTER', 2) CallCompanion('CRITTER', 5) DismissCompanion('MOUNT') "
                  "DismissCompanion('CRITTER') out = ''") == "");
    CHECK(ui.world.done == std::vector<std::string>{"cast 10673", "off 458 slot -1 taint 0"});

    // An action slot or the cursor holding one: "companion", its index + 1, its type (and the slot's spell).
    ui.world.bar[20] = kBombay;
    CHECK(ui.eval("local t, i, k, id = GetActionInfo(21) out = t .. i .. k .. id") == "companion2CRITTER10673");
    CHECK(ui.eval("PickupCompanion('MOUNT', 1) local t, i, k = GetCursorInfo() out = t .. i .. k") ==
          "companion1MOUNT");
    // Picked up again: put down; with another spell held, that one is dropped alone.
    CHECK(ui.eval("PickupCompanion('MOUNT', 1) out = select('#', GetCursorInfo())") == "0");
    CHECK(ui.eval("PickupCompanion('MOUNT', 1) PickupCompanion('CRITTER', 1) out = select('#', GetCursorInfo())") ==
          "0");
}

TEST_CASE("actions: UseAction, the page, and moving actions with the cursor") {
    ActionUi ui;
    CHECK(ui.eval("UseAction(1) UseAction(2, 'player') UseAction(3, 'nosuchunit') out = ''") == "");
    CHECK(ui.world.done == std::vector<std::string>{"use 0", "use 1"}); // a token that is no token does nothing
    CHECK(ui.eval("ChangeActionBarPage(3) out = GetActionBarPage()") == "3");
    CHECK(ui.eval("out = select(2, pcall(ChangeActionBarPage, 7))") ==
          "ChangeActionBarPage() needs a page in the range 1 to 6");
    ui.world.done.clear();
    // Pick Fireball off slot 1, drop it on slot 3: the slot empties, then takes it.
    CHECK(ui.eval("PickupAction(1) out = tostring(CursorHasSpell()) .. select(1, GetCursorInfo()) .. "
                  "select(2, GetCursorInfo())") == "1spell4");
    CHECK(ui.eval("PlaceAction(3) out = tostring(CursorHasSpell())") == "nil");
    CHECK(ui.world.done == std::vector<std::string>{"set 0 0", "set 2 143"});
    // Onto a full slot: the two swap, the old one going onto the cursor.
    CHECK(ui.eval("PickupAction(3) PlaceAction(2) out = select(4, GetActionInfo(2)) .. select(2, GetCursorInfo())") ==
          "1431");
    CHECK(ui.eval("ClearCursor() out = tostring(CursorHasSpell())") == "nil");
    // A passive spell is not placed (orig: GameError 0xAC); the possess bar's slots are left alone.
    ui.world.done.clear();
    CHECK(ui.eval("PickupSpell(2, 'spell') PlaceAction(5) PickupSpell(3, 'spell') PlaceAction(121) out = ''") == "");
    CHECK(ui.world.done.empty());
    REQUIRE(ui.world.posted.size() == 1); // GameError 0xAC, kind 2: UI_ERROR_MESSAGE
    CHECK(ui.world.posted[0].notice == "ERR_PASSIVE_ABILITY");
    CHECK_FALSE(ui.world.posted[0].errorInChat);
}

// Auto Attack's and Auto Shot's icons come from the weapons (orig: 0x005A84D0, 0x005A85E0; measured in the original:
// a hunter's Auto Attack INV_Axe_11 from the Worn Axe, Auto Shot INV_Weapon_Bow_05 from the Worn Shortbow).
TEST_CASE("actions: Auto Attack and Auto Shot show the weapons' icons") {
    ActionUi ui;
    constexpr std::uint32_t kShot = 75;
    ui.world.spell(kShot, "Auto Shot", "", "Interface\\Icons\\Ability_Whirlwind").autoShot = true;
    ui.world.book.spells.push_back(kShot);
    ui.world.bar[2] = kShot;
    // No weapons: Spell-Reset for the attack; Auto Shot keeps its own icon, but GetSpellInfo has none for it.
    CHECK(ui.eval("out = GetActionTexture(2) .. ' ' .. GetSpellTexture(1, 'spell')") ==
          "Interface\\Buttons\\Spell-Reset Interface\\Buttons\\Spell-Reset");
    CHECK(ui.eval("out = GetActionTexture(3) .. ' ' .. tostring(select(3, GetSpellInfo(75)))") ==
          "Interface\\Icons\\Ability_Whirlwind nil");
    ui.world.displayIcons = {{8100, "INV_Axe_11"}, {8200, "INV_Weapon_Bow_05"}, {8300, "INV_ThrowingAxe_01"}};
    ui.world.wear(15, 0x4000000000000001ULL, 37, 2, 0, 8100);
    ui.world.wear(17, 0x4000000000000002ULL, 2504, 2, 2, 8200);
    CHECK(ui.eval("out = GetActionTexture(2) .. ' ' .. GetActionTexture(3) .. ' ' .. select(3, GetSpellInfo(75))") ==
          "Interface\\Icons\\INV_Axe_11 Interface\\Icons\\INV_Weapon_Bow_05 Interface\\Icons\\INV_Weapon_Bow_05");
    // Disarmed (UNIT_FLAG_DISARMED) of the axe: Spell-Reset; disarmed of the bow (FLAG2 0x400): the spell's own icon.
    auto* player = ui.world.manager.find(kPlayer);
    player->setField(ow::net::uf::UNIT_FIELD_FLAGS, 0x00200000);
    player->setField(ow::net::uf::UNIT_FIELD_FLAGS_2, 0x400);
    CHECK(ui.eval("out = GetActionTexture(2) .. ' ' .. GetActionTexture(3)") ==
          "Interface\\Buttons\\Spell-Reset Interface\\Icons\\Ability_Whirlwind");
    player->setField(ow::net::uf::UNIT_FIELD_FLAGS, 0);
    player->setField(ow::net::uf::UNIT_FIELD_FLAGS_2, 0);
    // A thrown weapon (subclass 16) gives Auto Shot no icon of its own.
    ui.world.wear(17, 0x4000000000000003ULL, 3131, 2, 16, 8300);
    CHECK(ui.eval("out = GetActionTexture(3)") == "Interface\\Icons\\Ability_Whirlwind");
    // An item without a display shows the question mark.
    ui.world.wear(15, 0x4000000000000004ULL, 999, 2, 0, 0);
    CHECK(ui.eval("out = GetActionTexture(2)") == "Interface\\Icons\\INV_Misc_QuestionMark");
}

TEST_CASE("actions: the spellbook") {
    ActionUi ui;
    CHECK(ui.eval("out = GetNumSpellTabs()") == "3");
    // orig 0x0053BE70: name, icon, offset, count, highest-rank offset, highest-rank count.
    CHECK(ui.eval("local n, t, o, c, ho, hc = GetSpellTabInfo(2) out = n .. o .. c .. ho .. hc") == "Fire2221");
    CHECK(ui.eval("local n, t, o, c, ho, hc = GetSpellTabInfo(3) out = n .. o .. c .. ho .. hc") == "Frost4131");
    CHECK(ui.eval("local n, t, o, c = GetSpellTabInfo(4) out = tostring(n) .. tostring(t) .. o .. c") == "nilnil00");
    CHECK(ui.eval("local n, r = GetSpellName(3, 'spell') out = n .. r") == "FireballRank 1");
    CHECK(ui.eval("local n, r = GetSpellName(9, 'spell') out = tostring(n) .. tostring(r)") == "nilnil");
    CHECK(ui.eval("out = tostring(GetSpellName(1, 'pet'))") == "nil"); // no pet spells
    CHECK(ui.eval("out = GetSpellTexture(4, 'spell')") == "Interface\\Icons\\Spell_Fire_FlameBolt");
    CHECK(ui.eval("out = tostring(IsPassiveSpell(2, 'spell')) .. tostring(IsPassiveSpell(1, 'spell'))") == "1nil");
    // The highest-rank list's third spell is Fireball 2, the book's fourth (orig 0x0053B650).
    CHECK(ui.eval("out = GetKnownSlotFromHighestRankSlot(3) .. GetKnownSlotFromHighestRankSlot(9)") == "40");
    // GetSpellInfo by book index, by name (the highest rank without one), by id.
    CHECK(ui.eval("local n, r = GetSpellInfo(3, 'spell') out = n .. r") == "FireballRank 1");
    CHECK(ui.eval("local n, r = GetSpellInfo('Fireball') out = n .. r") == "FireballRank 2");
    CHECK(ui.eval("local n, r = GetSpellInfo('Fireball(Rank 1)') out = n .. r") == "FireballRank 1");
    // Cost, isFunnel, cast time and range from the client's rules (orig: 0x00540A30): the cost per second instead of
    // the cost when it is 1 or more, the cast time as Spell_C_GetCastTime gives it with allowNegative.
    ui.world.numbers[kFireball1] = {
        .powerType = 0,
        .cost = 30,
        .costPerSecond = 0,
        .minRange = 0,
        .maxRange = 35,
        .castMs = 1500,
        .cooldownMs = 0,
        .infoCastMs = 1500,
        .infoMinRange = 0,
        .infoMaxRange = 35,
    };
    CHECK(
        ui.eval("local _, _, _, c, f, p, t, lo, hi = GetSpellInfo(133) out = c .. tostring(f) .. p .. t .. lo .. hi") ==
        "30false01500035");
    ui.world.numbers[kFireball1].costPerSecond = 12;
    ui.world.numbers[kFireball1].infoCastMs = -908241;
    CHECK(ui.eval("local _, _, _, c, f, p, t = GetSpellInfo(133) out = c .. tostring(f) .. t") == "12true-908241");
    CHECK(ui.eval("local s, d, e = GetSpellCooldown(4, 'spell') out = s .. d .. e") == "1001.51");
    CHECK(ui.eval("CastSpell(4, 'spell') CastSpellByName('Fireball(Rank 1)') out = ''") == "");
    CHECK(ui.world.done == std::vector<std::string>{"cast 143", "cast 133"});
}

// orig: 0x005408E0 -> 0x0061E4B0 (the link) and 0x005DB060 (a profession's trade link).
TEST_CASE("actions: GetSpellLink") {
    ActionUi ui;
    CHECK(ui.eval("out = GetSpellLink(133)") == "|cff71d5ff|Hspell:133|h[Fireball]|h|r");
    CHECK(ui.eval("local l, t = GetSpellLink(3, 'spell') out = l .. tostring(t)") ==
          "|cff71d5ff|Hspell:133|h[Fireball]|h|rnil");
    CHECK(ui.eval("out = GetSpellLink('Fireball(Rank 1)')") == "|cff71d5ff|Hspell:133|h[Fireball]|h|r");
    // An index past the book: nil, nil; a name the book does not have: nothing at all.
    CHECK(ui.eval("out = select('#', GetSpellLink(9, 'spell')) .. tostring(GetSpellLink(9, 'spell'))") == "2nil");
    CHECK(ui.eval("out = select('#', GetSpellLink('Nothing'))") == "0");
    CHECK(ui.eval("out = select('#', GetSpellLink(999999)) .. tostring(GetSpellLink(999999))") == "2nil");
    // The error names the function as Lua's debug info does (0x00817EE0): through pcall it has no name.
    CHECK(ui.eval("local ok, e = pcall(function() GetSpellLink(0, 'spell') end) out = e") ==
          "[string \"test\"]:1: GetSpellLink(): Invalid spell slot");
    CHECK(ui.eval("local ok, e = pcall(GetSpellLink, 0, 'spell') out = e") == "UNKNOWN(): Invalid spell slot");
    CHECK(ui.eval("local ok, e = pcall(function() GetSpellName() end) out = e") ==
          "[string \"test\"]:1: GetSpellName(): Invalid spell slot");
    CHECK(ui.eval("local ok, e = pcall(CastSpellByName) out = e") == "Usage: CastSpellByName(name[, target])");
    ui.world.trades[kFireball1] = "|cffffd000|Htrade:133:1:75:3:A|h[Fireball]|h|r";
    CHECK(ui.eval("local _, t = GetSpellLink(133) out = t") == ui.world.trades[kFireball1]);
    // Attributes 0x80 and 0x100 together hide it; either alone does not.
    ui.world.spells[kFireball1].attributes = 0x80;
    CHECK(ui.eval("out = tostring(GetSpellLink(133) ~= nil)") == "true");
    ui.world.spells[kFireball1].attributes = 0x180;
    CHECK(ui.eval("local l, t = GetSpellLink(133) out = tostring(l) .. tostring(t)") == "nilnil");
}

TEST_CASE("actions: UnitCastingInfo") {
    ActionUi ui;
    CHECK(ui.eval("out = select('#', UnitCastingInfo('player'))") == "0");
    ui.world.casting = ow::ui::UnitCastView{.spellId = kFireball2, .start = 10.0, .end = 12.5, .castId = 7};
    // name, rank, text, icon, start ms, end ms, isTradeSkill, castID, notInterruptible (orig 0x00611DF0).
    // isTradeSkill and notInterruptible are booleans: 0x00611DF0 pushes both with lua_pushboolean (0x0084E4D0).
    CHECK(ui.eval("local n, r, t, i, s, e, ts, id, ni = UnitCastingInfo('player') "
                  "out = n .. r .. t .. s .. ' ' .. e .. tostring(ts) .. id .. tostring(ni)") ==
          "FireballRank 2Fireball10000 12500false7false");
    CHECK(ui.eval("out = select('#', UnitCastingInfo('target')) .. select('#', UnitChannelInfo('player'))") == "00");
}

TEST_CASE("actions: the bar events") {
    ActionWorld w;
    ow::ui::ActionWatch watch;
    // The first look: the slots the server filled, more than one, so slot 0 ("all").
    auto events = watch.poll(w);
    REQUIRE(!events.empty());
    CHECK(events[0].name == "ACTIONBAR_SLOT_CHANGED");
    CHECK(events[0].args == std::vector<EventArg>{0.0});
    CHECK(names(watch.poll(w)).empty());
    w.bar[5] = kArmor; // one slot: its number
    w.page = 2;
    events = watch.poll(w);
    CHECK(names(events) == std::vector<std::string>{"ACTIONBAR_PAGE_CHANGED", "ACTIONBAR_SLOT_CHANGED"});
    CHECK(events[1].args == std::vector<EventArg>{6.0});
    w.states[0].cooldownStart = 200.0;
    w.states[1].current = false;
    // The bags' event follows the bars' and the spellbook's: the client calls 0x005D6F10 (event 0x13C) right after
    // 0x0053BAC0 (0xB3, 0xF4) wherever a cooldown of the player's changes (T-0349).
    CHECK(names(watch.poll(w)) == std::vector<std::string>{"ACTIONBAR_UPDATE_COOLDOWN", "SPELL_UPDATE_COOLDOWN",
                                                           "BAG_UPDATE_COOLDOWN", "ACTIONBAR_UPDATE_STATE"});
    w.bonus = 1;
    w.states[0].noMana = false;
    CHECK(names(watch.poll(w)) ==
          std::vector<std::string>{"UPDATE_BONUS_ACTIONBAR", "ACTIONBAR_UPDATE_USABLE", "SPELL_UPDATE_USABLE"});
    // Shooting starts and stops (orig: 0x00800A00, 0x00807560: events 0x1AD, 0x1AE); IsAutoRepeatAction is 1 for the
    // slot whose spell it is.
    w.shooting = kFireball2;
    CHECK(names(watch.poll(w)) == std::vector<std::string>{"START_AUTOREPEAT_SPELL"});
    w.shooting = 0;
    CHECK(names(watch.poll(w)) == std::vector<std::string>{"STOP_AUTOREPEAT_SPELL"});
    // The auto-ranged switch's spell (0x007FE140) the same way; while it waits, the shot starting and stopping is
    // silent, and the switch letting go while shooting too.
    w.pending = kFireball2;
    CHECK(names(watch.poll(w)) == std::vector<std::string>{"START_AUTOREPEAT_SPELL"});
    w.shooting = kFireball2;
    CHECK(names(watch.poll(w)).empty());
    w.pending = 0;
    CHECK(names(watch.poll(w)).empty());
    w.shooting = 0;
    CHECK(names(watch.poll(w)) == std::vector<std::string>{"STOP_AUTOREPEAT_SPELL"});
}

TEST_CASE("actions: IsAutoRepeatAction is the slot's spell being shot") {
    ActionUi ui;
    CHECK(ui.eval("out = tostring(IsAutoRepeatAction(1))") == "nil");
    ui.world.shooting = kFireball2;
    CHECK(ui.eval("out = tostring(IsAutoRepeatAction(1)) .. tostring(IsAutoRepeatAction(2))") == "1nil");
    ui.world.shooting = 0;
    ui.world.pending = kFireball2; // the spell the auto-ranged switch waits to shoot counts too (0x005A9470)
    CHECK(ui.eval("out = tostring(IsAutoRepeatAction(1))") == "1");
}

TEST_CASE("actions: the spellbook events") {
    ActionWorld w;
    ow::ui::ActionWatch watch;
    auto events = watch.poll(w);
    CHECK(events.back().name == "SPELLS_CHANGED"); // the book as it came, no LEARNED_SPELL_IN_TAB
    // Fireball 3 learned: LEARNED_SPELL_IN_TAB with its tab (orig 0x00542030: 0x1C0, tab + 1), then SPELLS_CHANGED.
    w.book.spells.insert(w.book.spells.begin() + 4, 145);
    w.book.tabs[1].count = 3;
    events = watch.poll(w);
    REQUIRE(names(events) == std::vector<std::string>{"LEARNED_SPELL_IN_TAB", "SPELLS_CHANGED"});
    CHECK(events[0].args == std::vector<EventArg>{2.0});
}

TEST_CASE("actions: the forms bar's functions (0x0053C0B0 .. 0x0053DE90)") {
    ActionUi ui;
    CHECK(ui.eval("out = GetNumShapeshiftForms() .. GetShapeshiftForm()") == "00");
    ui.world.druid();
    CHECK(ui.eval("out = GetNumShapeshiftForms()") == "3");
    // icon, name, isActive, isCastable: castable is usable with the power for it.
    CHECK(ui.eval("local i, n, a, c = GetShapeshiftFormInfo(1) out = i .. n .. tostring(a) .. tostring(c)") ==
          "Interface\\Icons\\Ability_Racial_BearFormBear Formnil1");
    CHECK(ui.eval("local i, n, a, c = GetShapeshiftFormInfo(2) out = n .. tostring(a) .. tostring(c)") ==
          "Cat Formnilnil");
    CHECK(ui.eval("out = select('#', GetShapeshiftFormInfo(4)) .. select('#', GetShapeshiftFormInfo(0))") == "00");
    CHECK(ui.eval("GetShapeshiftFormInfo('x')").ends_with("Usage: GetShapeshiftFormInfo(index)"));
    // In Bear Form: the active icon, active and castable however its flags are.
    ui.world.forms[0] = {.usable = false, .noPower = true, .active = true, .shapeshift = true};
    ui.world.setForm(5);
    CHECK(ui.eval("local i, n, a, c = GetShapeshiftFormInfo(1) out = i .. tostring(a) .. tostring(c)") ==
          "Interface\\Icons\\Spell_Nature_WispSplode11");
    CHECK(ui.eval("out = GetShapeshiftForm() .. GetShapeshiftForm(true)") == "11");
    // The last form that is on wins (0x0053D4B0 walks from the end).
    ui.world.forms[2].active = true;
    CHECK(ui.eval("out = GetShapeshiftForm()") == "3");
    // A form byte without a form of the bar on: the count + 1; no form byte and the flag: 0.
    ui.world.forms[0].active = false;
    ui.world.forms[2].active = false;
    CHECK(ui.eval("out = GetShapeshiftForm()") == "4");
    ui.world.forms[2].active = true;
    ui.world.setForm(0);
    CHECK(ui.eval("out = GetShapeshiftForm() .. GetShapeshiftForm(1) .. GetShapeshiftForm('no')") == "303");
    CHECK(ui.eval("CastShapeshiftForm(2) CastShapeshiftForm(7) out = ''") == "");
    CHECK(ui.world.done == std::vector<std::string>{"cast 768"});
    CHECK(ui.eval("CancelShapeshiftForm() out = ''") == "");
    CHECK(ui.world.done.back() == "cancel form taint 0");
    CHECK(ui.eval("forceinsecure() CancelShapeshiftForm() out = ''") == "");
    CHECK(ui.world.done.back() == "cancel form taint 1");
    CHECK(ui.eval("local s, d, e = GetShapeshiftFormCooldown(1) out = s .. d .. e") == "001");
    CHECK(ui.eval("local s, d, e = GetShapeshiftFormCooldown(9) out = s .. d .. e") == "001");
}

TEST_CASE("actions: the forms bar's events") {
    ActionWorld w;
    ow::ui::ActionWatch watch;
    const auto shapeshift = [](const std::vector<ow::ui::ActionWatch::Event>& events) {
        std::vector<std::string> out;
        for (const auto& e : events) {
            if (e.name.starts_with("UPDATE_SHAPESHIFT")) {
                out.push_back(e.name);
            }
        }
        return out;
    };
    CHECK(shapeshift(watch.poll(w)).empty());
    w.druid();
    CHECK(shapeshift(watch.poll(w)) == std::vector<std::string>{"UPDATE_SHAPESHIFT_FORMS"});
    CHECK(names(watch.poll(w)).empty());
    // Cat Form gets the power for it: castable changed.
    w.forms[1].noPower = false;
    CHECK(names(watch.poll(w)) == std::vector<std::string>{"UPDATE_SHAPESHIFT_USABLE"});
    // Bear Form's aura comes, then the form byte: the byte says it (0x006DA130), the aura of a shapeshift does not.
    w.forms[0].active = true;
    CHECK(names(watch.poll(w)).empty());
    w.setForm(5);
    CHECK(names(watch.poll(w)) == std::vector<std::string>{"UPDATE_SHAPESHIFT_FORM"});
    // Devotion Aura has no MOD_SHAPESHIFT: its aura says it (0x00722090, 0x00727760).
    w.forms[2].active = true;
    CHECK(names(watch.poll(w)) == std::vector<std::string>{"UPDATE_SHAPESHIFT_FORM"});
    // A cooldown with forms on the bar: UPDATE_SHAPESHIFT_COOLDOWN between the bars' and the book's (0x0053BAC0).
    w.states[0].cooldownStart = 300.0;
    CHECK(names(watch.poll(w)) == std::vector<std::string>{"ACTIONBAR_UPDATE_COOLDOWN", "UPDATE_SHAPESHIFT_COOLDOWN",
                                                           "SPELL_UPDATE_COOLDOWN", "BAG_UPDATE_COOLDOWN"});
}

TEST_CASE("actions: UnitChannelInfo (0x00612090)") {
    ActionUi ui;
    ui.world.channelling = ow::ui::UnitCastView{.spellId = kFireball2, .start = 10.0, .end = 15.0, .castId = 0};
    (void)ui.eval("CHANNELING = 'Channeling' out = ''");
    // name, rank, text, icon, start ms, end ms, isTradeSkill, notInterruptible: eight values, no castID.
    CHECK(ui.eval("out = select('#', UnitChannelInfo('player')) .. select('#', UnitCastingInfo('player'))") == "80");
    // The text is CHANNELING for the token "player" in any case ...
    CHECK(ui.eval("local n, r, t, i, s, e, ts, ni = UnitChannelInfo('PLAYER') "
                  "out = n .. r .. t .. s .. ' ' .. e .. tostring(ts) .. tostring(ni)") ==
          "FireballRank 2Channeling10000 15000falsefalse");
    // ... and the spell's name with AttributesEx 0x20000000.
    ui.world.spells[kFireball2].channelNamed = true;
    CHECK(ui.eval("out = select(3, UnitChannelInfo('player'))") == "Fireball");
}

TEST_CASE("actions: the channel and delay events") {
    ActionWorld w;
    ow::ui::ActionWatch watch;
    (void)watch.poll(w);
    using K = ow::ui::CastEvent::Kind;
    const auto fired = [&](K kind, std::uint8_t castId) {
        w.events.assign(1, {
                               .kind = kind,
                               .caster = kPlayer,
                               .spellId = kFireball2,
                               .castId = castId,
                               .result = 0,
                               .endedCast = false,
                               .castTime = 1000,
                           });
        auto events = watch.poll(w);
        w.events.clear();
        return events;
    };
    auto events = fired(K::ChannelStart, 0);
    REQUIRE(events.size() == 1);
    CHECK(events[0].name == "UNIT_SPELLCAST_CHANNEL_START");
    CHECK(events[0].args ==
          std::vector<EventArg>{std::string("player"), std::string("Fireball"), std::string("Rank 2"), 0.0});
    CHECK(fired(K::ChannelUpdate, 0).at(0).name == "UNIT_SPELLCAST_CHANNEL_UPDATE");
    CHECK(fired(K::ChannelStop, 0).at(0).name == "UNIT_SPELLCAST_CHANNEL_STOP");
    events = fired(K::Delayed, 3);
    REQUIRE(events.size() == 1);
    CHECK(events[0].name == "UNIT_SPELLCAST_DELAYED");
    CHECK(events[0].args.at(3) == EventArg{3.0});
}

TEST_CASE("actions: UNIT_SPELLCAST_* in the client's order (0x007FECC0)") {
    ActionWorld w;
    ow::ui::ActionWatch watch;
    (void)watch.poll(w);
    using K = ow::ui::CastEvent::Kind;
    const auto cast = [&](K kind, std::uint8_t result = 0, bool ended = false, std::uint32_t castTime = 0) {
        w.events.clear();
        w.events.push_back({
            .kind = kind,
            .caster = kPlayer,
            .spellId = kFireball2,
            .castId = 3,
            .result = result,
            .endedCast = ended,
            .castTime = castTime,
        });
        auto events = watch.poll(w);
        w.events.clear();
        return events;
    };
    auto events = cast(K::Start, 0, false, 2500);
    REQUIRE(names(events) == std::vector<std::string>{"UNIT_SPELLCAST_START"});
    CHECK(events[0].args ==
          std::vector<EventArg>{std::string("player"), std::string("Fireball"), std::string("Rank 2"), 3.0});
    CHECK(names(cast(K::Go, 0, true)) == std::vector<std::string>{"UNIT_SPELLCAST_SUCCEEDED", "UNIT_SPELLCAST_STOP"});
    CHECK(names(cast(K::Start)).empty());                                              // an instant has no START ...
    CHECK(names(cast(K::Go)) == std::vector<std::string>{"UNIT_SPELLCAST_SUCCEEDED"}); // ... and no STOP
    CHECK(names(cast(K::Ended, 0x28, true)) ==
          std::vector<std::string>{"UNIT_SPELLCAST_INTERRUPTED", "UNIT_SPELLCAST_STOP"});
    CHECK(names(cast(K::Ended, 0x1B)) == std::vector<std::string>{"UNIT_SPELLCAST_FAILED_QUIET"});
    CHECK(names(cast(K::Ended, 0x3E)) == std::vector<std::string>{"UNIT_SPELLCAST_FAILED"});
}

TEST_CASE("bindings: Bindings.xml's commands and the keys bound to them") {
    ow::ui::Bindings b;
    REQUIRE(b.loadXml(R"(<Bindings>
        <Binding name="ACTIONBUTTON1" runOnUp="true" header="ACTIONBAR">ActionButtonDown(1)</Binding>
        <Binding name="ACTIONPAGE1">ChangeActionBarPage(1);</Binding>
    </Bindings>)"));
    b.loadWtf("bind 1 ACTIONBUTTON1\r\nbind SHIFT-1 ACTIONPAGE1\nbind 2 NOSUCHCOMMAND\nbind F1 ACTIONPAGE1\n"
              "bind F1 NONE\n");
    REQUIRE(b.commandFor("1") != nullptr);
    CHECK(b.commandFor("1")->name == "ACTIONBUTTON1");
    CHECK(b.commandFor("1")->runOnUp);
    CHECK(b.commandFor("1")->script == "ActionButtonDown(1)");
    CHECK_FALSE(b.commandFor("SHIFT-1")->runOnUp);
    CHECK(b.commandFor("2") == nullptr);  // no such command
    CHECK(b.commandFor("F1") == nullptr); // unbound again
    CHECK(b.keysFor("ACTIONPAGE1") == std::vector<std::string>{"SHIFT-1"});
    CHECK(b.keysFor("actionbutton1") == std::vector<std::string>{"1"}); // 0x0055E750 ignores the case
}

// The action keys the client's way: Bindings.xml's ACTIONBUTTON2 runs ActionButtonDown(2) on the press and
// ActionButtonUp(2) on the release, which clicks ActionButton2 (SecureActionButton_OnClick -> UseAction); the click
// finds the button's type through GetAttribute's modifier form (0x0049F2D0: "*type1", ...).
TEST_CASE("actions: the 2 key uses action slot 2 through FrameXML" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    auto created = ow::ui::Interface::create(
        fs, {.game = true, .screenWidth = 1228.8f, .screenHeight = 768.0f, .pixelHeight = 1200.0f});
    REQUIRE(created.has_value());
    ow::ui::Interface& ui = **created;
    ActionWorld world;
    ui.script().environment().world = &world;
    ow::ui::LoadLog log;
    REQUIRE(ui.load("Interface\\FrameXML\\FrameXML.toc", log));
    REQUIRE(ui.loadBindings());
    ui.enterWorld();
    // The load's UPDATE_BINDINGS (0x00562B80) has the buttons read their keys: ActionButton_UpdateHotkeys shows
    // GetBindingText(GetBindingKey("ACTIONBUTTON2"), "KEY_", 1) in the HotKey label; "-" has its KEY_MINUS text.
    REQUIRE(ui.vm().run("out = ActionButton2HotKey:GetText() .. (ActionButton2HotKey:IsShown() and '+' or '-') .. "
                        "' ' .. ActionButton11HotKey:GetText() .. ' ' .. select('#', GetBindingKey('ACTIONBUTTON2'))",
                        "test"));
    lua_getglobal(ui.vm().state(), "out");
    CHECK(std::string(lua_tostring(ui.vm().state(), -1)) == "2+ - 1");
    lua_pop(ui.vm().state(), 1);
    const auto errors = ui.vm().errorCount();
    const auto action = [](std::string_view) { return true; };
    CHECK(ui.runBinding("2", true, action));
    CHECK(ui.runBinding("2", false, action));
    CHECK(ui.vm().errorCount() == errors);
    CHECK(world.done == std::vector<std::string>{"use 1"});
}

// A cooldown's shading (orig: CGCooldown, black at alpha 0xA0, 0x005EC790): what has gone is clear, clockwise from
// 12 o'clock; SetReverse shades the part gone instead.
TEST_CASE("actions: the cooldown sweep") {
    const auto s = ow::ui::cooldownSweep(0.25f, false, 1.0f);
    CHECK(s.from == doctest::Approx(0.25f));
    CHECK(s.to == doctest::Approx(1.0f));
    CHECK(s.alpha == doctest::Approx(160.0f / 255.0f));
    const auto r = ow::ui::cooldownSweep(0.25f, true, 0.5f);
    CHECK(r.from == doctest::Approx(0.0f));
    CHECK(r.to == doctest::Approx(0.25f));
    CHECK(r.alpha == doctest::Approx(80.0f / 255.0f));
    // Three quarters left of a 40x40 button at (0, 0): from 3 o'clock round the bottom and the left to 12 o'clock.
    std::array<glm::vec2, 7> fan{};
    const std::size_t n = ow::ui::sweepFan(0.0f, 0.0f, 40.0f, 40.0f, 0.25f, 1.0f, fan);
    REQUIRE(n == 6);
    const std::array<glm::vec2, 6> want{{{20, 20}, {40, 20}, {40, 40}, {0, 40}, {0, 0}, {20, 0}}};
    for (std::size_t i = 0; i < n; ++i) {
        CHECK(fan[i].x == doctest::Approx(want[i].x).epsilon(1e-4));
        CHECK(fan[i].y == doctest::Approx(want[i].y).epsilon(1e-4));
    }
    CHECK(ow::ui::sweepFan(0.0f, 0.0f, 40.0f, 40.0f, 0.0f, 0.1f, fan) == 3); // no corner inside
}

TEST_CASE("actions: Cooldown frames keep SetCooldown for the sweep") {
    ActionUi ui;
    ui.files["t.toc"] = "t.xml";
    ui.files["t.xml"] = R"(<Ui><Cooldown name="Cd"/></Ui>)";
    (void)ui.load("t.toc");
    CHECK(ui.eval("Cd:SetCooldown(100.5, 1.5) Cd:SetReverse(true) out = tostring(Cd:GetReverse()) .. "
                  "tostring(Cd:GetDrawEdge())") == "1nil");
    const auto* cd = ui.registry.findFrame("Cd");
    REQUIRE(cd != nullptr);
    CHECK(cd->cooldown.startMs == 100500);
    CHECK(cd->cooldown.durationMs == 1500);
    CHECK(cd->cooldown.set);
    CHECK(ui.eval("out = select(2, pcall(Cd.SetCooldown, Cd))") == "Usage: Cd:SetCooldown(start, duration)");
    // SetCooldown shows the frame (orig: 0x005ECD70).
    CHECK(ui.eval("Cd:Hide() Cd:SetCooldown(1, 2) out = Cd:IsShown() and \"shown\" or \"hidden\"") == "shown");
}

// CGCooldown's step (orig: 0x005EC8F0): the sweep, then the star's second, then the frame hides itself; with
// SetReverse the shading stays a millisecond short of the end; a start in the future finishes at once.
TEST_CASE("actions: a cooldown's sweep, star and end") {
    ow::ui::FrameRegistry registry;
    ow::ui::Frame& cd = registry.createFrame("Cooldown", "Cd", nullptr);
    REQUIRE(registry.cooldowns().size() == 1);
    cd.cooldown = {.startMs = 1000, .durationMs = 1500, .set = true};
    CHECK_FALSE(ow::ui::stepCooldown(cd, 1500));
    CHECK(cd.cooldown.elapsedMs == 500);
    CHECK_FALSE(cd.cooldown.finishing);
    CHECK_FALSE(ow::ui::stepCooldown(cd, 2600));
    CHECK(cd.cooldown.finishing);
    CHECK(cd.cooldown.startMs == 2600);
    CHECK(cd.cooldown.durationMs == 1000);
    CHECK_FALSE(ow::ui::stepCooldown(cd, 3599));
    CHECK(ow::ui::stepCooldown(cd, 3600));
    CHECK_FALSE(cd.cooldown.finishing);

    cd.cooldown = {.startMs = 1000, .durationMs = 1500, .reverse = true, .set = true};
    CHECK_FALSE(ow::ui::stepCooldown(cd, 9000));
    CHECK(cd.cooldown.elapsedMs == 1499);
    CHECK_FALSE(cd.cooldown.finishing);

    cd.cooldown = {.startMs = 5000, .durationMs = 1500, .set = true};
    CHECK_FALSE(ow::ui::stepCooldown(cd, 4000));
    CHECK(cd.cooldown.finishing);
}

// The star's steps (orig: tables 0x00AD1434, 0x00A1D200, 0x00AD1418) and the edge's turn (0x00A1D218).
TEST_CASE("actions: the cooldown star and edge") {
    const auto start = ow::ui::cooldownStar(0, 1.0f);
    CHECK(start.alpha == doctest::Approx(0.0f));
    CHECK(start.uv[0].x == doctest::Approx(0.0f)); // unturned, unscaled
    CHECK(start.uv[2].y == doctest::Approx(1.0f));
    // Half way through the second step (250 ms): alpha 0.75, scale 0.62, turned about -0.195 rad.
    const auto mid = ow::ui::cooldownStar(250, 0.5f);
    CHECK(mid.alpha == doctest::Approx(0.375f).epsilon(1e-3));
    const float scale = (0.69930071f + 0.54054052f) * 0.5f;
    const float turn = (-0.13037610f - 0.25918141f) * 0.5f;
    const float c = std::cos(turn);
    const float s = std::sin(turn);
    CHECK(mid.uv[0].x == doctest::Approx(((-0.5f * c) + (0.5f * s)) * scale + 0.5f).epsilon(1e-3));
    CHECK(mid.uv[0].y == doctest::Approx(((-0.5f * s) - (0.5f * c)) * scale + 0.5f).epsilon(1e-3));
    CHECK(ow::ui::cooldownStar(999, 1.0f).alpha == doctest::Approx(0.0f).epsilon(1e-2));
    // A quarter of the way: the texture's top left corner turned to the top right (-90 degrees).
    const auto edge = ow::ui::cooldownEdge(0.25f, 1.0f);
    CHECK(edge[0].x == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(edge[0].y == doctest::Approx(1.0f).epsilon(1e-4));
    CHECK(edge[1].x == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(edge[1].y == doctest::Approx(0.0f).epsilon(1e-4));
}

// A Cooldown's sweep lies over its own regions, through the frame's effective scale as they are (T-0427: it was placed
// in the frame's own scale); nothing before SetCooldown, and the star in place of the sweep once it is over.
TEST_CASE("ui draw: a Cooldown's sweep is placed as its regions are") {
    ActionUi ui;
    ui.files["t.toc"] = "t.xml";
    ui.files["t.xml"] = R"(<Ui>
  <Frame name="Scaled">
    <Size x="400" y="400"/>
    <Anchors><Anchor point="CENTER"/></Anchors>
    <Frames>
      <Cooldown name="Cd">
        <Size x="100" y="100"/>
        <Anchors><Anchor point="CENTER"/></Anchors>
        <Layers><Layer level="BACKGROUND"><Texture name="$parentIcon" setAllPoints="true"/></Layer></Layers>
      </Cooldown>
    </Frames>
  </Frame>
</Ui>)";
    const std::string log = ui.load("t.toc");
    INFO(log);
    ow::ui::Frame* found = ui.registry.findFrame("Cd");
    REQUIRE(found != nullptr);
    CHECK(ui.eval("Scaled:SetScale(0.5) out = Cd:GetEffectiveScale()") == "0.5");
    ow::ui::Frame& cd = *found;
    const ow::ui::Screen screen{.width = 1024.0f, .height = 768.0f};
    ow::ui::DrawList list;
    const auto sweeps = [&] {
        list.collect(ui.registry, screen);
        return std::ranges::count_if(list.items(), [](const ow::ui::DrawItem& i) { return i.region == nullptr; });
    };
    CHECK(sweeps() == 0); // no SetCooldown yet
    cd.cooldown = {.startMs = 0, .durationMs = 1000, .elapsedMs = 250, .set = true};
    list.collect(ui.registry, screen);
    const auto items = list.items();
    const auto icon = std::ranges::find_if(items, [](const ow::ui::DrawItem& i) { return i.region != nullptr; });
    const auto sweep = std::ranges::find_if(items, [](const ow::ui::DrawItem& i) { return i.region == nullptr; });
    REQUIRE(icon != items.end());
    REQUIRE(sweep != items.end());
    CHECK(sweep->rect.left == doctest::Approx(icon->rect.left));
    CHECK(sweep->rect.right == doctest::Approx(icon->rect.right));
    CHECK(sweep->rect.top == doctest::Approx(icon->rect.top));
    CHECK(sweep->rect.right - sweep->rect.left == doctest::Approx(50.0f)); // 100 at scale 0.5
    CHECK(sweep->sweepFrom == doctest::Approx(0.25f));
    cd.cooldown.finishing = true;
    list.collect(ui.registry, screen);
    const auto star = std::ranges::find_if(list.items(), [](const ow::ui::DrawItem& i) { return i.region == nullptr; });
    REQUIRE(star != list.items().end());
    CHECK(star->texture == "interface\\cooldown\\star4.blp");
    CHECK(star->additive);
}
