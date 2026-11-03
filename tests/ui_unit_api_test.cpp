/// @file ui_unit_api_test.cpp
/// The unit functions and events from the objects (T-0327): the client's unit tokens (0x0060ABF0), what
/// UnitHealth/UnitPower/UnitLevel/... answer for a unit, and the field events of the watched units
/// (0x00614190). docs/re/ui.md "Units".
#include "ui_fixture.hpp"

#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"

#include <doctest/doctest.h>

#include <map>
#include <string>

using ow::test::UiFixture;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kPlayer = 0x0000000000000011ull;
constexpr std::uint64_t kWolf = 0xF130000299000022ull;
constexpr std::uint64_t kPet = 0xF140000001000033ull;

// A world with the player (a level 10 male human warrior: rage) and a level 12 wolf (mana 0) it can attack.
struct FakeWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::uint64_t self = kPlayer, targetGuid = 0, mouseoverGuid = 0;
    std::map<std::uint64_t, std::string> names{{kPlayer, "Arthas"}, {kWolf, "Young Wolf"}, {kPet, "Wolfie"}};
    ow::net::CreatureName wolfRecord = [] {
        ow::net::CreatureName r;
        r.entry = 299;
        r.found = true;
        r.name = "Young Wolf";
        return r;
    }();

    FakeWorld() {
        add(kPlayer, ow::net::ObjectTypeId::Player);
        set(kPlayer, uf::UNIT_FIELD_BYTES_0, 1u | (1u << 8) | (0u << 16) | (1u << 24)); // human warrior male, rage
        set(kPlayer, uf::UNIT_FIELD_HEALTH, 180);
        set(kPlayer, uf::UNIT_FIELD_MAXHEALTH, 200);
        set(kPlayer, uf::UNIT_FIELD_POWER1 + 1, 250); // 25 rage
        set(kPlayer, uf::UNIT_FIELD_MAXPOWER1 + 1, 1000);
        set(kPlayer, uf::UNIT_FIELD_LEVEL, 10);
        add(kWolf, ow::net::ObjectTypeId::Unit);
        set(kWolf, uf::UNIT_FIELD_HEALTH, 90);
        set(kWolf, uf::UNIT_FIELD_MAXHEALTH, 100);
        set(kWolf, uf::UNIT_FIELD_LEVEL, 12);
        set(kWolf, uf::UNIT_FIELD_TARGET, static_cast<std::uint32_t>(kPlayer));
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

    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return self; }
    std::uint64_t target() const override { return targetGuid; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return mouseoverGuid; }
    std::string_view name(const ow::object::Object& unit) const override {
        const auto it = names.find(unit.guid());
        return it != names.end() ? std::string_view(it->second) : std::string_view();
    }
    // The wolf hates us (1), we are hostile to it (1); anyone to itself friendly (4), else neutral.
    int reaction(const ow::object::Object& unit, const ow::object::Object& other) const override {
        if (unit.guid() == other.guid()) {
            return 4;
        }
        return (unit.guid() == kWolf || other.guid() == kWolf) ? 1 : 3;
    }
    bool canAttack(const ow::object::Object& unit, const ow::object::Object& other) const override {
        return unit.guid() == kPlayer && other.guid() == kWolf;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& unit) const override {
        return unit.guid() == kWolf ? &wolfRecord : nullptr;
    }
};

struct UnitUi : UiFixture {
    FakeWorld world;
    UnitUi() {
        script->registerGameApi();
        script->environment.classes = {
            {.id = 1, .name = "Warrior", .female = "", .male = "Warrior", .file = "WARRIOR"},
        };
        script->environment.races = {
            {
                .id = 1,
                .name = "Human",
                .female = "",
                .male = "",
                .file = "Human",
                .factionGroup = "Alliance",
                .factionName = "Alliance",
            },
        };
        script->environment.character = {.name = "Arthas", .race = 1, .classId = 1, .sex = 0, .level = 10};
        script->environment.world = &world;
    }
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
};

} // namespace

