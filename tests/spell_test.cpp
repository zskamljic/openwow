#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp" // writePackedGuid
#include "ow/net/spell.hpp"

#include <doctest/doctest.h>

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
    w.put(std::uint32_t{1500});                                               // cast time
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
    w.put(std::uint8_t{0}).put(std::uint32_t{49998})
        .put(cast_flag::PowerLeft | cast_flag::RuneList | cast_flag::Immunity);
    w.put(std::uint32_t{0});
    w.put(std::uint32_t{0}); // targets: self
    w.put(std::uint32_t{77});                                    // power left
    w.put(std::uint8_t{0x3F}).put(std::uint8_t{0x3C}).put(std::uint8_t{9}).put(std::uint8_t{9}); // runes 0, 1 spent
    w.put(std::uint32_t{1}).put(std::uint32_t{2});               // immunity
    auto s = parseSpellStart(w.data());
    REQUIRE(s);
    CHECK(s->targets.mask == 0);
    CHECK(s->power == 77);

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
        w.put(std::uint8_t{4}).put(std::uint32_t{133}).put(std::uint8_t{0x5F}); // SPELL_FAILED_OUT_OF_RANGE-ish
        auto f = parseCastFailed(w.data());
        REQUIRE(f);
        CHECK(f->castCount == 4);
        CHECK(f->result == 0x5F);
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
    w.put(std::uint32_t{122}).put(std::uint16_t{0}).put(std::uint16_t{0}).put(std::uint32_t{0})
        .put(std::uint32_t{0x80000000u | 12000});
    auto s = parseInitialSpells(w.data());
    REQUIRE(s);
    CHECK(s->spells == std::vector<std::uint32_t>{133, 168});
    REQUIRE(s->cooldowns.size() == 1);
    CHECK(s->cooldowns[0].categoryCooldown == 12000);
    CHECK(s->cooldowns[0].flag);

    ByteWriter b;
    b.put(std::uint8_t{1});
    for (std::size_t i = 0; i < kActionButtons; ++i)
        b.put(i == 0 ? std::uint32_t{133} : i == 1 ? std::uint32_t{0x80000000u | 159} : std::uint32_t{0});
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
    p.put(std::uint32_t{133}).put(std::uint32_t{1});
    p.put(std::uint32_t{3}).put(std::uint32_t{2}).put(std::uint32_t{0}).put(std::uint32_t{4});
    p.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint8_t{0});
    auto t = parsePeriodicLog(p.data());
    REQUIRE(t);
    REQUIRE(t->ticks.size() == 1);
    CHECK(t->ticks[0].damage());
    CHECK(t->ticks[0].amount == 2);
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
