#include "ow/app/spell_rules.hpp"
#include "ow/app/spellbook.hpp"
#include "ow/client/spells.hpp"
#include "ow/db/database.hpp"
#include "ow/net/spell.hpp"
#include "ow/vfs/filesystem.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <set>

using namespace ow::app;
namespace cr = ow::net::cast_result;

namespace {

// A level-10 caster with 200 of 300 base mana, standing at the origin.
UnitState caster() {
    UnitState u;
    u.player = true;
    u.health = 150;
    u.power[0] = 200;
    u.baseMana = 300;
    u.level = 10;
    u.combatReach = 1.5f;
    return u;
}

// Fireball-like: 30 mana, a 2.5 s cast, 35 yards at an enemy.
SpellInfo bolt() {
    SpellInfo s;
    s.id = 1;
    s.manaCost = 30;
    s.castTime = 2500;
    s.maxRange = s.maxRangeFriendly = 35.0f;
    s.target = SpellTarget::Enemy;
    s.implicitTargetA = {6, 0, 0};
    s.schoolMask = 4;
    s.interruptFlags = 0x0F;
    return s;
}

CastTarget enemyAt(float x) {
    CastTarget t;
    t.unit.health = 100;
    t.unit.combatReach = 1.5f;
    t.unit.position = {x, 0.0f, 0.0f};
    t.canAttack = true;
    return t;
}

} // namespace

TEST_CASE("spell rules: power cost, percentage of base mana, school modifiers") {
    auto s = bolt();
    auto u = caster();
    CHECK(powerCost(s, u) == 30);
    s.manaCostPct = 10; // 10% of base mana on top
    CHECK(powerCost(s, u) == 60);
    u.costModifier[2] = -5; // school 2 (fire, mask 4)
    CHECK(powerCost(s, u) == 55);
    u.costMultiplier[2] = -0.5f; // (60 - 5) * 0.5, rounded
    CHECK(powerCost(s, u) == 28);
    u.costModifier[2] = -1000;
    CHECK(powerCost(s, u) == 0); // never negative

    // A channel's cost each second (orig: 0x007FF100): ManaPerSecond + (level - BaseLevel) * per level, not clamped
    // below the base level; SPELLMOD_COST's percentage only when it is positive.
    s = bolt();
    u = caster();
    s.manaPerSecond = 10;
    s.manaPerSecondPerLevel = 2;
    s.baseLevel = u.level - 3;
    CHECK(powerCostPerSecond(s, u) == 16);
    s.baseLevel = u.level + 10; // 10 - 20: below 0, kept
    CHECK(powerCostPerSecond(s, u) == -10);

    // Health costs need more than the cost (a cast must not kill), mana only as much.
    s = bolt();
    u = caster();
    u.power[0] = 30;
    CHECK(hasPower(s, u));
    u.power[0] = 29;
    CHECK_FALSE(hasPower(s, u));
    s.powerType = -2;
    s.manaCost = 150;
    CHECK_FALSE(hasPower(s, u));
    s.manaCost = 149;
    CHECK(hasPower(s, u));
    CHECK(noPowerError(0) == "ERR_OUT_OF_MANA");
    CHECK(noPowerError(1) == "ERR_OUT_OF_RAGE");
    CHECK(noPowerError(-2) == "ERR_OUT_OF_HEALTH");
}

