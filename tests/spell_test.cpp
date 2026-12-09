#include "session_fixture.hpp"
#include "test_env.hpp"

#include "ow/client/spells.hpp"
#include "ow/core/bytes.hpp"
#include "ow/core/storm_hash.hpp"
#include "ow/net/movement.hpp" // writePackedGuid
#include "ow/net/opcodes.hpp"
#include "ow/net/spell.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

using namespace ow::net;
using ow::core::ByteWriter;

// The payloads are written field by field the way the server writes them (AzerothCore's
// Spell::SendSpellStart / SendSpellGo / SendCastResult, Unit::SendSpellNonMeleeDamageLog, ...),
// not with our own writer, so the readers are tested against the wire layout.

namespace {

constexpr std::uint64_t kMage = 0x0000000000000011ull;
constexpr std::uint64_t kWolf = 0xF130000000000123ull;

void unitTarget(ByteWriter& w, std::uint64_t guid) {
    w.put(target_flag::Unit);
    writePackedGuid(w, guid);
}

} // namespace

TEST_CASE("spell start: Fireball on a creature") {
    ByteWriter w;
    writePackedGuid(w, kMage); // cast item: the caster again
    writePackedGuid(w, kMage);
    w.put(std::uint8_t{3}).put(std::uint32_t{133}).put(std::uint32_t{0x2}); // count, spell, flags
    w.put(std::uint32_t{1500});                                             // cast time
    unitTarget(w, kWolf);
    auto s = parseSpellStart(w.data());
    REQUIRE(s);
    CHECK(s->caster == kMage);
    CHECK(s->castCount == 3);
    CHECK(s->spellId == 133);
    CHECK(s->castTime == 1500);
    CHECK(s->targets.mask == target_flag::Unit);
    CHECK(s->targets.unit == kWolf);
}

TEST_CASE("spell start: the optional blocks follow the cast flags") {
    ByteWriter w;
    writePackedGuid(w, kMage);
    writePackedGuid(w, kMage);
    w.put(std::uint8_t{0})
        .put(std::uint32_t{49998})
        .put(cast_flag::PowerLeft | cast_flag::RuneList | cast_flag::Immunity);
    w.put(std::uint32_t{0});
    w.put(std::uint32_t{0});                                                                      // targets: self
    w.put(std::uint32_t{77});                                                                     // power left
    w.put(std::uint8_t{0x3F}).put(std::uint8_t{0x3C}).put(std::uint8_t{9}).put(std::uint8_t{51}); // runes 0, 1 spent
    w.put(std::uint32_t{1}).put(std::uint32_t{2});                                                // immunity
    auto s = parseSpellStart(w.data());
    REQUIRE(s);
    CHECK(s->targets.mask == 0);
    CHECK(s->power == 77);
    REQUIRE(s->runes);
    const auto runes = s->runes.value_or(ow::net::RuneList{});
    CHECK(runes.before == 0x3F);
    CHECK(runes.after == 0x3C);
    CHECK(runes.regenerated[0] == 9); // by rune index
    CHECK(runes.regenerated[1] == 51);
    CHECK(runes.regenerated[2] == 0);

    auto cut = w.data();
    cut.pop_back();
    CHECK_FALSE(parseSpellStart(cut));
}

TEST_CASE("spell go: hits, misses and a reflect") {
    ByteWriter w;
    writePackedGuid(w, kMage);
    writePackedGuid(w, kMage);
    w.put(std::uint8_t{3}).put(std::uint32_t{133}).put(std::uint32_t{0x100});
    w.put(std::uint32_t{123456}); // server clock
    w.put(std::uint8_t{1}).put(kWolf);
    w.put(std::uint8_t{2});
    w.put(std::uint64_t{0xF130000000000200ull}).put(std::uint8_t{2});                       // resisted
    w.put(std::uint64_t{0xF130000000000201ull}).put(std::uint8_t{11}).put(std::uint8_t{1}); // reflected
    unitTarget(w, kWolf);
    auto g = parseSpellGo(w.data());
    REQUIRE(g);
    CHECK(g->castTime == 123456);
    REQUIRE(g->hits.size() == 1);
    CHECK(g->hits[0] == kWolf);
    REQUIRE(g->misses.size() == 2);
    CHECK(g->misses[0].reason == 2);
    CHECK(g->misses[1].reason == 11);
    CHECK(g->misses[1].reflect == 1);
    CHECK(g->targets.unit == kWolf);
}

TEST_CASE("cast failed, spell failure, cooldowns") {
    {
        ByteWriter w;
        w.put(std::uint8_t{4}).put(std::uint32_t{133}).put(std::uint8_t{0x61}); // SPELL_FAILED_OUT_OF_RANGE
        auto f = parseCastFailed(w.data());
        REQUIRE(f);
        CHECK(f->castCount == 4);
        CHECK(f->result == 0x61);
        CHECK(castResultName(f->result) == "OUT_OF_RANGE");
        CHECK(castResultName(0) == "SUCCESS");
        CHECK(castResultName(250) == "UNKNOWN");
        CHECK_FALSE(f->arg1);
        w.put(std::uint32_t{7});
        f = parseCastFailed(w.data());
        REQUIRE(f);
        CHECK(f->arg1 == 7u);
        CHECK_FALSE(f->arg2);
    }
    {
        ByteWriter w;
        writePackedGuid(w, kWolf);
        w.put(std::uint8_t{0}).put(std::uint32_t{6603}).put(std::uint8_t{0x28});
        auto f = parseSpellFailure(w.data());
        REQUIRE(f);
        CHECK(f->caster == kWolf);
        CHECK(f->spellId == 6603);
        CHECK(f->reason == 0x28);
    }
    {
        ByteWriter w;
        w.put(kMage).put(std::uint8_t{0});
        w.put(std::uint32_t{122}).put(std::uint32_t{25000}); // Frost Nova
        w.put(std::uint32_t{133}).put(std::uint32_t{0});
        auto c = parseSpellCooldown(w.data());
        REQUIRE(c);
        CHECK(c->guid == kMage);
        REQUIRE(c->spells.size() == 2);
        CHECK(c->spells[0].spellId == 122);
        CHECK(c->spells[0].cooldown == 25000);
        auto odd = w.data();
        odd.push_back(1);
        CHECK_FALSE(parseSpellCooldown(odd));
    }
    {
        ByteWriter w;
        w.put(std::uint32_t{122}).put(kMage);
        auto e = parseCooldownEvent(w.data());
        REQUIRE(e);
        CHECK(e->spellId == 122);
        CHECK(e->guid == kMage);
    }
}

