#include "ow/client/stand_state.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"

#include <doctest/doctest.h>

#include <string_view>

namespace uf = ow::net::uf;

namespace {

ow::object::Object makePlayer(std::uint64_t guid = 0x1) {
    ow::object::Object o(guid, ow::object::ObjectTypeId::Player);
    o.applyValues({{uf::UNIT_FIELD_HEALTH, 100u}});
    return o;
}

// The reason standStateRefusal gives, or "" when it would send the change.
std::string_view refusal(const ow::object::Object& self, const ow::client::MoverState& m, std::uint8_t state) {
    const auto r = ow::client::standStateRefusal(self, m, state);
    return r ? r->reason : std::string_view{};
}

} // namespace

TEST_CASE("stand state: dead refuses any change") {
    auto self = makePlayer();
    self.applyValues({{uf::UNIT_FIELD_HEALTH, 0u}});
    const ow::client::MoverState m{};
    CHECK(refusal(self, m, 1) == "dead");
    CHECK(refusal(self, m, 3) == "dead");
    CHECK(refusal(self, m, 0) == "dead");
}

TEST_CASE("stand state: taxi flight refuses") {
    const auto self = makePlayer();
    ow::object::Object mod = self;
    mod.applyValues({{uf::UNIT_FIELD_FLAGS, 0x100000u}});
    const ow::client::MoverState m{};
    CHECK(refusal(mod, m, 1) == "taxi");
}

TEST_CASE("stand state: feign death refuses") {
    const auto self = makePlayer();
    ow::object::Object mod = self;
    mod.applyValues({{uf::UNIT_FIELD_FLAGS_2, 0x1u}});
    const ow::client::MoverState m{};
    CHECK(refusal(mod, m, 1) == "feign death");
}

TEST_CASE("stand state: channeling refuses") {
    const auto self = makePlayer();
    ow::object::Object mod = self;
    mod.applyValues({{uf::UNIT_CHANNEL_SPELL, 12345u}});
    const ow::client::MoverState m{};
    CHECK(refusal(mod, m, 1) == "channeling");
}

TEST_CASE("stand state: sitting/sleeping while turning refused") {
    const auto self = makePlayer();
    ow::client::MoverState m;
    m.turnLeft = true;
    CHECK(refusal(self, m, 1) == "turning");
    m.turnLeft = false;
    m.turnRight = true;
    CHECK(refusal(self, m, 3) == "turning");
    CHECK(refusal(self, m, 8).empty()); // kneeling may turn: only sitting and sleeping check it
}

TEST_CASE("stand state: nonzero refused while moving/falling/swimming") {
    const auto self = makePlayer();
    ow::client::MoverState m;
    m.forward = true;
    CHECK(refusal(self, m, 1) == "moving");
    m.forward = false;
    m.airborne = true;
    CHECK(refusal(self, m, 8) == "moving");
    m.airborne = false;
    m.swimming = true;
    CHECK(refusal(self, m, 1) == "moving");
}

TEST_CASE("stand state: standing up allowed while moving") {
    const auto self = makePlayer();
    ow::client::MoverState m;
    m.forward = true;
    CHECK_FALSE(ow::client::standStateRefusal(self, m, 0).has_value());
    m.airborne = true;
    CHECK_FALSE(ow::client::standStateRefusal(self, m, 0).has_value());
    m.airborne = false;
    m.swimming = true;
    CHECK_FALSE(ow::client::standStateRefusal(self, m, 0).has_value());
}
