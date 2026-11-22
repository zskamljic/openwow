// The power tick, experience, environment damage and the small logs (T-0186): each parser against
// the bytes a capture of the original client holds, and client::Session's handlers through
// SessionFixture.

#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/combat.hpp"
#include "ow/net/logs.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <utility>
#include <vector>

namespace opcode = ow::net::opcode;
namespace uf = ow::net::uf;
using ow::test::SessionFixture;

namespace {

std::vector<std::uint8_t> powerUpdate(std::uint64_t unit, std::uint8_t type, std::uint32_t value) {
    ow::core::ByteWriter w;
    ow::net::writePackedGuid(w, unit);
    w.put(type).put(value);
    return std::move(w).data();
}

} // namespace

TEST_CASE("net: SMSG_POWER_UPDATE from captures - a mana tick and a pet's happiness") {
    // captures/2026-10-12-191321.owpk at 124.212s: unit 0xFC, mana 3184.
    const std::vector<std::uint8_t> mana{0x01, 0xfc, 0x00, 0x70, 0x0c, 0x00, 0x00};
    const auto m = ow::net::parsePowerUpdate(mana);
    REQUIRE(m);
    CHECK(m->unit == 0xFC);
    CHECK(m->powerType == ow::net::power::kMana);
    CHECK(m->value == 3184);

    // captures/2026-10-11-185601.owpk at 326.416s: a pet (high guid 0xF140) and its happiness.
    const std::vector<std::uint8_t> pet{0xd9, 0x02, 0x34, 0x01, 0x40, 0xf1, 0x04, 0xd8, 0xff, 0x0e, 0x00};
    const auto h = ow::net::parsePowerUpdate(pet);
    REQUIRE(h);
    CHECK(h->unit == 0xF140000134000002ULL);
    CHECK(h->powerType == ow::net::power::kHappiness);
    CHECK(h->value == 0x0EFFD8);

    CHECK_FALSE(ow::net::parsePowerUpdate(std::span(mana).first(6)));
}

TEST_CASE("net: SMSG_LOG_XPGAIN - only a kill carries the base xp and the group rate") {
    // captures/2026-10-13-135355.owpk at 266.428s: a non-kill gain of 45 (the discovery below).
    const std::vector<std::uint8_t> quest{0, 0, 0, 0, 0, 0, 0, 0, 0x2d, 0, 0, 0, 0x01, 0x00};
    const auto q = ow::net::parseLogXpGain(quest);
    REQUIRE(q);
    CHECK(q->victim == 0);
    CHECK(q->total == 45);
    CHECK(q->type == 1);
    CHECK(q->base == 0);
    CHECK(q->groupRate == 1.0f);
    CHECK(q->recruitAFriend == 0);

    // A kill, as 0x0050C720 reads it: the base and the rate between the type and the RaF byte.
    ow::core::ByteWriter w;
    w.put(std::uint64_t{0xF130000000001234}).put(std::uint32_t{120}).put(std::uint8_t{0});
    w.put(std::uint32_t{100}).put(0.5f).put(std::uint8_t{1});
    const auto k = ow::net::parseLogXpGain(std::move(w).data());
    REQUIRE(k);
    CHECK(k->victim == 0xF130000000001234ULL);
    CHECK(k->total == 120);
    CHECK(k->type == 0);
    CHECK(k->base == 100);
    CHECK(k->groupRate == 0.5f);
    CHECK(k->recruitAFriend == 1);

    // A kill without its base and rate is short, a non-kill with them has bytes left over.
    CHECK_FALSE(ow::net::parseLogXpGain(std::vector<std::uint8_t>{0, 0, 0, 0, 0, 0, 0, 0, 0x2d, 0, 0, 0, 0x00, 0x00}));
    auto longer = quest;
    longer.insert(longer.end() - 1, {0, 0, 0, 0, 0, 0, 0x80, 0x3f});
    CHECK_FALSE(ow::net::parseLogXpGain(longer));
}

