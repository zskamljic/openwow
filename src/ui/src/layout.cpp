#include "ow/ui/layout.hpp"

#include "ow/core/strings.hpp"
#include "ow/ui/widget.hpp"

#include <algorithm>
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
        const auto x = axis(object, Axis::X, scale, layout.sizedWidth() * scale, depth);
        if (!x) {
            return std::nullopt;
        }
        const auto y = axis(object, Axis::Y, scale, layout.sizedHeight() * scale, depth);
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
            const auto& anchor = object.layout.point(slot);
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

std::optional<FramePoint> parseFramePoint(std::string_view name) {
    for (std::size_t i = 0; i < kPointNames.size(); ++i) {
        if (core::iequals(name, kPointNames[i])) {
            return static_cast<FramePoint>(i);
        }
    }
    return std::nullopt;
}

std::string_view framePointName(FramePoint point) { return kPointNames[std::to_underlying(point)]; }

int Layout::pointCount() const {
    return static_cast<int>(std::ranges::count_if(points, [](const auto& p) { return p.has_value(); }));
}

float effectiveScale(const ScriptObject& object) {
    float scale = object.isFrame() ? object.layout.scale : 1.0f;
    for (const Frame* frame = object.parent(); frame != nullptr; frame = frame->parent()) {
        scale *= frame->layout.scale;
    }
    return scale;
}

void placeUnanchored(ScriptObject& region, std::string_view justifyH) {
    if (region.layout.pointCount() != 0) {
        return;
    }
    if (region.type() != "FontString") {
        region.layout.point(TopLeft) = Anchor{};
        region.layout.point(BottomRight) = Anchor{.relativePoint = BottomRight};
        return;
    }
    FramePoint point = Center;
    if (core::iequals(justifyH, "LEFT")) {
        point = Left;
    } else if (core::iequals(justifyH, "RIGHT")) {
        point = Right;
    }
    region.layout.point(point) = Anchor{.relativePoint = point};
}

bool dependsOn(const ScriptObject& object, const ScriptObject& on) {
    // NOLINTNEXTLINE(misc-no-recursion) bounded by kMaxDepth
    const auto walk = [&](const auto& self, const ScriptObject& o, int depth) -> bool {
        if (depth > kMaxDepth) {
            return false;
        }
        for (const auto& anchor : o.layout.points) {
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

} // namespace ow::ui