TEST_CASE("unit tokens resolve as the client's 0x0060ABF0") {
    FakeWorld w;
    w.targetGuid = kWolf;
    using ow::ui::resolveUnit;
    CHECK(resolveUnit(w, "player").guid == kPlayer);
    CHECK(resolveUnit(w, "PLAYER").guid == kPlayer); // any case
    CHECK(resolveUnit(w, "target").guid == kWolf);
    CHECK(resolveUnit(w, "targettarget").guid == kPlayer); // the wolf's UNIT_FIELD_TARGET
    CHECK(resolveUnit(w, "target-target").guid == kPlayer);
    CHECK(resolveUnit(w, "playertarget").guid == kWolf); // our own target is the UI's
    // A valid token naming nobody is the client's 0xFFFFFFFFFFFFFFFE; text that is no token is not valid.
    CHECK(resolveUnit(w, "pet").valid);
    CHECK(resolveUnit(w, "pet").guid == ow::ui::kNoUnit);
    CHECK(resolveUnit(w, "party1").guid == ow::ui::kNoUnit);
    CHECK(resolveUnit(w, "mouseover").guid == ow::ui::kNoUnit);
    CHECK(resolveUnit(w, "none").guid == ~0ull);
    CHECK(!resolveUnit(w, "nobody").valid);
    CHECK(!resolveUnit(w, "targetpet").valid); // "pet" only after ourselves or the group
    // A name: the player's (whole, any case), with suffixes after a dash.
    CHECK(resolveUnit(w, "arthas").guid == kPlayer);
    CHECK(resolveUnit(w, "Arthas-target").guid == kWolf);
    // The pet: our charm, else our summon.
    w.add(kPet, ow::net::ObjectTypeId::Unit);
    w.set(kPlayer, uf::UNIT_FIELD_SUMMON, static_cast<std::uint32_t>(kPet));
    w.set(kPlayer, uf::UNIT_FIELD_SUMMON + 1, static_cast<std::uint32_t>(kPet >> 32));
    CHECK(resolveUnit(w, "pet").guid == kPet);
    CHECK(resolveUnit(w, "Wolfie").guid == kPet);
    CHECK(ow::ui::unitTokens(w, kPet) == std::vector<std::string>{"pet"});
    CHECK(ow::ui::unitTokens(w, kWolf) == std::vector<std::string>{"target"});
}

TEST_CASE("unit functions answer from the objects") {
    UnitUi ui;
    ui.world.targetGuid = kWolf;
    CHECK(ui.eval("out = UnitHealth('player') .. '/' .. UnitHealthMax('player')") == "180/200");
    // Rage is kept in tenths (0x00AF5220); the warrior's bar type is 1.
    CHECK(ui.eval("out = UnitPower('player') .. '/' .. UnitPowerMax('player')") == "25/100");
    CHECK(ui.eval("local t, s = UnitPowerType('player') out = t .. s") == "1RAGE");
    CHECK(ui.eval("out = UnitPower('player', 9)") == "0"); // a type past 7
    CHECK(ui.eval("out = UnitPower('target', 1)") == "0"); // another's other type
    CHECK(ui.eval("out = UnitName('target')") == "Young Wolf");
    CHECK(ui.eval("out = UnitName('player')") == "Arthas");
    CHECK(ui.eval("out = tostring(UnitName('focus'))") == "nil");
    CHECK(ui.eval("out = UnitLevel('target')") == "12");
    CHECK(ui.eval("out = UnitReaction('target', 'player')") == "2");
    CHECK(ui.eval("out = tostring(UnitIsEnemy('target', 'player'))") == "1");
    CHECK(ui.eval("out = tostring(UnitIsFriend('player', 'target'))") == "nil");
    CHECK(ui.eval("out = tostring(UnitIsFriend('player', 'player'))") == "1");
    CHECK(ui.eval("out = tostring(UnitCanAttack('player', 'target'))") == "1");
    CHECK(ui.eval("out = tostring(UnitIsPlayer('target')) .. tostring(UnitIsPlayer('player'))") == "nil1");
    CHECK(ui.eval("out = tostring(UnitExists('target')) .. tostring(UnitExists('pet'))") == "1nil");
    CHECK(ui.eval("out = tostring(UnitIsUnit('targettarget', 'player'))") == "1");
    CHECK(ui.eval("out = UnitGUID('target')") == "0xF130000299000022");
    CHECK(ui.eval("local n, f = UnitClass('player') out = n .. f") == "WarriorWARRIOR");
    CHECK(ui.eval("out = UnitSex('player')") == "2");
    CHECK(ui.eval("out = UnitClassification('target')") == "normal");
    // A boss (creature type flag 0x4, 0x00715D70) and a hostile unit ten levels above us show the skull.
    ui.world.wolfRecord.typeFlags = 0x4;
    CHECK(ui.eval("out = UnitLevel('target')") == "-1");
    ui.world.wolfRecord.typeFlags = 0;
    ui.world.set(kWolf, uf::UNIT_FIELD_LEVEL, 20);
    CHECK(ui.eval("out = UnitLevel('target')") == "-1");
    ui.world.wolfRecord.rank = 1;
    CHECK(ui.eval("out = UnitClassification('target')") == "elite");
    // Feign Death: the dead flag on someone else reads as dead with no health.
    ui.world.set(kWolf, uf::UNIT_DYNAMIC_FLAGS, 0x20);
    CHECK(ui.eval("out = UnitHealth('target') .. tostring(UnitIsDead('target'))") == "01");
    // With no world every unit is missing; "player" falls back to the selected character.
    ui.script->environment.world = nullptr;
    CHECK(ui.eval("out = UnitHealth('player') .. UnitLevel('player') .. tostring(UnitExists('player'))") == "010nil");
}