TEST_CASE("initial spells and action buttons") {
    ByteWriter w;
    w.put(std::uint8_t{0}).put(std::uint16_t{2});
    w.put(std::uint32_t{133}).put(std::uint16_t{0});
    w.put(std::uint32_t{168}).put(std::uint16_t{0});
    w.put(std::uint16_t{1});
    w.put(std::uint32_t{122})
        .put(std::uint16_t{0})
        .put(std::uint16_t{0})
        .put(std::uint32_t{0})
        .put(std::uint32_t{0x80000000u | 12000});
    auto s = parseInitialSpells(w.data());
    REQUIRE(s);
    CHECK(s->spells == std::vector<std::uint32_t>{133, 168});
    REQUIRE(s->cooldowns.size() == 1);
    CHECK(s->cooldowns[0].categoryCooldown == 12000);
    CHECK(s->cooldowns[0].flag);

    ByteWriter b;
    b.put(std::uint8_t{1});
    for (std::size_t i = 0; i < kActionButtons; ++i) {
        std::uint32_t button = 0;
        if (i == 0) {
            button = 133;
        } else if (i == 1) {
            button = 0x80000000u | 159;
        }
        b.put(button);
    }
    auto a = parseActionButtons(b.data());
    REQUIRE(a);
    CHECK(actionId(a->slots[0]) == 133);
    CHECK(actionType(a->slots[0]) == action_type::Spell);
    CHECK(actionType(a->slots[1]) == action_type::Item);
    CHECK(actionId(a->slots[1]) == 159);

    ByteWriter clear;
    clear.put(std::uint8_t{2});
    auto c = parseActionButtons(clear.data());
    REQUIRE(c);
    CHECK(c->state == 2);
}

TEST_CASE("initial spells: a cooldown count larger than the entries sent (AzerothCore, T-0204)") {
    // Player::SendInitialSpells writes m_spellCooldowns.size() and then skips the cooldowns the client tracks
    // itself: after a Charge and a quick re-login, a count of 2 with one entry.
    ByteWriter w;
    w.put(std::uint8_t{0}).put(std::uint16_t{1});
    w.put(std::uint32_t{100}).put(std::uint16_t{0});
    w.put(std::uint16_t{2});
    w.put(std::uint32_t{100}).put(std::uint16_t{0}).put(std::uint16_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0});
    auto s = parseInitialSpells(w.data());
    REQUIRE(s);
    CHECK(s->spells == std::vector<std::uint32_t>{100});
    REQUIRE(s->cooldowns.size() == 1);
    CHECK(s->cooldowns[0].spellId == 100);

    // Every cooldown skipped: a count and nothing after it.
    ByteWriter none;
    none.put(std::uint8_t{0}).put(std::uint16_t{1}).put(std::uint32_t{100}).put(std::uint16_t{0}).put(std::uint16_t{1});
    auto n = parseInitialSpells(none.data());
    REQUIRE(n);
    CHECK(n->spells.size() == 1);
    CHECK(n->cooldowns.empty());

    // A spell list that ends early is still an error.
    ByteWriter cut;
    cut.put(std::uint8_t{0}).put(std::uint16_t{2}).put(std::uint32_t{100}).put(std::uint16_t{0});
    CHECK_FALSE(parseInitialSpells(cut.data()).has_value());
}

TEST_CASE("spell damage and periodic ticks") {
    ByteWriter w;
    writePackedGuid(w, kWolf);
    writePackedGuid(w, kMage);
    w.put(std::uint32_t{133}).put(std::uint32_t{17}).put(std::uint32_t{0}).put(std::uint8_t{4});
    w.put(std::uint32_t{0}).put(std::uint32_t{3}).put(std::uint8_t{0}).put(std::uint8_t{0});
    w.put(std::uint32_t{0}).put(std::uint32_t{0x2}).put(std::uint8_t{0});
    auto d = parseSpellDamage(w.data());
    REQUIRE(d);
    CHECK(d->target == kWolf);
    CHECK(d->caster == kMage);
    CHECK(d->damage == 17);
    CHECK(d->schoolMask == 4);
    CHECK(d->resisted == 3);
    CHECK(d->crit());

    ByteWriter p;
    writePackedGuid(p, kWolf);
    writePackedGuid(p, kMage);
    p.put(std::uint32_t{133}).put(std::uint32_t{5});
    p.put(std::uint32_t{3}).put(std::uint32_t{2}).put(std::uint32_t{0}).put(std::uint32_t{4});
    p.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint8_t{0});
    p.put(std::uint32_t{24}).put(std::uint32_t{0}).put(std::uint32_t{35});           // energize: 35 mana
    p.put(std::uint32_t{64}).put(std::uint32_t{0}).put(std::uint32_t{12}).put(0.5f); // leech
    p.put(std::uint32_t{99}).put(std::uint32_t{7});                                  // unknown: the end
    auto t = parsePeriodicLog(p.data());
    REQUIRE(t);
    REQUIRE(t->ticks.size() == 3);
    CHECK(t->ticks[0].damage());
    CHECK(t->ticks[0].amount == 2);
    CHECK(t->ticks[1].energize());
    CHECK(t->ticks[1].amount == 35);
    CHECK(t->ticks[2].leech());
    CHECK(t->ticks[2].amount == 12);
    CHECK(t->ticks[2].multiplier == 0.5f);
}