TEST_CASE("spell rules: the caster's state, in Spell_C_CheckCast's order") {
    auto s = bolt();
    auto u = caster();
    CHECK_FALSE(checkCast(s, u));
    u.power[0] = 0;
    CHECK(checkCast(s, u) == cr::NoPower);
    u = caster();
    u.flags = 0x00040000; // stunned
    CHECK(checkCast(s, u) == cr::Stunned);
    s.attributes[5] = 0x8; // usable while stunned
    CHECK_FALSE(checkCast(s, u));
    s = bolt();
    u.flags = 0x00002000; // silenced: only a spell silence prevents
    CHECK_FALSE(checkCast(s, u));
    s.preventionType = 1;
    CHECK(checkCast(s, u) == cr::Silenced);
    s = bolt();
    u = caster();
    u.mounted = true;
    // The player's own cast: autoDismount and autoStand ("1" by default) let it through, and the server
    // dismounts or stands it up; with them off the client refuses.
    constexpr AutoActions kOff{.stand = false, .dismount = false, .unshift = false};
    CHECK_FALSE(checkCast(s, u));
    CHECK(checkCast(s, u, kOff) == cr::NotMounted);
    u.flags = 0x00100000; // on a taxi nothing dismounts it
    CHECK(checkCast(s, u) == cr::NotMounted);
    u.flags = 0;
    u.mounted = false;
    u.standState = 1; // sitting
    CHECK_FALSE(checkCast(s, u));
    CHECK(checkCast(s, u, kOff) == cr::NotStanding);
    u.standState = 0;
    u.moving = true; // a cast time and InterruptFlags' movement bit
    CHECK(checkCast(s, u) == cr::Moving);
    s.castTime = 0; // instants are cast on the run
    CHECK_FALSE(checkCast(s, u));
    u.moving = false;
    s.attributes[0] = 0x10000000; // not in combat
    u.flags = 0x00080000;
    CHECK(checkCast(s, u) == cr::AffectingCombat);
    s = bolt();
    u = caster();
    s.casterAuraState = 3;
    CHECK(checkCast(s, u) == cr::CasterAuraState);
    u.auraState = 1u << 2;
    CHECK_FALSE(checkCast(s, u));
    s = bolt();
    std::array<std::uint32_t, 1> auras{77};
    s.excludeCasterAuraSpell = 77;
    CHECK_FALSE(checkCast(s, u));
    u.auras = auras;
    CHECK(checkCast(s, u) == cr::CasterAuraState);
}

TEST_CASE("spell rules: shapeshift forms and stealth") {
    auto s = bolt();
    auto u = caster();
    s.stances = 1u << 0; // only in form 1
    CHECK(checkCast(s, u) == cr::OnlyShapeshift);
    u.form = 1;
    CHECK_FALSE(checkCast(s, u));
    u.form = 5;
    CHECK(checkCast(s, u) == cr::OnlyShapeshift);
    s.stances = 0;
    s.attributes[0] = 0x00010000; // not while shapeshifted
    CHECK(checkCast(s, u, AutoActions{true, true, false}) == cr::NotShapeshift);
    CHECK_FALSE(checkCast(s, u)); // autoUnshift
    s.attributes[0] = 0;
    s.stancesNot = 1u << 4;
    CHECK(checkCast(s, u, AutoActions{true, true, false}) == cr::NotShapeshift);
    // SpellShapeshiftForm flags: 0x400 casts only the form's own spells, 0x100 keeps autoUnshift from leaving it.
    s.stancesNot = 0;
    u.formFlags = 0x400;
    CHECK(checkCast(s, u, AutoActions{true, true, false}) == cr::NotShapeshift);
    CHECK_FALSE(checkCast(s, u)); // autoUnshift still leaves the form
    s.stances = 1u << 4;
    CHECK_FALSE(checkCast(s, u, AutoActions{true, true, false})); // its own stance spell
    s.stances = 0;
    u.formFlags = 0x400 | 0x100;
    CHECK(checkCast(s, u) == cr::NotShapeshift);
    // A stance (form flag 1: the warrior's, Stealth, Shadowform) is not shapeshifted (0x00721CA0): Battle Stance
    // (Attributes 0x10000) casts from Defensive Stance (form 18, flags 0x7), and 0x400 does not apply there.
    s.attributes[0] = 0x00010000;
    u.form = 18;
    u.formFlags = 0x7;
    CHECK_FALSE(checkCast(s, u, AutoActions{true, true, false}));
    u.formFlags = 0x401;
    CHECK_FALSE(checkCast(s, u, AutoActions{true, true, false}));
    s = bolt();
    u = caster();
    s.attributes[0] = 0x00020000; // only stealthed
    CHECK(checkCast(s, u) == cr::OnlyStealthed);
    u.stealthed = true;
    CHECK_FALSE(checkCast(s, u));
}

