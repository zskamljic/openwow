#pragma once

// Predicted power regen (T-0587, docs/re/power-prediction.md): the client's local power
// regeneration between server updates. Pure math/state so it can be tested without a session.

#include <algorithm>
#include <array>
#include <cstdint>

namespace ow::client {

inline constexpr int kPowerTypeCount = 7;
inline constexpr int kPowerTypeRune = 5;
inline constexpr std::uint32_t kPowerRegenTickMs = 100; // orig: step runs when elapsed > 99ms
inline constexpr std::uint32_t kManaInterruptMs = 5000;
inline constexpr std::uint32_t kUnitFlag2RegeneratePower = 0x800;
inline constexpr std::uint32_t kUnitFlag2IgnorePowerRegenPrediction = 0x100;

[[nodiscard]] inline bool powerTypePredicted(int type) {
    return type >= 0 && type < kPowerTypeCount && type != kPowerTypeRune;
}

// orig: 0x004F5300 base rates by power type (normal, interrupted).
[[nodiscard]] inline double basePowerRegenPerSec(int power, bool interrupted) {
    static constexpr std::array<double, 7> kRegen{0.0, -12.5, 5.0, 10.0, 0.0, 0.0, -12.5};
    static constexpr std::array<double, 7> kInterrupted{0.0, 0.0, 5.0, 10.0, 0.0, 0.0, 0.0};
    if (power < 0 || power >= kPowerTypeCount) {
        return 0.0;
    }
    return (interrupted ? kInterrupted : kRegen)[static_cast<std::size_t>(power)];
}

// orig: 0x004F5390: base + modifier(flat or interrupted) + 0.001.
[[nodiscard]] inline double powerRegenPerSec(int power, float modifier, bool interrupted) {
    return basePowerRegenPerSec(power, interrupted) + static_cast<double>(modifier) + 0.001;
}

struct PredictedPowerState {
    std::array<std::int32_t, kPowerTypeCount> value{};
    std::array<std::uint32_t, kPowerTypeCount> carryThousandths{}; // +0xFD0
    std::uint32_t manaInterruptUntil = 0;                          // +0xFD4
    std::uint32_t lastTickMs = 0;
    bool inited = false;
};

// One regen step for a single power type (orig: 0x00722D80). `elapsedMs` is > 99ms.
// Returns the new value (clamped to [0,max]).
[[nodiscard]] inline std::int32_t stepPredictedPower(PredictedPowerState& st, int type, std::int32_t maxValue,
                                                     double ratePerSec, std::uint32_t elapsedMs) {
    if (!powerTypePredicted(type)) {
        return st.value[static_cast<std::size_t>(type)];
    }
    auto& value = st.value[static_cast<std::size_t>(type)];
    auto& carry = st.carryThousandths[static_cast<std::size_t>(type)];
    // rate is points per second; accumulate thousandths over elapsedMs.
    const double delta = ratePerSec * static_cast<double>(elapsedMs); // thousandths total = rate*elapsedMs
    // delta is in "points * ms / 1000"? Wait: points/sec * ms = points*ms/sec = thousandths of points.
    // So whole points = trunc(delta / 1000), remainder thousandths.
    const std::int64_t totalThousandths = static_cast<std::int64_t>(delta) + static_cast<std::int64_t>(carry);
    // Use truncation toward zero for the points like the original's integer conversion.
    std::int64_t points = totalThousandths / 1000;
    std::int64_t rem = totalThousandths % 1000;
    if (rem < 0) {
        // keep carry non-negative by borrowing
        rem += 1000;
        points -= 1;
    }
    carry = static_cast<std::uint32_t>(std::clamp<std::int64_t>(rem, 0, 999));
    const std::int64_t next = static_cast<std::int64_t>(value) + points;
    value = static_cast<std::int32_t>(std::clamp<std::int64_t>(next, 0, static_cast<std::int64_t>(maxValue)));
    return value;
}

} // namespace ow::client