TEST_CASE("aura update: set with duration, from someone else, and removed") {
    ByteWriter w;
    writePackedGuid(w, kWolf);
    w.put(std::uint8_t{0}).put(std::uint32_t{133});
    w.put(std::uint8_t{aura_flag::Negative | aura_flag::Duration}).put(std::uint8_t{1}).put(std::uint8_t{0});
    writePackedGuid(w, kMage);
    w.put(std::uint32_t{4000}).put(std::uint32_t{3990});
    w.put(std::uint8_t{1}).put(std::uint32_t{0}); // slot 1 emptied
    w.put(std::uint8_t{2}).put(std::uint32_t{20217});
    w.put(std::uint8_t{aura_flag::NotCaster | aura_flag::Positive}).put(std::uint8_t{80}).put(std::uint8_t{0});
    auto u = parseAuraUpdate(w.data(), false);
    REQUIRE(u);
    CHECK(u->unit == kWolf);
    REQUIRE(u->slots.size() == 3);
    CHECK(u->slots[0].spellId == 133);
    CHECK(u->slots[0].caster == kMage);
    CHECK(u->slots[0].duration == 4000);
    CHECK(u->slots[0].remaining == 3990);
    CHECK(u->slots[1].spellId == 0);
    CHECK(u->slots[2].caster == kWolf); // NotCaster: its own
    CHECK(u->slots[2].remaining == 0);
}

TEST_CASE("cast spell and cancel cast as the client writes them") {
    SpellTargets t;
    t.mask = target_flag::Unit;
    t.unit = kWolf;
    const auto cast = buildCastSpell(5, 133, t);
    ByteWriter want;
    want.put(std::uint8_t{5}).put(std::uint32_t{133}).put(std::uint8_t{0});
    unitTarget(want, kWolf);
    CHECK(cast == want.data());

    const auto self = buildCastSpell(1, 1459, SpellTargets{});
    CHECK(self.size() == 1 + 4 + 1 + 4);

    const auto cancel = buildCancelCast(133);
    CHECK(cancel == std::vector<std::uint8_t>{0, 133, 0, 0, 0});
}

// The skill frame's packets (T-0617): CMSG_UNLEARN_SKILL / CMSG_SKILL_BUY_STEP put the skill (0x005CE2C0,
// 0x005CE6F0); CMSG_SKILL_BUY_RANK puts a u32 0, the pairs, then writes their count over the 0 (0x005CE5D0).
TEST_CASE("skill packets: the skill id, and the count before the (skill, points) pairs") {
    CHECK(buildSkillId(197) == std::vector<std::uint8_t>{197, 0, 0, 0});
    const std::array<std::pair<std::uint32_t, std::uint32_t>, 2> ups{{{95, 2}, {0x1234, 1}}};
    CHECK(buildSkillBuyRank(ups) ==
          std::vector<std::uint8_t>{2, 0, 0, 0, 95, 0, 0, 0, 2, 0, 0, 0, 0x34, 0x12, 0, 0, 1, 0, 0, 0});
    CHECK(buildSkillBuyRank({}) == std::vector<std::uint8_t>{0, 0, 0, 0});
}

TEST_CASE("cast spell with a missile trajectory: the flag, the pitch and speed, the movement block") {
    SpellTargets t;
    t.mask = target_flag::SourceLocation | target_flag::DestLocation;
    t.source = {.x = 1785.0f, .y = 767.6f, .z = 51.2f};
    t.dest = {.x = 1788.7f, .y = 730.7f, .z = 66.4f};
    MissileTrajectory traj;
    traj.pitch = 0.78f;
    traj.speed = 35.0f;
    traj.mover = 0x432;
    traj.movement.position = {.x = 1784.7f, .y = 767.6f, .z = 50.3f};
    traj.movement.time = 99;
    const auto cast = buildCastSpell(3, 44854, t, &traj);
    ByteWriter want;
    want.put(std::uint8_t{3}).put(std::uint32_t{44854}).put(std::uint8_t{2});
    writeSpellTargets(want, t);
    want.put(0.78f).put(35.0f).put(std::uint8_t{1}).put(std::uint32_t{0xB7});
    writePackedGuid(want, 0x432);
    writeMovementInfo(want, traj.movement);
    CHECK(cast == want.data());
    // The original's capture (Owcastbar, TrajTest): 82 bytes, u8 1 then b7 00 00 00 and the packed guid 03 32 04.
    CHECK(cast.size() == 82);
    CHECK(cast[44] == 1);
    CHECK(cast[45] == 0xB7);
    CHECK(cast[49] == 0x03);

    traj.mover.reset();
    const auto still = buildCastSpell(3, 44854, t, &traj);
    CHECK(still.size() == 6 + 4 + 2 + 24 + 8 + 1);
    CHECK(still.back() == 0);

    const auto pet = buildPetCastSpell(0xF130006F34000001ull, 3, 44854, t, &traj);
    CHECK(pet.size() == still.size() + 8);
    CHECK(std::equal(still.begin(), still.end(), pet.begin() + 8));
}

namespace {
float asFloat(std::uint32_t bits) { return std::bit_cast<float>(bits); }
std::uint32_t asBits(float f) { return std::bit_cast<std::uint32_t>(f); }
} // namespace