TEST_CASE("spell rules: IsUsableSpell - dead, target auras, then power") {
    auto s = bolt();
    auto u = caster();
    CHECK_FALSE(checkUsable(s, u, nullptr));
    u.dead = true;
    CHECK(checkUsable(s, u, nullptr) == cr::CasterDead);
    s.attributes[0] = 0x00800000; // castable while dead
    CHECK_FALSE(checkUsable(s, u, nullptr));
    s = bolt();
    u = caster();
    u.power[0] = 10;
    CHECK(checkUsable(s, u, nullptr) == cr::NoPower);
    s.effect[0] = 47; // a trade skill is always usable
    CHECK_FALSE(checkUsable(s, u, nullptr));
    s = bolt();
    u = caster();
    s.targetAuraState = 2; // Execute-like: the target below 20% health
    CHECK(checkUsable(s, u, nullptr) == cr::TargetAuraState);
    auto t = enemyAt(10.0f);
    CHECK(checkUsable(s, u, &t) == cr::TargetAuraState);
    t.unit.auraState = 1u << 1;
    CHECK_FALSE(checkUsable(s, u, &t));
    t.canAttack = false; // the relation is only asked here, by the first implicit target
    CHECK(checkUsable(s, u, &t) == cr::BadTargets);
}

TEST_CASE("spell rules: what a spell may be cast at") {
    auto s = bolt();
    auto t = enemyAt(10.0f);
    CHECK((spellTargetMask(s) & 0x80) != 0);
    CHECK(targetFits(s, t));
    t.canAttack = false;
    CHECK_FALSE(targetFits(s, t));
    t.canAttack = true;
    t.unit.health = 0; // a dead enemy, without the dead dynamic flag
    CHECK_FALSE(targetFits(s, t));
    t.unit.flags = 0x00010000; // untargetable
    t.unit.health = 100;
    CHECK_FALSE(targetFits(s, t));
    s.attributes[6] = 0x01000000;
    CHECK(targetFits(s, t));

    // Ally spells take friends; resurrection (a dead-unit spell) only the dead.
    SpellInfo heal;
    heal.implicitTargetA = {21, 0, 0};
    CastTarget friendT;
    friendT.unit.health = 50;
    friendT.friendly = true;
    CHECK(targetFits(heal, friendT));
    friendT.friendly = false;
    CHECK_FALSE(targetFits(heal, friendT));
    SpellInfo rez;
    rez.targets = 0x8000 | 0x0400; // a friendly corpse, dead units
    rez.implicitTargetA = {21, 0, 0};
    friendT.friendly = true;
    CHECK_FALSE(targetFits(rez, friendT)); // alive
    friendT.unit.health = 0;
    friendT.unit.player = true;
    CHECK(targetFits(rez, friendT));
}

