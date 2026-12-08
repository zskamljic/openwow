#include "session_fixture.hpp"

#include "ow/app/spell_bar.hpp"
#include "ow/app/spell_rules.hpp"
#include "ow/app/spellbook.hpp"
#include "ow/core/bytes.hpp"
#include "ow/db/database.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/pet.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/script_vm.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/player.hpp"
#include "test_env.hpp"

#include "ow_luacpp.h"

#include <SDL3/SDL_keycode.h>
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace ow::app;

TEST_CASE("spellbook: GlobalStrings lines, escapes, and what is not a string") {
    const auto s = parseGlobalStrings("SPELL_FAILED_OUT_OF_RANGE = \"Out of range\";\n"
                                      "QUOTED = \"say \\\"hi\\\"\\nnow\";\r\n"
                                      "-- a comment = \"no\"\n"
                                      "NUMBER = 5;\n"
                                      "DECIMAL = \"\\124T\\65\\0663\\t|\";\n"
                                      "lower_case = \"kept\";\n"
                                      "BROKEN = \"no end\n");
    CHECK(s.at("SPELL_FAILED_OUT_OF_RANGE") == "Out of range");
    CHECK(s.at("QUOTED") == "say \"hi\"\nnow");
    // Lua's decimal escapes, at most three digits: GlobalStrings writes `|` as \124 (texture links).
    CHECK(s.at("DECIMAL") == "|TAB3\t|");
    CHECK(s.at("lower_case") == "kept");
    CHECK_FALSE(s.contains("NUMBER"));
    CHECK_FALSE(s.contains("BROKEN"));
    CHECK(s.size() == 4);
}

TEST_CASE("spellbook: a mage's first spells out of the client's data" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const Spellbook book(db, fs);

    const auto* fireball = book.find(133);
    REQUIRE(fireball);
    CHECK(fireball->name == "Fireball");
    CHECK(fireball->rank == "Rank 1");
    CHECK(fireball->castTime == 1500);
    CHECK(fireball->gcdCategory == 133);
    CHECK(fireball->gcd == 1500);
    CHECK(fireball->target == SpellTarget::Enemy);
    CHECK(fireball->maxRange == doctest::Approx(35.0f));
    CHECK(fireball->icon == "Interface\\Icons\\Spell_Fire_FlameBolt");
    CHECK(fireball->visual != 0);
    CHECK_FALSE(fireball->passive);
    CHECK_FALSE(fireball->attack);
    const auto* autoAttack = book.find(6603);
    REQUIRE(autoAttack);
    CHECK(autoAttack->attack);

    const auto* intellect = book.find(1459); // Arcane Intellect: a friend, ourselves when none
    REQUIRE(intellect);
    CHECK(intellect->target == SpellTarget::Friend);
    CHECK(intellect->castTime == 0);

    const auto* nova = book.find(122); // Frost Nova: around us, 25 s cooldown
    REQUIRE(nova);
    CHECK(nova->target == SpellTarget::None);
    CHECK(nova->recovery == 0); // the cooldown is its category's
    CHECK(nova->categoryRecovery == 25000);
    CHECK(nova->category != 0);

    const auto* stoneskin = book.find(8071); // Stoneskin Totem: an Earth Totem (TotemCategory 2: type 2, mask 1)
    REQUIRE(stoneskin);
    CHECK(stoneskin->toolCategories[0].id == 2);
    CHECK(stoneskin->toolCategories[0].type == 2);
    CHECK(stoneskin->toolCategories[0].mask == 1);
    CHECK(stoneskin->toolCategories[1].id == 0);
    CHECK(book.toolCategoryName(166) == "Skinning Knife"); // Skinning's
    CHECK(book.withArgument(book.castError(0x82), book.toolCategoryName(2)) == "Requires Earth Totem");

    CHECK(book.find(0xFFFFFF) == nullptr);
    CHECK(book.castError(0x61) == "Out of range");
    CHECK(book.text("ERR_GENERIC_NO_TARGET") == "You have no target.");
    CHECK(book.text("NOT_A_KEY") == "NOT_A_KEY");
}