// The original's own calls of Spell_C_WatermarkTrajectory (0x007FE520), logged by the hook's trajectory group
// (OW_TRACE_TRAJECTORY=1) on four TrajTest casts: the counter, then pitch, speed, source, destination as raw bits
// before and after.
TEST_CASE("missile trajectory watermark: bit for bit as the original" * doctest::skip(!ow::test::clientDir())) {
    const auto table = ow::core::loadStormHashTable(ow::test::requireValue(ow::test::clientDir()) / "Wow.exe");
    REQUIRE(table.has_value());
    // Each row: the counter, then the eight inputs, then the eight outputs.
    using Row = std::array<std::uint32_t, 17>;
    const std::array samples{
        Row{
            0x432,
            0x3f471afd,
            0x420c0900,
            0x44df2165,
            0x443fe92d,
            0x424cb451,
            0x44df95de,
            0x4436afcd,
            0x4284bccf,
            0x3f471af4,
            0x420c0900,
            0x44df216f,
            0x443fe92d,
            0x424cb451,
            0x44df95d9,
            0x4436afc5,
            0x4284bcc9,
        },
        Row{
            0x433,
            0x3f480223,
            0x420bf89b,
            0x44df2242,
            0x443feec1,
            0x424cb370,
            0x44df96a7,
            0x4436b6db,
            0x4284ee36,
            0x3f480223,
            0x420bf89a,
            0x44df224e,
            0x443feec5,
            0x424cb371,
            0x44df96a4,
            0x4436b6d6,
            0x4284ee31,
        },
        Row{
            0x434,
            0x3f496b46,
            0x420bf5c8,
            0x44df17e9,
            0x44400448,
            0x424ca8d8,
            0x44e5e36d,
            0x44338472,
            0x421c20ed,
            0x3f496b47,
            0x420bf5cb,
            0x44df17ef,
            0x4440044a,
            0x424ca8d1,
            0x44e5e36e,
            0x4433847f,
            0x421c20ed,
        },
        Row{
            0x435,
            0x3f494177,
            0x420c08cc,
            0x44df13fb,
            0x444000ad,
            0x424caf3f,
            0x44e85d47,
            0x444868fe,
            0x41e0174e,
            0x3f49417f,
            0x420c08ce,
            0x44df13f1,
            0x444000ad,
            0x424caf36,
            0x44e85d44,
            0x444868f2,
            0x41e0174f,
        },
    };
    for (const auto& r : samples) {
        float pitch = asFloat(r[1]);
        float speed = asFloat(r[2]);
        Vec3 src{.x = asFloat(r[3]), .y = asFloat(r[4]), .z = asFloat(r[5])};
        Vec3 dst{.x = asFloat(r[6]), .y = asFloat(r[7]), .z = asFloat(r[8])};
        watermarkTrajectory(*table, r[0], pitch, speed, src, dst);
        const std::array got{
            asBits(pitch), asBits(speed), asBits(src.x), asBits(src.y),
            asBits(src.z), asBits(dst.x), asBits(dst.y), asBits(dst.z),
        };
        CHECK(std::ranges::equal(got, std::span(r).subspan(9)));
    }
}

// --- the session's spell state -------------------------------------------------------------

using ow::client::SpellEvent;
using ow::client::SpellState;

namespace {

SpellCast castOf(std::uint64_t caster, std::uint32_t spell, std::uint32_t castTime, std::uint64_t target = 0) {
    SpellCast c;
    c.caster = c.casterItem = caster;
    c.spellId = spell;
    c.castTime = castTime;
    c.targets.mask = (target != 0) ? target_flag::Unit : 0;
    c.targets.unit = target;
    return c;
}

} // namespace

TEST_CASE("spell state: SMSG_INITIAL_SPELLS sorts what we know and starts the running cooldowns") {
    SpellState s;
    InitialSpells spells;
    spells.spells = {6603, 133, 168};
    spells.cooldowns = {
        {.spellId = 133, .cooldown = 3000},
        {.spellId = 168, .categoryCooldown = 1500}, // the longer of the two counts
        {.spellId = 6603},                          // nothing left: no cooldown
    };
    s.initialSpells(spells, 1000);
    CHECK(s.knownGeneration() == 1);
    CHECK(s.known() == std::vector<std::uint32_t>{133, 168, 6603});
    CHECK(s.knows(168));
    CHECK_FALSE(s.knows(116));
    REQUIRE(s.cooldownOf(133));
    CHECK(s.cooldownOf(133)->start == 1000);
    CHECK(s.cooldownOf(133)->duration == 3000);
    REQUIRE(s.cooldownOf(168));
    CHECK(s.cooldownOf(168)->duration == 1500);
    CHECK(s.cooldownOf(6603) == nullptr);

    // A second list replaces the first.
    InitialSpells relearned;
    relearned.spells = {116};
    s.initialSpells(relearned, 2000);
    CHECK(s.known() == std::vector<std::uint32_t>{116});
    CHECK(s.knownGeneration() == 2);
    s.initialSpells(relearned, 3000);
    CHECK(s.knownGeneration() == 2);
}

TEST_CASE("spell state: SMSG_LEARNED_SPELL, SMSG_SUPERCEDED_SPELL and SMSG_REMOVED_SPELL change the known spells") {
    SpellState s;
    InitialSpells spells;
    spells.spells = {6603, 133};
    s.initialSpells(spells, 0);
    ow::core::ByteWriter learned;
    learned.put(std::uint32_t{1459}).put(std::uint16_t{0});
    const auto l = ow::net::parseLearnedSpell(std::move(learned).data());
    REQUIRE(l);
    s.learnSpell(*l);
    CHECK(s.knownGeneration() == 2);
    s.learnSpell(*l); // twice is still once
    CHECK(s.knownGeneration() == 2);
    CHECK(s.known() == std::vector<std::uint32_t>{133, 1459, 6603});
    ow::core::ByteWriter superceded;
    superceded.put(std::uint32_t{133}).put(std::uint32_t{143});
    const auto r = ow::net::parseSupercededSpell(std::move(superceded).data());
    REQUIRE(r);
    CHECK(r->replaced == 133);
    s.supersedeSpell(*r);
    CHECK(s.knownGeneration() == 4);
    CHECK(s.known() == std::vector<std::uint32_t>{143, 1459, 6603});
    s.removeSpell({.spell = 1459, .replaced = 0});
    CHECK(s.knownGeneration() == 5);
    CHECK(s.known() == std::vector<std::uint32_t>{143, 6603});
    CHECK(!ow::net::parseRemovedSpell({}));
}