TEST_CASE("spell rules: range, with both combat reaches") {
    const auto u = caster();
    auto s = bolt();
    auto t = enemyAt(0.0f);
    auto r = spellRange(s, u, t);
    CHECK(r.min == doctest::Approx(0.0f));
    CHECK(r.max == doctest::Approx(38.0f)); // 35 + 1.5 + 1.5
    t.unit.position.x = 38.0f;
    CHECK_FALSE(checkRange(s, u, t));
    t.unit.position.x = 38.1f;
    CHECK(checkRange(s, u, t) == cr::OutOfRange);

    // A player's ranged attack: times the ranged weapon's RangedModRange / 100, before the reaches.
    {
        auto shot = s;
        shot.attributes[0] = 0x2;
        auto hunter = u;
        hunter.player = true;
        hunter.rangedWeaponRange = 50.0f;
        CHECK(spellRange(shot, hunter, t).max == doctest::Approx(20.5f)); // 35 * 0.5 + 3
        hunter.player = false;                                            // only a player's
        CHECK(spellRange(shot, hunter, t).max == doctest::Approx(38.0f));
        hunter.player = true;
        hunter.rangedWeaponRange.reset(); // not cached yet
        CHECK(spellRange(shot, hunter, t).max == doctest::Approx(38.0f));
    }

    // A minimum range (a hunter's shot): too close inside it; the reaches move it out too.
    s.minRange = 5.0f;
    r = spellRange(s, u, t);
    CHECK(r.min == doctest::Approx(8.0f));
    t.unit.position.x = 7.0f;
    CHECK(checkRange(s, u, t) == cr::TooClose);

    // Melee: both reaches and a third more, at least 5 yards; +8/3 when both move.
    s = bolt();
    s.rangeFlags = 1;
    r = spellRange(s, u, t);
    CHECK(r.max == doctest::Approx(5.0f)); // 1.5 + 1.5 + 4/3 = 4.33 -> 5
    t.unit.combatReach = 3.0f;
    CHECK(spellRange(s, u, t).max == doctest::Approx(1.5f + 3.0f + 4.0f / 3.0f));
    auto moving = u;
    moving.runningLeeway = true;
    CHECK(spellRange(s, moving, t).max == doctest::Approx(1.5f + 3.0f + 4.0f / 3.0f)); // the target stands
    t.unit.runningLeeway = true;
    CHECK(spellRange(s, moving, t).max == doctest::Approx(1.5f + 3.0f + 4.0f / 3.0f + 8.0f / 3.0f));

    // Friendly targets use the friendly half of SpellRange.
    s = bolt();
    s.maxRangeFriendly = 40.0f;
    t = enemyAt(0.0f);
    t.friendly = true;
    CHECK(spellRange(s, u, t).max == doctest::Approx(43.0f));
    s.attributes[0] = 0x4; // on next swing: the client does not limit it
    CHECK(spellRange(s, u, t).max == doctest::Approx(100.0f));
}

TEST_CASE("spell rules: a mage's first spells, read from the client's data" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const Spellbook book(db, fs);
    const auto* fireball = book.find(133);
    REQUIRE(fireball);
    CHECK(fireball->powerType == 0);
    CHECK(fireball->maxRange == doctest::Approx(35.0f));
    CHECK(fireball->castTime > 0);
    CHECK((spellTargetMask(*fireball) & 0x80) != 0);
    auto u = caster();
    u.power[0] = 0;
    CHECK(checkUsable(*fireball, u, nullptr) == cr::NoPower);
    u.power[0] = 1000;
    u.moving = true;
    CHECK(checkCast(*fireball, u) == cr::Moving);
}