// The reader against a second implementation: the shipped GlobalStrings.lua run in Lua, as the client
// runs it. Every string global the file sets must come out of parseGlobalStrings with the same bytes.
TEST_CASE("spellbook: parseGlobalStrings reads the shipped file as Lua does" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto file = fs.read("Interface\\FrameXML\\GlobalStrings.lua");
    REQUIRE(file);
    const auto text = ow::core::asChars(*file);
    const auto ours = parseGlobalStrings(text);

    auto vm = ow::ui::ScriptVm::create();
    REQUIRE(vm);
    lua_State* L = vm->state();
    std::set<std::string> before;
    for (lua_pushnil(L); lua_next(L, LUA_GLOBALSINDEX) != 0; lua_pop(L, 1)) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            before.emplace(lua_tostring(L, -2));
        }
    }
    REQUIRE(vm->run(text, "@GlobalStrings.lua"));
    std::size_t strings = 0;
    std::size_t mismatches = 0;
    for (lua_pushnil(L); lua_next(L, LUA_GLOBALSINDEX) != 0; lua_pop(L, 1)) {
        if (lua_type(L, -2) != LUA_TSTRING || lua_type(L, -1) != LUA_TSTRING || before.contains(lua_tostring(L, -2))) {
            continue;
        }
        ++strings;
        std::size_t length = 0;
        const char* value = lua_tolstring(L, -1, &length);
        const auto it = ours.find(lua_tostring(L, -2));
        if (it == ours.end() || it->second != std::string_view(value, length)) {
            if (++mismatches <= 5) {
                MESSAGE("differs: " << lua_tostring(L, -2));
            }
        }
    }
    MESSAGE(strings << " strings in GlobalStrings.lua");
    CHECK(strings > 8000);
    CHECK(mismatches == 0);
    CHECK(ours.size() == strings);
}

// orig: 0x00812030 / 0x008104A0. Expected values from SkillLineAbility.dbc read by a separate Python script (its
// rows from 3684: 439 of Tailoring in a row, from Tailoring 3908 to 75597).
TEST_CASE("spellbook: a trade link's recipes" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    const Spellbook book(db, fs);
    const auto tailoring = book.linkRecipes(197);
    REQUIRE(tailoring.size() == 439);
    CHECK(tailoring.front().spell == 3908);
    CHECK(tailoring[1].spell == 3909);
    CHECK(tailoring.back().spell == 75597);
    const auto leather = book.linkRecipes(165);
    CHECK(!leather.empty());
    CHECK(book.linkRecipes(129).size() == 34); // First Aid
    CHECK(book.linkRecipes(8).empty());        // Fire: CanLink is 0
    CHECK(book.linkRecipes(0).empty());
}

// orig: 0x0071A670 -> 0x00812410: SkillLineAbility's SupercededBySpell, for the rows our race and class may use.
TEST_CASE("spellbook: the next rank, by race and class" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    const Spellbook book(db, fs);
    constexpr std::uint8_t kHuman = 1;
    constexpr std::uint8_t kWarrior = 1;
    constexpr std::uint8_t kMage = 8;
    CHECK(book.nextRank(78, kHuman, kWarrior) == 284); // Heroic Strike 1 -> 2 -> 3
    CHECK(book.nextRank(284, kHuman, kWarrior) == 285);
    CHECK(book.nextRank(78, kHuman, kMage) == 0);  // a warrior's row only
    CHECK(book.nextRank(133, kHuman, kMage) == 0); // Fireball's rows name no next rank
    CHECK(Spellbook::withArgument("You already know %s.", "Fireball") == "You already know Fireball.");
    CHECK(Spellbook::withArgument("No argument", "x") == "No argument");
}

// orig: 0x00731260's skinning branch. Skinning's ranks (8613, 8617, ...) all have SKINNING (0x5F) first with base
// points 0 and 5 points a level, so the value is 1 + 5 * (skill / 5); Herb Gathering 32605, Mining 32606 and
// Engineering 49383 are the spells for kinds 1, 2 and 3.
TEST_CASE("spell rules: the skinning spell and its value" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    const Spellbook book(db, fs);
    const std::vector<std::uint32_t> known{133, 8613, 32606, 8617, 2575};
    CHECK(skinSpell(known, book, 0) == 8617); // the last one learned
    CHECK(skinSpell(known, book, 2) == 32606);
    CHECK(skinSpell(known, book, 1) == 0);
    CHECK(skinSpell({}, book, 0) == 0);
    const auto* skinning = book.find(8613);
    REQUIRE(skinning != nullptr);
    CHECK(skinning->maxRange == doctest::Approx(5.0f));
    CHECK(skinningValue(*skinning, 0) == 1);
    CHECK(skinningValue(*skinning, 1) == 1);
    CHECK(skinningValue(*skinning, 74) == 71);
    CHECK(skinningValue(*skinning, 75) == 76);
    CHECK(skinningValue(*skinning, 100) == 101);
    const auto* fireball = book.find(133);
    REQUIRE(fireball != nullptr);
    CHECK(skinningValue(*fireball, 300) == 0); // no SKINNING effect
}