TEST_CASE("spell state: SMSG_ACTION_BUTTONS fills the bars; state 2 clears them") {
    SpellState s;
    ActionButtons buttons;
    buttons.slots[0] = 133;                                              // a spell
    buttons.slots[13] = (std::uint32_t{action_type::Item} << 24) | 6948; // an item on the second page
    s.actionButtons(buttons);
    CHECK(s.actionBar()[0] == 133);
    CHECK(actionType(s.actionBar()[13]) == action_type::Item);
    CHECK(actionId(s.actionBar()[13]) == 6948);
    CHECK(s.actionBar()[1] == 0);

    s.setAction(1, 168);
    s.setAction(kActionButtons, 116); // out of range: ignored
    CHECK(s.actionBar()[1] == 168);

    ActionButtons cleared;
    cleared.state = 2; // the server's "clear" (talent reset)
    s.actionButtons(cleared);
    CHECK(std::ranges::all_of(s.actionBar(), [](std::uint32_t a) { return a == 0; }));
}

TEST_CASE("spell state: a cast runs from its start to its go") {
    SpellState s;
    s.setSelf(kMage);
    s.spellStart(castOf(kMage, 133, 1500, kWolf), 1000);
    const auto* cast = s.castOf(kMage);
    REQUIRE(cast);
    CHECK(cast->target == kWolf);
    CHECK(cast->progress(1750) == doctest::Approx(0.5f));
    CHECK(cast->progress(9999) == 1.0f);

    s.spellGo(castOf(kMage, 133, 0, kWolf), 2500);
    CHECK_FALSE(s.castOf(kMage));
    const auto events = s.takeEvents();
    REQUIRE(events.size() == 2);
    CHECK(events[0].kind == SpellEvent::Kind::Start);
    CHECK(events[0].ours);
    CHECK(events[1].kind == SpellEvent::Kind::Go);
    CHECK(s.takeEvents().empty());

    // An instant: a start without a cast time leaves no cast bar.
    s.spellStart(castOf(kWolf, 6603, 0), 3000);
    CHECK_FALSE(s.castOf(kWolf));
}

TEST_CASE("spell state: the 0x69 trajectory window (FUN_006FBE30/50/80, FUN_006FBEB0)") {
    SpellState s;
    s.setSelf(kMage);
    CHECK(s.trajectoryWindowOf(kMage) == nullptr);
    // A send alone is not enough: the window opens when the server's SPELL_START for that spell arrives.
    s.trajectorySent(kMage, 44854, 1000);
    REQUIRE(s.trajectoryWindowOf(kMage) != nullptr);
    CHECK(s.trajectoryWindowOf(kMage)->spellId == 44854);
    CHECK(s.trajectoryWindowOf(kMage)->sentAt == 1000);
    CHECK_FALSE(s.trajectoryWindowOf(kMage)->open());
    // Another spell's start does not fill it; an instant one (castTime 0) does, as the client's handler does.
    s.spellStart(castOf(kMage, 133, 0), 1100);
    CHECK_FALSE(s.trajectoryWindowOf(kMage)->open());
    s.spellStart(castOf(kMage, 44854, 0), 1200);
    CHECK(s.trajectoryWindowOf(kMage)->open());
    CHECK(s.trajectoryWindowOf(kMage)->startedAt == 1200);
    // Another spell's end leaves it; its own clears it (FUN_006FBE80 compares the spell).
    s.spellGo(castOf(kMage, 133, 0), 1300);
    CHECK(s.trajectoryWindowOf(kMage)->open());
    s.spellGo(castOf(kMage, 44854, 0), 1400);
    CHECK(s.trajectoryWindowOf(kMage) == nullptr);

    // A refusal and an interruption end it too, and so does the unit going.
    s.trajectorySent(kMage, 44854, 2000);
    s.spellStart(castOf(kMage, 44854, 1000), 2100);
    s.castFailed({.castCount = 2, .spellId = 44854, .result = 0x69, .arg1 = {}, .arg2 = {}}, 2200);
    CHECK(s.trajectoryWindowOf(kMage) == nullptr);
    s.trajectorySent(kMage, 44854, 2300);
    s.spellStart(castOf(kMage, 44854, 1000), 2400);
    s.spellFailure({.caster = kMage, .castCount = 3, .spellId = 44854, .reason = 0x28}, 2500);
    CHECK(s.trajectoryWindowOf(kMage) == nullptr);
    s.trajectorySent(kMage, 44854, 2600);
    s.forget(kMage);
    CHECK(s.trajectoryWindowOf(kMage) == nullptr);
    // A new send replaces what the last one was for.
    s.trajectorySent(kMage, 44854, 2700);
    s.spellStart(castOf(kMage, 44854, 0), 2800);
    s.trajectorySent(kMage, 49872, 2900);
    CHECK_FALSE(s.trajectoryWindowOf(kMage)->open());
    CHECK(s.trajectoryWindowOf(kMage)->spellId == 49872);
}

TEST_CASE("spell state: interruptions and refusals") {
    SpellState s;
    s.setSelf(kMage);
    s.spellStart(castOf(kWolf, 300, 2000), 0);
    s.spellFailure({.caster = kWolf, .castCount = 0, .spellId = 999, .reason = 40}, 10); // another spell: not this cast
    CHECK(s.castOf(kWolf));
    s.spellFailure({.caster = kWolf, .castCount = 0, .spellId = 300, .reason = 40}, 20);
    s.spellFailure({.caster = kWolf, .castCount = 0, .spellId = 300, .reason = 40},
                   20); // _FAILED_OTHER, the same interruption again
    CHECK_FALSE(s.castOf(kWolf));
    auto events = s.takeEvents();
    REQUIRE(events.size() == 2);
    CHECK(events[1].kind == SpellEvent::Kind::Interrupted);

    s.castFailed({.castCount = 1, .spellId = 133, .result = 0x61, .arg1 = {}, .arg2 = {}}, 30);
    events = s.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == SpellEvent::Kind::Failed);
    CHECK(events[0].result == 0x61);
}