TEST_CASE("spell rules: talents' spell modifiers on cost and range, for our class's spells only") {
    ow::client::SpellModifiers mods;
    const auto at = [](std::size_t bit, std::uint8_t op) { return bit * ow::net::kSpellModifierOps + op; };
    auto s = bolt();
    s.spellFamily = 3;
    s.spellFamilyFlags = {0x1, 0, 0x2}; // bits 0 and 65
    auto u = caster();
    u.family = 3;
    CHECK_FALSE(spellModifier(s, u, kSpellModCost)); // no table: not ours
    u.modifiers = &mods;
    CHECK_FALSE(spellModifier(s, u, kSpellModCost)); // all zero

    // Summed over the spell's bits; other bits and other ops do not count.
    mods.flat[at(0, kSpellModCost)] = -4;
    mods.pct[at(65, kSpellModCost)] = -10;
    mods.pct[at(65, kSpellModRange)] = 20;
    mods.pct[at(1, kSpellModCost)] = -50;
    const auto cost = spellModifier(s, u, kSpellModCost);
    REQUIRE(cost);
    CHECK(cost->first == -4);
    CHECK(cost->second == 90);
    CHECK(powerCost(s, u) == 23); // (30 - 4) * 90 / 100, in integers
    mods.pct[at(0, kSpellModCost)] = -200;
    CHECK(ow::test::requireValue(spellModifier(s, u, kSpellModCost)).second == 0); // never below 0%
    CHECK(powerCost(s, u) == 0);
    mods.pct[at(0, kSpellModCost)] = 0;

    // Range: (35 + flat) * pct%, then the reaches.
    CHECK(spellRange(s, u, enemyAt(0.0f)).max == doctest::Approx(35.0f * 1.2f + 3.0f));
    mods.flat[at(65, kSpellModRange)] = 5;
    CHECK(spellRange(s, u, enemyAt(0.0f)).max == doctest::Approx(40.0f * 1.2f + 3.0f));

    // Another class's spell, or one with AttributesEx3 0x20000000, takes none.
    u.family = 8;
    CHECK(powerCost(s, u) == 30);
    u.family = 3;
    s.attributes[3] = 0x20000000;
    CHECK(powerCost(s, u) == 30);
    CHECK(spellRange(s, u, enemyAt(0.0f)).max == doctest::Approx(38.0f));
}

// orig: Spell_C_GetCastTime @ 0x007FF180, Spell_C_HandleSpellCooldown @ 0x00806DD0 (T-0219).
TEST_CASE("spell rules: cast time and cooldowns with the spell modifiers and haste") {
    ow::client::SpellModifiers mods;
    const auto at = [](std::size_t bit, std::uint8_t op) { return bit * ow::net::kSpellModifierOps + op; };
    auto s = bolt();
    s.spellFamily = 3;
    s.spellFamilyFlags = {0x1, 0, 0};
    s.recovery = 8000;
    s.categoryRecovery = 6000;
    s.gcd = 1500;
    auto u = caster();
    u.family = 3;
    u.modifiers = &mods;
    CHECK(castTime(s, u) == 2500);
    CHECK(recovery(s, u) == 8000);

    // Haste scales the cast time, to the nearest even millisecond; not an ability's or a trade skill's.
    u.modCastSpeed = 0.8f;
    CHECK(castTime(s, u) == 2000);
    s.attributes[0] = 0x10;
    CHECK(castTime(s, u) == 2500);
    s.attributes[0] = 0;
    u.modCastSpeed = 1.0f;

    // Op 10: -0.5 s flat then -20%; a -100% one makes it instant, so moving no longer refuses it.
    mods.flat[at(0, kSpellModCastTime)] = -500;
    mods.pct[at(0, kSpellModCastTime)] = -20;
    CHECK(castTime(s, u) == 1600); // (2500 - 500) * 80 / 100
    u.moving = true;
    CHECK(checkCast(s, u) == cr::Moving);
    mods.pct[at(0, kSpellModCastTime)] = -100;
    CHECK(castTime(s, u) == 0);
    CHECK_FALSE(checkCast(s, u));
    u.moving = false;

    // A ranged attack adds half a second; never below 0. With a ranged weapon all of it scales by the ranged attack
    // time over the weapon's delay (haste on the weapon), truncated.
    s.attributes[0] = 0x2;
    CHECK(castTime(s, u) == 500);
    u.rangedWeaponDelay = 3000;
    u.rangedAttackTime = 2000;
    CHECK(castTime(s, u) == 333); // 500 * 2000 / 3000
    u.rangedWeaponDelay = 0;      // nothing worn (or not cached): the half second alone
    CHECK(castTime(s, u) == 500);
    s.attributes[0] = 0;

    // Auto Shot's SpellCastTimes row 18 is -1000000: castTime clamps at 0, GetSpellInfo's allowNegative does not
    // (measured in the original: -908241 for a level 10 hunter with a 2300 ms Worn Shortbow and 2090 ms ranged attack
    // time; here 3000 and 2000).
    mods.flat[at(0, kSpellModCastTime)] = 0;
    mods.pct[at(0, kSpellModCastTime)] = 0;
    s.attributes[0] = 0x2;
    s.castTime = static_cast<std::uint32_t>(-1000000);
    u.rangedWeaponDelay = 3000;
    CHECK(castTime(s, u) == 0);
    CHECK(signedCastTime(s, u) == -666333); // (-1000000 + 500) * 2000 / 3000, truncated
    s.castTime = 2500;
    u.rangedWeaponDelay = 0;
    s.attributes[0] = 0;

    // Op 11 on the spell's own recovery and its category's; op 21 on the global cooldown.
    mods.flat[at(0, kSpellModCooldown)] = -2000;
    CHECK(recovery(s, u) == 6000);
    CHECK(categoryRecovery(s, u) == 4000);
    s.attributes[6] = 0x80000000; // the category keeps its own
    CHECK(categoryRecovery(s, u) == 6000);
    mods.pct[at(0, kSpellModGlobalCooldown)] = -50;
    CHECK(globalCooldown(s, u) == 750);
    mods.flat[at(0, kSpellModCooldown)] = -9000;
    CHECK(recovery(s, u) == 0);
}

