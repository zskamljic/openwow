/// @file ui_stat_api_test.cpp
/// The character stats (T-0348): UnitStat, UnitArmor, UnitAttackPower, the ratings and chances, from the update
/// fields as the client's functions read them; HasPetUI. The data test's expected values are the original client's
/// answers for Owcastbar (a level 10 human mage) with the same fields. docs/re/paperdoll.md "Stats".
#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/db/database.hpp"
#include "ow/net/query.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/stat_api.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <bit>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

using ow::test::UiFixture;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kPlayer = 0x0000000000000011ull;
constexpr std::uint64_t kWolf = 0xF130000299000022ull;
constexpr std::uint64_t kImp = 0xF140000001000033ull;

std::uint32_t bits(float f) { return std::bit_cast<std::uint32_t>(f); }

struct FakeWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    const ow::db::Database* db = nullptr;
    std::uint32_t weaponSkillLine = 0; // what SkillLineAbility_Find would answer for a weapon's spell
    std::unordered_map<std::uint32_t, std::uint32_t> skillLines; // a DBC test's per-spell skill lines
    std::unordered_map<std::uint32_t, ow::net::ItemStats> items; // the item cache TryOn reads
    std::vector<std::string> errors;                             // UI_ERROR_MESSAGE keys

    FakeWorld() {
        add(kPlayer, ow::net::ObjectTypeId::Player);
        set(kPlayer, uf::UNIT_FIELD_BYTES_0, 1u | (1u << 8) | (1u << 24)); // human warrior, rage
        set(kPlayer, uf::UNIT_FIELD_LEVEL, 10);
        add(kWolf, ow::net::ObjectTypeId::Unit);
        set(kWolf, uf::UNIT_FIELD_LEVEL, 12);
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
    void setGuid(std::uint64_t guid, std::uint16_t field, std::uint64_t value) {
        set(guid, field, static_cast<std::uint32_t>(value));
        set(guid, static_cast<std::uint16_t>(field + 1), static_cast<std::uint32_t>(value >> 32));
    }

    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kPlayer; }
    std::uint64_t target() const override { return kWolf; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object&) const override { return {}; }
    int reaction(const ow::object::Object&, const ow::object::Object&) const override { return 4; }
    bool canAttack(const ow::object::Object&, const ow::object::Object&) const override { return false; }
    std::unordered_map<std::uint64_t, ow::net::CreatureName> creatures; // creature records by unit
    std::vector<std::string> sent;                                      // the skill frame's packets
    const ow::net::CreatureName* creature(const ow::object::Object& unit) const override {
        const auto it = creatures.find(unit.guid());
        return it != creatures.end() ? &it->second : nullptr;
    }
    void unlearnSkill(std::uint32_t skill) override { sent.push_back("unlearn " + std::to_string(skill)); }
    void buySkillStep(std::uint32_t skill) override { sent.push_back("step " + std::to_string(skill)); }
    void buySkillRanks(std::span<const std::pair<std::uint32_t, std::uint32_t>> ups) override {
        sent.push_back("ranks " + std::to_string(ups.size()));
    }
    const ow::db::Database* database() const override { return db; }
    std::uint32_t spellSkillLine(std::uint32_t spell) const override {
        const auto it = skillLines.find(spell);
        return it != skillLines.end() ? it->second : weaponSkillLine;
    }
    const ow::net::ItemStats* item(std::uint32_t entry) const override {
        const auto it = items.find(entry);
        return it == items.end() ? nullptr : &it->second;
    }
    const ow::net::ItemStats* cachedItem(std::uint32_t entry) const override { return item(entry); }
    void postChatLine(const ow::ui::ChatLineView& line) override {
        if (line.origin == ow::ui::ChatLineView::Origin::ChatError) {
            errors.push_back(line.notice);
        }
    }
};