// orig: 0x00542030 places each spell, 0x0053CA70 sorts: General first (Attack, Shoot and the racials), then the skill
// lines by name; the trade skills and the hidden spells stay out. The spells are a level-1 human mage's
// (AzerothCore's playercreateinfo_spell) plus Fireball 2 and Frost Armor 2.
TEST_CASE("spellbook: the book's tabs and order, as the client pages it" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    const Spellbook book(db, fs);
    const std::vector<std::uint32_t> known{143, 133, 168, 7300, 6603, 5019, 668, 81, 20599, 20864, 59752, 2382, 3365};
    const auto pages = book.book(known, 1, 8);
    std::string out;
    for (std::size_t t = 0, i = 0; t < pages.tabs.size(); ++t) {
        out += pages.tabs[t].name + ":";
        for (std::size_t n = 0; n < pages.tabs[t].count; ++n, ++i) {
            const auto* info = book.find(pages.spells[i]);
            out += " " + info->name + (info->rank.empty() ? "" : "(" + info->rank + ")");
        }
        out += " |";
    }
    CHECK(out == "General: Auto Attack Diplomacy(Racial Passive) Dodge(Passive) Every Man for Himself(Racial) "
                 "Mace Specialization(Racial Passive) Shoot |Fire: Fireball(Rank 1) Fireball(Rank 2) |"
                 "Frost: Frost Armor(Rank 1) Frost Armor(Rank 2) |");
    // Language: Common, Generic and Opening are hidden (Attributes 0x80); each name's highest rank is in `highest`.
    CHECK(pages.spells.size() == 10);
    CHECK(pages.highest == std::vector<std::uint32_t>{6603, 20599, 81, 59752, 20864, 5019, 143, 7300});
    CHECK(pages.tabs[0].icon == "Interface\\Icons\\Ability_Kick");
    CHECK(pages.tabs[1].highestCount == 1);
}

// The forms bar's list (orig: 0x00542030 fills it, 0x0053C680 sorts it by StanceBarOrder). The orders, read from
// Spell.dbc's field 215 with a separate decoder: Bear 0, Aquatic 1, Cat 2, Travel 3, Moonkin 4; Battle 0,
// Defensive 1, Berserker 2; Devotion Aura 0 and Retribution Aura 1 (AttributesEx2 0x11, no MOD_SHAPESHIFT);
// Fireball has no MOD_SHAPESHIFT (aura 36) effect.
TEST_CASE("spellbook: the forms bar's spells and their order" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    const Spellbook book(db, fs);
    CHECK(book.forms(std::vector<std::uint32_t>{768, 133, 783, 5487, 1066, 24858}) ==
          std::vector<std::uint32_t>{5487, 1066, 768, 783, 24858});
    CHECK(book.forms(std::vector<std::uint32_t>{2458, 71, 2457, 2457}) == std::vector<std::uint32_t>{2457, 71, 2458});
    CHECK(book.forms(std::vector<std::uint32_t>{7294, 465}) == std::vector<std::uint32_t>{465, 7294});
    // Stealth: MOD_SHAPESHIFT, AttributesEx2 0x200000 (no 0x2): on the bar; its active icon (activeIconID 30).
    CHECK(book.forms(std::vector<std::uint32_t>{1784}) == std::vector<std::uint32_t>{1784});
    const auto* bear = book.find(5487);
    REQUIRE(bear != nullptr);
    CHECK(bear->activeIconId == 122);
    CHECK(book.book(std::vector<std::uint32_t>{768, 5487}, 4, 11).forms == std::vector<std::uint32_t>{5487, 768});
}