// orig: Spell_C_GetCategoryRecovery @ 0x007FEF60's weapon parts (T-0257).
TEST_CASE("spell rules: the category cooldown and the weapons") {
    auto s = bolt();
    s.categoryRecovery = 6000;
    auto u = caster();
    u.rangedAttackTime = 2000;
    u.mainHandDelay = 2600;
    CHECK(categoryRecovery(s, u) == 6000);
    s.attributes[0] = 0x2; // a ranged attack: plus the ranged attack time
    CHECK(categoryRecovery(s, u) == 8000);
    s.attributes[2] = 0x20000; // ... unless AttributesEx2 0x20000 (Arcane Shot)
    CHECK(categoryRecovery(s, u) == 6000);
    s.attributes = {};
    s.categoryFlags = 1; // SpellCategory flag 1: by the main hand's delay over a second
    CHECK(categoryRecovery(s, u) == 15600);
}

// orig: Spell_C_CheckCast @ 0x00739650, its per-effect pet rules (T-0253).
TEST_CASE("spell rules: a second pet, and a spell at a pet we do not have") {
    auto summon = bolt(); // Summon Imp: SPELL_EFFECT_SUMMON_PET
    summon.effect = {56, 0, 0};
    summon.implicitTargetA = {1, 0, 0};
    auto u = caster();
    CHECK_FALSE(checkCast(summon, u));
    u.summon = 0xF140000000000001;
    CHECK(checkCast(summon, u) == cr::AlreadyHaveSummon);
    u.charm = 0xF130000000000002; // a charm counts first
    CHECK(checkCast(summon, u) == cr::AlreadyHaveCharm);
    summon.attributes[1] = 0x1; // dismisses the pet first
    CHECK_FALSE(checkCast(summon, u));

    auto charm = bolt(); // Enslave Demon: an aura of SPELL_AURA_MOD_CHARM
    charm.effect = {6, 0, 0};
    charm.auraName = {6, 0, 0};
    CHECK(checkCast(charm, u) == cr::AlreadyHaveCharm);

    auto mend = bolt(); // Mend Pet: its effect is at TARGET_UNIT_PET, as A or as B
    mend.implicitTargetA = {5, 0, 0};
    u = caster();
    CHECK(checkCast(mend, u) == cr::NoPet);
    u.summon = 0xF140000000000001;
    CHECK_FALSE(checkCast(mend, u));
    mend.implicitTargetA = {1, 0, 0};
    mend.implicitTargetB = {0, 5, 0};
    u.summon = 0;
    CHECK(checkCast(mend, u) == cr::NoPet);
    u.power[0] = 0; // the power comes first
    CHECK(checkCast(mend, u) == cr::NoPower);
}

