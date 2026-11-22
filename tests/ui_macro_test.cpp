// What a macro's lines name (T-0433): ow::ui::macro against the client's 0x00565C40, 0x005F0DF0 and 0x005650C0
// as docs/re/action-bar.md "A macro's spell and item" reads them.

#include <doctest/doctest.h>

#include "ow/core/strings.hpp"
#include "ow/ui/macro_resolve.hpp"

#include <map>
#include <string>

using namespace ow::ui::macro;

namespace {

// FrameXML's SLASH_*1 values (GlobalStrings.lua).
std::optional<Command> commandOf(std::string_view word) {
    static const std::map<std::string, Command, std::less<>> kWords{
        {"/cast", Command::Cast},
        {"/use", Command::Cast},
        {"/castrandom", Command::Random},
        {"/userandom", Command::Random},
        {"/castsequence", Command::Sequence},
        {"/equip", Command::Equip},
        {"/equipslot", Command::EquipSlot},
    };
    for (const auto& [name, command] : kWords) {
        if (ow::core::iequals(name, word)) {
            return command;
        }
    }
    return std::nullopt;
}

Lookups lookups() {
    return Lookups{
        .test =
            [](std::string_view conditions) {
                if (conditions.empty() || conditions == "yes") {
                    return Test::True;
                }
                return conditions == "no" ? Test::False : Test::Unknown;
            },
        .castSequence = [](std::string_view) { return std::optional<std::string>("Frostbolt"); },
        .itemByName = [](std::string_view name) -> std::uint32_t { return name == "Hearthstone" ? 6948 : 0; },
        .spellByName = [](std::string_view name) -> std::uint32_t {
            static const std::map<std::string, std::uint32_t, std::less<>> kSpells{
                {"Fireball", 133},
                {"Frostbolt", 116},
            };
            const auto it = kSpells.find(name);
            return it != kSpells.end() ? it->second : 0;
        },
        .entryAt = [](int bag, int slot) -> std::optional<std::uint32_t> {
            if (bag == 0) {
                static const std::map<int, std::uint32_t> kWorn{
                    {12, 9000}, // trinket 1 (13)
                    {23, 9001}, // the backpack's first
                };
                const auto it = kWorn.find(slot);
                return it != kWorn.end() ? it->second : 0U;
            }
            if (bag > 2) {
                return std::nullopt;
            }
            return slot == 1 ? 9002U : 0U;
        },
    };
}

Target target(std::string_view body) { return resolve(parse(body, commandOf), lookups()); }

} // namespace

TEST_CASE("macro: the lines kept end at the first that does not depend on the moment") {
    const Parsed p = parse("/say hi\n#showtooltip\n/cast Fireball\n/cast Frostbolt", commandOf);
    REQUIRE(p.lines.size() == 1);
    CHECK(p.lines[0].command == Command::Cast);
    CHECK(p.lines[0].text == "Fireball");
    CHECK(p.showTooltip);
    CHECK_FALSE(p.dynamic);

    // A conditional line is dynamic: the reading goes on past it, to a #show line or the end.
    const Parsed q =
        parse("/cast [combat] Fireball\n  /use   13  \n/cast Frostbolt\n#show Fireball\n/cast X", commandOf);
    REQUIRE(q.lines.size() == 4);
    CHECK(q.lines[1].text == "13");
    CHECK(q.lines[3].command == Command::Show);
    CHECK(q.dynamic);
    CHECK_FALSE(q.showTooltip);
}

TEST_CASE("macro: the reading's stops and passes") {
    CHECK(parse("/cast none\n/cast Fireball", commandOf).lines.empty());     // "none" ends it
    CHECK(parse("/cast None\n/cast Fireball", commandOf).lines.size() == 1); // with the case
    CHECK(parse("#SHOW Fireball\n", commandOf).lines.empty());               // strncmp: "#show" only
    CHECK(parse("#showtooltipx Fireball", commandOf).showTooltip);
    CHECK(parse("/CAST Fireball", commandOf).lines.size() == 1); // the commands compare without case
    const Parsed slot = parse("/equipslot 13 Hearthstone", commandOf);
    CHECK_FALSE(slot.dynamic); // its own slot number does not count
    CHECK(parse("/equipslot 13 14", commandOf).dynamic);
    CHECK(parse("/castsequence Fireball, Frostbolt", commandOf).dynamic);
}