TEST_CASE("spell rules: a toggled spell is on while a positive aura of it is (0x00802CB0)") {
    ow::app::SpellInfo bear;
    bear.id = 5487;
    const std::array<ow::net::AuraSlot, 2> auras{
        ow::net::AuraSlot{.slot = 0, .spellId = 1, .flags = ow::net::aura_flag::Positive},
        ow::net::AuraSlot{.slot = 1, .spellId = 5487, .flags = ow::net::aura_flag::Positive},
    };
    CHECK_FALSE(ow::app::spellOn(bear, auras)); // no active icon: never on
    bear.activeIconId = 122;
    CHECK(ow::app::spellOn(bear, auras));
    const std::array<ow::net::AuraSlot, 1> negative{
        ow::net::AuraSlot{.slot = 1, .spellId = 5487, .flags = ow::net::aura_flag::Negative},
    };
    CHECK_FALSE(ow::app::spellOn(bear, negative));
}

namespace {

constexpr std::uint64_t kPet = 0xF140000001000002ull;

// The CHARMEDBY field pair that makes Session::ourMinion accept the caster (0x0080FC4C).
void createPet(ow::test::SessionFixture& f) {
    f.createStill(
        kPet, ow::net::ObjectTypeId::Unit,
        {
            {ow::net::uf::UNIT_FIELD_CHARMEDBY, static_cast<std::uint32_t>(ow::test::SessionFixture::kSelf)},
            {ow::net::uf::UNIT_FIELD_CHARMEDBY + 1, static_cast<std::uint32_t>(ow::test::SessionFixture::kSelf >> 32)},
        });
}

std::vector<std::uint8_t> petBar(std::uint32_t spell) {
    ow::core::ByteWriter w;
    w.put(kPet).put(std::uint16_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0});
    w.put((std::uint32_t{1} << 24) | spell); // slot 1: an enabled spell action
    for (std::size_t i = 1; i < ow::net::kPetActionSlots; ++i) {
        w.put(std::uint32_t{0});
    }
    w.put(std::uint8_t{1}).put(spell); // one known spell, no cooldowns yet
    w.put(std::uint8_t{0});
    return std::move(w).data();
}

void deliverGo(ow::test::SessionFixture& f, std::uint64_t caster, std::uint32_t spell) {
    ow::core::ByteWriter w;
    ow::net::writePackedGuid(w, caster); // cast item: the caster
    ow::net::writePackedGuid(w, caster);
    w.put(std::uint8_t{1}).put(spell).put(std::uint32_t{0});
    w.put(std::uint32_t{123456});                // server clock
    w.put(std::uint8_t{0}).put(std::uint8_t{0}); // no hits or misses
    w.put(std::uint32_t{0});                     // no targets
    f.deliver(ow::net::opcode::SMSG_SPELL_GO, std::move(w).data());
}

void deliverFailure(ow::test::SessionFixture& f, std::uint32_t spell, std::uint8_t result) {
    ow::core::ByteWriter w;
    w.put(std::uint8_t{1}).put(spell).put(result);
    f.deliver(ow::net::opcode::SMSG_CAST_FAILED, std::move(w).data());
}