TEST_CASE("spell packets: MSG_CHANNEL_START, MSG_CHANNEL_UPDATE and SMSG_SPELL_DELAYED") {
    ByteWriter start;
    writePackedGuid(start, kMage);
    start.put(std::uint32_t{5143}).put(std::int32_t{5000}); // Arcane Missiles, 5 s
    const auto s = parseChannelStart(start.data());
    REQUIRE(s);
    CHECK(s->caster == kMage);
    CHECK(s->spellId == 5143);
    CHECK(s->duration == 5000);

    ByteWriter update;
    writePackedGuid(update, kWolf);
    update.put(std::uint32_t{1500});
    const auto u = parseCastTimeChange(update.data());
    REQUIRE(u);
    CHECK(u->caster == kWolf);
    CHECK(u->time == 1500);
    CHECK_FALSE(parseCastTimeChange(std::span(update.data()).first(3)));
}

TEST_CASE("spell state: a channel from its start to an update of 0 (0x00801C90, 0x00801DB0)") {
    SpellState s;
    s.setSelf(kMage);
    s.channelStart({.caster = kMage, .spellId = 5143, .duration = 0}, 100); // no duration: nothing
    CHECK_FALSE(s.channelOf(kMage));
    CHECK(s.takeEvents().empty());

    s.spellStart(castOf(kMage, 133, 1500, kWolf), 500);
    s.channelStart({.caster = kMage, .spellId = 5143, .duration = 5000}, 1000);
    CHECK_FALSE(s.castOf(kMage)); // the channel takes the cast's place
    const auto* channel = s.channelOf(kMage);
    REQUIRE(channel);
    CHECK(channel->spellId == 5143);
    CHECK(channel->start == 1000);
    CHECK(channel->end == 6000);
    CHECK(channel->running(5999));
    CHECK_FALSE(channel->running(6000));
    auto events = s.takeEvents();
    REQUIRE(events.size() == 2);
    CHECK(events[1].kind == SpellEvent::Kind::ChannelStart);
    CHECK(events[1].spellId == 5143);
    CHECK(events[1].castCount == 0);
    CHECK(events[1].ours);

    // Pushed back at 2000 with 3500 left: the end is 5500, and the start keeps the length of 5000.
    s.channelUpdate({.caster = kMage, .time = 3500}, 2000);
    CHECK(channel->end == 5500);
    CHECK(channel->start == 500);
    s.channelUpdate({.caster = kWolf, .time = 3500}, 2000); // it channels nothing
    events = s.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == SpellEvent::Kind::ChannelUpdate);

    s.channelUpdate({.caster = kMage, .time = 0}, 5500);
    CHECK_FALSE(s.channelOf(kMage));
    events = s.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == SpellEvent::Kind::ChannelStop);
    CHECK(events[0].spellId == 5143);
}

TEST_CASE("spell state: SMSG_SPELL_DELAYED moves the cast in progress (0x00801B80)") {
    SpellState s;
    s.setSelf(kMage);
    s.spellDelayed({.caster = kMage, .time = 500}, 0); // no cast: nothing
    CHECK(s.takeEvents().empty());

    s.channelStart({.caster = kMage, .spellId = 5143, .duration = 5000}, 0);
    auto cast = castOf(kMage, 133, 2500, kWolf);
    cast.castCount = 9;
    s.spellStart(cast, 1000);
    (void)s.takeEvents();
    s.spellDelayed({.caster = kMage, .time = 500}, 1200);
    REQUIRE(s.castOf(kMage));
    CHECK(s.castOf(kMage)->start == 1500);
    CHECK(s.castOf(kMage)->duration == 2500);
    CHECK_FALSE(s.channelOf(kMage)); // the handler clears the channel fields
    const auto events = s.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == SpellEvent::Kind::Delayed);
    CHECK(events[0].spellId == 133);
    CHECK(events[0].castCount == 9);
}

TEST_CASE("spell state: which casts the channel and delay handlers show") {
    SpellState s;
    s.setSelf(kMage);
    // 1: no record. 2: a ranged attack. 3: hidden from others (Attributes 0x80). 4: AttributesEx3 0x2000, which only
    // the channel handlers test. 5: AttributesEx4 0x1. 6: a ranged attack that AttributesEx4 0x08000000 shows anyway.
    s.setSpellShowLookup([](std::uint32_t id) -> std::optional<ow::client::SpellShowFlags> {
        switch (id) {
        case 2: return ow::client::SpellShowFlags{.attributes = 0x2, .attributesEx3 = 0, .attributesEx4 = 0};
        case 3: return ow::client::SpellShowFlags{.attributes = 0x80, .attributesEx3 = 0, .attributesEx4 = 0};
        case 4: return ow::client::SpellShowFlags{.attributes = 0, .attributesEx3 = 0x2000, .attributesEx4 = 0};
        case 5: return ow::client::SpellShowFlags{.attributes = 0, .attributesEx3 = 0, .attributesEx4 = 0x1};
        case 6: return ow::client::SpellShowFlags{.attributes = 0x2, .attributesEx3 = 0, .attributesEx4 = 0x08000000};
        case 7: return ow::client::SpellShowFlags{};
        default: return std::nullopt;
        }
    });
    const auto channels = [&](std::uint64_t caster, std::uint32_t spell) {
        s.forget(caster);
        s.channelStart({.caster = caster, .spellId = spell, .duration = 1000}, 0);
        return s.channelOf(caster) != nullptr;
    };
    CHECK_FALSE(channels(kMage, 1));
    CHECK_FALSE(channels(kMage, 2)); // not even our own
    CHECK(channels(kMage, 3));       // ours: the rest is not asked
    CHECK(channels(kMage, 4));
    CHECK(channels(kMage, 5));
    CHECK_FALSE(channels(kWolf, 3));
    CHECK_FALSE(channels(kWolf, 4));
    CHECK_FALSE(channels(kWolf, 5));
    CHECK(channels(kWolf, 6));
    CHECK(channels(kWolf, 7));

    const auto delays = [&](std::uint32_t spell) {
        s.spellStart(castOf(kWolf, spell, 2000), 0);
        (void)s.takeEvents();
        s.spellDelayed({.caster = kWolf, .time = 100}, 0);
        return !s.takeEvents().empty();
    };
    CHECK_FALSE(delays(3));
    CHECK(delays(4)); // the delay handler does not test AttributesEx3
    CHECK_FALSE(delays(5));
}

