#include "ow/app/sheath_change.hpp"

namespace ow::app {

namespace {

constexpr std::uint8_t kInventoryTypeBow = 15, kInventoryTypeThrown = 25, kInventoryTypeRangedRight = 26;

// orig: the item's sheathe type picks the arm animation: types 3 and 7 (mask 0x88) HipSheath, else SheathAnim.
std::uint16_t armAnimation(std::uint8_t sheatheType) {
    return ((1U << (sheatheType & 31U)) & 0x88U) != 0 ? kAnimHipSheath : kAnimSheath;
}

// Inventory type 25 / 26: held in the right hand (key bone 3, slot 0), else the left (key bone 2, slot 1).
bool rangedInRightHand(const SheathItems& items) {
    return items.rangedInventoryType == kInventoryTypeThrown || items.rangedInventoryType == kInventoryTypeRangedRight;
}

} // namespace

SheathItems SheathItems::of(const world::Equipment& equipment) {
    using world::EquipmentSlot;
    return {
        .mainHand = equipment.inventoryType(EquipmentSlot::MainHand) != 0,
        .offHand = equipment.inventoryType(EquipmentSlot::OffHand) != 0,
        .mainSheatheType = equipment.sheatheType(EquipmentSlot::MainHand),
        .offSheatheType = equipment.sheatheType(EquipmentSlot::OffHand),
        .rangedInventoryType = equipment.inventoryType(EquipmentSlot::Ranged),
        .rangedSheatheType = equipment.sheatheType(EquipmentSlot::Ranged),
    };
}

world::HandPose handPoseOf(std::uint8_t state, std::optional<std::uint8_t> offHandState) {
    return {
        .mainDrawn = state == 1,
        .offDrawn = state != 2 && offHandState.value_or(state) == 1,
        .ranged = state == 2 ? world::HandPose::Ranged::Drawn : world::HandPose::Ranged::Hidden,
    };
}

void SheathChange::rangedRefresh(bool sheathed) {
    // The melee items in hand go too when it is drawn (CM2Model_DetachChildrenAt 1/2/0); by then a change has put them
    // away, so the pose keeps them where they are.
    if (!m_hands) {
        return; // only during a change (event() starts the pose)
    }
    m_hands->ranged = sheathed ? world::HandPose::Ranged::Sheathed : world::HandPose::Ranged::Drawn;
    m_sheathedRefresh = m_sheathedRefresh || sheathed;
}

void SheathChange::start(std::uint8_t old, std::uint8_t state, const SheathItems& items, world::HandPose shown,
                         PlayArm play) {
    m_hands = shown;
    if (old == 0) {
        fromSheathed(state, items, play);
    } else if (old == 1) {
        if (items.mainHand) {
            play(kKeyBoneShoulderRight, armAnimation(items.mainSheatheType));
            m_bits &= ~kMainPending;
        } else {
            mainSecond(old, state, items, play);
        }
        if (items.offHand) {
            play(kKeyBoneShoulderLeft, armAnimation(items.offSheatheType));
            m_bits &= ~kOffPending;
        } else {
            offSecond(old, state, items, play);
        }
    } else if (old == 2) {
        // (CM2Model_DetachChildrenAt(0x23) first: not a point openwow attaches anything to.)
        if (items.rangedInventoryType == 0) {
            fromSheathed(state, items, play);
        } else if (rangedInRightHand(items)) {
            play(kKeyBoneShoulderRight, kAnimSheath);
            m_bits &= ~kMainPending;
            offSecond(old, state, items, play);
        } else {
            play(kKeyBoneShoulderLeft, kAnimSheath);
            m_bits &= ~kOffPending;
            mainSecond(old, state, items, play);
        }
    }
}

void SheathChange::fromSheathed(std::uint8_t state, const SheathItems& items, PlayArm play) {
    if (state == 1) {
        if (items.mainHand) {
            play(kKeyBoneShoulderRight, armAnimation(items.mainSheatheType));
            m_bits |= kMainPending;
        }
        if (items.offHand) {
            play(kKeyBoneShoulderLeft, armAnimation(items.offSheatheType));
            m_bits |= kOffPending;
        }
    } else if (state == 2 && items.rangedInventoryType != 0) {
        rangedRefresh(true);
        const bool right = rangedInRightHand(items);
        play(right ? kKeyBoneShoulderRight : kKeyBoneShoulderLeft, armAnimation(items.rangedSheatheType));
        m_bits |= right ? kMainPending : kOffPending;
    }
}

bool SheathChange::mainSecond(std::uint8_t old, std::uint8_t state, const SheathItems& items, PlayArm play) {
    m_bits |= kMainPending;
    if (old == 0) {
        return false;
    }
    if (state == 1 && items.mainHand) {
        play(kKeyBoneShoulderRight, armAnimation(items.mainSheatheType));
        return true;
    }
    if (state == 2 && items.rangedInventoryType != 0 && rangedInRightHand(items)) {
        rangedRefresh(true);
        play(kKeyBoneShoulderRight, armAnimation(items.rangedSheatheType));
        return true;
    }
    return false;
}

bool SheathChange::offSecond(std::uint8_t old, std::uint8_t state, const SheathItems& items, PlayArm play) {
    m_bits |= kOffPending;
    if (old == 0) {
        return false;
    }
    if (state == 1 && items.offHand) {
        play(kKeyBoneShoulderLeft, armAnimation(items.offSheatheType));
        return true;
    }
    if (state == 2 && items.rangedInventoryType != 0 && !rangedInRightHand(items)) {
        rangedRefresh(true);
        play(kKeyBoneShoulderLeft, armAnimation(items.rangedSheatheType));
        return true;
    }
    return false;
}

bool SheathChange::event(std::uint32_t id, std::uint8_t old, std::uint8_t state, const SheathItems& items,
                         const world::HandPose& shown) {
    if (id != kEventSheathRight && id != kEventSheathLeft) {
        return false;
    }
    auto& hands = m_hands ? *m_hands : m_hands.emplace(shown);
    const int slot = id == kEventSheathRight ? 0 : 1;
    const auto mask = slot == 0 ? kMainPending : kOffPending;
    // orig: 0x00732500: a pending hand with a state to draw takes the stored state's item; otherwise the old state's
    // goes away.
    const bool draw = (m_bits & mask) != 0 && state != 0;
    const auto at = draw ? state : old;
    if (at == 2) {
        const bool skip =
            (items.rangedInventoryType == kInventoryTypeBow && slot == 0) || (rangedInRightHand(items) && slot == 1);
        if (!skip && items.rangedInventoryType != 0) {
            rangedRefresh(!draw);
        }
    } else if (slot == 0 && items.mainHand) { // 0x007310A0(slot, sheathed)
        hands.mainDrawn = draw;
        m_sheathedRefresh = m_sheathedRefresh || !draw;
    } else if (slot == 1 && items.offHand) {
        hands.offDrawn = draw;
    }
    if (old == 2) { // Player_RefreshWeaponSlot(0): the main hand as the stored state has it
        hands.mainDrawn = state == 1 && items.mainHand;
    }
    return true;
}

void SheathChange::layerEnded(std::uint32_t keyBone, std::uint16_t animation, std::uint8_t old, std::uint8_t state,
                              const SheathItems& items, const world::HandPose& shown, PlayArm play) {
    if (animation != kAnimSheath && animation != kAnimHipSheath) {
        return;
    }
    if (!m_hands) {
        m_hands = shown;
    }
    if (keyBone == kKeyBoneShoulderLeft && (m_bits & kOffPending) == 0) {
        offSecond(old, state, items, play);
    } else if (keyBone == kKeyBoneShoulderRight && (m_bits & kMainPending) == 0) {
        mainSecond(old, state, items, play);
    }
}

} // namespace ow::app