// SMSG_ITEM_QUERY_SINGLE_RESPONSE with the fields Item_Use (0x00708C20) reads (T-0368). Written in the wire
// layout of parseItemQueryResponse, with an on-use spell and the bonding/page-text flags the test needs.
std::vector<std::uint8_t> itemRecord(std::uint32_t entry, std::string_view name, std::uint32_t bonding,
                                     std::uint32_t spell, std::uint32_t pageText = 0) {
    ow::core::ByteWriter w;
    w.put(entry).put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::int32_t{-1});
    w.cstring(name);
    for (int i = 0; i < 3; ++i) {
        w.cstring(""); // names 2..4
    }
    for (int i = 0; i < 18; ++i) {
        w.put(std::uint32_t{0}); // displayId .. requiredReputationRank
    }
    w.put(std::int32_t{1}).put(std::int32_t{1}).put(std::uint32_t{0}).put(std::uint32_t{0});
    w.put(std::uint32_t{0}).put(std::uint32_t{0}); // scaling distribution and value
    for (int i = 0; i < 2; ++i) {
        w.put(0.0f).put(0.0f).put(std::uint32_t{0}); // damage
    }
    for (int i = 0; i < 7; ++i) {
        w.put(std::uint32_t{0}); // armor and resistances
    }
    w.put(std::uint32_t{0}).put(std::uint32_t{0}).put(0.0f); // delay, ammoType, rangedModRange
    for (int i = 0; i < 5; ++i) {
        w.put(i == 0 ? spell : std::uint32_t{0})
            .put(std::uint32_t{0})
            .put(std::int32_t{-1})
            .put(std::int32_t{0})
            .put(std::uint32_t{0})
            .put(std::int32_t{0});
    }
    w.put(bonding).cstring("");
    w.put(pageText);
    for (int i = 0; i < 4; ++i) {
        w.put(std::uint32_t{0}); // language, pageMaterial, startQuest, lockId
    }
    w.put(std::int32_t{0}); // material
    for (int i = 0; i < 10; ++i) {
        w.put(std::uint32_t{0}); // sheath .. totemCategory
    }
    for (int i = 0; i < 3; ++i) {
        w.put(std::uint32_t{0}).put(std::uint32_t{0}); // sockets
    }
    w.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0}); // socket bonus, gem, disenchant
    w.put(0.0f);
    for (int i = 0; i < 3; ++i) {
        w.put(std::uint32_t{0}); // duration, limit category, holiday
    }
    return std::move(w).data();
}

} // namespace

// Furious Howl's 40 s recovery is in Spell.dbc, so the pet's GO makes an entry on the pet list which
// PetActionButton_OnUpdate/GetPetActionCooldown read (0x0080FC4C -> 0x00805B10 -> 0x00809000).
TEST_CASE("spellbar: a pet's GO starts the cooldown shown on its bar" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    SpellBar bar(db, fs);
    ow::test::SessionFixture f;
    auto& s = f.session();
    constexpr std::uint32_t kHowl = 24604;
    createPet(f);
    f.deliver(ow::net::opcode::SMSG_PET_SPELLS, petBar(kHowl));

    deliverGo(f, kPet, kHowl);
    const auto events = s.spellEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].pet);
    CHECK_FALSE(events[0].ours);
    bar.update(s, nullptr, {});

    REQUIRE(s.spells().petStartedCooldowns().contains(kHowl));
    CHECK_FALSE(s.spells().startedCooldowns().contains(kHowl));
    const auto [start, duration, enabled] = bar.petCooldownWindow(s, kHowl);
    CHECK(duration == 40000);
    CHECK(start <= duration);
    CHECK(enabled);

    // A refusal that is not NOT_READY leaves even a waiting entry alone; NOT_READY clears it (0x00807F10).
    // Furious Howl has no category: its recovery is the entry to match (0x00807DA0).
    s.startCooldown(kHowl, {.start = s.now(), .recovery = 40000, .onEvent = true});
    deliverFailure(f, kHowl, ow::net::cast_result::ItemNotReady);
    bar.update(s, nullptr, {});
    CHECK(s.spells().startedCooldowns().contains(kHowl));
    deliverFailure(f, kHowl, ow::net::cast_result::NotReady);
    bar.update(s, nullptr, {});
    CHECK_FALSE(s.spells().startedCooldowns().contains(kHowl));
}

// PetInfo_SendPetAction @ 0x005D4210 calls FUN_00805D70 @ 0x00805D70 on a spell press: Bite's 1.5 s global
// cooldown shows on the pet bar before any SMSG_SPELL_GO arrives.
TEST_CASE("spellbar: pressing a pet spell starts its global cooldown" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    SpellBar bar(db, fs);
    ow::test::SessionFixture f;
    auto& s = f.session();
    constexpr std::uint32_t kBite = 17253;
    createPet(f);
    f.deliver(ow::net::opcode::SMSG_PET_SPELLS, petBar(kBite));

    REQUIRE(bar.key(SDLK_1, false, true));
    bar.update(s, nullptr, {});
    const auto [start, duration, enabled] = bar.petCooldownWindow(s, kBite);
    CHECK(duration == 1500);
    CHECK(start <= duration);
    CHECK(enabled);
    CHECK(f.sent(ow::net::opcode::CMSG_PET_ACTION).size() == 1);
}

