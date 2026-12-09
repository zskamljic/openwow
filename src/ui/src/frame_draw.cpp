/// @file frame_draw.cpp
#include "ow/ui/frame_draw.hpp"

#include "ow/ui/frame_script.hpp"
#include "ow/ui/widget.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

namespace ow::ui {

namespace {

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

// The scissor the client sets around a scroll child's frame render callback (0x0096B610): its
// scroll frame's rectangle clamped to the viewport. The decompiled helper reads GetRect of `this`
// (0x0048F890), intersects it with the viewport (0x00408070, 0x0047BFF0/0x0047C020), then calls
// the child's render callback; the child's own rectangle is not part of the scissor. Descendants
// inherit it, nested scroll frames intersect their clips. An empty overlap is returned as an empty
// rect so the caller drops the item rather than treating it as unclipped.
std::optional<UiRect> scrollClip(const Frame& frame, const LayoutPass& layout) {
    const UiRect viewport{.left = 0.0f, .bottom = 0.0f, .right = layout.screen().width, .top = layout.screen().height};
    std::optional<UiRect> result;
    for (const Frame* parent = frame.parent(); parent != nullptr; parent = parent->parent()) {
        const Frame* child = parent->scrollChild;
        if (child == nullptr) {
            continue;
        }
        bool inside = false;
        for (const Frame* at = &frame; at != nullptr; at = at->parent()) {
            if (at == child) {
                inside = true;
                break;
            }
        }
        if (!inside) {
            continue;
        }
        const auto outer = layout.screenRect(*parent);
        if (!outer.has_value()) {
            continue;
        }
        const auto both = intersect(*outer, viewport);
        if (!both.has_value()) {
            return UiRect{};
        }
        if (result.has_value()) {
            const auto cut = intersect(*result, *both);
            if (!cut.has_value()) {
                return UiRect{};
            }
            result = cut;
        } else {
            result = both;
        }
    }
    return result;
}

} // namespace

void DrawList::collect(FrameRegistry& registry, const Screen& screen, const Frame* highlighted, FrameScript* script) {
    m_items.clear();
    m_frames.clear();
    m_rangeChanged.clear();
    // The client works out a dirty scroll range in its frame render pass (0x0096B5A0), before any
    // region of the frame is drawn, and fires OnScrollRangeChanged there (0x0096AFD0). Its Lua getter
    // only reads the cached value, so the old answer survives until this pass. Hidden frames have no
    // layer update: FrameXML resizes the QuestLog child while the frame is hidden and even a script
    // asking one tick after Show() still sees the old range (T-0510).
    for (const auto& owned : registry.frames()) {
        if (owned->visible() && owned->scrollFrame.rangeDirty && updateScrollChildRect(*owned, screen)) {
            m_rangeChanged.emplace_back(owned.get(), owned->scrollFrame.horizontalRange,
                                        owned->scrollFrame.verticalRange);
        }
    }
    // The frames to draw, by strata, level and then the order they were made (the registry's).
    const auto all = registry.frames();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Frame& frame = *all[i];
        // A Cooldown draws its sweep without a region of its own, a Minimap its map, a Model its model.
        if (frame.visible() && (!frame.regions().empty() || frame.cooldown.set || frame.type() == "Minimap" ||
                                frame.model.unit != 0 || !frame.model.file.empty())) {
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
    // Handlers run after the list is built: a handler may create frames, which would invalidate the
    // registry span iterated above. The arguments are the new ranges (the client converts them through
    // DDC at 0x0096AFD0; our ranges are already in UI units).
    if (script != nullptr) {
        for (const auto& [frame, horizontal, vertical] : m_rangeChanged) {
            lua_pushnumber(script->state(), horizontal);
            lua_pushnumber(script->state(), vertical);
            script->run(*frame, "OnScrollRangeChanged", 2);
        }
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

namespace {

// The finishing star's six steps (orig: tables 0x00AD1434 alpha, 0x00A1D200.. turn in radians, copied reversed after
// a 0 at 0x00C24254, 0x00AD1418 texture coordinate scale), each 1000/6 ms (0x00A1D1F8, 0x00A1D1FC).
constexpr std::array<float, 7> kStarAlpha{0.0f, 0.5f, 1.0f, 0.75f, 0.5f, 0.25f, 0.0f};
constexpr std::array<float, 7> kStarTurn{
    0.0f, -0.13037610f, -0.25918141f, -0.39269909f, -0.51836282f, -0.65188050f, -0.78539819f,
};
constexpr std::array<float, 7> kStarScale{
    1.0f, 0.69930071f, 0.54054052f, 0.62893081f, 0.75187969f, 0.625f, 0.86956525f,
};
constexpr float kStarStepMs = 166.66667f;
constexpr std::uint32_t kStarMs = 1000;

// The quad's corners (+-0.5) turned by `radians` and scaled about the texture's centre, as the client's texture
// coordinates: top left, top right, bottom right, bottom left.
std::array<glm::vec2, 4> turnedQuad(float radians, float scale) {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    const auto at = [&](float x, float y) {
        return glm::vec2{(((c * x) - (s * y)) * scale) + 0.5f, (((s * x) + (c * y)) * scale) + 0.5f};
    };
    return {at(-0.5f, -0.5f), at(0.5f, -0.5f), at(0.5f, 0.5f), at(-0.5f, 0.5f)};
}

} // namespace

bool stepCooldown(Frame& frame, std::uint32_t nowMs) {
    auto& c = frame.cooldown;
    c.elapsedMs = nowMs - c.startMs;
    if (c.elapsedMs < c.durationMs) {
        return false;
    }
    if (c.finishing) {
        c.finishing = false;
        return true;
    }
    if (c.reverse) {
        c.elapsedMs = c.durationMs - 1;
        return false;
    }
    c.startMs = nowMs;
    c.durationMs = kStarMs;
    c.elapsedMs = 0;
    c.finishing = true;
    return false;
}

CooldownStar cooldownStar(std::uint32_t elapsedMs, float frameAlpha) {
    const auto ms = static_cast<float>(std::min(elapsedMs, kStarMs - 1));
    const auto step = std::min(static_cast<std::size_t>(ms * 0.006f), kStarAlpha.size() - 2);
    const float t = (ms - (static_cast<float>(step) * kStarStepMs)) * 0.006f;
    const auto lerp = [&](const std::array<float, 7>& v) { return v[step] + ((v[step + 1] - v[step]) * t); };
    return {.uv = turnedQuad(lerp(kStarTurn), lerp(kStarScale)), .alpha = lerp(kStarAlpha) * frameAlpha};
}

std::array<glm::vec2, 4> cooldownEdge(float elapsed, float scale) {
    constexpr float kTurn = -6.2831855f; // 0x00A1D218
    return turnedQuad(elapsed * kTurn, scale);
}

void DrawList::addRegions(const Frame& frame, const LayoutPass& layout, std::size_t layer, bool text, Region* bar,
                          float alpha, const std::optional<UiRect>& clip) {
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
            // A portrait replaces its texture: the host draws it through the same rectangle and layer.
            if (region->portrait.has_value()) {
                m_items.push_back({.portrait = region, .rect = *rect, .alpha = alpha * region->alpha(), .clip = clip});
            }
            m_items.push_back({.region = region, .rect = *rect, .alpha = alpha * region->alpha(), .clip = clip});
        }
    }
}

// A Cooldown's sweep, its finishing star and its edge, over its regions (it has none of its own in FrameXML), from
// what its step saw (orig: CGCooldown's OnFrameRender 0x005EBD20: the sweep and the star in the ARTWORK layer,
// the edge in OVERLAY; the client's colours 0x005EC790 leave only the star in its second, only the others before).
// A PlayerModel's unit goes after the BACKGROUND regions (the frames that show one, CharacterModelFrame and
// DressUpModel, have no regions of their own; their buttons are child frames, drawn after). A model loaded from a
// file goes after the ARTWORK regions (orig: CSimpleModel's layer draw 0x00960240 queues CSimpleModel_Render for layer
// 2, after CSimpleFrame's 0x00490840). The glue's ModelFFX backgrounds are drawn by the glue screen itself
// (app::GlueScreen).
void DrawList::addModel(const Frame& frame, const LayoutPass& layout, std::size_t layer, float alpha,
                        const std::optional<UiRect>& clip) {
    const auto& model = frame.model;
    const bool unit = model.unit != 0 && layer == std::to_underlying(DrawLayer::Background);
    const bool file = model.unit == 0 && !model.file.empty() && frame.type() != "ModelFFX" &&
                      layer == std::to_underlying(DrawLayer::Artwork);
    if (!unit && !file) {
        return;
    }
    if (const auto rect = layout.screenRect(frame)) {
        m_items.push_back({.region = nullptr, .model = &frame, .rect = *rect, .alpha = alpha, .clip = clip});
    }
}

void DrawList::addCooldown(const Frame& frame, const LayoutPass& layout, float alpha,
                           const std::optional<UiRect>& clip) {
    const auto& c = frame.cooldown;
    // On the screen as the frame's regions are, through its effective scale (T-0427).
    const auto rect = layout.screenRect(frame);
    if (!rect || !c.set) {
        return;
    }
    if (c.finishing) {
        const CooldownStar star = cooldownStar(c.elapsedMs, alpha);
        m_items.push_back({
            .rect = *rect,
            .alpha = star.alpha,
            .texture = "interface\\cooldown\\star4.blp",
            .uv = star.uv,
            .tint = {0x50 / 255.0f, 0xA0 / 255.0f, 1.0f},
            .additive = true,
            .clip = clip,
        });
        return;
    }
    if (c.durationMs == 0) {
        return; // not stepped yet: the client's 0 / 0
    }
    const float elapsed = static_cast<float>(c.elapsedMs) / static_cast<float>(c.durationMs);
    const CooldownSweep sweep = cooldownSweep(elapsed, c.reverse, alpha);
    m_items.push_back(
        {.rect = *rect, .alpha = sweep.alpha, .sweepFrom = sweep.from, .sweepTo = sweep.to, .clip = clip});
    if (c.drawEdge) {
        // Blend mode 0 (DISABLE) in the client; drawn blended as every DISABLE texture is (docs/re/ui.md).
        m_items.push_back({
            .rect = *rect,
            .alpha = alpha,
            .texture = "interface\\cooldown\\edge.blp",
            .uv = cooldownEdge(elapsed, effectiveScale(frame)),
            .clip = clip,
        });
    }
}

void DrawList::addFrame(Frame& frame, const LayoutPass& layout, const Frame* highlighted) {
    const float alpha = effectiveAlpha(frame);
    if (alpha <= 0.0f) {
        return;
    }
    const auto clip = scrollClip(frame, layout);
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
            addRegions(frame, layout, layer, text, bar, alpha, clip);
        }
        // The minimap's map goes after its BACKGROUND regions (orig: CGMinimapFrame's OnFrameRender 0x005832C0 queues
        // the draw 0x00581E80 for layer 0 only, after CSimpleFrame's for the layer).
        if (layer == std::to_underlying(DrawLayer::Background) && frame.type() == "Minimap") {
            if (const auto rect = layout.screenRect(frame)) {
                m_items.push_back({.region = nullptr, .minimap = &frame, .rect = *rect, .alpha = alpha, .clip = clip});
            }
        }
        addModel(frame, layout, layer, alpha, clip);
    }
    if (frame.cooldown.set) {
        addCooldown(frame, layout, alpha, clip);
    }
}

} // namespace ow::ui
