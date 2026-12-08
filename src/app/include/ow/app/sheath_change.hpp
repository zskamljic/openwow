#pragma once

// The animated sheath change (T-0632): CGUnit_C_SetSheathState 0x00736D30 with instant 0 (ToggleSheath, 0x006E23A0)
// plays the arms' sheath animations (0x59 SheathAnim / 0x5A HipSheath) on key bones 3 (right arm, main hand) and 2
// (left arm, off hand), and each hand's item moves when its animation passes $SHR / $SHL; a change between melee and
// ranged plays a second animation on that arm once the first ends. docs/re/character.md "Toggling the weapons".

#include "ow/core/function_ref.hpp"
#include "ow/world/equipment.hpp"

#include <cstdint>
#include <optional>
#include <utility>

namespace ow::app {

// The unit's visible items as the change reads them (the visible-item records, vtable +0x12C: +4 inventory type,
// +5 sheathe type); an empty slot has none.
struct SheathItems {
    bool mainHand = false;
    bool offHand = false;
    std::uint8_t mainSheatheType = 0;
    std::uint8_t offSheatheType = 0;
    std::uint8_t rangedInventoryType = 0; // 0: no ranged item
    std::uint8_t rangedSheatheType = 0;
    // From the equipment of a look (Equipment::inventoryType / sheatheType of slots 15..17).
    [[nodiscard]] static SheathItems of(const world::Equipment& equipment);
};

inline constexpr std::uint32_t kEventSheathRight = 0x52485324; // "$SHR": the main hand's item moves
inline constexpr std::uint32_t kEventSheathLeft = 0x4C485324;  // "$SHL": the off hand's
inline constexpr std::uint16_t kAnimSheath = 0x59;             // SheathAnim
inline constexpr std::uint16_t kAnimHipSheath = 0x5A;          // HipSheath
inline constexpr std::uint32_t kKeyBoneShoulderLeft = 2, kKeyBoneShoulderRight = 3;

// What the hands show at a stored state (0x0072DBC0 / 0x0072B7F0 after an instant change): melee in hand at 1 (the
// off hand at its own state), the ranged weapon in hand at 2 and not shown otherwise.
[[nodiscard]] world::HandPose handPoseOf(std::uint8_t state, std::optional<std::uint8_t> offHandState);

class SheathChange {
public:
    // Plays `animation` on key bone `keyBone` (orig: 0x00735820 -> CM2Model_SetAnimation on that slot).
    using PlayArm = core::FunctionRef<void(std::uint32_t keyBone, std::uint16_t animation)>;

    // orig: 0x00736B60, run by 0x00736D30 once it stored `state` over `old` with instant 0. `shown` is what the hands
    // show when it starts.
    void start(std::uint8_t old, std::uint8_t state, const SheathItems& items, world::HandPose shown, PlayArm play);
    // An instant change (CGUnit_C_ApplySheathChange 0x00731F40) or a new look: the hands show the stored state again.
    void reset() {
        m_hands.reset();
        m_bits = 0;
    }
    // orig: CGUnit_C_OnAnimEvent 0x00732650: $SHR -> 0x00732500(slot 0, 0x100000), $SHL -> (slot 1, 0x200000).
    // False for any other event.
    // `shown` is what the hands show when no change ran yet (the event fires on any 0x59/0x5A the unit plays).
    bool event(std::uint32_t id, std::uint8_t old, std::uint8_t state, const SheathItems& items,
               const world::HandPose& shown);
    // orig: CGUnit_C_OnModelAnimationEnd 0x0073BBD0 -> 0x00737BD0 for key bone 2 or 3 when its animation was 0x59 or
    // 0x5A: the arm whose pending bit is still clear starts its second animation (0x007367B0 / 0x007368B0).
    void layerEnded(std::uint32_t keyBone, std::uint16_t animation, std::uint8_t old, std::uint8_t state,
                    const SheathItems& items, const world::HandPose& shown, PlayArm play);

    // What the hands show while a change runs; nullopt: the stored state's (handPoseOf).
    [[nodiscard]] const std::optional<world::HandPose>& hands() const { return m_hands; }
    // CGUnit_C +0xA38 bits 0x100000 (main hand) and 0x200000 (off hand): the hand's item still to be drawn.
    [[nodiscard]] std::uint32_t bits() const { return m_bits; }
    // Whether an event since the last call sheathed the main hand's item (0x007310A0(0, 1) with an item) or the ranged
    // weapon (0x0072B7F0(1)): both run CGUnit_C_UpdateAuraStateKits(1, 0).
    [[nodiscard]] bool takeSheathedRefresh() { return std::exchange(m_sheathedRefresh, false); }

    static constexpr std::uint32_t kMainPending = 0x100000, kOffPending = 0x200000;

private:
    void fromSheathed(std::uint8_t state, const SheathItems& items, PlayArm play);                 // 0x007369B0
    bool mainSecond(std::uint8_t old, std::uint8_t state, const SheathItems& items, PlayArm play); // 0x007367B0
    bool offSecond(std::uint8_t old, std::uint8_t state, const SheathItems& items, PlayArm play);  // 0x007368B0
    void rangedRefresh(bool sheathed); // Player_RefreshRangedWeapon 0x0072B7F0 (the pose part)

    std::optional<world::HandPose> m_hands;
    std::uint32_t m_bits = 0;
    bool m_sheathedRefresh = false;
};

} // namespace ow::app
