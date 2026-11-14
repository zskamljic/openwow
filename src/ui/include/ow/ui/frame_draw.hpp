#pragma once
// What the laid-out frames draw, in the order the client draws it: frames by strata, then level, then
// the order they were made; each frame's regions by layer, textures before font strings, then in the order
// the frame got them. The
// GPU side (glue_renderer.hpp) turns the list into quads; this part needs no GPU, so it is tested on its
// own (docs/re/ui.md "Drawing").

#include "ow/ui/layout.hpp"

#include <glm/vec2.hpp>

#include <array>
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
    const Region* region = nullptr; ///< null: a Cooldown frame's sweep over `rect`, or the minimap's map
    /// A Minimap frame's map over `rect` (its frame's), drawn by the host's painter (GlueRenderer::setMinimapPainter).
    const Frame* minimap = nullptr;
    UiRect rect;
    float alpha = 1.0f; // the region's alpha times its frame's and every ancestor's
    /// A sweep: the shaded part runs clockwise from 12 o'clock, from `sweepFrom` to `sweepTo` turns (0..1).
    float sweepFrom = 0.0f, sweepTo = 0.0f;
};

/// The shaded part of a cooldown (orig: CGCooldown, black at alpha 0xA0 times the frame's, 0x005EC790): the time
/// gone so far is clear and the rest dark, the clear part growing clockwise from 12 o'clock; SetReverse swaps the
/// two. `elapsed` is the part of the cooldown gone (0..1). The edge and the finishing star (edge.blp, star4.blp)
/// are not drawn yet.
struct CooldownSweep {
    float from = 0.0f, to = 0.0f; ///< turns
    float alpha = 0.0f;
};
[[nodiscard]] CooldownSweep cooldownSweep(float elapsed, bool reverse, float frameAlpha);

/// A fan over `rect` (pixels, y down) from its centre covering the turns `from`..`to` clockwise from 12 o'clock,
/// clipped to the rect: the centre, the two rays' ends and the corners between them. Returns how many points.
std::size_t sweepFan(float x, float y, float w, float h, float from, float to, std::array<glm::vec2, 7>& out);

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
    // addFrame()'s parts: the regions of one draw layer, textures or text; a Cooldown's sweep.
    void addRegions(const Frame& frame, const LayoutPass& layout, std::size_t layer, bool text, Region* bar,
                    float alpha);
    void addCooldownSweep(const Frame& frame, const LayoutPass& layout, float alpha);

    std::vector<DrawItem> m_items;
    std::vector<std::pair<Frame*, std::size_t>> m_frames; // the visible ones and their creation index
};

} // namespace ow::ui
