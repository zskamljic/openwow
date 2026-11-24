/// @file ui_unit_api_test.cpp
/// The unit functions and events from the objects (T-0327): the client's unit tokens (0x0060ABF0), what
/// UnitHealth/UnitPower/UnitLevel/... answer for a unit, and the field events of the watched units
/// (0x00614190). docs/re/ui.md "Units".
#include "ui_fixture.hpp"

#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"

#include <doctest/doctest.h>

#include <array>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

using ow::test::UiFixture;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kPlayer = 0x0000000000000011ull;
constexpr std::uint64_t kWolf = 0xF130000299000022ull;
constexpr std::uint64_t kPet = 0xF140000001000033ull;
constexpr std::uint64_t kAuraMate = 0x0000000000000055ull;

// A world with the player (a level 10 male human warrior: rage) and a level 12 wolf (mana 0) it can attack.
struct FakeWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::uint64_t self = kPlayer, targetGuid = 0, mouseoverGuid = 0;
    std::map<std::uint64_t, std::string> names{{kPlayer, "Arthas"}, {kWolf, "Young Wolf"}, {kPet, "Wolfie"}};
    std::array<ow::net::PartyMember, 4> party{};
    std::map<std::uint64_t, std::string> playerNames;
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
    std::span<const ow::net::PartyMember> partyMembers() const override { return party; }
    std::string_view playerName(std::uint64_t guid) const override {
        const auto it = playerNames.find(guid);
        return it != playerNames.end() ? std::string_view(it->second) : std::string_view();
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
    // The auras: the wolf has one buff and one debuff, found by index or name; the query is kept to look at.
    mutable ow::ui::AuraQuery asked;
    mutable std::string askedName, askedRank;
    bool playerCancelable = true;
    std::vector<std::string> canceled;
    std::vector<std::uint64_t> auraPackets;
    std::optional<ow::ui::AuraView> aura(const ow::object::Object& unit,
                                         const ow::ui::AuraQuery& query) const override {
        asked = query;
        askedName = query.name.value_or("<none>");
        askedRank = query.rank.value_or("<none>");
        if (unit.guid() == kPlayer &&
            ((query.index == 0 && (query.filter & ow::ui::AuraQuery::Cancelable) != 0) || query.name == "Renew")) {
            ow::ui::AuraView view;
            view.spellId = 139;
            view.name = "Renew";
            view.slot = 7;
            view.cancelable = playerCancelable;
            return view;
        }
        if (unit.guid() != kWolf) {
            return std::nullopt;
        }
        ow::ui::AuraView view;
        if ((query.filter & ow::ui::AuraQuery::Harmful) != 0 && (query.index == 0 || query.name == "Frost Nova")) {
            view.spellId = 122;
            view.name = "Frost Nova";
            view.rank = "Rank 1";
            view.icon = "Interface\\Icons\\Spell_Frost_FrostNova";
            view.debuffType = "Magic";
            view.duration = 8.0;
            view.expiration = 108.5;
            view.caster = kPlayer;
            return view;
        }
        if ((query.filter & ow::ui::AuraQuery::Helpful) != 0 && query.index == 0) {
            view.spellId = 6947;
            view.name = "Curse of the Bleakheart";
            view.count = 3;
            view.caster = kPet; // no token: the pet is not ours here
            view.stealable = true;
            view.consolidate = true;
            return view;
        }
        return std::nullopt;
    }
    // A party member out of sight answers from its stats record (0x006147C0).
    mutable ow::ui::AuraQuery partyAsked;
    mutable std::uint64_t partyAskedGuid = 0;
    std::optional<ow::ui::AuraView> partyAura(std::uint64_t guid, const ow::ui::AuraQuery& query) const override {
        partyAsked = query;
        partyAskedGuid = guid;
        if (guid != kAuraMate || query.index != 0) {
            return std::nullopt;
        }
        ow::ui::AuraView view;
        view.spellId = 21562;
        view.name = "Prayer of Fortitude";
        view.count = 1;
        return view;
    }
    std::span<const std::uint64_t> auraUpdates() const override { return auraPackets; }
    void turnSpellOff(std::uint32_t spellId, int slot, bool tainted) override {
        canceled.push_back(std::to_string(spellId) + ":" + std::to_string(slot) + ":" + (tainted ? "1" : "0"));
    }
    const ow::net::CreatureName* creature(const ow::object::Object& unit) const override {
        return unit.guid() == kWolf ? &wolfRecord : nullptr;
    }
};

