#include "ow/client/stand_state.hpp"

#include "ow/object/object_manager.hpp"

namespace ow::client {

std::optional<StandStateRefusal> standStateRefusal(const object::Object& self, const MoverState& movement,
                                                   std::uint8_t state) {
    namespace uf = net::uf;
    constexpr std::uint32_t kTaxiFlight = 0x100000;
    constexpr std::uint32_t kFeignDeath = 0x1;
    constexpr std::uint8_t kSit = 1;
    constexpr std::uint8_t kSleep = 3;

    if (self.u32(uf::UNIT_FIELD_HEALTH) == 0) {
        return StandStateRefusal{"dead"};
    }
    if ((self.u32(uf::UNIT_FIELD_FLAGS) & kTaxiFlight) != 0) {
        return StandStateRefusal{"taxi"};
    }
    if ((self.u32(uf::UNIT_FIELD_FLAGS_2) & kFeignDeath) != 0) {
        return StandStateRefusal{"feign death"};
    }
    if (self.u32(uf::UNIT_CHANNEL_SPELL) != 0) {
        return StandStateRefusal{"channeling"};
    }

    const bool turning = movement.turnLeft || movement.turnRight;
    if ((state == kSit || state == kSleep) && turning) {
        return StandStateRefusal{"turning"};
    }

    if (state != 0 && (movement.forward || movement.backward || movement.strafeLeft || movement.strafeRight ||
                       movement.airborne || movement.swimming)) {
        return StandStateRefusal{"moving"};
    }
    return std::nullopt;
}

} // namespace ow::client
