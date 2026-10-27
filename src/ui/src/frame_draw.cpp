/// @file frame_draw.cpp
#include "ow/ui/frame_draw.hpp"

#include "ow/ui/widget.hpp"

#include <algorithm>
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

// The rectangle in screen UI units (layoutRect answers in the object's own scale).
std::optional<UiRect> screenRect(const ScriptObject& object, const Screen& screen) {
    auto rect = layoutRect(object, screen);
    if (!rect) {
        return std::nullopt;
    }
    const float scale = effectiveScale(object);
    return UiRect{.left = rect->left * scale,
                  .bottom = rect->bottom * scale,
                  .right = rect->right * scale,
                  .top = rect->top * scale};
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
        if (a.first->strata != b.first->strata) {
            return a.first->strata < b.first->strata;
        }
        if (a.first->level != b.first->level) {
            return a.first->level < b.first->level;
        }
        return a.second < b.second;
    });
    for (const auto& entry : m_frames) {
        Frame& frame = *entry.first;
        const float alpha = effectiveAlpha(frame);
        if (alpha <= 0.0f) {
            continue;
        }
        if (frame.backdrop) {
            if (const auto rect = layoutRect(frame, screen)) {
                updateBackdropCoords(frame, rect->right - rect->left, rect->top - rect->bottom);
            }
        }
        for (std::size_t layer = 0; layer < kDrawLayerCount; ++layer) {
            if (static_cast<DrawLayer>(layer) == DrawLayer::Highlight && &frame != highlighted &&
                !frame.highlightLocked) {
                continue;
            }
            // A layer's textures, then its font strings: a button's text is its first region, yet it shows
            // over the button's textures (the original's login screen).
            for (const bool text : {false, true}) {
                for (const Region* region : frame.regions()) {
                    if (std::to_underlying(region->layer) != layer || !region->shown || region->alpha <= 0.0f ||
                        (region->type() == "FontString") != text) {
                        continue;
                    }
                    if (const auto rect = screenRect(*region, screen)) {
                        m_items.push_back({.region = region, .rect = *rect, .alpha = alpha * region->alpha});
                    }
                }
            }
        }
    }
}

} // namespace ow::ui