struct StatUi : UiFixture {
    FakeWorld world;
    StatUi() : UiFixture(ow::ui::kGameFrameTypes) {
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

TEST_CASE("stats: the unit functions read the unit's fields") {
    StatUi ui;
    auto& w = ui.world;
    // Strength 109 with +10 and -3; a negative stamina shows as 0 (the client's clamp).
    w.set(kPlayer, uf::UNIT_FIELD_STAT0, 109);
    w.set(kPlayer, uf::UNIT_FIELD_POSSTAT0, 10);
    w.set(kPlayer, uf::UNIT_FIELD_NEGSTAT0, static_cast<std::uint32_t>(-3));
    w.set(kPlayer, uf::UNIT_FIELD_STAT0 + 2, static_cast<std::uint32_t>(-5));
    CHECK(ui.eval("out = table.concat({UnitStat('player', 1)}, ',')") == "109,109,10,-3");
    CHECK(ui.eval("out = table.concat({UnitStat('player', 3)}, ',')") == "-5,0,0,0");
    CHECK(ui.eval("out = table.concat({UnitStat('focus', 1)}, ',')") == "0,0,0,0");
    CHECK(ui.eval("UnitStat('player', 6)").find("Invalid stat index in UnitStat") != std::string::npos);
    CHECK(ui.eval("UnitStat('player')").find("Usage: UnitStat(\"unit\", statIndex)") != std::string::npos);
    // Fire resistance 20 with +5: the active player's base, total and buffs; another unit's total only.
    w.set(kPlayer, uf::UNIT_FIELD_RESISTANCES + 2, 20);
    w.set(kPlayer, uf::UNIT_FIELD_RESISTANCEBUFFMODSPOSITIVE + 2, 5);
    w.set(kWolf, uf::UNIT_FIELD_RESISTANCES + 2, 30);
    CHECK(ui.eval("out = table.concat({UnitResistance('player', 2)}, ',')") == "15,20,5,0");
    CHECK(ui.eval("out = table.concat({UnitResistance('target', 2)}, ',')") == "30,30,0,0");
    CHECK(ui.eval("UnitResistance('player', 7)").find("Invalid resistance index") != std::string::npos);
    // Attack power times 1 + the multiplier, rounded to even: 100 * 1.25 = 125, 10 * 1.25 = 12.5 -> 12,
    // -6 * 1.25 = -7.5 -> -8.
    w.set(kPlayer, uf::UNIT_FIELD_ATTACK_POWER, 100);
    w.set(kPlayer, uf::UNIT_FIELD_ATTACK_POWER_MODS, 10u | (static_cast<std::uint32_t>(0xFFFA) << 16));
    w.set(kPlayer, uf::UNIT_FIELD_ATTACK_POWER_MULTIPLIER, bits(0.25f));
    CHECK(ui.eval("out = table.concat({UnitAttackPower('player')}, ',')") == "125,12,-8");
    // Damage: the four floats, then the player's physical bonuses; a creature's are 0, 0, 1.
    w.set(kPlayer, uf::UNIT_FIELD_MINDAMAGE, bits(43.5f));
    w.set(kPlayer, uf::UNIT_FIELD_MINDAMAGE + 1, bits(46.5f));
    w.set(kPlayer, uf::PLAYER_FIELD_MOD_DAMAGE_DONE_POS, 7);
    w.set(kPlayer, uf::PLAYER_FIELD_MOD_DAMAGE_DONE_PCT, bits(1.0f));
    CHECK(ui.eval("out = table.concat({UnitDamage('player')}, ',')") == "43.5,46.5,0,0,7,0,1");
    CHECK(ui.eval("out = table.concat({UnitDamage('target')}, ',')") == "0,0,0,0,0,0,1");
    // 1600 ms is 1.6000000759959 s (0.001f in extended precision); no off-hand weapon: nil.
    w.set(kPlayer, uf::UNIT_FIELD_BASEATTACKTIME, 1600);
    CHECK(ui.eval("local a, b = UnitAttackSpeed('player') out = string.format('%.13f %s', a, tostring(b))") ==
          "1.6000000759959 nil");
    // Talent points: the active player's.
    w.set(kPlayer, uf::PLAYER_CHARACTER_POINTS1, 3);
    w.set(kPlayer, uf::PLAYER_CHARACTER_POINTS1 + 1, 2);
    CHECK(ui.eval("out = table.concat({UnitCharacterPoints('player')}, ',')") == "3,2");
    CHECK(ui.eval("out = table.concat({UnitCharacterPoints('target')}, ',')") == "0,0");
}

TEST_CASE("stats: weapon skill values add the skill, temporary bonus and rating points") {
    using ow::ui::weaponSkillValues;
    // The whole points of ratings 0 + 20/21/22 are added to the skill's temporary bonus, not to its base.
    const auto ranged = weaponSkillValues(300, 5, 20, 22, false);
    CHECK(ranged.base == 300);
    CHECK(ranged.modifier == 47);
    const auto both = weaponSkillValues(300, 5, 20, 21, true);
    CHECK(both.base == 300);
    CHECK(both.modifier == 46);
    // Only UnitAttackBothHands raises the modifier to -base when the sum is negative (0x00610450).
    const auto clamped = weaponSkillValues(-10, 5, 0, 0, true);
    CHECK(clamped.base == -10);
    CHECK(clamped.modifier == 10);
    const auto unclamped = weaponSkillValues(-10, 5, 0, 0, false);
    CHECK(unclamped.base == -10);
    CHECK(unclamped.modifier == 5);
}

TEST_CASE("stats: UnitAttackBothHands and UnitRangedAttack read the skill slot") {
    StatUi ui;
    auto& w = ui.world;
    // Skill 162 with a value of 290, a permanent bonus of 10 and a temporary bonus of 5: 300 + 5.
    w.weaponSkillLine = 162;
    w.set(kPlayer, uf::PLAYER_SKILL_INFO_1_1, 162);
    w.set(kPlayer, uf::PLAYER_SKILL_INFO_1_1 + 1, 290);
    w.set(kPlayer, uf::PLAYER_SKILL_INFO_1_1 + 2, (10u << 16) | 5u);
    // Both hands push base then modifier (0x00610450), as does the ranged one (0x006107D0).
    CHECK(ui.eval("out = table.concat({UnitAttackBothHands('player')}, ',')") == "300,5,300,5");
    CHECK(ui.eval("out = table.concat({UnitRangedAttack('player')}, ',')") == "300,5");
    // An unrelated unit has no weapon skill; a unit we summoned answers level * 5 in the both-hands vtable,
    // but UnitRangedAttack requires a player.
    CHECK(ui.eval("out = table.concat({UnitAttackBothHands('target')}, ',')") == "0,0,0,0");
    CHECK(ui.eval("out = table.concat({UnitRangedAttack('target')}, ',')") == "0,0");
    w.setGuid(kWolf, uf::UNIT_FIELD_SUMMONEDBY, kPlayer);
    CHECK(ui.eval("out = table.concat({UnitAttackBothHands('target')}, ',')") == "60,0,60,0");
    CHECK(ui.eval("out = table.concat({UnitRangedAttack('target')}, ',')") == "0,0");
    CHECK(ui.eval("UnitAttackBothHands()").find("Usage: UnitAttackBothHands") != std::string::npos);
    CHECK(ui.eval("UnitRangedAttack()").find("Usage: UnitRangedAttack") != std::string::npos);
}

TEST_CASE("stats: the player functions read the active player's fields") {
    StatUi ui;
    auto& w = ui.world;
    w.set(kPlayer, uf::PLAYER_DODGE_PERCENTAGE, bits(4.5f));
    w.set(kPlayer, uf::PLAYER_FIELD_COMBAT_RATING_1 + 5, 12);
    w.set(kPlayer, uf::PLAYER_FIELD_MOD_DAMAGE_DONE_POS + 1, 30);
    w.set(kPlayer, uf::PLAYER_FIELD_MOD_DAMAGE_DONE_NEG + 1, static_cast<std::uint32_t>(-4));
    w.set(kPlayer, uf::PLAYER_EXPERTISE, 10);
    w.set(kPlayer, uf::PLAYER_FIELD_MOD_TARGET_RESISTANCE, 15);
    CHECK(ui.eval("out = GetDodgeChance()") == "4.5");
    CHECK(ui.eval("out = GetCombatRating(6)") == "12");
    CHECK(ui.eval("GetCombatRating(26)").find("ratingIndex is in the range 1 .. 25") != std::string::npos);
    CHECK(ui.eval("out = GetMaxCombatRatingBonus(15) .. ' ' .. GetMaxCombatRatingBonus(1)") == "33.000001311302 -1");
    CHECK(ui.eval("out = GetSpellBonusDamage(2)") == "26");
    CHECK(ui.eval("out = table.concat({GetExpertisePercent()}, ',')") == "2.5,0");
    CHECK(ui.eval("out = GetSpellPenetration()") == "-15");
    // A warrior's rage: no mana regeneration; the power's own is -12.5 + the flat modifier + 0.001.
    CHECK(ui.eval("out = table.concat({GetManaRegen()}, ',')") == "0,0");
    CHECK(ui.eval("local a, b = GetPowerRegen() out = string.format('%.10f %.10f', a, b)") ==
          "-12.4990000000 0.0010000000");
    // Without the world every answer is the no-player one.
    ui.script->environment().world = nullptr;
    CHECK(ui.eval("out = GetCombatRating(6) .. GetDodgeChance()") == "00");
}

TEST_CASE("stats: HasPetUI answers for a pet with a pet number, twice for a hunter's") {
    StatUi ui;
    auto& w = ui.world;
    CHECK(ui.eval("out = table.concat({tostring(HasPetUI()), tostring(select(2, HasPetUI()))}, ',')") == "nil,nil");
    w.add(kImp, ow::net::ObjectTypeId::Unit);
    w.setGuid(kPlayer, uf::UNIT_FIELD_SUMMON, kImp);
    w.setGuid(kImp, uf::UNIT_FIELD_CREATEDBY, kPlayer);
    CHECK(ui.eval("local a, b = HasPetUI() out = tostring(a) .. ',' .. tostring(b)") == "nil,nil"); // no number
    w.set(kImp, uf::UNIT_FIELD_PETNUMBER, 7);
    CHECK(ui.eval("local a, b = HasPetUI() out = tostring(a) .. ',' .. tostring(b)") == "1,nil"); // a warrior's
    w.set(kPlayer, uf::UNIT_FIELD_BYTES_0, 1u | (3u << 8) | (2u << 24));                          // a hunter
    CHECK(ui.eval("local a, b = HasPetUI() out = tostring(a) .. ',' .. tostring(b)") == "1,1");
}

// Script_GetPetHappiness @ 0x005D3B00: FUN_0071F400 compares POWER5 against the record's 1/3 and 2/3
// thresholds, and the record's three floats (0.75, 1.0, 1.25) are multiplied by 100. Owhunt's boar's
// 75 points gave 1, 75 in the original client.
TEST_CASE("stats: GetPetHappiness steps with POWER5") {
    StatUi ui;
    auto& w = ui.world;
    const auto ask = [&] {
        return ui.eval("local state, damage = GetPetHappiness() out = tostring(state) .. '|' .. tostring(damage)");
    };
    CHECK(ask() == "nil|0");

    w.add(kImp, ow::net::ObjectTypeId::Unit);
    w.setGuid(kPlayer, uf::UNIT_FIELD_SUMMON, kImp);
    w.setGuid(kImp, uf::UNIT_FIELD_CREATEDBY, kPlayer);
    w.set(kImp, uf::UNIT_FIELD_PETNUMBER, 7);
    w.set(kPlayer, uf::UNIT_FIELD_BYTES_0, 1u | (3u << 8) | (2u << 24)); // a hunter
    for (const auto& [power, expected] : {
             std::pair{0U, "1|75"},
             std::pair{333333U, "2|100"},
             std::pair{666666U, "3|125"},
             std::pair{1000000U, "3|125"},
         }) {
        w.set(kImp, uf::UNIT_FIELD_POWER5, power);
        CHECK(ask() == expected);
    }
}

TEST_CASE("stats: weapon skills with a weapon in each hand, against the client's DBC" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    StatUi ui;
    auto& w = ui.world;
    w.db = &db;
    // Spell.dbc's first passive weapon rows: 201 (sword, skill 43) and 196 (axe, skill 44); 203 (unarmed,
    // skill 162) is what ItemSubClass.dbc's flag-4 row gives an empty hand (0x006337C0).
    w.skillLines = {{201, 43}, {196, 44}, {203, 162}};
    const auto setSkill = [&](int slot, std::uint32_t skill, std::uint32_t value, std::uint32_t temporary) {
        w.set(kPlayer, static_cast<std::uint16_t>(uf::PLAYER_SKILL_INFO_1_1 + slot * 3), skill);
        w.set(kPlayer, static_cast<std::uint16_t>(uf::PLAYER_SKILL_INFO_1_1 + slot * 3 + 1), value);
        w.set(kPlayer, static_cast<std::uint16_t>(uf::PLAYER_SKILL_INFO_1_1 + slot * 3 + 2), temporary);
    };
    setSkill(0, 43, 300, 5);
    setSkill(1, 44, 150, 0);
    setSkill(2, 162, 1, 0);
    const auto both = [&] { return ui.eval("out = table.concat({UnitAttackBothHands('player')}, ',')"); };
    // Empty hands and an empty ranged slot all use the unarmed spell's skill line (spell 203, line 162).
    CHECK(both() == "1,0,1,0");
    CHECK(ui.eval("out = table.concat({UnitRangedAttack('player')}, ',')") == "1,0");
    // Item 25 is a sword (class 2, subclass 7 -> spell 201); item 37 an axe (subclass 0 -> spell 196).
    constexpr std::uint64_t kSword = 0xFF00000000000044ull;
    constexpr std::uint64_t kAxe = 0xFF00000000000055ull;
    w.add(kSword, ow::net::ObjectTypeId::Item);
    w.set(kSword, uf::OBJECT_FIELD_ENTRY, 25);
    w.add(kAxe, ow::net::ObjectTypeId::Item);
    w.set(kAxe, uf::OBJECT_FIELD_ENTRY, 37);
    w.setGuid(kPlayer, uf::PLAYER_FIELD_INV_SLOT_HEAD + 15 * 2, kSword);
    w.setGuid(kPlayer, uf::PLAYER_FIELD_INV_SLOT_HEAD + 16 * 2, kAxe);
    CHECK(both() == "300,5,150,0");
    CHECK(ui.eval("out = table.concat({UnitRangedAttack('player')}, ',')") == "1,0");
}

TEST_CASE("stats: ratings and chances through the game tables, as the original answers" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    StatUi ui;
    auto& w = ui.world;
    w.db = &db;
    // Owcastbar: a level 10 human mage with agility 22, stamina 25, intellect 34, spirit 37, crit ratings of 3.
    w.set(kPlayer, uf::UNIT_FIELD_BYTES_0, 1u | (8u << 8) | (1u << 16));
    for (const auto& [i, v] : {std::pair{0, 21}, {1, 22}, {2, 25}, {3, 34}, {4, 37}}) {
        w.set(kPlayer, static_cast<std::uint16_t>(uf::UNIT_FIELD_STAT0 + i), static_cast<std::uint32_t>(v));
    }
    w.set(kPlayer, uf::UNIT_FIELD_RESISTANCES, 65);
    w.set(kPlayer, uf::PLAYER_FIELD_COMBAT_RATING_1 + 8, 3);
    const auto num = [&](const std::string& expr) { return ui.eval("out = string.format('%.14g', " + expr + ")"); };
    CHECK(num("GetCombatRatingBonus(9)") == "5.5714239697105");
    CHECK(num("GetCritChanceFromAgility('player')") == "5.0006001256406");
    CHECK(num("GetSpellCritChanceFromIntellect('player')") == "4.7733001410961");
    CHECK(num("GetUnitHealthRegenRateFromSpirit('player')") == "5.5895530134439");
    CHECK(num("GetUnitManaRegenRateFromSpirit('player')") == "5.4938731354427");
    CHECK(ui.eval("out = table.concat({UnitArmor('player')}, ',')") == "65,65,65,0,0");
    // A mage gains 2 attack power a point of strength above 10 and none from agility (ChrClasses DamageBonusStat).
    CHECK(ui.eval("out = GetAttackPowerForStat(1, 50) .. ',' .. GetAttackPowerForStat(2, 50)") == "80,0");
    CHECK(ui.eval("out = tostring(UnitHasRelicSlot('player'))") == "nil");
}

TEST_CASE("PlayerModel: SetUnit keeps the unit and copies it when it is there; SetRotation is the facing") {
    StatUi ui;
    ui.files["Empty.toc"] = "";
    (void)ui.load("Empty.toc"); // a loader, which CreateFrame needs
    CHECK(ui.eval("local m = CreateFrame('PlayerModel', 'TestModel') m:SetRotation(0.61) out = m:GetFacing()") ==
          "0.61000001430511");
    const auto* frame = ui.registry.findFrame("TestModel");
    REQUIRE(frame != nullptr);
    CHECK(ui.eval("TestModel:SetUnit('nobody') out = 'ok'") == "ok"); // no unit: nothing kept
    CHECK(frame->model.unit == 0);
    CHECK(ui.eval("TestModel:SetUnit('player') out = 'ok'") == "ok");
    CHECK(frame->model.unit == kPlayer);
    CHECK(frame->model.unitSerial == 1);
    CHECK(ui.eval("TestModel:RefreshUnit() out = 'ok'") == "ok");
    CHECK(frame->model.unitSerial == 2);
    CHECK(ui.eval("TestModel:SetUnit('focus') out = 'ok'") == "ok"); // a token naming nobody: kept, not copied
    CHECK(frame->model.unit == ow::ui::kNoUnit);
    CHECK(frame->model.unitSerial == 2);
    CHECK(ui.eval("TestModel:SetUnit()").find("Usage: SetUnit(\"unit\")") != std::string::npos);
}

TEST_CASE("ui model: DressUpModel TryOn, Dress and Undress change only the copy's items") {
    StatUi ui;
    ui.files["Empty.toc"] = "";
    (void)ui.load("Empty.toc"); // a loader, which CreateFrame needs
    ow::net::ItemStats helm;
    helm.displayId = 1001;
    helm.inventoryType = 1; // INVTYPE_HEAD
    ow::net::ItemStats sword;
    sword.displayId = 1002;
    sword.inventoryType = 21; // INVTYPE_WEAPONMAINHAND
    ow::net::ItemStats cloak;
    cloak.inventoryType = 16; // INVTYPE_CLOAK, the client's component slot 10
    ow::net::ItemStats tabard;
    tabard.inventoryType = 19; // INVTYPE_TABARD, component slot 9
    ow::net::ItemStats offHand;
    offHand.inventoryType = 22; // INVTYPE_WEAPONOFFHAND
    ow::net::ItemStats ranged;
    ranged.inventoryType = 26; // INVTYPE_RANGEDRIGHT, which 0x005980D0 puts on the main-hand record
    ui.world.items.emplace(111, helm);
    ui.world.items.emplace(222, sword);
    ui.world.items.emplace(333, cloak);
    ui.world.items.emplace(444, tabard);
    ui.world.items.emplace(555, offHand);
    ui.world.items.emplace(666, ranged);

    CHECK(ui.eval("local m = CreateFrame('DressUpModel', 'DressMe') m:SetUnit('player') out = 'ok'") == "ok");
    const auto* frame = ui.registry.findFrame("DressMe");
    REQUIRE(frame != nullptr);
    CHECK(ui.eval("DressMe:TryOn('|cff0070dd|Hitem:111:0:0:0:0:0:0:0:80|h[Helm]|h|r') out = 'ok'") == "ok");
    CHECK(frame->model.dressItems[0] == 111u); // the copy's head slot
    CHECK(frame->model.dressSerial == 1);
    CHECK(frame->model.unit == kPlayer); // the unit it copied, and its serial, are untouched
    CHECK(frame->model.unitSerial == 1);
    CHECK(ui.eval("DressMe:TryOn(222) DressMe:TryOn(333) DressMe:TryOn(444) DressMe:TryOn(555) "
                  "DressMe:TryOn(666) out = 'ok'") == "ok");
    CHECK(frame->model.dressItems[15] == 666u); // ranged-right also uses the main-hand record
    CHECK(frame->model.dressItems[14] == 333u); // cape, not the tabard slot
    CHECK(frame->model.dressItems[18] == 444u); // tabard, not the cape slot
    CHECK(frame->model.dressItems[16] == 555u); // off hand
    CHECK(ui.eval("DressMe:Undress() out = 'ok'") == "ok");
    CHECK(frame->model.dressItems[0] == 0u);
    CHECK(frame->model.dressItems[14] == 0u);
    CHECK(frame->model.dressItems[18] == 0u);
    CHECK(frame->model.dressItems[15] == 0u);
    CHECK(frame->model.dressItems[16] == 0u);
    CHECK_FALSE(frame->model.dressItems[17].has_value()); // the ranged slot is not cleared
    CHECK(frame->model.dressSerial == 7);

    CHECK(ui.eval("DressMe:Dress() out = 'ok'") == "ok");
    for (const auto& dress : frame->model.dressItems) {
        CHECK_FALSE(dress.has_value()); // back to the unit's own items
    }
    CHECK(frame->model.dressSerial == 8);
    CHECK(ui.eval("DressMe:TryOn('enchant:5') DressMe:TryOn(nil) out = 'ok'") == "ok");
    CHECK(ui.world.errors == std::vector<std::string>{"ERR_NOT_EQUIPPABLE", "ERR_NOT_EQUIPPABLE"});
    CHECK(frame->model.dressSerial == 8); // the refused calls made no copy
    CHECK(ui.eval("local m = CreateFrame('PlayerModel', 'PlainModel') out = tostring(m.TryOn)") == "nil");
}

namespace {

/// Skill slot `slot`: id and step, value and maximum, temporary and permanent bonus (PLAYER_SKILL_INFO_1_1 + 3 *
/// slot, two shorts each).
void setSkill(FakeWorld& w, std::uint16_t slot, std::uint32_t skill, std::uint32_t step, std::uint32_t value,
              std::uint32_t max, std::uint32_t temporary = 0) {
    const auto field = static_cast<std::uint16_t>(uf::PLAYER_SKILL_INFO_1_1 + (3 * slot));
    w.set(kPlayer, field, skill | (step << 16));
    w.set(kPlayer, static_cast<std::uint16_t>(field + 1), value | (max << 16));
    w.set(kPlayer, static_cast<std::uint16_t>(field + 2), temporary);
}

} // namespace

// The skill frame's list (T-0617; orig: 0x005CD9B0 builds it, 0x005CD5E0 sorts it, 0x005CDE20 answers
// GetSkillLineInfo). For a human warrior (race 1, class 1), SkillRaceClassInfo.dbc's flags: Swords 43, Defense 95,
// Language: Common 98, First Aid 129 0x80; Arms 26 0x410 (value capped at 1); Mining 186 and Tailoring 197 0xA0
// (abandonable, shown once they have a value); GENERIC (DND) 183 0x492 (2: never shown). SkillLine categories: 6
// Weapon Skills, 7 Class Skills, 9 Secondary Skills, 10 Languages, 11 Professions, whose SkillLineCategory sort
// indices are 5, 2, 4, 7, 3.
TEST_CASE("skills: the skill frame's list, its headers and its lines, against the client's DBC" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    StatUi ui;
    auto& w = ui.world;
    w.db = &db;
    auto& lines = ui.script->environment().skillLines;
    setSkill(w, 0, 43, 0, 50, 50);
    setSkill(w, 1, 95, 0, 45, 50, 5);
    setSkill(w, 2, 98, 0, 300, 300);
    setSkill(w, 3, 26, 0, 1, 1);
    setSkill(w, 4, 129, 1, 1, 75);
    setSkill(w, 5, 186, 1, 0, 75);
    setSkill(w, 6, 197, 1, 5, 75);
    setSkill(w, 7, 183, 0, 1, 1);
    CHECK(lines.sync(w));
    CHECK_FALSE(lines.sync(w));
    ui.files["T.toc"] = "A.lua\n";
    ui.files["A.lua"] = "n = 0 local f = CreateFrame('Frame') f:RegisterEvent('SKILL_LINES_CHANGED') "
                        "f:SetScript('OnEvent', function() n = n + 1 end)";
    ui.load("T.toc");
    CHECK(ui.eval("out = GetNumSkillLines()") == "11");
    const std::string names = "local t = {} for i = 1, GetNumSkillLines() do local name, header = GetSkillLineInfo(i) "
                              "t[i] = name .. ',' .. tostring(header) end out = table.concat(t, '|')";
    CHECK(ui.eval(names) == "Class Skills,1|Arms,nil|Professions,1|Tailoring,nil|Secondary Skills,1|First Aid,nil|"
                            "Weapon Skills,1|Defense,nil|Swords,nil|Languages,1|Language: Common,nil");
    const auto line = [&](int i) {
        return ui.eval(std::format("local t = {{GetSkillLineInfo({0})}} local s = {{}} for i = 1, 12 do "
                                   "s[i] = tostring(t[i]) end out = select('#', GetSkillLineInfo({0})) .. ':' .. "
                                   "table.concat(s, ',')",
                                   i));
    };
    CHECK(line(1) == "12:Class Skills,1,1,0,0,0,0,nil,nil,nil,0,0");
    CHECK(line(2) == "13:Arms,nil,nil,1,0,0,1,nil,nil,nil,0,1");      // 0x400: capped at 1
    CHECK(line(4) == "13:Tailoring,nil,nil,5,0,0,75,1,nil,nil,0,1");  // 0x20 with a step: abandonable
    CHECK(line(8) == "13:Defense,nil,nil,45,0,5,50,nil,nil,nil,0,1"); // the temporary bonus is the modifier
    CHECK(line(12) == "13:nil,nil,nil,0,0,0,0,nil,nil,nil,0,0");      // past the list
    CHECK(ui.eval("out = select(13, GetSkillLineInfo(8))").starts_with("Higher defense"));

    // The selection is a skill: collapsing its header hides it (0), expanding every header shows it again.
    CHECK(ui.eval("SetSelectedSkill(9) out = GetSelectedSkill()") == "9");
    CHECK(ui.eval("CollapseSkillHeader(7) out = n .. ',' .. GetNumSkillLines() .. ',' .. GetSelectedSkill()") ==
          "1,9,0");
    // The hidden lines go last in the client's qsort order (by hand: 11 lines, pivot First Aid at 5; the scans stop
    // at the Weapon Skills header (6) and First Aid (5), 0..4 is pushed, 6..10 [Weapon Skills, Defense, Swords,
    // Languages, Language: Common] goes to shortsort, which moves the first hidden line, Defense, to the end, then
    // Swords): 10 is Swords, 11 Defense. The client reads past GetNumSkillLines too.
    CHECK(ui.eval("local name, h, e = GetSkillLineInfo(7) out = name .. ',' .. tostring(e) .. ',' .. "
                  "GetSkillLineInfo(8) .. ',' .. GetSkillLineInfo(10) .. ',' .. GetSkillLineInfo(11)") ==
          "Weapon Skills,nil,Languages,Swords,Defense");
    CHECK(ui.eval("ExpandSkillHeader(0) out = n .. ',' .. GetNumSkillLines() .. ',' .. GetSelectedSkill()") ==
          "2,11,9");
    CHECK(ui.eval("CollapseSkillHeader(0) out = GetNumSkillLines()") == "5");
    CHECK(ui.eval("ExpandSkillHeader(0) out = GetNumSkillLines()") == "11");

    // Skill points: Defense has room (45 of 50), Swords has none. No SkillCostsData for either: a point costs 0,
    // so AcceptSkillUps has nothing to send (the client tests the pending cost, 0x00C22B00).
    CHECK(ui.eval("n = 0 AddSkillUp(8) out = n .. ',' .. select(5, GetSkillLineInfo(8))") == "1,1");
    CHECK(ui.eval("AddSkillUp(9) out = n .. ',' .. select(5, GetSkillLineInfo(9))") == "1,0");
    CHECK(ui.eval("AcceptSkillUps() RemoveSkillUp(8) out = n .. ',' .. select(5, GetSkillLineInfo(8))") == "2,0");
    // CancelSkillUps drops the points and always fires (0x005CD820); the adjusted points are the player's
    // PLAYER_CHARACTER_POINTS2 less the pending cost, here 0 (0x005CE540).
    CHECK(ui.eval("AddSkillUp(8) CancelSkillUps() out = n .. ',' .. select(5, GetSkillLineInfo(8))") == "4,0");
    CHECK(ui.eval("CancelSkillUps() out = n") == "5");
    w.set(kPlayer, uf::PLAYER_CHARACTER_POINTS2, 7);
    CHECK(ui.eval("out = GetAdjustedSkillPoints()") == "7");
    CHECK(ui.eval("BuySkillTier(6) AbandonSkill(4) out = ''") == ""); // First Aid sells no step (no flag 8 or 4)
    CHECK(w.sent == std::vector<std::string>{"unlearn 197"});

    // A value changing rebuilds the list: every header expanded, no points pending.
    CHECK(
        ui.eval(
            "CollapseSkillHeader(1) AddSkillUp(7) out = GetNumSkillLines() .. ',' .. select(5, GetSkillLineInfo(7))") ==
        "10,1");
    setSkill(w, 0, 43, 0, 51, 55);
    CHECK(lines.sync(w));
    CHECK(ui.eval("out = GetNumSkillLines() .. ',' .. select(5, GetSkillLineInfo(8))") == "11,0");
    CHECK(ui.eval("out = select(4, GetSkillLineInfo(9))") == "51");
}

// GetPetExperience, GetPetFoodTypes, UnitCreatureFamily (T-0617; orig: 0x005D3A20, 0x005D3BD0, 0x00611820): the
// hunter pet's experience fields; CreatureFamily.dbc's pet food mask over ItemPetFood.dbc (Wolf 1: 0x1, Meat;
// Bear 4: 0x3F, Meat .. Fruit) and its name. GetTimeToWellRested is IsMacClient's function (0x00510B90): nil.
TEST_CASE("pet paper doll: experience, food types and creature family" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    StatUi ui;
    auto& w = ui.world;
    w.db = &db;
    const std::string ask = "out = table.concat({GetPetExperience()}, ',') .. '|' .. "
                            "table.concat({GetPetFoodTypes()}, ',') .. '|' .. tostring(UnitCreatureFamily('target'))";
    CHECK(ui.eval(ask) == "0,0||nil");
    CHECK(ui.eval("out = tostring(GetTimeToWellRested())") == "nil");

    w.creatures[kWolf].family = 1;
    CHECK(ui.eval(ask) == "0,0||Wolf"); // the target's family; no pet yet
    w.add(kImp, ow::net::ObjectTypeId::Unit);
    w.setGuid(kPlayer, uf::UNIT_FIELD_SUMMON, kImp);
    w.setGuid(kImp, uf::UNIT_FIELD_CREATEDBY, kPlayer);
    w.set(kImp, uf::UNIT_FIELD_PETNUMBER, 7);
    w.set(kImp, uf::UNIT_FIELD_PETEXPERIENCE, 120);
    w.set(kImp, uf::UNIT_FIELD_PETNEXTLEVELEXP, 900);
    w.creatures[kImp].family = 4;
    CHECK(ui.eval(ask) == "0,0||Wolf");                                  // a warrior's pet is no hunter pet
    w.set(kPlayer, uf::UNIT_FIELD_BYTES_0, 1u | (3u << 8) | (2u << 24)); // a hunter
    CHECK(ui.eval(ask) == "120,900|Meat,Fish,Cheese,Bread,Fungus,Fruit|Wolf");
    CHECK(ui.eval("out = tostring(UnitCreatureFamily('player'))") == "nil");
    CHECK(ui.eval("UnitCreatureFamily()").starts_with("error: "));
}