TEST_CASE("spell state: cooldowns, deferred and cleared") {
    SpellState s;
    s.setSelf(kMage);
    s.spellCooldown({.guid = kMage, .flags = 0, .spells = {{.spellId = 122, .cooldown = 25000}}}, 100);
    REQUIRE(s.cooldownOf(122));
    CHECK(s.cooldownOf(122)->start == 100);
    CHECK(s.cooldownOf(122)->duration == 25000);
    s.spellCooldown({.guid = kWolf, .flags = 0, .spells = {{.spellId = 1, .cooldown = 1}}}, 100); // not ours
    CHECK_FALSE(s.cooldownOf(1));

    s.spellCooldown({.guid = kMage, .flags = 1, .spells = {{.spellId = 543, .cooldown = 30000}}},
                    200); // starts at its event
    CHECK_FALSE(s.cooldownOf(543));
    s.cooldownEvent({.spellId = 543, .guid = kMage}, 900);
    REQUIRE(s.cooldownOf(543));
    CHECK(s.cooldownOf(543)->start == 900);
    CHECK(s.cooldownOf(543)->duration == 30000);
    s.clearCooldown({.spellId = 543, .guid = kMage});
    CHECK_FALSE(s.cooldownOf(543));
}

TEST_CASE("spell state: pet cooldowns are a separate list, reset by SMSG_PET_SPELLS") {
    SpellState s;
    s.setSelf(kMage);
    s.petSpells(kWolf,
                {
                    {.spellId = 17253, .cooldownMs = 1000, .categoryCooldownMs = 6000},
                    {.spellId = 3110, .cooldownMs = 1500, .categoryCooldownMs = 500, .onHold = true},
                },
                1000);
    CHECK(s.petGuid() == kWolf);
    REQUIRE(s.petCooldownOf(17253));
    CHECK(s.petCooldownOf(17253)->start == 1000);
    CHECK(s.petCooldownOf(17253)->duration == 6000); // the longer of the two counts
    CHECK_FALSE(s.petCooldownOf(3110));              // on hold: no cooldown until its event
    CHECK_FALSE(s.cooldownOf(17253));                // not on our list

    // SMSG_SPELL_COOLDOWN and its event go to the list of the guid SMSG_PET_SPELLS named.
    s.spellCooldown({.guid = kWolf, .flags = 0, .spells = {{.spellId = 26064, .cooldown = 45000}}}, 2000);
    REQUIRE(s.petCooldownOf(26064));
    CHECK(s.petCooldownOf(26064)->duration == 45000);
    s.spellCooldown({.guid = kMage, .flags = 0, .spells = {{.spellId = 133, .cooldown = 3000}}}, 2000);
    CHECK(s.cooldownOf(133) != nullptr);
    s.spellCooldown({.guid = kWolf, .flags = 1, .spells = {{.spellId = 1850, .cooldown = 180000}}}, 2500);
    CHECK_FALSE(s.petCooldownOf(1850));
    s.cooldownEvent({.spellId = 1850, .guid = kWolf}, 9000);
    REQUIRE(s.petCooldownOf(1850));
    CHECK(s.petCooldownOf(1850)->start == 9000);
    s.clearCooldown({.spellId = 1850, .guid = kWolf});
    CHECK_FALSE(s.petCooldownOf(1850));

    // A bar update clears the old list first even when the pet is unchanged (0x00804420 -> 0x00802A50).
    s.petSpells(kWolf, {}, 10000);
    CHECK(s.petCooldowns().empty());
    CHECK(s.petGuid() == kWolf);
    s.startPetCooldown(26064, {.start = 11000, .recovery = 45000});
    REQUIRE(s.petCooldownOf(26064) == nullptr);
    REQUIRE(s.petStartedCooldowns().contains(26064));
    s.petSpells(0, {}, 12000); // dismissed: the bar and its list go away
    CHECK(s.petGuid() == 0);
    CHECK(s.petStartedCooldowns().empty());

    // A GO by our minion is marked as the pet's; an ordinary GO by us is not.
    s.spellGo(castOf(kWolf, 17253, 0, kMage), 13000, true);
    auto events = s.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].pet);
    CHECK_FALSE(events[0].ours);
    CHECK(events[0].caster == kWolf);
    s.spellGo(castOf(kMage, 133, 0), 14000);
    events = s.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK_FALSE(events[0].pet);
    CHECK(events[0].ours);
}

TEST_CASE("spell state: NOT_READY clears only the cooldowns waiting on their event") {
    SpellState s;
    s.setSelf(kMage);
    s.startCooldown(12043,
                    {.start = 1000, .category = 4, .categoryRecovery = 60000, .onEvent = true}); // Presence of Mind
    s.startCooldown(439, {.item = 118, .start = 1000, .category = 4, .categoryRecovery = 60000, .onEvent = true});
    s.startCooldown(2139, {.start = 1000, .recovery = 24000}); // Counterspell: ready on its own
    s.spellCooldown({.guid = kMage, .flags = 1, .spells = {{.spellId = 543, .cooldown = 30000}}}, 1000);

    CHECK(s.clearEventCooldown(12043, 0, 4));
    CHECK_FALSE(s.startedCooldowns().contains(12043));
    CHECK_FALSE(s.startedCooldowns().contains(439)); // same category, also waiting
    CHECK(s.startedCooldowns().contains(2139));      // not waiting: untouched
    CHECK(s.cooldownChanges() == 5);                 // three starts, the deferred entry and the clear

    CHECK(s.clearEventCooldown(543, 0, 0)); // the server's flag-1 entry goes too
    CHECK(s.clearEventCooldown(2139, 0, 0) == false);
    CHECK(s.startedCooldowns().contains(2139));
}

