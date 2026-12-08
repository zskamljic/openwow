#include "ow/client/power_prediction.hpp"
#include "ow/client/session.hpp"
#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"

#include <doctest/doctest.h>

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

TEST_CASE("predicted power: energy regens in 100ms steps with thousandths carry") {
    ow::client::PredictedPowerState st{};
    st.inited = true;
    st.value[3] = 0; // energy
    st.carryThousandths[3] = 0;
    const auto rate = ow::client::powerRegenPerSec(/*energy*/ 3, /*modifier*/ 0.0f, /*interrupted*/ false);
    // 10/s + 0.001 = 10.001 per sec. 150ms => 1.50015 points => +1, carry 500 thousandths.
    (void)ow::client::stepPredictedPower(st, 3, 100, rate, 150);
    CHECK(st.value[3] == 1);
    CHECK(st.carryThousandths[3] == 500);

    (void)ow::client::stepPredictedPower(st, 3, 100, rate, 100);
    CHECK(st.value[3] == 2);
    CHECK(st.carryThousandths[3] == 500);
}

TEST_CASE("predicted power: clamps at max and does not go below zero") {
    ow::client::PredictedPowerState st{};
    st.inited = true;
    st.value[1] = 1; // rage
    const auto rageDecay = ow::client::powerRegenPerSec(/*rage*/ 1, /*modifier*/ 0.0f, /*interrupted*/ false);
    // rage base is -12.5/s (+0.001) => decays.
    (void)ow::client::stepPredictedPower(st, 1, 100, rageDecay, 1000);
    CHECK(st.value[1] == 0);

    st.value[3] = 99;
    const auto energy = ow::client::powerRegenPerSec(3, 0.0f, false);
    (void)ow::client::stepPredictedPower(st, 3, 100, energy, 1000);
    CHECK(st.value[3] == 100);
}

TEST_CASE("predicted power: mana uses interrupted modifier when flagged by caller") {
    ow::client::PredictedPowerState st{};
    st.inited = true;
    st.value[0] = 50;
    const auto normal = ow::client::powerRegenPerSec(0, 5.0f, false);
    const auto interrupted = ow::client::powerRegenPerSec(0, 2.0f, true);
    CHECK(normal > interrupted);
    (void)ow::client::stepPredictedPower(st, 0, 100, interrupted, 2000);
    CHECK(st.value[0] == 54); // (0 + 2 + 0.001)*2s = 4.002
}

TEST_CASE("session: predicted power ignores a lower field update for player (0x007234D0)") {
    SessionFixture f({
        {uf::UNIT_FIELD_HEALTH, 100},
        {uf::UNIT_FIELD_MAXHEALTH, 100},
        {uf::UNIT_FIELD_POWER1 + 3, 50}, // energy
        {uf::UNIT_FIELD_MAXPOWER1 + 3, 100},
        {uf::UNIT_FIELD_FLAGS_2, 0x800}, // regenerate power
    });
    auto& s = f.session();
    s.setPredictedPowerEnabled(true);
    (void)s.predictedUnitPower(SessionFixture::kSelf, 3);

    // Server gives higher value: prediction follows.
    f.deliver(opcode::SMSG_POWER_UPDATE, powerUpdate(SessionFixture::kSelf, 3, 80));
    CHECK(s.predictedUnitPower(SessionFixture::kSelf, 3) == 80);

    // A lower field value arrives: prediction must not go down (orig 0x007234D0).
    f.setValues(SessionFixture::kSelf, {{static_cast<std::uint16_t>(uf::UNIT_FIELD_POWER1 + 3), 10}});
    CHECK(s.predictedUnitPower(SessionFixture::kSelf, 3) == 80);
}

} // namespace

TEST_CASE("session: predicted energy rises on update ticks (T-0587)") {
    SessionFixture f({
        {uf::UNIT_FIELD_HEALTH, 100},
        {uf::UNIT_FIELD_MAXHEALTH, 100},
        {uf::UNIT_FIELD_POWER1 + 3, 0}, // energy
        {uf::UNIT_FIELD_MAXPOWER1 + 3, 100},
        {uf::UNIT_FIELD_POWER_REGEN_FLAT_MODIFIER + 3, 0}, // base gives 10/s + 0.001
        {uf::UNIT_FIELD_BYTES_0, 3u << 24},                // power type = energy
        {uf::UNIT_FIELD_FLAGS_2, 0x800},                   // REGENERATE_POWER
    });
    auto& s = f.session();
    s.setPredictedPowerEnabled(true);
    (void)s.predictedUnitPower(SessionFixture::kSelf, 3); // seed/init
    CHECK(s.predictedUnitPower(SessionFixture::kSelf, 3) == 0);

    f.advance(std::chrono::milliseconds(150));
    f.session().update();
    CHECK(s.predictedUnitPower(SessionFixture::kSelf, 3) == 1);

    f.advance(std::chrono::milliseconds(100));
    f.session().update();
    CHECK(s.predictedUnitPower(SessionFixture::kSelf, 3) == 2);
}