TEST_CASE("net: SMSG_EXPLORATION_EXPERIENCE - the area and its xp") {
    // captures/2026-10-13-135355.owpk at 266.428s: AreaTable 87 (Goldshire), 45 xp.
    const auto d = ow::net::parseExplorationExperience(std::vector<std::uint8_t>{0x57, 0, 0, 0, 0x2d, 0, 0, 0});
    REQUIRE(d);
    CHECK(d->area == 87);
    CHECK(d->xp == 45);
    CHECK_FALSE(ow::net::parseExplorationExperience(std::vector<std::uint8_t>{0x57, 0, 0, 0}));
}

TEST_CASE("net: SMSG_ENVIRONMENTAL_DAMAGE_LOG - a full guid, the type, damage, absorbed, resisted") {
    // captures/2026-10-12-191321.owpk at 390.349s: player 0x3EA fell for 55.
    const std::vector<std::uint8_t> fall{0xea, 0x03, 0, 0, 0, 0, 0, 0, 0x02, 0x37, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const auto f = ow::net::parseEnvironmentalDamageLog(fall);
    REQUIRE(f);
    CHECK(f->victim == 0x3EA);
    CHECK(f->type == ow::net::environmentDamage::kFall);
    CHECK(f->damage == 55);

    // The client's order (0x00755270 makes the 4th field an absorb, the 5th a resist), not
    // AzerothCore's (docs/re/server-quirks.md).
    ow::core::ByteWriter w;
    w.put(std::uint64_t{0x9D}).put(ow::net::environmentDamage::kLava);
    w.put(std::uint32_t{300}).put(std::uint32_t{20}).put(std::uint32_t{10});
    const auto l = ow::net::parseEnvironmentalDamageLog(std::move(w).data());
    REQUIRE(l);
    CHECK(l->damage == 300);
    CHECK(l->absorbed == 20);
    CHECK(l->resisted == 10);

    CHECK_FALSE(ow::net::parseEnvironmentalDamageLog(std::span(fall).first(20)));
}

TEST_CASE("net: SMSG_SPELLENERGIZELOG - packed target and caster, spell, power, amount") {
    // captures/2026-10-11-113542.owpk at 130.776s: player 0x3EC gains 90 rage from spell 34846.
    const std::vector<std::uint8_t> rage{
        0x03, 0xec, 0x03, 0x03, 0xec, 0x03, 0x1e, 0x88, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x5a, 0x00, 0x00, 0x00,
    };
    const auto e = ow::net::parseEnergizeLog(rage);
    REQUIRE(e);
    CHECK(e->target == 0x3EC);
    CHECK(e->caster == 0x3EC);
    CHECK(e->spellId == 34846);
    CHECK(e->powerType == ow::net::power::kRage);
    CHECK(e->amount == 90);
    CHECK_FALSE(ow::net::parseEnergizeLog(std::span(rage).first(17)));
}

TEST_CASE("net: SMSG_ITEM_PUSH_RESULT - a created item into the backpack") {
    // captures/2026-10-13-165914.owpk at 673.993s: player 0x3EA made one item 3732, backpack slot 24.
    const std::vector<std::uint8_t> payload{
        0xea, 0x03, 0, 0, 0, 0, 0, 0, // player
        0,    0,    0, 0,             // received
        1,    0,    0, 0,             // created
        1,    0,    0, 0,             // show in chat
        0xff,                         // bag
        0x18, 0,    0, 0,             // slot
        0x94, 0x0e, 0, 0,             // item
        0,    0,    0, 0,             // suffix factor
        0,    0,    0, 0,             // random property
        1,    0,    0, 0,             // count
        1,    0,    0, 0,             // count in inventory
    };
    REQUIRE(payload.size() == 45);
    const auto p = ow::net::parseItemPushResult(payload);
    REQUIRE(p);
    CHECK(p->player == 0x3EA);
    CHECK(p->received == 0);
    CHECK(p->created == 1);
    CHECK(p->showInChat == 1);
    CHECK(p->bag == 0xFF);
    CHECK(p->slot == 24);
    CHECK(p->itemEntry == 3732);
    CHECK(p->suffixFactor == 0);
    CHECK(p->randomProperty == 0);
    CHECK(p->count == 1);
    CHECK(p->countInInventory == 1);
    CHECK_FALSE(ow::net::parseItemPushResult(std::span(payload).first(44)));
}

TEST_CASE("net: SMSG_ENCHANTMENTLOG - packed target and caster, item, enchantment") {
    // captures/2026-10-21-203621.owpk at 513.745s: player 0x1B7 enchants their own item 11750.
    const std::vector<std::uint8_t> ench{0x03, 0xb7, 0x01, 0x03, 0xb7, 0x01, 0xe6, 0x2d, 0, 0, 0x20, 0x0e, 0, 0};
    const auto e = ow::net::parseEnchantmentLog(ench);
    REQUIRE(e);
    CHECK(e->target == 0x1B7);
    CHECK(e->caster == 0x1B7);
    CHECK(e->itemEntry == 11750);
    CHECK(e->enchantSpell == 3616);
    CHECK_FALSE(ow::net::parseEnchantmentLog(std::span(ench).first(13)));
}

TEST_CASE("session: SMSG_POWER_UPDATE sets the unit's power field, clamped to its maximum") {
    SessionFixture f({
        {uf::UNIT_FIELD_HEALTH, 100},
        {uf::UNIT_FIELD_MAXHEALTH, 100},
        {uf::UNIT_FIELD_POWER1 + ow::net::power::kRage, 50},
        {uf::UNIT_FIELD_MAXPOWER1 + ow::net::power::kRage, 100},
    });
    const auto rage = [&] {
        return f.session().objects().find(SessionFixture::kSelf)->u32(uf::UNIT_FIELD_POWER1 + ow::net::power::kRage);
    };
    const auto version = f.session().objects().find(SessionFixture::kSelf)->valuesVersion();

    f.deliver(opcode::SMSG_POWER_UPDATE, powerUpdate(SessionFixture::kSelf, ow::net::power::kRage, 80));
    CHECK(rage() == 80);
    CHECK(f.session().objects().find(SessionFixture::kSelf)->valuesVersion() != version);

    // orig: CGUnit_C::SetPower @ 0x00722C50 caps it at the unit's maximum.
    f.deliver(opcode::SMSG_POWER_UPDATE, powerUpdate(SessionFixture::kSelf, ow::net::power::kRage, 250));
    CHECK(rage() == 100);

    // A unit we do not have, and a power type with no field, change nothing.
    f.deliver(opcode::SMSG_POWER_UPDATE, powerUpdate(0xF130000000004321, ow::net::power::kRage, 5));
    f.deliver(opcode::SMSG_POWER_UPDATE, powerUpdate(SessionFixture::kSelf, 7, 5));
    CHECK(rage() == 100);
}

TEST_CASE("session: experience and discoveries queue up in arrival order") {
    SessionFixture f;
    (void)f.session().takeXpEvents();
    ow::core::ByteWriter kill;
    kill.put(std::uint64_t{0xF130000000001234}).put(std::uint32_t{120}).put(std::uint8_t{0});
    kill.put(std::uint32_t{100}).put(1.2f).put(std::uint8_t{0});
    f.deliver(opcode::SMSG_LOG_XPGAIN, std::move(kill).data());
    f.deliver(opcode::SMSG_EXPLORATION_EXPERIENCE, std::vector<std::uint8_t>{0x57, 0, 0, 0, 0x2d, 0, 0, 0});

    const auto xp = f.session().takeXpEvents();
    REQUIRE(xp.size() == 2);
    CHECK(xp[0].victim == 0xF130000000001234ULL);
    CHECK(xp[0].amount == 120);
    CHECK(xp[0].base == 100);
    CHECK(xp[0].groupRate == 1.2f);
    CHECK(xp[0].type == 0);
    CHECK(xp[0].kind == ow::client::XpEvent::Kind::Kill);
    CHECK(xp[1].kind == ow::client::XpEvent::Kind::Exploration);
    CHECK(xp[1].area == 87);
    CHECK(xp[1].amount == 45);
    CHECK(f.session().takeXpEvents().empty());
}

TEST_CASE("session: environment damage and a power gain become combat events") {
    SessionFixture f;
    (void)f.session().takeCombatEvents();
    ow::core::ByteWriter fall;
    fall.put(SessionFixture::kSelf).put(ow::net::environmentDamage::kFall);
    fall.put(std::uint32_t{55}).put(std::uint32_t{0}).put(std::uint32_t{0});
    f.deliver(opcode::SMSG_ENVIRONMENTAL_DAMAGE_LOG, std::move(fall).data());
    // A unit we do not have: the client drops it (0x00756800).
    ow::core::ByteWriter stranger;
    stranger.put(std::uint64_t{0x9D}).put(ow::net::environmentDamage::kFire);
    stranger.put(std::uint32_t{10}).put(std::uint32_t{0}).put(std::uint32_t{0});
    f.deliver(opcode::SMSG_ENVIRONMENTAL_DAMAGE_LOG, std::move(stranger).data());

    ow::core::ByteWriter gain;
    ow::net::writePackedGuid(gain, SessionFixture::kSelf);
    ow::net::writePackedGuid(gain, SessionFixture::kSelf);
    gain.put(std::uint32_t{34846}).put(std::uint32_t{ow::net::power::kRage}).put(std::uint32_t{90});
    f.deliver(opcode::SMSG_SPELLENERGIZELOG, std::move(gain).data());

    const auto events = f.session().takeCombatEvents();
    REQUIRE(events.size() == 2);
    CHECK(events[0].kind == ow::client::CombatEvent::Kind::Environment);
    CHECK(events[0].environmentType == ow::net::environmentDamage::kFall);
    CHECK(events[0].attacker == 0);
    CHECK(events[0].target == SessionFixture::kSelf);
    CHECK(events[0].damage == 55);
    CHECK(events[1].kind == ow::client::CombatEvent::Kind::Energize);
    CHECK(events[1].powerType == ow::net::power::kRage);
    CHECK(events[1].attacker == SessionFixture::kSelf);
    CHECK(events[1].spellId == 34846);
    CHECK(events[1].damage == 90);
}

TEST_CASE("session: pushed items queue for chat; an enchantment log queues for the combat log") {
    SessionFixture f;
    ow::core::ByteWriter push;
    push.put(SessionFixture::kSelf).put(std::uint32_t{0}).put(std::uint32_t{1}).put(std::uint32_t{1});
    push.put(std::uint8_t{0xFF}).put(std::uint32_t{24}).put(std::uint32_t{3732}).put(std::uint32_t{0});
    push.put(std::uint32_t{0}).put(std::uint32_t{1}).put(std::uint32_t{1});
    f.deliver(opcode::SMSG_ITEM_PUSH_RESULT, std::move(push).data());
    f.deliver(opcode::SMSG_ENCHANTMENTLOG,
              std::vector<std::uint8_t>{0x03, 0xb7, 0x01, 0x03, 0xb7, 0x01, 0xe6, 0x2d, 0, 0, 0x20, 0x0e, 0, 0});

    const auto items = f.session().takeItemPushes();
    REQUIRE(items.size() == 1);
    CHECK(items[0].itemEntry == 3732);
    CHECK(items[0].slot == 24);
    CHECK(f.session().takeItemPushes().empty());

    // orig: 0x00751050 posts it to the combat log; no chat line (T-0363).
    const auto logs = f.session().takeEnchantmentLogs();
    REQUIRE(logs.size() == 1);
    CHECK(logs[0].log.target == 0x1B7);
    CHECK(logs[0].log.caster == 0x1B7);
    CHECK(logs[0].log.itemEntry == 11750);
    CHECK(logs[0].log.enchantSpell == 3616);
    CHECK(f.session().takeEnchantmentLogs().empty());
}
