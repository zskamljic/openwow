#include "ow/net/stand_state.hpp"

#include "ow/core/bytes.hpp"

namespace ow::net {

std::vector<std::uint8_t> buildStandStateChange(std::uint8_t state) {
    core::ByteWriter w;
    w.put(std::uint32_t{state});
    return std::move(w).data();
}

} // namespace ow::net
