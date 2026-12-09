#include "ow/ui/layout.hpp"

#include "ow/core/strings.hpp"
#include "ow/ui/widget.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace ow::ui {

namespace {

constexpr std::array<std::string_view, kFramePointCount> kPointNames{
    "TOPLEFT", "TOP", "TOPRIGHT", "LEFT", "CENTER", "RIGHT", "BOTTOMLEFT", "BOTTOM", "BOTTOMRIGHT",
};

using enum FramePoint;
// The points that place each edge, in the order the client tries them (orig: 0x009EA83C..0x009EA874).
constexpr std::array kLeftPoints{TopLeft, Left, BottomLeft};
constexpr std::array kRightPoints{TopRight, Right, BottomRight};
constexpr std::array kCenterXPoints{Top, Center, Bottom};
constexpr std::array kTopPoints{TopLeft, Top, TopRight};
constexpr std::array kBottomPoints{BottomLeft, Bottom, BottomRight};
constexpr std::array kCenterYPoints{Left, Center, Right};

// Anchors that loop back on themselves leave the object unresolved, as the client's per-edge
// in-progress flags do (Layout::activePass catches those). This only bounds the recursion: a SimpleHTML
// frame hangs each block from the one before, so its credits are a chain of 1267 (T-0244; 64 cut it at 61).
constexpr int kMaxDepth = 4096;

enum class Axis : std::uint8_t { X, Y };

// Where a point of `rect` is along one axis: the points come in rows of three, top to bottom, each
// left to right.
float pointCoordinate(const UiRect& rect, FramePoint point, Axis axis) {
    const int index = std::to_underlying(point);
    const int step = axis == Axis::X ? index % 3 : 2 - index / 3; // 0 low edge, 1 middle, 2 high edge
    const float low = axis == Axis::X ? rect.left : rect.bottom;
    const float high = axis == Axis::X ? rect.right : rect.top;
    return std::array{low, (low + high) * 0.5f, high}[static_cast<std::size_t>(step)];
}

// One LayoutPass's walk; its state is on the objects (Layout::resolvedPass and so on).
class Resolver {
public:
    Resolver(const Screen& screen, std::uint64_t pass) : m_screen(screen), m_pass(pass) {}

    // The rectangle in screen units (scale 1), resolved once per pass.
    // NOLINTNEXTLINE(misc-no-recursion) anchor chains; bounded by kMaxDepth and the active pass
    std::optional<UiRect> screenRect(const ScriptObject& object, int depth) {
        const Layout& layout = object.layout;
        if (layout.resolvedPass == m_pass) {
            return layout.resolved;
        }
        if (depth > kMaxDepth || layout.activePass == m_pass) {
            return std::nullopt; // an anchor loop
        }
        layout.activePass = m_pass;
        layout.resolved = compute(object, depth);
        layout.activePass = 0;
        layout.resolvedPass = m_pass;
        return layout.resolved;
    }

private:
    // NOLINTNEXTLINE(misc-no-recursion) see screenRect
    std::optional<UiRect> compute(const ScriptObject& object, int depth) {
        const Layout& layout = object.layout;
        const float scale = effectiveScale(object);
        const float width = layout.sizedWidth() != 0.0f ? layout.sizedWidth() : modelExtent(object, m_screen, 0);
        const auto x = axis(object, Axis::X, scale, width * scale, depth);
        if (!x) {
            return std::nullopt;
        }
        const float height = layout.sizedHeight() != 0.0f ? layout.sizedHeight() : modelExtent(object, m_screen, 1);
        const auto y = axis(object, Axis::Y, scale, height * scale, depth);
        if (!y) {
            return std::nullopt;
        }
        return UiRect{.left = x->first, .bottom = y->first, .right = x->second, .top = y->second};
    }

    // The first set point of `slots` whose relative object is placed, along `axis`.
    // NOLINTNEXTLINE(misc-no-recursion) see screenRect
    std::optional<float> point(const ScriptObject& object, std::span<const FramePoint> slots, Axis axis, float scale,
                               int depth) {
        for (const FramePoint slot : slots) {
            const auto& anchor = object.point(slot);
            if (!anchor.has_value()) {
                continue;
            }
            const ScriptObject* relative = anchor->relativeTo != nullptr ? anchor->relativeTo : object.parent();
            const auto rect = relative != nullptr ? screenRect(*relative, depth + 1)
                                                  : std::optional<UiRect>{UiRect{
                                                        .right = m_screen.width,
                                                        .top = m_screen.height,
                                                    }};
            if (!rect.has_value()) {
                continue;
            }
            const float offset = axis == Axis::X ? anchor->x : anchor->y;
            return pointCoordinate(*rect, anchor->relativePoint, axis) + offset * scale;
        }
        return std::nullopt;
    }

