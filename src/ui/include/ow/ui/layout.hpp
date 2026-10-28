#pragma once

// Where frames and regions are: anchors, size and scale, resolved into a rectangle (the client's
// CLayoutFrame; docs/re/ui.md "Layout").

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace ow::ui {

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

// What a frame or region keeps for layout. Width and height are what SetWidth/SetHeight (or <Size>)
// asked for; 0 means "from the anchors".
struct Layout {
    std::array<std::optional<Anchor>, kFramePointCount> points;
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

    [[nodiscard]] std::optional<Anchor>& point(FramePoint p) { return points[std::to_underlying(p)]; }
    [[nodiscard]] const std::optional<Anchor>& point(FramePoint p) const { return points[std::to_underlying(p)]; }
    [[nodiscard]] int pointCount() const;
    void clearPoints() { points.fill(std::nullopt); }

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

// The product of the scales from the object up to the top (a region uses its frame's).
[[nodiscard]] float effectiveScale(const ScriptObject& object);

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

private:
    Screen m_screen;
    std::uint64_t m_pass;
};

// LayoutPass(screen).rect(object).
[[nodiscard]] std::optional<UiRect> layoutRect(const ScriptObject& object, const Screen& screen);

} // namespace ow::ui