TEST_CASE("macro: the option a line's conditions pick") {
    const ConditionTest test = lookups().test;
    CHECK(selectOption("Fireball", test).value == "Fireball");
    CHECK(selectOption("[no] Fireball; Frostbolt", test).value == "Frostbolt");
    CHECK(selectOption("[no] Fireball; [no] Frostbolt", test).value == std::nullopt);
    CHECK(selectOption("[no][yes]  Fireball ;x", test).value == "Fireball");
    CHECK(selectOption("[ ] Fireball", test).value == "Fireball");
    CHECK(selectOption("[yes", test).value == ""); // no ']': the value is past the end
    CHECK(selectOption("[maybe] Fireball", test).unknown);
}

TEST_CASE("macro: what the first applicable line names") {
    CHECK(target("/cast Fireball") == Target{.item = 0, .spell = 133});
    CHECK(target("/use Hearthstone") == Target{.item = 6948, .spell = 0});
    CHECK(target("/cast Nothing") == Target{.item = 0, .spell = kNoSpell});
    CHECK(target("/equip Fireball") == Target{.item = 0, .spell = kNoSpell}); // items only
    CHECK(target("/castrandom Fireball, Frostbolt") == Target{.item = 0, .spell = 133});
    CHECK(target("/castsequence reset=3 Fireball, Frostbolt") == Target{.item = 0, .spell = 116});
    CHECK(target("/cast [no] Fireball\n/cast Frostbolt") == Target{.item = 0, .spell = 116});
    CHECK(target("/cast [no] Fireball\n/cast [no] Frostbolt") == Target{});
    CHECK(target("/cast [maybe] Fireball\n/cast Frostbolt") == Target{}); // not evaluated: nothing
    CHECK(target("#show Frostbolt\n/cast Fireball") == Target{.item = 0, .spell = 116});
    CHECK(target("/say hi") == Target{});
}

TEST_CASE("macro: inventory slot numbers") {
    CHECK(target("/use 13") == Target{.item = 9000, .spell = 0});
    CHECK(target("/use 14") == Target{.item = 0, .spell = kNoSpell});  // empty
    CHECK(target("/use 0") == Target{.item = 0, .spell = kNoSpell});   // slot -1
    CHECK(target("/use 24") == Target{.item = 0, .spell = kNoSpell});  // past 23
    CHECK(target("/use 0 1") == Target{.item = 9001, .spell = 0});     // the backpack
    CHECK(target("/use 1 2") == Target{.item = 9002, .spell = 0});     // bag 1
    CHECK(target("/use 4 2") == Target{.item = 0, .spell = kNoSpell}); // a bag that is not there
    CHECK(target("/use 5 2") == Target{.item = 0, .spell = kNoSpell});
    CHECK(target("/equipslot 14 13") == Target{.item = 9000, .spell = 0});
    // An over-long slot number (macro/user/server data) must not overflow; it names no slot (T-0441).
    CHECK(target("/use 99999999999") == Target{.item = 0, .spell = kNoSpell});
    CHECK(target("/use 1 99999999999") == Target{.item = 0, .spell = kNoSpell});
    CHECK(target("/equipslot 13 99999999999") == Target{.item = 0, .spell = kNoSpell});
}

namespace {

// The client's condition functions, as far as these tests need them: combat is on, the target does not exist.
ConditionFacts facts() {
    return [](Condition condition, std::string_view unit,
              std::span<const std::string_view> arguments) -> std::optional<bool> {
        if (condition == Condition::Combat) {
            if (arguments.empty()) {
                return true;
            }
            return numericArgument(arguments) == 1;
        }
        if (condition == Condition::Exists) {
            return false;
        }
        if (condition == Condition::Help) {
            return unit == "party1" ? std::optional<bool>(true) : std::nullopt;
        }
        return condition == Condition::Always ? std::optional<bool>(true) : std::nullopt;
    };
}

} // namespace

