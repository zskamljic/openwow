#pragma once
/// @file money_text.hpp
/// The money's text the loot window and the quest frame share (orig: 0x007E7D80).

#include "ow/core/function_ref.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace ow::ui {

/// The money's text (orig: 0x007E7D80): a part for each non-zero amount, gold first, joined by `separator`.
/// `part(global, amount)` writes one part from its global string (GOLD_AMOUNT, SILVER_AMOUNT, COPPER_AMOUNT,
/// "%d Gold"); each caller fills the format its own way.
inline std::string moneyText(std::int64_t copper, std::string_view separator,
                             core::FunctionRef<std::string(const char* global, std::int64_t amount)> part) {
    const std::array parts{
        std::pair<const char*, std::int64_t>{"GOLD_AMOUNT", copper / 10000},
        std::pair<const char*, std::int64_t>{"SILVER_AMOUNT", copper / 100 % 100},
        std::pair<const char*, std::int64_t>{"COPPER_AMOUNT", copper % 100},
    };
    std::string text;
    for (const auto& [global, amount] : parts) {
        if (amount == 0) {
            continue;
        }
        if (!text.empty()) {
            text += separator;
        }
        text += part(global, amount);
    }
    return text;
}

} // namespace ow::ui