// orig: 0x0080C790 (T-0524): a player's HELD_ITEM_ONLY spell (Flametongue Weapon, Attributes 0x200) goes on a wielded
// weapon without a click. Without temporary enchantments the main hand; with the main hand's only the off hand; with
// both of this spell's (EffectMiscValue 5), the one with less time left (the disassembly at 0x0080CA65 compares the
// off hand's first, a tie keeps the main hand); a hand the spell's weapon classes leave out (a shield) is skipped;
// with no weapon the cast waits for a click.
TEST_CASE("spellbar: a weapon imbue goes on the wielded weapon that takes it" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    constexpr std::uint32_t kFlametongue = 8024;
    constexpr std::uint64_t kMain = 0x4000000000000101;
    constexpr std::uint64_t kOff = 0x4000000000000102;
    namespace uf = ow::net::uf;
    const auto* info = SpellBar(db, fs).book().find(kFlametongue);
    REQUIRE(info != nullptr);
    REQUIRE((info->attributes[0] & kAttr0HeldItemOnly) != 0);
    const auto mine = static_cast<std::uint32_t>(info->miscValue.at(0)); // effect 0 is ENCHANT_ITEM_TEMPORARY
    REQUIRE(info->effect.at(0) == 54);
    REQUIRE(mine == 5);
    struct Hand {
        std::uint64_t guid;
        std::uint32_t enchant, left;
        std::uint32_t entry = 2092; // Worn Dagger; 2362 Worn Wooden Shield
    };
    const auto castWith = [&](std::vector<Hand> hands) -> std::optional<std::uint64_t> {
        ow::test::SessionFixture f({
            {uf::UNIT_FIELD_HEALTH, 100},
            {uf::UNIT_FIELD_MAXHEALTH, 100},
            {uf::UNIT_FIELD_POWER1, 1000},
            {uf::UNIT_FIELD_MAXPOWER1, 1000},
            {uf::UNIT_FIELD_LEVEL, 10},
        });
        ow::test::Fields slots;
        for (std::size_t i = 0; i < hands.size(); ++i) {
            const auto field = static_cast<std::uint16_t>(uf::PLAYER_FIELD_INV_SLOT_HEAD + (2 * (15 + i)));
            if (hands[i].guid == 0) {
                continue;
            }
            f.createStill(hands[i].guid, ow::net::ObjectTypeId::Item,
                          {
                              {uf::OBJECT_FIELD_ENTRY, hands[i].entry},
                              {uf::ITEM_FIELD_FLAGS, 1}, // soulbound for good: no END_BOUND_TRADEABLE
                              {uf::ITEM_FIELD_ENCHANTMENT_2_1, hands[i].enchant},
                              {static_cast<std::uint16_t>(uf::ITEM_FIELD_ENCHANTMENT_2_1 + 1), hands[i].left},
                          });
            slots[field] = static_cast<std::uint32_t>(hands[i].guid);
            slots[static_cast<std::uint16_t>(field + 1)] = static_cast<std::uint32_t>(hands[i].guid >> 32);
        }
        if (!slots.empty()) {
            f.setValues(ow::test::SessionFixture::kSelf, slots);
        }
        SpellBar bar(db, fs);
        bar.castOn(f.session(), nullptr, kFlametongue, {});
        const auto sent = f.sent(ow::net::opcode::CMSG_CAST_SPELL);
        if (sent.empty()) {
            CHECK(bar.targetingItem());
            return std::nullopt;
        }
        // u8 cast count, u32 spell, u8 flags, u32 target mask (0x10), the item's packed guid.
        const auto& p = sent.back();
        REQUIRE(p.size() > 10);
        const std::uint32_t mask = p[6] | (p[7] << 8U) | (p[8] << 16U) | (static_cast<std::uint32_t>(p[9]) << 24U);
        CHECK(mask == 0x10);
        std::uint64_t guid = 0;
        const std::uint8_t bits = p[10];
        std::size_t at = 11;
        for (int b = 0; b < 8; ++b) {
            if ((bits & (1u << b)) != 0) {
                guid |= std::uint64_t{p.at(at++)} << (8 * b);
            }
        }
        return guid;
    };
    CHECK(castWith({{kMain, 0, 0}, {kOff, 0, 0}}) == kMain);
    CHECK(castWith({{kMain, 1, 600}, {kOff, 0, 0}}) == kOff);
    CHECK(castWith({{kMain, mine, 900}, {kOff, mine, 300}}) == kOff);
    CHECK(castWith({{kMain, mine, 300}, {kOff, mine, 900}}) == kMain);
    CHECK(castWith({{kMain, mine, 300}, {kOff, mine, 300}}) == kMain);
    CHECK(castWith({{kMain, 1, 300}, {kOff, mine, 900}}) == kOff);
    CHECK(castWith({{0, 0, 0}, {kOff, 0, 0}}) == kOff);
    CHECK(castWith({{kMain, 1, 300}, {kOff, 0, 0, 2362}}) == kMain); // the shield is left out: the main hand alone
    CHECK_FALSE(castWith({}).has_value());
}

