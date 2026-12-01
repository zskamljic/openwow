#pragma once

// SpellMissileMotion.dbc's scripts (T-0150): small Lua bodies that bend a spell missile's flight - a parabola, a
// spiral, "drunken" wobble. The client wraps each body in a function of the missile's state that returns the
// offsets (orig: 0x007587D0 builds "return function(<inputs>) local <output> = 0.0 ... <body> return <outputs> end"
// from the name tables at 0x00ADA7C0 and 0x00ADA7F4, 0x006FF0A0 compiles it once per motion id, 0x00700350 runs it
// each frame through 0x00758480). docs/re/spell-visuals.md "Missiles".
//
// The client compiles them in the UI's Lua state (0x00817DB0); ours is a ui::ScriptVm of its own with the same
// globals: the 204 scripts of 3.3.5a use only their own locals, the client's degree-based sin and cos, and
// math.fmod, so they cannot tell the difference.

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ow::ui {
class ScriptVm;
}

namespace ow::app {

// The script's arguments, in the order of 0x00ADA7C0 (0x00700350 fills them).
struct MotionInputs {
    double progress = 0.0;          // 0..1 along the flight, never decreasing (0x006FFED0)
    double time = 0.0;              // seconds since launch
    double missileIndex = 0.0;      // which of the motion's MissileCount copies
    double missileCount = 1.0;      //
    double distanceToFirePos = 0.0; // from the launch point
    double distanceToImpactPos = 0.0;
    double startDistance = 0.0; // launch to destination, at launch
    double totalDistance = 0.0; // launch to destination, now
    double rand1 = 0.0, rand2 = 0.0, rand3 = 0.0;
    double spellId = 0.0;
};

// Its results, in the order of 0x00ADA7F4; each starts at 0 and a result that is not a finite number reads as 0.
struct MotionOutputs {
    double transAngle = 0.0; // degrees about the flight line: transMag goes up at 0, to the right at 90
    double transMag = 0.0;
    double transRight = 0.0, transFront = 0.0, transUp = 0.0;
    double modelYaw = 0.0, modelPitch = 0.0, modelRoll = 0.0; // degrees, the model's own turn
    double speedAbs = 0.0;                                    // > 0: the speed
    double speedScalar = 0.0;                                 // > 0: the spell's speed times this
    double speedOffset = 0.0;                                 // != 0: the spell's speed plus this (at least 0.01)
    double scale = 0.0;                                       // > 0: the model's scale (at least 0.01)
};

class MissileMotion {
public:
    [[nodiscard]] static std::expected<MissileMotion, std::string> create();
    ~MissileMotion();
    MissileMotion(MissileMotion&&) noexcept;
    MissileMotion& operator=(MissileMotion&&) noexcept;
    MissileMotion(const MissileMotion&) = delete;
    MissileMotion& operator=(const MissileMotion&) = delete;

    // Runs motion `id`'s script (compiled on first use from `body`). nullopt when it does not compile or fails at
    // run time; the client then keeps the missile on its line (a compile failure is -1 for good, 0x006FF0A0; a run
    // failure marks the script dead, 0x00758480's -2).
    std::optional<MotionOutputs> run(std::uint32_t id, std::string_view body, const MotionInputs& in);

private:
    MissileMotion() = default;
    // The registry reference of each motion's compiled function, or a dead mark.
    static constexpr int kDead = -2;
    int compile(std::uint32_t id, std::string_view body);

    std::unique_ptr<ui::ScriptVm> m_vm;
    std::unordered_map<std::uint32_t, int> m_functions;
};

// The script source the client builds around a body (0x007587D0).
[[nodiscard]] std::string missileMotionSource(std::string_view body);

} // namespace ow::app
