#pragma once

#include "ow/client/movement_sender.hpp"
#include "ow/net/update_fields.hpp"

#include <optional>
#include <string_view>

namespace ow::object {
class Object;
}

namespace ow::client {

// Why requestStandState refuses (docs/re/stand-state.md). `nullopt` means it would send
// CMSG_STANDSTATECHANGE.
struct StandStateRefusal {
    std::string_view reason;
};

// The active player's stand-state change checks (CGPlayer_C_RequestStandState @ 0x006DCB40).
// movement is the mover's last known state (Session::m_moverState).
[[nodiscard]] std::optional<StandStateRefusal> standStateRefusal(const object::Object& self, const MoverState& movement,
                                                                 std::uint8_t state);

} // namespace ow::client