TEST_CASE("spellbar: a bind-on-use item asks before the cast (T-0368)" * doctest::skip(!ow::test::clientDir())) {
    constexpr std::uint64_t kItem = 0x4000000000000301ull;
    constexpr std::uint32_t kEntry = 990001;
    constexpr std::uint32_t kFood = 433; // Food: a spell the bar can cast without a target
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    SpellBar bar(db, fs);
    ow::test::SessionFixture f;
    auto& s = f.session();
    f.createStill(kItem, ow::net::ObjectTypeId::Item,
                  {{ow::net::uf::OBJECT_FIELD_ENTRY, kEntry}, {ow::net::uf::ITEM_FIELD_STACK_COUNT, 1}});
    f.deliver(ow::net::opcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, itemRecord(kEntry, "Bindable Food", 3, kFood));
    REQUIRE(s.cachedItemStats(kEntry) != nullptr);

    bar.pressItem({.bag = 255, .slot = 26, .guid = kItem}, "");
    bar.update(s, nullptr, {});
    CHECK(bar.bindOnUsePending());
    CHECK(bar.takeUiEvents() == std::vector<std::string>{"USE_BIND_CONFIRM"});
    CHECK(f.sent(ow::net::opcode::CMSG_CAST_SPELL).empty());
    // ClearCursor gives the pending use up; a second click asks again, then the popup's OK casts it.
    bar.cancelBindOnUse();
    CHECK_FALSE(bar.bindOnUsePending());
    bar.pressItem({.bag = 255, .slot = 26, .guid = kItem}, "");
    bar.update(s, nullptr, {});
    CHECK(bar.bindOnUsePending());
    (void)bar.takeUiEvents();
    bar.confirmBindOnUse(s, nullptr);
    CHECK_FALSE(bar.bindOnUsePending());
    CHECK(f.sent(ow::net::opcode::CMSG_USE_ITEM).size() == 1); // an item use goes as CMSG_USE_ITEM, not CAST_SPELL
}

TEST_CASE("spellbar: a readable item asks for its text instead of casting (T-0368)" *
          doctest::skip(!ow::test::clientDir())) {
    constexpr std::uint64_t kItem = 0x4000000000000302ull;
    constexpr std::uint32_t kEntry = 990002;
    constexpr std::uint32_t kFood = 433;
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    SpellBar bar(db, fs);
    ow::test::SessionFixture f;
    auto& s = f.session();
    f.createStill(kItem, ow::net::ObjectTypeId::Item,
                  {{ow::net::uf::OBJECT_FIELD_ENTRY, kEntry}, {ow::net::uf::ITEM_FIELD_STACK_COUNT, 1}});
    f.deliver(ow::net::opcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, itemRecord(kEntry, "A Diary", 0, kFood, 1));
    REQUIRE(s.cachedItemStats(kEntry) != nullptr);

    bar.pressItem({.bag = 255, .slot = 26, .guid = kItem}, "");
    bar.update(s, nullptr, {});
    const auto queries = f.sent(ow::net::opcode::CMSG_ITEM_TEXT_QUERY);
    REQUIRE(queries.size() == 1);
    ow::core::ByteReader reader(queries[0]);
    CHECK(reader.get<std::uint64_t>() == kItem); // the guid, as CMSG_ITEM_TEXT_QUERY 0xAD writes it
    CHECK(f.sent(ow::net::opcode::CMSG_USE_ITEM).empty());
    CHECK(f.sent(ow::net::opcode::CMSG_CAST_SPELL).empty());
    CHECK_FALSE(bar.bindOnUsePending());
}

