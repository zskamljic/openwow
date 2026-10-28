#pragma once
// What the laid-out frames draw, in the order the client draws it: frames by strata, then level, then
// the order they were made; each frame's regions by layer, textures before font strings, then in the order
// the frame got them. The
// GPU side (glue_renderer.hpp) turns the list into quads; this part needs no GPU, so it is tested on its
// own (docs/re/ui.md "Drawing").

#include "ow/ui/layout.hpp"

#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace ow::ui {

class FrameRegistry;
class Frame;
class Region;

// One region to draw: where on the screen (UI units, y up from the bottom) and how opaque.
struct DrawItem {
    const Region* region = nullptr;
    UiRect rect;
    float alpha = 1.0f; // the region's alpha times its frame's and every ancestor's
};

// The regions to draw this frame. Kept between frames, so collecting allocates nothing once warm.
class DrawList {
public:
    // Every visible frame's shown regions that are placed on both axes and not fully transparent. A
    // frame's HIGHLIGHT layer only counts for `highlighted` (the frame under the mouse). Recuts the
    // backdrops of the frames it visits for their current size, as the client does when a shown frame
    // is sized.
    void collect(FrameRegistry& registry, const Screen& screen, const Frame* highlighted = nullptr);
    [[nodiscard]] std::span<const DrawItem> items() const { return m_items; }

private:
    void addFrame(Frame& frame, const LayoutPass& layout, const Frame* highlighted);

    std::vector<DrawItem> m_items;
    std::vector<std::pair<Frame*, std::size_t>> m_frames; // the visible ones and their creation index
};

} // namespace ow::ui
