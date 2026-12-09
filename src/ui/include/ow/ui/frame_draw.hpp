#pragma once
// What the laid-out frames draw, in the order the client draws it: frames by strata, then level, then
// the order they were made; each frame's regions by layer, textures before font strings, then in the order
// the frame got them. The
// GPU side (glue_renderer.hpp) turns the list into quads; this part needs no GPU, so it is tested on its
// own (docs/re/ui.md "Drawing").

#include "ow/ui/layout.hpp"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ow::ui {

class FrameRegistry;
class Frame;
class FrameScript;
class Region;

// One region to draw: where on the screen (UI units, y up from the bottom) and how opaque.
struct DrawItem {
    const Region* region = nullptr; ///< null: a Cooldown frame's sweep over `rect`, or the minimap's map
    /// A Minimap frame's map over `rect` (its frame's), drawn by the host's painter (GlueRenderer::setMinimapPainter).
    const Frame* minimap = nullptr;
    /// A PlayerModel frame's unit model (Frame::ModelScene::unit) over `rect`, drawn by the host's painter
    /// (GlueRenderer::setModelPainter).
    const Frame* model = nullptr;
    /// A Texture showing a unit's portrait (Region::portrait), drawn by the host's portrait painter.
    const Region* portrait = nullptr;
    UiRect rect;
    float alpha = 1.0f; // the region's alpha times its frame's and every ancestor's
    /// A sweep: the shaded part runs clockwise from 12 o'clock, from `sweepFrom` to `sweepTo` turns (0..1).
    float sweepFrom = 0.0f, sweepTo = 0.0f;
    /// A cooldown's finishing star or edge (region null): `texture` over `rect`, its texture coordinates top left, top
    /// right, bottom right, bottom left, tinted, added (the star) or blended.
    // NOLINTNEXTLINE(readability-redundant-member-init) clang warns of designated initialisers that skip it without one
    std::string_view texture{};
    std::array<glm::vec2, 4> uv{};
    glm::vec3 tint{1.0f};
    bool additive = false;
    /// A ScrollFrame clips its child to its own rectangle, clamped to the viewport, while the child
    /// renders (orig: the scissor at 0x0096B610, installed by 0x0096B9A0). Screen units, y up;
    /// unset when the region is not inside a scroll child. An empty clip means nothing is shown.
    std::optional<UiRect> clip;
};

/// The shaded part of a cooldown (orig: CGCooldown, black at alpha 0xA0 times the frame's, 0x005EC790): the time
/// gone so far is clear and the rest dark, the clear part growing clockwise from 12 o'clock; SetReverse swaps the
/// two. `elapsed` is the part of the cooldown gone (0..1). The client textures the fan with star4.blp, whose alpha
/// is 1 everywhere, so the black shading is the same without it.
struct CooldownSweep {
    float from = 0.0f, to = 0.0f; ///< turns
    float alpha = 0.0f;
};
[[nodiscard]] CooldownSweep cooldownSweep(float elapsed, bool reverse, float frameAlpha);

/// A Cooldown's step once a frame while it is shown (orig: CGCooldown's OnLayerUpdate 0x005EC8F0), `nowMs` on
/// GetTime's clock: the time gone; once the cooldown is over (or starts in the future: the client compares unsigned),
/// the finishing star's second starts, or with SetReverse the shading stays a millisecond short of the end. Returns
/// true when the star's second is over: the frame hides itself.
[[nodiscard]] bool stepCooldown(Frame& frame, std::uint32_t nowMs);

/// The finishing star (orig: 0x005EC1E0's second branch; star4.blp added, tinted 0x50A0FF): in six steps of 1/6 s
/// its alpha goes 0, 0.5, 1, 0.75, 0.5, 0.25, 0 (times the frame's), it turns up to 45 degrees clockwise and its
/// texture coordinates shrink to 0.54 (the star grows) and back. `elapsedMs` into its second.
struct CooldownStar {
    std::array<glm::vec2, 4> uv{}; ///< top left, top right, bottom right, bottom left
    float alpha = 0.0f;
};
[[nodiscard]] CooldownStar cooldownStar(std::uint32_t elapsedMs, float frameAlpha);

/// SetDrawEdge's edge (orig: 0x005EC1E0's first branch; edge.blp, white at the frame's alpha, drawn in the OVERLAY
/// layer with blend mode 0): the texture's texture coordinates turned a whole turn over the cooldown, so its line
/// from the centre follows the sweep, scaled by the frame's effective scale (+0x7C). Top left, top right, bottom
/// right, bottom left.
[[nodiscard]] std::array<glm::vec2, 4> cooldownEdge(float elapsed, float scale);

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
    void collect(FrameRegistry& registry, const Screen& screen, const Frame* highlighted = nullptr,
                 FrameScript* script = nullptr); // fires OnScrollRangeChanged for ranges worked out here
    [[nodiscard]] std::span<const DrawItem> items() const { return m_items; }

private:
    void addFrame(Frame& frame, const LayoutPass& layout, const Frame* highlighted);
    // addFrame()'s parts: the regions of one draw layer, textures or text; a Cooldown's sweep.
    void addRegions(const Frame& frame, const LayoutPass& layout, std::size_t layer, bool text, Region* bar,
                    float alpha, const std::optional<UiRect>& clip);
    void addCooldown(const Frame& frame, const LayoutPass& layout, float alpha, const std::optional<UiRect>& clip);
    /// A Model frame's draw item at its layer: a PlayerModel's unit after BACKGROUND, a model file after ARTWORK.
    void addModel(const Frame& frame, const LayoutPass& layout, std::size_t layer, float alpha,
                  const std::optional<UiRect>& clip);

    std::vector<DrawItem> m_items;
    std::vector<std::pair<Frame*, std::size_t>> m_frames;         // the visible ones and their creation index
    std::vector<std::tuple<Frame*, float, float>> m_rangeChanged; // kept warm; handlers run after the list
};

} // namespace ow::ui
