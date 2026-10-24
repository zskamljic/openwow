#include "test_env.hpp"

#include "ow/client/stand_state.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"

#include <doctest/doctest.h>

namespace uf = ow::net::uf;

namespace {

ow::object::Object makePlayer(std::uint64_t guid = 0x1) {
    ow::object::Object o(guid, ow::object::ObjectTypeId::Player);
    // healthy by default
    o.applyValues({{uf::UNIT_FIELD_HEALTH, 100}});
    return o;
}

} // namespace

TEST_CASE("stand state: dead refuses any change") {
    auto self = makePlayer();
    self.applyValues({{uf::UNIT_FIELD_HEALTH, 0}});
    ow::client::MoverState m{};
    CHECK(ow::client::standStateRefusal(self, m, 1).has_value());
    CHECK(ow::client::standStateRefusal(self, m, 3).has_value());
    CHECK(ow::client::standStateRefusal(self, m, 0).has_value());
}

TEST_CASE("stand state: taxi flight refuses") {
    auto self = makePlayer();
    self.applyValues({{uf::UNIT_FIELD_FLAGS, 0x100000}});
    ow::client::MoverState m{};
    CHECK(ow::client::standStateRefusal(self, m, 1).has_value());
}

TEST_CASE("stand state: feign death refuses") {
    auto self = makePlayer();
    self.applyValues({{uf::UNIT_FIELD_FLAGS_2, 0x1}});
    ow::client::MoverState m{};
    CHECK(ow::client::standStateRefusal(self, m, 1).has_value());
}

TEST_CASE("stand state: channeling refuses") {
    auto self = makePlayer();
    self.applyValues({{uf::UNIT_CHANNEL_SPELL, 12345}});
    ow::client::MoverState m{};
    CHECK(ow::client::standStateRefusal(self, m, 1).has_value());
}

TEST_CASE("stand state: sitting/sleeping while turning refused") {
    auto self = makePlayer();
    ow::client::MoverState m{};
    m.turnLeft = true;
    CHECK(ow::client::standStateRefusal(self, m, 1).has_value());
    m.turnLeft = false;
    m.turnRight = true;
    CHECK(ow::client::standStateRefusal(self, m, 3).has_value());
}

TEST_CASE("stand state: nonzero refused while moving/falling/swimming") {
    auto self = makePlayer();
    ow::client::MoverState m{};
    m.forward = true;
    CHECK(ow::client::standStateRefusal(self, m, 1).has_value());
    m.forward = false;
    m.airborne = true;
    CHECK(ow::client::standStateRefusal(self, m, 8).has_value());
    m.airborne = false;
    m.swimming = true;
    CHECK(ow::client::standStateRefusal(self, m, 1).has_value());
}

TEST_CASE("stand state: standing up allowed while moving") {
    auto self = makePlayer();
    ow::client::MoverState m{};
    m.forward = true;
    CHECK_FALSE(ow::client::standStateRefusal(self, m, 0).has_value());
    m.airborne = true;
    CHECK_FALSE(ow::client::standStateRefusal(self, m, 0).has_value());
    m.airborne = false;
    m.swimming = true;
    CHECK_FALSE(ow::client::standStateRefusal(self, m, 0).has_value());
}
