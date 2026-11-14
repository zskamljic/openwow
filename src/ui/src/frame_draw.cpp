/// @file frame_draw.cpp
#include "ow/ui/frame_draw.hpp"

#include "ow/ui/widget.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <tuple>
#include <utility>

namespace ow::ui {

namespace {

// A frame's alpha times its ancestors' (the client keeps it as the frame's effective alpha, 0x004911B0).
float effectiveAlpha(const Frame& frame) {
    float alpha = frame.alpha();
    for (const Frame* parent = frame.parent(); parent != nullptr; parent = parent->parent()) {
        alpha *= parent->alpha();
    }
    return alpha;
}

// A status bar's texture shows the value's share of the bar from its left (the fill). The texture is cut with it,
// not squeezed: its right texture coordinate is the share too. Nothing shows for an empty bar or an empty range.
// (What the client's update does is not read yet - CSimpleStatusBar's SetValue is vfunc +0xE4 - so vertical bars
// and SetRotatesTexture are not done; FrameXML's unit frames are horizontal.)
bool cutBar(const Frame& frame, Region& bar, UiRect& rect) {
    const float range = frame.maxValue() - frame.minValue();
    const float share = range > 0.0f ? std::clamp((frame.value() - frame.minValue()) / range, 0.0f, 1.0f) : 0.0f;
    if (share <= 0.0f) {
        return false;
    }
    rect.right = rect.left + (rect.right - rect.left) * share;
    bar.texCoord = {0.0f, 0.0f, 0.0f, 1.0f, share, 0.0f, share, 1.0f};
    return true;
}

} // namespace

void DrawList::collect(FrameRegistry& registry, const Screen& screen, const Frame* highlighted) {
    m_items.clear();
    m_frames.clear();
    // The frames to draw, by strata, level and then the order they were made (the registry's).
    const auto all = registry.frames();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Frame& frame = *all[i];
        // A Cooldown draws its sweep without a region of its own, a Minimap its map.
        if (frame.visible() &&
            (!frame.regions().empty() || frame.cooldown.duration > 0.0 || frame.type() == "Minimap")) {
            m_frames.emplace_back(&frame, i);
        }
    }
    std::ranges::sort(m_frames, [](const auto& a, const auto& b) {
        return std::tie(a.first->strata, a.first->level, a.second) <
               std::tie(b.first->strata, b.first->level, b.second);
    });
    // Nothing moves while the list is collected: one pass places every frame and region.
    const LayoutPass layout(screen);
    for (const auto& entry : m_frames) {
        addFrame(*entry.first, layout, highlighted);
    }
}

// One frame's regions: its layers bottom up; in each, the textures, then the font strings (a button's text
// is its first region, yet it shows over the button's textures: the original's login screen).
CooldownSweep cooldownSweep(float elapsed, bool reverse, float frameAlpha) {
    elapsed = std::clamp(elapsed, 0.0f, 1.0f);
    const float alpha = frameAlpha * (160.0f / 255.0f);
    return reverse ? CooldownSweep{.from = 0.0f, .to = elapsed, .alpha = alpha}
                   : CooldownSweep{.from = elapsed, .to = 1.0f, .alpha = alpha};
}

std::size_t sweepFan(float x, float y, float w, float h, float from, float to, std::array<glm::vec2, 7>& out) {
    constexpr float kTau = 6.28318530718f;
    const glm::vec2 centre{x + (w * 0.5f), y + (h * 0.5f)};
    const float hw = w * 0.5f;
    const float hh = h * 0.5f;
    // The point on the rect's edge `turns` clockwise from 12 o'clock (y grows down).
    const auto edge = [&](float turns) {
        const glm::vec2 d{std::sin(turns * kTau), -std::cos(turns * kTau)};
        const float tx = d.x != 0.0f ? hw / std::abs(d.x) : 1e30f;
        const float ty = d.y != 0.0f ? hh / std::abs(d.y) : 1e30f;
        return centre + d * std::min(tx, ty);
    };
    std::size_t n = 0;
    out[n++] = centre;
    out[n++] = edge(from);
    // The corners, clockwise from the top right, at their angles from 12 o'clock.
    const float corner = std::atan2(hw, hh) / kTau;
    const auto corners = std::to_array<std::pair<float, glm::vec2>>({
        {corner, centre + glm::vec2{hw, -hh}},
        {0.5f - corner, centre + glm::vec2{hw, hh}},
        {0.5f + corner, centre + glm::vec2{-hw, hh}},
        {1.0f - corner, centre + glm::vec2{-hw, -hh}},
    });
    for (const auto& [at, point] : corners) {
        if (at > from && at < to) {
            out[n++] = point;
        }
    }
    out[n++] = edge(to);
    return n;
}

void DrawList::addRegions(const Frame& frame, const LayoutPass& layout, std::size_t layer, bool text, Region* bar,
                          float alpha) {
    for (const Region* region : frame.regions()) {
        const bool wanted = std::to_underlying(region->layer) == layer && region->shown() && region->alpha() > 0.0f &&
                            (region->type() == "FontString") == text;
        if (!wanted) {
            continue;
        }
        if (auto rect = layout.screenRect(*region)) {
            if (region == bar && !cutBar(frame, *bar, *rect)) {
                continue;
            }
            m_items.push_back({.region = region, .rect = *rect, .alpha = alpha * region->alpha()});
        }
    }
}

// A Cooldown's sweep, over its regions (it has none of its own in FrameXML), on GetTime's clock.
void DrawList::addCooldownSweep(const Frame& frame, const LayoutPass& layout, float alpha) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const auto elapsed = static_cast<float>((now - frame.cooldown.start) / frame.cooldown.duration);
    if (const auto rect = layout.rect(frame); rect && elapsed >= 0.0f && elapsed < 1.0f) {
        const CooldownSweep sweep = cooldownSweep(elapsed, frame.cooldown.reverse, alpha);
        m_items.push_back(
            {.region = nullptr, .rect = *rect, .alpha = sweep.alpha, .sweepFrom = sweep.from, .sweepTo = sweep.to});
    }
}

void DrawList::addFrame(Frame& frame, const LayoutPass& layout, const Frame* highlighted) {
    const float alpha = effectiveAlpha(frame);
    if (alpha <= 0.0f) {
        return;
    }
    if (frame.backdrop) {
        if (const auto rect = layout.rect(frame)) {
            updateBackdropCoords(frame, rect->right - rect->left, rect->top - rect->bottom);
        }
    }
    const bool lit = &frame == highlighted || frame.highlightLocked;
    Region* bar = frame.type() == "StatusBar" ? frame.part("BarTexture") : nullptr;
    for (std::size_t layer = 0; layer < kDrawLayerCount; ++layer) {
        if (static_cast<DrawLayer>(layer) == DrawLayer::Highlight && !lit) {
            continue;
        }
        for (const bool text : {false, true}) {
            addRegions(frame, layout, layer, text, bar, alpha);
        }
        // The minimap's map goes after its BACKGROUND regions (orig: CGMinimapFrame's OnFrameRender 0x005832C0 queues
        // the draw 0x00581E80 for layer 0 only, after CSimpleFrame's for the layer).
        if (layer == std::to_underlying(DrawLayer::Background) && frame.type() == "Minimap") {
            if (const auto rect = layout.screenRect(frame)) {
                m_items.push_back({.region = nullptr, .minimap = &frame, .rect = *rect, .alpha = alpha});
            }
        }
    }
    if (frame.cooldown.duration > 0.0 && frame.type() == "Cooldown") {
        addCooldownSweep(frame, layout, alpha);
    }
}

} // namespace ow::ui