struct UnitUi : UiFixture {
    FakeWorld world;
    UnitUi() {
        script->registerGameApi();
        script->environment().classes = {
            {.id = 1, .name = "Warrior", .female = "", .male = "Warrior", .file = "WARRIOR"},
        };
        script->environment().races = {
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
        script->environment().character = {.name = "Arthas", .race = 1, .classId = 1, .sex = 0, .level = 10};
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

TEST_CASE("a party member's name resolves without an object (0x0060A630)") {
    constexpr std::uint64_t kMate = 0x0000000000000042ull;
    FakeWorld w;
    w.party[0].guid = kMate;
    w.party[0].status = 1;
    w.playerNames[kMate] = "Owgrpb";
    using ow::ui::resolveUnit;
    // The group list's name is enough: the original asks the party frame before the name cache or objects.
    CHECK(resolveUnit(w, "Owgrpb").guid == kMate);
    CHECK(resolveUnit(w, "owgrpb").guid == kMate);
    CHECK(resolveUnit(w, "party1").guid == kMate);
    CHECK(!resolveUnit(w, "nobody").valid);
    UnitUi ui;
    ui.world.party = w.party;
    ui.world.playerNames = w.playerNames;
    // The original pushes 1 or nil here (0x0060C920), not a Lua boolean.
    CHECK(ui.eval("out = tostring(UnitInParty('Owgrpb')) .. '/' .. tostring(UnitInParty('party1'))") == "1/1");
}

TEST_CASE("a unit out of sight: its name from the group list or the name cache, UnitInRange (T-0513)") {
    constexpr std::uint64_t kMate = 0x0000000000000042ull;
    constexpr std::uint64_t kNear = 0x0000000000000043ull;
    constexpr std::uint64_t kStranger = 0x0000000000000044ull;
    UnitUi ui;
    auto& w = ui.world;
    w.party[0] = {.name = "Owshield", .guid = kMate, .status = 1};
    w.party[1] = {.name = "Owplain", .guid = kNear, .status = 1};
    w.playerNames[kStranger] = "Faraway";
    // orig: 0x0060E740 asks the group record (0x00513CB0) when the object is not there, then the name cache.
    CHECK(ui.eval("out = UnitName('party1')") == "Owshield");
    w.targetGuid = kStranger;
    CHECK(ui.eval("out = UnitName('target')") == "Faraway");
    // UnitInRange (0x00612F10): only a group member we have, within 40 yards of our mover; else nil.
    CHECK(ui.eval("out = tostring(UnitInRange('party1'))") == "nil"); // not in sight
    const auto place = [&](std::uint64_t guid, float x) {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = guid;
        create.objectType = ow::net::ObjectTypeId::Player;
        create.movement = ow::net::MovementBlock{};
        create.movement->position = ow::net::Vec3{.x = x, .y = 0.0f, .z = 0.0f};
        w.manager.apply(create);
    };
    place(kPlayer, 0.0f);
    place(kNear, 39.0f);
    place(kMate, 41.0f);
    CHECK(ui.eval("out = tostring(UnitInRange('party2')) .. '/' .. tostring(UnitInRange('party1'))") == "1/nil");
    CHECK(ui.eval("out = tostring(UnitInRange('player'))") == "1");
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
    ui.script->environment().world = nullptr;
    CHECK(ui.eval("out = UnitHealth('player') .. UnitLevel('player') .. tostring(UnitExists('player'))") == "010nil");
}

TEST_CASE("UnitSelectionColor scales its bytes as 0x0060DA00") {
    // The original answered these digits for a hostile Kobold Tunneler and for "none" (2026-11-24, Owcastbar):
    // red is 255 * 0x3B80806E as a double, the other channels that product rounded to a float.
    UnitUi ui;
    const auto colour = [&](const std::string& unit) {
        return ui.eval("local r, g, b, a = UnitSelectionColor('" + unit +
                       "') out = string.format('%.17g %.17g %.17g %.17g', r, g, b, a)");
    };
    CHECK(colour("none") == "0 0 0.99999779462814331 0.99999779462814331");
    CHECK(colour("nosuchtoken") == "0 0 0.99999779462814331 0.99999779462814331");
    ui.world.targetGuid = kWolf; // an NPC, hostile to us
    CHECK(colour("target") == "0.99999780301004648 0 0 0.99999779462814331");
    CHECK(ui.eval("out = select(2, pcall(UnitSelectionColor))") == R"(Usage: UnitSelectionColor("unit"))");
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

TEST_CASE("UnitAura, UnitBuff, UnitDebuff: the arguments 0x00608390 reads and the eleven answers") {
    UnitUi ui;
    ui.world.targetGuid = kWolf;
    const std::string all = "local function show(...) local t = {} for i = 1, select('#', ...) do "
                            "t[i] = tostring((select(i, ...))) end out = #t .. ':' .. table.concat(t, ',') end ";
    CHECK(ui.eval(all + "show(UnitDebuff('target', 1))") ==
          "11:Frost Nova,Rank 1,Interface\\Icons\\Spell_Frost_FrostNova,0,Magic,8,108.5,player,nil,nil,122");
    CHECK(ui.world.asked.filter == ow::ui::AuraQuery::Harmful);
    CHECK(ui.world.asked.index == 0);
    // No icon, type or caster token: nils; a rank-less spell's rank is the empty string.
    CHECK(ui.eval(all + "show(UnitBuff('target', '1'))") == "11:Curse of the Bleakheart,,nil,3,nil,0,0,nil,1,1,6947");
    CHECK(ui.eval(all + "show(UnitAura('target', 2))") == "0:");
    CHECK(ui.eval(all + "show(UnitAura('player', 1))") == "0:");
    CHECK(ui.eval(all + "show(UnitAura('party3', 1))") == "0:"); // no such unit
    CHECK(ui.eval(all + "show(UnitAura('target', 0))") == "0:");
    CHECK(ui.world.asked.index == -1);

    // By name: the rank is the third argument, the filter the fourth.
    CHECK(ui.eval(all + "show(UnitAura('target', 'Frost Nova', nil, 'HARMFUL'))") ==
          "11:Frost Nova,Rank 1,Interface\\Icons\\Spell_Frost_FrostNova,0,Magic,8,108.5,player,nil,nil,122");
    CHECK(ui.world.askedName == "Frost Nova");
    CHECK(ui.world.askedRank == "<none>");
    CHECK(ui.world.asked.index == -1);
    ui.eval("UnitAura('target', 'Frost Nova', 'Rank 1', 'PLAYER')");
    CHECK(ui.world.askedRank == "Rank 1");
    using Q = ow::ui::AuraQuery;
    CHECK(ui.world.asked.filter == (Q::Helpful | Q::Player));

    // The filter words: split at spaces and '|', any case; HELPFUL and HARMFUL replace each other, the last
    // wins; UnitBuff and UnitDebuff then force theirs; an unknown word is skipped.
    const auto filter = [&](const std::string& call) {
        ui.eval(call);
        return ui.world.asked.filter;
    };
    CHECK(filter("UnitAura('target', 1)") == Q::Helpful);
    CHECK(filter("UnitAura('target', 1, 'HARMFUL')") == Q::Harmful);
    CHECK(filter("UnitAura('target', 1, 'HARMFUL|HELPFUL')") == Q::Helpful);
    CHECK(filter("UnitAura('target', 1, 'harmful raid|Player')") == (Q::Harmful | Q::Raid | Q::Player));
    CHECK(filter("UnitAura('target', 1, ' | CANCELABLE  NOT_CANCELABLE bogus')") ==
          (Q::Helpful | Q::Cancelable | Q::NotCancelable));
    CHECK(filter("UnitBuff('target', 1, 'HARMFUL|RAID')") == (Q::Helpful | Q::Raid));
    CHECK(filter("UnitDebuff('target', 1, 'PLAYER')") == (Q::Harmful | Q::Player));
    CHECK(filter("UnitAura('target', 1, 5)") == Q::Helpful); // a number is a string to Lua: one unknown word

    CHECK(ui.eval("UnitAura('target')") ==
          "error: [string \"test\"]:1: Usage: UnitAura(\"unit\", [index] or [\"name\", \"rank\"][, \"filter\"])");
    CHECK(ui.eval("UnitBuff({}, 1)") ==
          "error: [string \"test\"]:1: Usage: UnitBuff(\"unit\", [index] or [\"name\", \"rank\"][, \"filter\"])");
    CHECK(ui.eval("UnitDebuff('target', true)") ==
          "error: [string \"test\"]:1: Usage: UnitDebuff(\"unit\", [index] or [\"name\", \"rank\"][, \"filter\"])");
}

TEST_CASE("UnitAura: a group member out of sight answers from the party stats (T-0367)") {
    UnitUi ui;
    const std::string show = "local function answer(...) local t = {} for i = 1, select('#', ...) do "
                             "t[i] = tostring((select(i, ...))) end return table.concat(t, ',') end ";
    ui.world.party[0] = {.name = "Owbot", .guid = kAuraMate, .status = 1};
    const std::string expected = "Prayer of Fortitude,,nil,1,nil,0,0,nil,nil,nil,21562";
    CHECK(ui.eval(show + "out = answer(UnitAura('party1', 1))") == expected);
    CHECK(ui.world.partyAskedGuid == kAuraMate);
    CHECK(ui.world.partyAsked.index == 0);
    // The client uses the member record when the unit has flag 0x10000 even though its object is here.
    ui.world.add(kAuraMate, ow::net::ObjectTypeId::Player);
    ui.world.set(kAuraMate, uf::UNIT_FIELD_FLAGS, 0x10000);
    CHECK(ui.eval(show + "out = answer(UnitAura('party1', 1))") == expected);
    // Without that flag its own aura slots are asked, which are empty in this world.
    ui.world.set(kAuraMate, uf::UNIT_FIELD_FLAGS, 0);
    CHECK(ui.eval(show + "out = answer(UnitAura('party1', 1))") == "");
    CHECK(ui.eval(show + "out = answer(UnitAura('party2', 1))") == ""); // not in the group
}

TEST_CASE("CancelUnitBuff: the slot, the cancelable filter and the caller's taint (0x00804220)") {
    UnitUi ui;
    CHECK(ui.eval("CancelUnitBuff('player', 'Renew') out = ''") == "");
    CHECK(ui.world.canceled == std::vector<std::string>{"139:7:0"});
    CHECK(ui.eval("forceinsecure() CancelUnitBuff('player', 1, 'CANCELABLE') out = ''") == "");
    CHECK(ui.world.canceled.back() == "139:7:1");

    ui.world.playerCancelable = false;
    ui.world.canceled.clear();
    CHECK(ui.eval("CancelUnitBuff('player', 'Renew') out = ''") == "");
    CHECK(ui.world.canceled.empty()); // the client refuses a slot without flag 0x10 by default
    CHECK(ui.eval("CancelUnitBuff('player', 'Renew', nil, 'PLAYER') out = ''") == "");
    CHECK(ui.world.canceled == std::vector<std::string>{"139:7:0"});
    CHECK(ui.eval("CancelUnitBuff('target', 1, 'CANCELABLE') out = ''") == "");
    CHECK(ui.world.canceled.size() == 1); // another unit's vehicle-aura branch is not modelled
    CHECK(ui.eval("CancelUnitBuff('player')") ==
          "error: [string \"test\"]:1: Usage: CancelUnitBuff(\"unit\", [index] or [\"name\", \"rank\"][, \"filter\"])");
}

TEST_CASE("the one token a GUID is named by (0x0060B420), through its owner too") {
    FakeWorld w;
    using ow::ui::unitTokenOf;
    CHECK(unitTokenOf(w, kPlayer) == "player");
    CHECK(unitTokenOf(w, kWolf).empty());
    CHECK(unitTokenOf(w, 0).empty());
    w.mouseoverGuid = kWolf;
    CHECK(unitTokenOf(w, kWolf) == "mouseover");
    w.targetGuid = kWolf;
    CHECK(unitTokenOf(w, kWolf) == "target"); // the target before the mouseover
    // A totem of ours answers "player"; a unit the target made answers "target"; a stranger's nothing.
    w.add(kPet, ow::net::ObjectTypeId::Unit);
    CHECK(unitTokenOf(w, kPet).empty());
    w.set(kPet, uf::UNIT_FIELD_CREATEDBY, static_cast<std::uint32_t>(kWolf));
    w.set(kPet, uf::UNIT_FIELD_CREATEDBY + 1, static_cast<std::uint32_t>(kWolf >> 32));
    CHECK(unitTokenOf(w, kPet) == "target");
    w.set(kPet, uf::UNIT_FIELD_CHARMEDBY, static_cast<std::uint32_t>(kPlayer)); // the charmer before the creator
    CHECK(unitTokenOf(w, kPet) == "player");
    w.set(kPlayer, uf::UNIT_FIELD_SUMMON, static_cast<std::uint32_t>(kPet));
    w.set(kPlayer, uf::UNIT_FIELD_SUMMON + 1, static_cast<std::uint32_t>(kPet >> 32));
    CHECK(unitTokenOf(w, kPet) == "pet");
}

TEST_CASE("unit events: UNIT_AURA once a frame for each unit with an aura packet, under each of its tokens") {
    FakeWorld w;
    w.targetGuid = kPlayer;
    ow::ui::UnitEventWatch watch;
    CHECK(watch.poll(w).empty());
    w.auraPackets = {kPlayer, kWolf, kPlayer}; // the wolf has no token; the player's second packet adds nothing
    auto events = watch.poll(w);
    REQUIRE(events.size() == 2);
    CHECK(events[0].name == "UNIT_AURA");
    CHECK(events[0].unit == "player");
    CHECK(events[1].name == "UNIT_AURA");
    CHECK(events[1].unit == "target");
    w.targetGuid = kWolf;
    w.auraPackets = {kWolf, kWolf, kPlayer};
    events = watch.poll(w);
    std::erase_if(events, [](const auto& e) { return e.name != "UNIT_AURA"; }); // the new target's field events aside
    REQUIRE(events.size() == 2);
    CHECK(events[0].unit == "target");
    CHECK(events[1].unit == "player");
}
