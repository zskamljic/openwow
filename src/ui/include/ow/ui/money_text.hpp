#pragma once
/// @file money_text.hpp
/// Money's text (orig: 0x007E7D80): GOLD_AMOUNT, SILVER_AMOUNT, COPPER_AMOUNT globals joined with a separator.

#include "ow/core/function_ref.hpp"
#include <string>
#include <string_view>

namespace ow::ui {

/// Money's text (orig: 0x007E7D80): GOLD_AMOUNT, SILVER_AMOUNT, COPPER_AMOUNT globals joined with a separator.
/// Each global is looked up; if empty, the "%d" fallback is used. Zero parts are skipped.
inline std::string moneyText(std::string_view separator, core::FunctionRef<std::string(const char*)> globalLookup,
                             std::int64_t copper) {
    const std::array parts{
        std::pair<const char*, std::int64_t>{"GOLD_AMOUNT", copper / 10000},
        std::pair<const char*, std::int64_t>{"SILVER_AMOUNT", copper / 100 % 100},
        std::pair<const char*, std::int64_t>{"COPPER_AMOUNT", copper % 100},
    };
    std::string text;
    for (const auto& [globalName, amount] : parts) {
        if (amount == 0) {
            continue;
        }
        const std::string format = globalLookup(globalName);
        const char* part = format.empty() ? "%d" : format.c_str();
        if (const auto at = std::string_view(part).find("%d"); at != std::string::npos) {
            // Need to replace "%d" with the amount, but we can't modify the format string directly
            // So we build the part manually
            const std::string_view before = std::string_view(part).substr(0, at);
            const std::string_view after = std::string_view(part).substr(at + 2);
            text += before;
            text += std::to_string(amount);
            text += after;
        } else {
            text += part;
        }
        if (!text.empty()) {
            text += separator;
        }
    }
    // Remove trailing separator
    if (!text.empty()) {
        text.resize(text.size() - separator.size());
    }
    return text;
}

} // namespace ow::ui
