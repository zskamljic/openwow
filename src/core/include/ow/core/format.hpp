#pragma once

// Formatting without allocating, for text drawn every frame (unit frames, cooldowns, stack counts).

#include <array>
#include <cstddef>
#include <format>
#include <string_view>
#include <utility>

namespace ow::core {

// A small stack buffer for formatTo.
template <std::size_t N> using FormatBuffer = std::array<char, N>;

// Formats into `buf` and returns what was written, cut off at the buffer's size. The view lives as
// long as `buf` does.
template <std::size_t N, typename... Args>
[[nodiscard]] std::string_view formatTo(FormatBuffer<N>& buf, std::format_string<Args...> format, Args&&... args) {
    const auto written = std::format_to_n(buf.data(), N, format, std::forward<Args>(args)...);
    return {buf.data(), static_cast<std::size_t>(written.out - buf.data())};
}

} // namespace ow::core
