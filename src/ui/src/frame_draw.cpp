/// @file frame_draw.cpp
#include "ow/ui/frame_draw.hpp"

#include "ow/ui/widget.hpp"

#include <algorithm>
#include <tuple>
#include <utility>

namespace ow::ui {

namespace {

// A frame's alpha times its ancestors' (the client keeps it as the frame's effective alpha, 0x004911B0).
float effectiveAlpha(const Frame& frame) {
    float alpha = frame.alpha;
    for (const Frame* parent = frame.parent(); parent != nullptr; parent = parent->parent()) {
        alpha *= parent->alpha;
    }
    return alpha;
}

// A status bar's texture shows the value's share of the bar from its left (the fill). The texture is cut with it,
// not squeezed: its right texture coordinate is the share too. Nothing shows for an empty bar or an empty range.
// (What the client's update does is not read yet - CSimpleStatusBar's SetValue is vfunc +0xE4 - so vertical bars
// and SetRotatesTexture are not done; FrameXML's unit frames are horizontal.)
bool cutBar(const Frame& frame, Region& bar, UiRect& rect) {
    const float range = frame.maxValue - frame.minValue;
    const float share = range > 0.0f ? std::clamp((frame.value - frame.minValue) / range, 0.0f, 1.0f) : 0.0f;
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
        if (frame.visible() && !frame.regions().empty()) {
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
            for (const Region* region : frame.regions()) {
                const bool wanted = std::to_underlying(region->layer) == layer && region->shown &&
                                    region->alpha > 0.0f && (region->type() == "FontString") == text;
                if (!wanted) {
                    continue;
                }
                if (auto rect = layout.screenRect(*region)) {
                    if (region == bar && !cutBar(frame, *bar, *rect)) {
                        continue;
                    }
                    m_items.push_back({.region = region, .rect = *rect, .alpha = alpha * region->alpha});
                }
            }
        }
    }
}

} // namespace ow::ui