    // Both edges along one axis (left/right or bottom/top) from the points and the size. orig: the
    // edge functions and their fallback 0x00488BE0: the far edge minus the size, else the centre
    // minus half the size, else (no size) the centre mirrored from the far edge.
    // NOLINTNEXTLINE(misc-no-recursion) see screenRect
    std::optional<std::pair<float, float>> axis(const ScriptObject& object, Axis axis, float scale, float size,
                                                int depth) {
        const bool x = axis == Axis::X;
        const auto low = point(object, x ? kLeftPoints : kBottomPoints, axis, scale, depth);
        const auto high = point(object, x ? kRightPoints : kTopPoints, axis, scale, depth);
        const auto centre = point(object, x ? kCenterXPoints : kCenterYPoints, axis, scale, depth);
        // `sign` is +1 for the low edge (left, bottom), -1 for the high one.
        const auto edge = [&](const std::optional<float>& fromPoint, const std::optional<float>& opposite,
                              float sign) -> std::optional<float> {
            if (fromPoint.has_value()) {
                return fromPoint;
            }
            if (opposite.has_value() && size != 0.0f) {
                return *opposite - sign * size;
            }
            if (centre.has_value()) {
                if (size != 0.0f) {
                    return *centre - sign * size * 0.5f;
                }
                if (opposite.has_value()) {
                    return 2.0f * *centre - *opposite;
                }
            }
            return std::nullopt;
        };
        const auto lowEdge = edge(low, high, 1.0f);
        const auto highEdge = edge(high, low, -1.0f);
        if (!lowEdge.has_value() || !highEdge.has_value()) {
            return std::nullopt;
        }
        return std::pair{*lowEdge, *highEdge};
    }

    Screen m_screen;
    std::uint64_t m_pass;
};

// A new pass number for each LayoutPass, so what an earlier pass left on the objects is stale.
std::uint64_t nextPass() {
    static std::uint64_t pass = 0;
    return ++pass;
}

} // namespace

// The login background's 219.04 yards answer 317399 at 16:10 (GetWidth).
float modelExtent(const ScriptObject& object, const Screen& screen, std::size_t axis) {
    const auto* frame = dynamic_cast<const Frame*>(&object);
    if (frame == nullptr || frame->model.file.empty() || screen.height <= 0.0f) {
        return 0.0f;
    }
    const float aspect = screen.width / screen.height;
    constexpr float kNormalisedHeight = 768.0f;
    return (frame->model.box.at(axis + 3) - frame->model.box.at(axis)) * kNormalisedHeight *
           std::sqrt(1.0f + (aspect * aspect));
}

std::optional<FramePoint> parseFramePoint(std::string_view name) {
    for (std::size_t i = 0; i < kPointNames.size(); ++i) {
        if (core::iequals(name, kPointNames[i])) {
            return static_cast<FramePoint>(i);
        }
    }
    return std::nullopt;
}

std::string_view framePointName(FramePoint point) { return kPointNames[std::to_underlying(point)]; }

float effectiveScale(const ScriptObject& object) {
    float scale = object.isFrame() ? object.layout.scale : 1.0f;
    for (const Frame* frame = object.parent(); frame != nullptr; frame = frame->parent()) {
        scale *= frame->layout.scale;
    }
    return scale;
}

float effectiveAlpha(const ScriptObject& object) {
    // orig: 0x0049F900/0x004911B0: each level keeps a byte; the product is (parent * own) / 255 truncated.
    const auto alphaByte = [](float alpha) {
        return static_cast<std::uint8_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
    };
    std::array<const ScriptObject*, 64> chain = {};
    std::size_t count = 0;
    bool tooDeep = false;
    for (const ScriptObject* o = &object; o != nullptr; o = o->parent()) {
        if (count < chain.size()) {
            chain[count++] = o;
        } else {
            tooDeep = true;
            break;
        }
    }
    if (tooDeep) {
        // Unexpected depth: fall back to a float product (no per-level byte truncation).
        float alpha = 1.0f;
        for (const ScriptObject* o = &object; o != nullptr; o = o->parent()) {
            alpha *= o->alpha();
        }
        return alpha;
    }
    std::uint8_t alpha = alphaByte(chain[count - 1]->alpha());
    for (std::size_t i = count - 1; i > 0; --i) {
        alpha = static_cast<std::uint8_t>(
            (static_cast<int>(alpha) * static_cast<int>(alphaByte(chain[i - 1]->alpha()))) / 255);
    }
    return static_cast<float>(alpha) / 255.0f;
}

