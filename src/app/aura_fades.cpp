#include "ow/app/aura_fades.hpp"

#include "ow/app/spell_visuals.hpp"
#include "ow/client/spells.hpp"

#include <algorithm>
#include <cmath>

namespace ow::app {

namespace {
constexpr std::int32_t kDefaultFadeMs = 1000; // orig: 0x0071ABE0, a node without a fade of its own
constexpr std::int32_t kFadeInMs = 1000;      // orig: CGObject_C_PostInit 0x00744A50, when vtable +0xE4 says so
} // namespace

void ObjectFade::fadeTo(float alpha, std::int32_t ms, std::uint32_t now) {
    // orig: CGObject_C_FadeAlpha 0x00744030: alpha * 255 stored as a float (FSTP), then rounded to nearest even.
    const float scaled = std::clamp(alpha, 0.0f, 1.0f) * 255.0f;
    const auto target = static_cast<std::uint8_t>(std::lrint(scaled));
    if (target == m_current) {
        m_target = target;
        m_duration = 0;
        return;
    }
    m_start = now;
    m_duration = ms;
    m_from = m_current;
    m_target = target;
    if (ms == 0) {
        m_current = target;
    }
}

std::uint8_t ObjectFade::step(std::uint32_t now) {
    // orig: 0x0071AC30 (0x00743E10 for other objects)
    if (m_duration != 0) {
        const auto elapsed = static_cast<std::int32_t>(now - m_start);
        if (elapsed - m_duration < 0) {
            const int delta = (static_cast<int>(m_target) - static_cast<int>(m_from)) * elapsed / m_duration;
            m_current = static_cast<std::uint8_t>(m_from + delta);
        } else {
            m_duration = 0;
            m_current = m_target;
        }
    }
    return m_current;
}

void AuraFades::drop(Unit& u, std::uint32_t spellId) {
    // orig: 0x0071AB80
    std::erase_if(u.nodes, [&](const Node& n) { return n.spellId == spellId; });
}

void AuraFades::refade(Unit& u, std::uint32_t now) {
    // orig: 0x0071ABE0: the display's opacity (vtable +0xE8, 0x00715B50) times the newest node's alpha, over its fade.
    // The product in x87 precision, passed on as a float.
    double alpha = u.opacity;
    std::int32_t ms = kDefaultFadeMs;
    if (!u.nodes.empty()) {
        alpha *= static_cast<double>(u.nodes.front().alpha);
        if (u.nodes.front().fadeMs != 0) {
            ms = u.nodes.front().fadeMs;
        }
    }
    u.fade.fadeTo(static_cast<float>(alpha), ms, now);
}

void AuraFades::auraUpdate(std::uint64_t unit, const std::flat_map<std::uint8_t, client::Aura>* auras,
                           VisualCatalog& catalog, std::uint8_t auraVision, std::uint32_t now) {
    auto& u = m_units[unit];
    const auto spellIn = [&](std::uint8_t slot) -> std::uint32_t {
        if (auras == nullptr) {
            return 0;
        }
        const auto it = auras->find(slot);
        return it == auras->end() ? 0 : it->second.slot.spellId;
    };
    // The client reads a packet's slots twice: first those whose aura went or changed (0x0071E930: a slot that
    // played a state kit drops its node and fades back), then the new ones (0x00724820). We diff against the slots
    // that played instead of reading packets, so an aura the vision test held back is tried again on any update.
    for (auto it = u.handles.begin(); it != u.handles.end();) {
        if (spellIn(it->first) == it->second) {
            ++it;
            continue;
        }
        drop(u, it->second);
        m_kitEvents.push_back({.unit = unit, .spellId = it->second, .applied = false});
        it = u.handles.erase(it);
        refade(u, now);
    }
    if (auras == nullptr) {
        return;
    }
    for (const auto& [slot, aura] : *auras) {
        const auto spellId = aura.slot.spellId;
        if (spellId == 0 || u.handles.contains(slot)) {
            continue;
        }
        const auto* visual = catalog.visualOf(spellId);
        // orig: 0x00724820 -> 0x007FE3E0: an aura that needs a vision the player lacks plays nothing.
        if (visual != nullptr && visual->auraVisionMask != 0 && (auraVision & visual->auraVisionMask) == 0) {
            continue;
        }
        u.handles.insert_or_assign(slot, spellId);
        m_kitEvents.push_back({.unit = unit, .spellId = spellId, .applied = true});
        // The state kit (a kit of type 2 through CGUnit_C_PlaySpellVisualKit 0x00745230 -> 0x0073B140 -> 0x007265C0).
        // Not modelled: SpellVisual[1] when *0x00D3920C < 2, a kit with flag 1 held back by 0x0072AF60, and a
        // visual with a missile still in flight (it plays on impact).
        const auto* kit = visual != nullptr ? catalog.kitOf(visual->stateKit) : nullptr;
        if (kit == nullptr || !kit->unitAlpha) {
            continue;
        }
        // orig: 0x007265C0 case 14
        drop(u, spellId);
        if (kit->unitAlpha->alpha > 0.0f && kit->unitAlpha->alpha <= 1.0f) {
            u.nodes.insert(u.nodes.begin(),
                           Node{.spellId = spellId, .alpha = kit->unitAlpha->alpha, .fadeMs = kit->unitAlpha->fadeMs});
        }
        refade(u, now);
    }
}

void AuraFades::display(std::uint64_t unit, std::uint32_t displayId, float opacity, std::uint32_t now, bool fadeIn) {
    auto& u = m_units[unit];
    if (u.shown && u.displayId == displayId) {
        return;
    }
    u.displayId = displayId;
    u.opacity = opacity;
    if (!u.shown) {
        // orig: CGObject_C_PostInit 0x00744A50: FadeAlpha(vtable +0xE8 (the display's opacity), 1000 ms or 0) from
        // the constructor's 0. An aura's node that came first (ours, not the client's order) is kept in the product.
        u.shown = true;
        const double alpha = static_cast<double>(opacity) * (u.nodes.empty() ? 1.0 : u.nodes.front().alpha);
        u.fade.fadeTo(static_cast<float>(alpha), fadeIn ? kFadeInMs : 0, now);
        return;
    }
    refade(u, now);
}

void AuraFades::setCameraFade(std::uint64_t unit, std::uint8_t alpha) { m_units[unit].camera = alpha; }

void AuraFades::timedFade(std::uint64_t unit, float factor, std::int32_t fadeMs, std::int32_t holdMs,
                          std::int32_t backMs, std::uint32_t now) {
    auto& u = m_units[unit];
    // The alpha is passed as a byte from FUN_00407930(opacity x factor), an integer, read by CGObject_C_FadeAlpha as a
    // 0..1 float: so 0 or 1.
    const float alpha = std::round(u.opacity * factor);
    u.timedStart = now;
    u.timedUntil = static_cast<std::uint32_t>(fadeMs + holdMs);
    u.timedBackMs = backMs;
    u.fade.fadeTo(alpha, fadeMs, now);
}

float AuraFades::alpha(std::uint64_t unit, std::uint32_t now) {
    const auto it = m_units.find(unit);
    if (it == m_units.end()) {
        return 1.0f;
    }
    if (auto& u = it->second; u.timedStart != 0 && static_cast<std::int32_t>(now - u.timedStart - u.timedUntil) >= 0) {
        u.fade.fadeTo(u.opacity, u.timedBackMs, now); // 0x0073DAB0: the display's opacity (vtable +0xE8) back
        u.timedStart = 0;
    }
    // orig: 0x0071AC30: M2 alpha (+0x178) = the camera's fade byte (+0xCB, 0x00737390) times this one, times the
    // float 1/65025 (0x00A34C10).
    const auto fade = it->second.fade.step(now);
    return static_cast<float>(it->second.camera) * static_cast<float>(fade) * (1.0f / 65025.0f);
}

} // namespace ow::app