// orig: Spell_C_CheckCast @ 0x00739650, its SPELL_EFFECT_LEARN_SPELL branch (T-0256).
TEST_CASE("spell rules: a spell that teaches one we know, or a rank above it") {
    auto tome = bolt(); // a tome or a trainer's teaching spell: effect 36 with the spell it teaches
    tome.effect = {36, 0, 0};
    tome.triggerSpell = {284, 0, 0};
    std::set<std::uint32_t> known;
    const auto knows = [&](std::uint32_t id) { return known.contains(id); };
    const auto next = [](std::uint32_t id) -> std::uint32_t {
        switch (id) {
        case 284: return 285;
        case 285: return 1608;
        default: return 0;
        }
    };
    CHECK_FALSE(alreadyKnown(tome, knows, next));
    known.insert(284);
    CHECK(alreadyKnown(tome, knows, next) == 284);
    known = {1608}; // two ranks above
    CHECK(alreadyKnown(tome, knows, next) == 284);
    known = {78}; // a rank below does not count
    CHECK_FALSE(alreadyKnown(tome, knows, next));
    tome.triggerSpell = {0, 0, 0}; // an item names the spell: not done
    known = {284};
    CHECK_FALSE(alreadyKnown(tome, knows, next));
    const auto loop = [](std::uint32_t id) { return id; }; // a chain that loops ends
    tome.triggerSpell = {500, 0, 0};
    CHECK_FALSE(alreadyKnown(tome, knows, loop));
}

// orig: 0x00803EE0 for WorldFrame_UpdateSpellTargetCursor @ 0x004F66C0 (T-0256).
TEST_CASE("spell rules: the targeting cursor's grade of the place under the mouse") {
    auto blizzard = bolt(); // a ground spell: 30 yards, 0 minimum
    blizzard.maxRange = blizzard.maxRangeFriendly = 30.0f;
    auto u = caster();
    u.combatReach = 1.5f; // the caster's own reach counts, a place has none
    CHECK(placeState(blizzard, u, std::nullopt) == PlaceState::Unable);
    CHECK(placeState(blizzard, u, glm::vec3(20.0f, 0.0f, 0.0f)) == PlaceState::Valid);
    CHECK(placeState(blizzard, u, glm::vec3(31.0f, 0.0f, 0.0f)) == PlaceState::Valid);  // 30 + 1.5
    CHECK(placeState(blizzard, u, glm::vec3(32.0f, 0.0f, 0.0f)) == PlaceState::Unable); // past the range
    CHECK(placeState(blizzard, u, glm::vec3(0.0f, 0.0f, 127.0f)) == PlaceState::Far);   // past 4 x 31.5
    blizzard.minRange = 8.0f;                                                           // too close
    CHECK(placeState(blizzard, u, glm::vec3(5.0f, 0.0f, 0.0f)) == PlaceState::Unable);
}

// The spell's own kind (orig: 0x007FE1B0), which picks GetSpellInfo's friendly or hostile range.
TEST_CASE("spell rules: a spell's own kind") {
    SpellInfo s;
    CHECK(spellKind(s) == 0);
    s.targets = 0x100; // TARGET_FLAG_UNIT_ALLY
    CHECK(spellKind(s) == 1);
    s.targets = 0x80; // an enemy
    CHECK(spellKind(s) == 2);
    s.targets = 0;
    s.implicitTargetA = {1, 0, 0}; // the caster, with a dummy aura: not helpful yet
    s.auraName = {4, 0, 0};
    CHECK(spellKind(s) == 0);
    s.auraName = {0, 0, 0};
    CHECK(spellKind(s) == 1);
    s.implicitTargetB = {0, 6, 0}; // any effect at an enemy wins over the caster
    CHECK(spellKind(s) == 2);
    s.implicitTargetB = {0, 0, 0};
    s.implicitTargetA = {0, 0, 21}; // a friendly unit
    CHECK(spellKind(s) == 1);
}