// Spell_C_AimTrajectory 0x00809F80's first check (FUN_006FBEB0 0x006FBEB0): while the caster's trajectory window is
// open (a trajectory cast sent, its SPELL_START arrived and its end not yet), a second trajectory cast is refused
// 0x69 through Spell_C_CancelCast and no packet goes out (docs/re/spell-rules.md "The 0x69 window").
TEST_CASE("spellbar: a trajectory cast is refused 0x69 while the last one runs" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    SpellBar bar(db, fs);
    ow::test::SessionFixture f;
    auto& s = f.session();
    REQUIRE(s.activeMover() == ow::test::SessionFixture::kSelf);
    // A projectile spell's cost is refused (NoPower) on a player with no power of its type: give it every type, so
    // whatever class the fixture is can cast.
    ow::test::Fields power;
    for (std::uint16_t i = 0; i < 7; ++i) {
        power.emplace(ow::net::uf::UNIT_FIELD_POWER1 + i, 1000);
    }
    f.setValues(ow::test::SessionFixture::kSelf, power);
    // The aim is only reached by a player controller (trajectory() refuses without one: the client's caster must be
    // the active mover, which the controller stands in for).
    ow::world::PlayerController player(
        {ow::test::SessionFixture::kX, ow::test::SessionFixture::kY, ow::test::SessionFixture::kZ}, 0.0f);

    // A projectile spell reaches the aim; the refusal stands before the trajectory is solved and before the spell's
    // range and target checks, so only the earlier rules have to let a candidate through.
    const std::string inProgress = bar.book().castError(0x69);
    REQUIRE_FALSE(inProgress.empty());
    const auto spells = db.table<ow::db::schema::Spell>();
    REQUIRE(spells);
    bool refused = false;
    for (const auto& row : spells->get()) {
        const auto id = row.getUInt32(0);
        const SpellInfo* info = bar.book().find(id);
        if (info == nullptr || !info->missile || !info->missile->trajectory() || info->passive || info->attack ||
            info->companion || info->wantsItem() || info->wantsLocation()) {
            continue;
        }
        // The send of a trajectory cast (0x006FBE30 at 0x0080B479) and the server's SPELL_START for it (0x006FBE50
        // from 0x008069BD) open the window; the cast is instant, as a projectile's is.
        const ow::net::SpellTargets targets;
        s.castSpell(id, targets, ow::client::Session::CastTrajectory{.pitch = 0.2f, .speed = 20.0f});
        REQUIRE(s.spells().trajectoryWindowOf(ow::test::SessionFixture::kSelf) != nullptr);
        f.deliver(ow::net::opcode::SMSG_SPELL_START, [&] {
            ow::core::ByteWriter w;
            ow::net::writePackedGuid(w, ow::test::SessionFixture::kSelf); // cast item
            ow::net::writePackedGuid(w, ow::test::SessionFixture::kSelf); // caster
            w.put(std::uint8_t{1}).put(id).put(std::uint32_t{0});         // count, spell, cast flags
            w.put(std::uint32_t{0});                                      // cast time: instant
            w.put(std::uint32_t{0});                                      // targets: none
            return std::move(w).data();
        }());
        REQUIRE(s.spells().trajectoryWindowOf(ow::test::SessionFixture::kSelf)->open());

        const auto before = f.sent(ow::net::opcode::CMSG_CAST_SPELL).size();
        bar.castOn(s, &player, id, {});
        const auto failures = bar.takeCastFailures();
        if (failures.empty()) {
            continue; // the spell turned itself off or waits for a target: not a cast of it
        }
        REQUIRE(failures.size() == 1);
        CHECK(failures[0].spellId == id);
        if (failures[0].text != inProgress) {
            continue; // another rule refused it first (power, range, the spell's own state): the next candidate
        }
        CHECK(f.sent(ow::net::opcode::CMSG_CAST_SPELL).size() == before);              // the refusal sent nothing
        CHECK(s.spells().trajectoryWindowOf(ow::test::SessionFixture::kSelf)->open()); // and ended nothing
        refused = true;
        break;
    }
    CHECK_MESSAGE(refused, "no projectile spell reached the aim with " << inProgress);
}
