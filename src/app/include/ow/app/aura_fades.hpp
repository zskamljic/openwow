#pragma once

// A unit's model alpha (T-0412): the display's opacity times the alpha the newest of its auras' state kits sets
// (CharProc 14: an invisible player at half alpha), faded to over a time the kit gives. docs/re/spell-visuals.md
// "Unit alpha".

#include <cstdint>
#include <flat_map>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ow::client {
struct Aura;
}

namespace ow::app {

class VisualCatalog;

// CGObject_C's fade alpha (orig: CGObject_C_FadeAlpha 0x00744030; the per-frame step 0x00743E10, the unit's
// 0x0071AC30): a byte moved linearly from where it is to a target over some ms.
class ObjectFade {
public:
    // A duration of 0 sets the target at once; one below 0 sets it at the next step().
    void fadeTo(float alpha, std::int32_t ms, std::uint32_t now);
    // The byte at `now` (the fade ends once its time is up).
    std::uint8_t step(std::uint32_t now);

private:
    std::uint32_t m_start = 0;
    std::int32_t m_duration = 0; // 0: not fading
    // As the object's constructor (0x00745E60) leaves them: transparent, so a new object fades in.
    std::uint8_t m_current = 0, m_from = 0, m_target = 0;
};

class AuraFades {
public:
    // The unit's aura slots changed (an SMSG_AURA_UPDATE(_ALL) for it; null: it has none). Slots whose spell went
    // or changed drop their alpha (orig: 0x0071E930), then each new one plays its spell's state kit (0x00724820),
    // in slot order. `auraVision`: our PLAYER_FIELD_BYTES2 byte 3.
    void auraUpdate(std::uint64_t unit, const std::flat_map<std::uint8_t, client::Aura>* auras, VisualCatalog& catalog,
                    std::uint8_t auraVision, std::uint32_t now);
    // The unit's display (UNIT_FIELD_DISPLAYID) and its CreatureDisplayInfo opacity, 0..1. A unit seen the first time
    // fades in from nothing over a second, or takes its alpha at once without `fadeIn` (CGObject_C_PostInit
    // 0x00744A50, fadesIn()); a new display fades to it (orig: 0x0073E410 -> 0x0071ABE0).
    void display(std::uint64_t unit, std::uint32_t displayId, float opacity, std::uint32_t now, bool fadeIn = true);
    // The camera's fade of the unit it looks at (orig: CGUnit_C_SetCameraFadeAlpha 0x00737390, +0xCB), 0..255.
    void setCameraFade(std::uint64_t unit, std::uint8_t alpha);
    // Whether display() would change anything (so the opacity is looked up only then).
    [[nodiscard]] bool newDisplay(std::uint64_t unit, std::uint32_t displayId) const {
        const auto it = m_units.find(unit);
        return it == m_units.end() || !it->second.shown || it->second.displayId != displayId;
    }
    // The model alpha at `now`, 0..1 (1 for a unit not seen).
    float alpha(std::uint64_t unit, std::uint32_t now);
    // CharProc 15 (CGUnit_C_FadeToAlphaTimed 0x0071A940): to round(opacity x factor) over fadeMs, and after fadeMs +
    // holdMs back to the display's opacity over backMs (CGUnit_C_UpdateNameState 0x0073DAB0).
    void timedFade(std::uint64_t unit, float factor, std::int32_t fadeMs, std::int32_t holdMs, std::int32_t backMs,
                   std::uint32_t now);
    // The state kits auraUpdate started (an aura's handle set) and stopped (its slot's spell went), in order, for
    // SpellVisuals::auraKit.
    struct KitEvent {
        std::uint64_t unit = 0;
        std::uint32_t spellId = 0;
        bool applied = false;
    };
    [[nodiscard]] std::vector<KitEvent> takeKitEvents() { return std::exchange(m_kitEvents, {}); }
    void forget(std::uint64_t unit) { m_units.erase(unit); }
    void clear() {
        m_units.clear();
        m_kitEvents.clear();
    }

private:
    struct Node {
        std::uint32_t spellId = 0; // the key: the aura's spell
        float alpha = 1.0f;
        std::int32_t fadeMs = 0;
    };
    struct Unit {
        std::vector<Node> nodes;                            // newest first (orig: the list at CGUnit_C+0x984)
        std::flat_map<std::uint8_t, std::uint32_t> handles; // slot -> spell whose state kit played (CGUnit_C+0xEDC)
        std::uint32_t displayId = 0;
        bool shown = false; // display() has run
        float opacity = 1.0f;
        ObjectFade fade;
        std::uint8_t camera = 255; // +0xCB
        // CharProc 15's way back (+0xB28 start, +0xB2C fade + hold, +0xB30 the fade back); 0: none.
        std::uint32_t timedStart = 0, timedUntil = 0;
        std::int32_t timedBackMs = 0;
    };
    static void drop(Unit& u, std::uint32_t spellId);
    static void refade(Unit& u, std::uint32_t now);

    std::unordered_map<std::uint64_t, Unit> m_units;
    std::vector<KitEvent> m_kitEvents;
};

} // namespace ow::app
