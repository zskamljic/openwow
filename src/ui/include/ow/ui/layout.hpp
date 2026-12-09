#pragma once

// Where frames and regions are: anchors, size and scale, resolved into a rectangle (the client's
// CLayoutFrame; docs/re/ui.md "Layout").

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace ow::ui {

class Frame;
class ScriptObject;

// The nine anchor points, in the client's order (its point slots and the lists at 0x009EA83C..).
enum class FramePoint : std::uint8_t { TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight };
inline constexpr std::size_t kFramePointCount = 9;

// "TOPLEFT" and so on, case-insensitive; nullopt for anything else.
[[nodiscard]] std::optional<FramePoint> parseFramePoint(std::string_view name);
[[nodiscard]] std::string_view framePointName(FramePoint point);

// One SetPoint: this object's `point` sits at `relativePoint` of `relativeTo` (the parent when null),
// moved by an offset in this object's own scale.
struct Anchor {
    ScriptObject* relativeTo = nullptr;
    FramePoint relativePoint = FramePoint::TopLeft;
    float x = 0.0f;
    float y = 0.0f;
};

// The edges in UI units, y up from the bottom of the screen.
struct UiRect {
    float left = 0.0f;
    float bottom = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
};

// An object's anchor slots, one per FramePoint (ScriptObject::points; set through ScriptObject::setPoint).
using AnchorPoints = std::array<std::optional<Anchor>, kFramePointCount>;

// What a frame or region keeps for layout besides its anchors (ScriptObject::points). Width and height are
// what SetWidth/SetHeight (or <Size>) asked for; 0 means "from the anchors".
struct Layout {
    float width = 0.0f;
    float height = 0.0f;
    float scale = 1.0f; // frames only: SetScale; a region draws at its frame's scale
    // A Texture's current image (SetTexture): its size stands in for a width or height of 0.
    float imageWidth = 0.0f;
    float imageHeight = 0.0f;
    // A FontString's measured text, likewise (T-0217); never below 1, as the client answers (0x00483F30).
    float textWidth = 0.0f;
    float textHeight = 0.0f;

    // The size the anchors are completed with, and GetWidth/GetHeight report before the rectangle.
    [[nodiscard]] float sizedWidth() const {
        if (width != 0.0f) {
            return width;
        }
        return imageWidth != 0.0f ? imageWidth : textWidth;
    }
    [[nodiscard]] float sizedHeight() const {
        if (height != 0.0f) {
            return height;
        }
        return imageHeight != 0.0f ? imageHeight : textHeight;
    }

    // LayoutPass's scratch, as the client keeps its in-progress flags on the object: the pass that
    // placed this object and the rectangle it got (screen units), and the pass walking through it now.
    mutable std::uint64_t resolvedPass = 0;
    mutable std::uint64_t activePass = 0;
    mutable std::optional<UiRect> resolved;
};

// The screen the top-level objects are laid out in, in UI units (GetScreenWidth, GetScreenHeight).
struct Screen {
    float width = 0.0f;
    float height = 0.0f;
};

// A Model frame's size along `axis` (0 x, 1 y) without one of its own: its model's M2 header box extent (orig:
// CSimpleModel's layout overrides 0x0095FAA0/0x0095FAF0), a size in the client's normalised units, which are
// 768 * sqrt(1 + aspect^2) UI units (0x0047BF90 sets the factors). 0 for anything else or without a model.
[[nodiscard]] float modelExtent(const ScriptObject& object, const Screen& screen, std::size_t axis);

// The product of the scales from the object up to the top (a region uses its frame's).
[[nodiscard]] float effectiveScale(const ScriptObject& object);

// The product of the alphas from the object up to the top (orig: Script_GetEffectiveAlpha 0x0049F900, which
// reads the object's own alpha byte +0xBC times its parent's effective alpha byte +0xBD). The client keeps
// each level's alpha in a byte and truncates the product at every step (CSimpleFrame_SetParent 0x004911B0
// sets +0xBD = parent +0xBD * parent +0xBC / 0xFF); ours are floats, so the answer can differ by that 8-bit
// rounding.
[[nodiscard]] float effectiveAlpha(const ScriptObject& object);

// A region created without a point of its own: a Texture fills its frame, a FontString sits on its
// frame's LEFT, RIGHT or CENTER by its horizontal justification ("LEFT", "RIGHT", anything else).
// The client does this once a region is loaded or created (orig: 0x004830E0, 0x004836D0).
void placeUnanchored(ScriptObject& region, std::string_view justifyH);

// Whether `object`'s place depends on `on`: anchored to it, directly or through other anchors and
// parents (the client refuses such a SetPoint: "%s is dependent on this").
[[nodiscard]] bool dependsOn(const ScriptObject& object, const ScriptObject& on);

// Rectangles for as long as no anchor, size or scale changes: each object is resolved once per pass
// (an anchor's relative is asked for every point and edge) and the result kept on the object, so a
// pass allocates nothing. A draw takes one pass for every frame; layoutRect takes one per call.
class LayoutPass {
public:
    explicit LayoutPass(const Screen& screen);

    // The object's rectangle in its own scale, or nullopt while its anchors don't pin both axes (the
    // client's GetLeft returning nil). orig: CLayoutFrame rect @ 0x004893C0, edges @ 0x004892A0 (left),
    // 0x00489100 (bottom), 0x00489070 (right), 0x00489330 (top).
    [[nodiscard]] std::optional<UiRect> rect(const ScriptObject& object) const;
    // The same in screen units (scale 1).
    [[nodiscard]] std::optional<UiRect> screenRect(const ScriptObject& object) const;
    // The screen the rectangles above are measured in (the client's DDC viewport).
    [[nodiscard]] const Screen& screen() const noexcept { return m_screen; }

private:
    Screen m_screen;
    std::uint64_t m_pass;
};

// LayoutPass(screen).rect(object).
[[nodiscard]] std::optional<UiRect> layoutRect(const ScriptObject& object, const Screen& screen);

// The part of `a` inside `b`, or nullopt when they do not overlap (a zero-width or zero-height
// intersection counts as none). Rectangles are in screen units, y up.
[[nodiscard]] std::optional<UiRect> intersect(const UiRect& a, const UiRect& b);

// A ScrollFrame's range calculation (orig: CSimpleScrollFrame's OnLayerUpdate 0x0096B5A0 ->
// 0x0096B4C0): max(0, child width - frame width) and the same for height, divided by the frame's
// scale, in UI units. Consumes the dirty flag UpdateScrollChildRect (0x009727B0) sets; does nothing
// without a child or while either rectangle is unresolved. Returns whether either range changed
// (orig: the comparison against 0x009F1224 and OnScrollRangeChanged at 0x0096AFD0).
bool updateScrollChildRect(Frame& frame, const Screen& screen);

// Places the scroll child's TOPLEFT on the frame's TOPLEFT at (-horizontal, +vertical)
// (orig: CSimpleScrollFrame's owner repositioning 0x0096B1C0, called by 0x0096B440/0x0096B480 and
// 0x0096B3A0). The offsets are in UI units, as SetHorizontal/VerticalScroll answer them.
void positionScrollChild(Frame& frame);

} // namespace ow::ui