void placeUnanchored(ScriptObject& region, std::string_view justifyH) {
    if (region.pointCount() != 0) {
        return;
    }
    if (region.type() != "FontString") {
        region.setPoint(TopLeft, Anchor{});
        region.setPoint(BottomRight, Anchor{.relativePoint = BottomRight});
        return;
    }
    FramePoint point = Center;
    if (core::iequals(justifyH, "LEFT")) {
        point = Left;
    } else if (core::iequals(justifyH, "RIGHT")) {
        point = Right;
    }
    region.setPoint(point, Anchor{.relativePoint = point});
}

bool dependsOn(const ScriptObject& object, const ScriptObject& on) {
    // NOLINTNEXTLINE(misc-no-recursion) bounded by kMaxDepth
    const auto walk = [&](const auto& self, const ScriptObject& o, int depth) -> bool {
        if (depth > kMaxDepth) {
            return false;
        }
        for (const auto& anchor : o.points()) {
            if (!anchor.has_value()) {
                continue;
            }
            const ScriptObject* relative = anchor->relativeTo != nullptr ? anchor->relativeTo : o.parent();
            if (relative == &on || (relative != nullptr && self(self, *relative, depth + 1))) {
                return true;
            }
        }
        return false;
    };
    return walk(walk, object, 0);
}

LayoutPass::LayoutPass(const Screen& screen) : m_screen(screen), m_pass(nextPass()) {}

std::optional<UiRect> LayoutPass::screenRect(const ScriptObject& object) const {
    return Resolver(m_screen, m_pass).screenRect(object, 0);
}

std::optional<UiRect> LayoutPass::rect(const ScriptObject& object) const {
    const auto rect = screenRect(object);
    if (!rect.has_value()) {
        return std::nullopt;
    }
    const float scale = effectiveScale(object);
    return UiRect{
        .left = rect->left / scale,
        .bottom = rect->bottom / scale,
        .right = rect->right / scale,
        .top = rect->top / scale,
    };
}

std::optional<UiRect> layoutRect(const ScriptObject& object, const Screen& screen) {
    return LayoutPass(screen).rect(object);
}

std::optional<UiRect> intersect(const UiRect& a, const UiRect& b) {
    const UiRect result{
        .left = std::max(a.left, b.left),
        .bottom = std::max(a.bottom, b.bottom),
        .right = std::min(a.right, b.right),
        .top = std::min(a.top, b.top),
    };
    if (result.right <= result.left || result.top <= result.bottom) {
        return std::nullopt;
    }
    return result;
}

bool updateScrollChildRect(Frame& frame, const Screen& screen) {
    auto& scroll = frame.scrollFrame;
    const float oldX = scroll.horizontalRange;
    const float oldY = scroll.verticalRange;
    scroll.rangeDirty = false;
    if (frame.scrollChild == nullptr) {
        return false; // 0x0096B4C0 returns without touching the ranges when it has no child
    }
    const LayoutPass layout(screen);
    const auto frameRect = layout.screenRect(frame);
    const auto childRect = layout.screenRect(*frame.scrollChild);
    if (!frameRect.has_value() || !childRect.has_value()) {
        return false;
    }
    const float scale = effectiveScale(frame); // CSimpleScrollFrame +0x7C
    if (scale <= 0.0f) {
        return false;
    }
    // CLayoutFrame::GetRect answers {bottom, left, top, right} (0x00489230); the client subtracts
    // the frame's width/height (from its own GetRect, 0x0096B5A0) and divides by the frame's scale.
    scroll.horizontalRange =
        std::max(0.0f, (childRect->right - childRect->left) - (frameRect->right - frameRect->left)) / scale;
    scroll.verticalRange =
        std::max(0.0f, (childRect->top - childRect->bottom) - (frameRect->top - frameRect->bottom)) / scale;
    return scroll.horizontalRange != oldX || scroll.verticalRange != oldY;
}

void positionScrollChild(Frame& frame) {
    if (frame.scrollChild == nullptr) {
        return;
    }
    // The child's TOPLEFT is set on the scroll frame's TOPLEFT at (-h, +v). Both 0x0096B3A0 (initial
    // placement) and 0x0096B1C0 (later offsets) call ClearAllPoints first (0x0048A510) and pass the
    // scroll frame as the relative explicitly, so a scroll child never keeps other anchors.
    frame.scrollChild->clearPoints();
    frame.scrollChild->setPoint(
        TopLeft,
        Anchor{.relativeTo = &frame, .x = -frame.scrollFrame.horizontalOffset, .y = frame.scrollFrame.verticalOffset});
}

} // namespace ow::ui