TEST_CASE("macro: the conditions a group compiles") {
    const auto group = compileConditions("target=party1,nohelp:1/2,harm,@pet");
    REQUIRE(group.has_value());
    CHECK(group->unit == "pet"); // the last unit wins for every condition in the group
    REQUIRE(group->terms.size() == 2);
    CHECK(group->terms[0].condition == Condition::Help);
    CHECK(group->terms[0].negated);
    CHECK(group->terms[0].arguments == std::vector<std::string_view>{"1", "2"});
    CHECK(group->terms[1].condition == Condition::Harm);
    CHECK_FALSE(group->terms[1].negated);

    CHECK(compileConditions("target=party1").has_value()); // a unit alone is a valid group
    CHECK(compileConditions("combat").has_value());
    CHECK(compileConditions("@party1").has_value());
    CHECK_FALSE(compileConditions("nope").has_value());   // GameError 0x23E: no such name
    CHECK_FALSE(compileConditions("Combat").has_value()); // SStrNCmp: the case counts
    CHECK_FALSE(compileConditions("no").has_value());     // shorter than 3 bytes: the name "no", not a prefix
    const auto empty = compileConditions("");
    REQUIRE(empty.has_value());
    CHECK(empty->terms.empty()); // 0x005F0BB0 skips a zero-length group entirely
    const auto blank = compileConditions(" ");
    REQUIRE(blank.has_value());
    REQUIRE(blank->terms.size() == 1); // the empty name is table entry 0, whose function always answers true
    CHECK(blank->terms[0].condition == Condition::Always);

    const auto aliases = compileConditions("mod,btn,bar,worn,form");
    REQUIRE(aliases.has_value());
    CHECK(aliases->terms[0].condition == Condition::Modifier);
    CHECK(aliases->terms[1].condition == Condition::Button);
    CHECK(aliases->terms[2].condition == Condition::ActionBar);
    CHECK(aliases->terms[3].condition == Condition::Equipped);
    CHECK(aliases->terms[4].condition == Condition::Stance);
}

TEST_CASE("macro: the condition facts, negation and arguments") {
    const ConditionTest test = conditionTest(facts());
    CHECK(test("") == Test::True); // no conditions pass without asking any fact
    CHECK(test("combat") == Test::True);
    CHECK(test("nocombat") == Test::False); // the "no" prefix has no space requirement
    CHECK(test("no combat") == Test::False);
    CHECK(test("combat, exists") == Test::False);
    CHECK(test("combat:1") == Test::True);
    CHECK(test("combat:0") == Test::False); // the value is compared with the numeric argument
    CHECK(test("nocombat:0") == Test::True);
    CHECK(test("help") == Test::Unknown); // there is no unit: the fact cannot be answered
    CHECK(test("@party1,help") == Test::True);
    CHECK(test("@party1,nohelp") == Test::False);
    CHECK(test("dead") == Test::Unknown);
    CHECK(test("nope") == Test::Unknown);
    CHECK(test(" combat , combat ") == Test::True);
    CHECK(test("combat:") == Test::True); // no characters after ':': no argument (0x005F0040)
    const ConditionTest none =
        conditionTest([](Condition, std::string_view, std::span<const std::string_view>) -> std::optional<bool> {
            return std::nullopt;
        });
    CHECK(none("") == Test::True);  // no conditions at all
    CHECK(none(" ") == Test::True); // the empty name's table entry answers true without a fact
    CHECK(none("combat") == Test::Unknown);
    CHECK(numericArgument(std::vector<std::string_view>{"12/3"}) == 12);
    CHECK(numericArgument(std::vector<std::string_view>{"x"}) == 0);
    CHECK(numericArgument(std::vector<std::string_view>{}) == 0);
}

TEST_CASE("macro: options pick by their compiled conditions") {
    const ConditionTest test = conditionTest(facts());
    CHECK(selectOption("[combat] Fireball; Frostbolt", test).value == "Fireball");
    CHECK(selectOption("[nocombat] Fireball; Frostbolt", test).value == "Frostbolt");
    CHECK(selectOption("[combat][exists] Fireball; Frostbolt", test).value == "Fireball"); // later groups untested
    CHECK(selectOption("[exists][combat] Fireball; Frostbolt", test).value == "Fireball");
    CHECK(selectOption("[dead] Fireball; Frostbolt", test).unknown);
    CHECK(selectOption("[exists] Fireball; [nocombat] Frostbolt", test).value == std::nullopt);
    CHECK(selectOption("[combat] Fireball; [nocombat] Frostbolt", test).value == "Fireball");
}