TEST_CASE("unit events: a watched unit's field changes fire once for each of its tokens") {
    FakeWorld w;
    ow::ui::UnitEventWatch watch;
    CHECK(watch.poll(w).empty()); // the first look takes the values as they are
    w.set(kPlayer, uf::UNIT_FIELD_HEALTH, 150);
    w.set(kPlayer, uf::UNIT_FIELD_POWER1 + 1, 300);
    w.set(kWolf, uf::UNIT_FIELD_HEALTH, 10); // not watched: no role
    auto events = watch.poll(w);
    REQUIRE(events.size() == 2);
    CHECK(events[0].name == "UNIT_HEALTH");
    CHECK(events[0].unit == "player");
    CHECK(events[1].name == "UNIT_RAGE");
    CHECK(watch.poll(w).empty()); // nothing changed since
    // The target starts from its values when it gets the role; a change then fires for "target".
    w.targetGuid = kWolf;
    CHECK(watch.poll(w).empty());
    w.set(kWolf, uf::UNIT_FIELD_MAXHEALTH, 120);
    w.set(kWolf, uf::UNIT_FIELD_TARGET + 1, 1); // one event for the GUID's two words
    events = watch.poll(w);
    REQUIRE(events.size() == 2);
    CHECK(events[0].name == "UNIT_TARGET");
    CHECK(events[1].name == "UNIT_MAXHEALTH");
    CHECK(events[1].unit == "target");
    // Written with the same value: no change, no event (0x004D5150 compares).
    w.set(kWolf, uf::UNIT_FIELD_MAXHEALTH, 120);
    CHECK(watch.poll(w).empty());
}

TEST_CASE("unit events: a player's visible items changing is UNIT_INVENTORY_CHANGED, once") {
    FakeWorld w;
    ow::ui::UnitEventWatch watch;
    CHECK(watch.poll(w).empty());
    w.set(kPlayer, static_cast<std::uint16_t>(uf::PLAYER_VISIBLE_ITEM_1_ENTRYID + 30), 25);   // main hand
    w.set(kPlayer, static_cast<std::uint16_t>(uf::PLAYER_VISIBLE_ITEM_1_ENTRYID + 32), 2488); // off hand
    const auto events = watch.poll(w);
    REQUIRE(events.size() == 1);
    CHECK(events[0].name == "UNIT_INVENTORY_CHANGED");
    CHECK(events[0].unit == "player");
}