TEST_CASE("spell state: a cooldown event that came before its entry was made") {
    SpellState s;
    s.setSelf(kMage);
    // A potion out of combat: SPELL_GO at 1000, the event right behind it at 1010; the bar makes the entry later.
    s.cooldownEvent({.spellId = 439, .guid = kMage}, 1010);
    s.startCooldown(439, {.item = 118, .start = 1000, .category = 4, .categoryRecovery = 60000, .onEvent = true});
    CHECK_FALSE(s.startedCooldowns().at(439).onEvent);
    CHECK(s.startedCooldowns().at(439).start == 1010);
    // The next one in combat: the old event is spent, the entry waits; the event then starts it.
    s.startCooldown(439, {.item = 118, .start = 70000, .category = 4, .categoryRecovery = 60000, .onEvent = true});
    CHECK(s.startedCooldowns().at(439).onEvent);
    s.cooldownEvent({.spellId = 439, .guid = kMage}, 90000);
    CHECK_FALSE(s.startedCooldowns().at(439).onEvent);
    CHECK(s.startedCooldowns().at(439).start == 90000);
    // An event from before the cast does not count.
    s.cooldownEvent({.spellId = 439, .guid = kMage}, 150000); // nothing waits: remembered
    s.startCooldown(439, {.item = 118, .start = 160000, .category = 4, .categoryRecovery = 60000, .onEvent = true});
    CHECK(s.startedCooldowns().at(439).onEvent);
}

TEST_CASE("spell state: auras by slot, _ALL replaces them") {
    SpellState s;
    AuraUpdate u;
    u.unit = kWolf;
    AuraSlot a;
    a.slot = 3;
    a.spellId = 133;
    a.flags = aura_flag::Duration;
    a.duration = 8000;
    a.remaining = 8000;
    u.slots = {a};
    s.auraUpdate(u, 1000);
    const auto* auras = s.aurasOf(kWolf);
    REQUIRE(auras);
    REQUIRE(auras->contains(3));
    CHECK(auras->at(3).left(3000) == 6000);
    CHECK(auras->at(3).left(99000) == 0);

    u.slots = {AuraSlot{.slot = 3, .spellId = 0}};
    s.auraUpdate(u, 2000);
    CHECK_FALSE(s.aurasOf(kWolf));

    u.slots = {a};
    s.auraUpdate(u, 0);
    a.slot = 5;
    u.all = true;
    u.slots = {a};
    s.auraUpdate(u, 0);
    REQUIRE(s.aurasOf(kWolf));
    CHECK(s.aurasOf(kWolf)->size() == 1);
    CHECK(s.aurasOf(kWolf)->contains(5));
    s.forget(kWolf);
    CHECK_FALSE(s.aurasOf(kWolf));
}

TEST_CASE("spell state: a unit's aura lists stay with it and each update asks for a new sort") {
    SpellState s;
    CHECK_FALSE(s.auraOrder(kWolf));
    AuraUpdate u;
    u.unit = kWolf;
    u.slots = {AuraSlot{.slot = 3, .spellId = 133, .flags = 1}};
    s.auraUpdate(u, 1000);
    auto* order = s.auraOrder(kWolf);
    REQUIRE(order);
    CHECK_FALSE(order->sorted);
    order->all = {{.slot = 3, .spellId = 133}};
    order->sorted = true;
    // The last aura going leaves the lists to the next sort (the client's unit keeps its arrays).
    u.slots = {AuraSlot{.slot = 3, .spellId = 0}};
    s.auraUpdate(u, 2000);
    CHECK_FALSE(s.aurasOf(kWolf));
    REQUIRE(s.auraOrder(kWolf) == order);
    CHECK(order->all.size() == 1);
    CHECK_FALSE(order->sorted);
    // One entry per packet, for UNIT_AURA.
    CHECK(s.takeAuraUpdates() == std::vector<std::uint64_t>{kWolf, kWolf});
    CHECK(s.takeAuraUpdates().empty());
    s.forget(kWolf);
    CHECK_FALSE(s.auraOrder(kWolf));
}

TEST_CASE("spell state: the cast count skips 0") {
    SpellState s;
    std::uint8_t last = 0;
    for (int i = 0; i < 300; ++i) {
        last = s.nextCastCount();
        CHECK(last != 0);
    }
    CHECK(last == 300 - 255);
}

TEST_CASE("spell modifiers: SMSG_SET_FLAT/PCT_SPELL_MODIFIER set a bit and op's total") {
    const auto modifier = [](std::uint8_t bit, std::uint8_t op, std::int32_t value) {
        ByteWriter w; // Player::SendSpellModifier's order: bit, op, value
        w.put(bit).put(op).put(value);
        return std::move(w).data();
    };
    const auto m = parseSpellModifier(modifier(65, 14, -10));
    REQUIRE(m);
    CHECK(m->bit == 65);
    CHECK(m->op == 14);
    CHECK(m->value == -10);
    CHECK_FALSE(parseSpellModifier(std::vector<std::uint8_t>{1, 2, 3}));
    CHECK_FALSE(parseSpellModifier(modifier(96, 0, 1))); // only 96 family bits
    CHECK_FALSE(parseSpellModifier(modifier(0, 31, 1))); // and 31 ops

    ow::test::SessionFixture f;
    const auto& mods = f.session().spells().modifiers();
    f.deliver(opcode::SMSG_SET_FLAT_SPELL_MODIFIER, modifier(3, 5, 4));
    f.deliver(opcode::SMSG_SET_PCT_SPELL_MODIFIER, modifier(3, 5, 20));
    CHECK(mods.flat[3 * kSpellModifierOps + 5] == 4);
    CHECK(mods.pct[3 * kSpellModifierOps + 5] == 20);
    f.deliver(opcode::SMSG_SET_FLAT_SPELL_MODIFIER, modifier(3, 5, 6)); // a total, not a change
    CHECK(mods.flat[3 * kSpellModifierOps + 5] == 6);
}
