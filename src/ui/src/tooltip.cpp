/// @file tooltip.cpp
/// GameTooltip's lines, size and place (T-0333; orig: CGTooltip, docs/re/tooltip.md): the TextLeftN/TextRightN
/// FontStrings, AddLine (0x0061FEC0), ClearLines (0x0061C620), the layout its Show runs (0x0061CFF0 ->
/// 0x0061CAF0) and the owner anchors (0x0061B040). The content setters (SetUnit, SetSpell, ...) are in
/// tooltip_content.cpp.

#include "ow/core/strings.hpp"
#include "ow/ui/frame_script.hpp"
#include "ow/ui/layout.hpp"
#include "ow/ui/widget.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <string_view>

namespace ow::ui {

namespace {

// The layout's sizes in UI units (orig: the constants it scales, 0x00A246CC.. below; measured against the
// original's GetWidth/GetHeight, T-0333).
constexpr float kDoubleLineGap = 38.4f;  // 0x00A246CC: between a line's left and right text
constexpr float kBorder = 10.24f;        // 0x00A246D0: each side, top and bottom
constexpr float kLineSpacing = 2.0f;     // 0x00A246D8: between lines
constexpr float kWrapWidth = 230.4f;     // 0x00A246DC: a wrapping line's widest
constexpr float kNewLineOffset = -2.0f;  // 0x009E8D00: a made line under the one before
constexpr float kNewRightOffset = 40.0f; // 0x00A0FF3C: a made right text from its left's LEFT

// The anchor names in SetOwner's order (orig: 0x0061EB40), their index the client's +0x2A0.
constexpr std::array<std::string_view, 12> kAnchors{
    "ANCHOR_LEFT", "ANCHOR_RIGHT",    "ANCHOR_BOTTOMLEFT", "ANCHOR_BOTTOM", "ANCHOR_BOTTOMRIGHT", "ANCHOR_TOPLEFT",
    "ANCHOR_TOP",  "ANCHOR_TOPRIGHT", "ANCHOR_CURSOR",     "ANCHOR_NONE",   "ANCHOR_PRESERVE",    "ANCHOR_CURSOR_RIGHT",
};

std::size_t anchorIndex(std::string_view name) {
    for (std::size_t i = 0; i < kAnchors.size(); ++i) {
        if (core::iequals(kAnchors[i], name)) {
            return i;
        }
    }
    return 0; // ANCHOR_LEFT
}

Region* findRegion(const Frame& frame, std::string_view name) {
    for (Region* region : frame.regions()) {
        if (region->type() == "FontString" && core::iequals(region->name(), name)) {
            return region;
        }
    }
    return nullptr;
}

std::string tooltipName(const Frame& frame) { return frame.name().empty() ? "<unnamed>" : frame.name(); }

std::string_view tooltipAnchorName(std::size_t index) {
    return index < kAnchors.size() ? kAnchors[index] : std::string_view{};
}

// The widest of the lines that do not wrap: left, the gap when both sides have text, right; at least `width`.
float unwrappedWidth(const Frame::Tooltip& tip, float width, const auto& measure) {
    for (std::size_t i = 0; i < tip.numLines; ++i) {
        const auto& line = tip.lines[i];
        if (line.wrap) {
            continue;
        }
        float w = line.left->shown() && line.right->shown() ? kDoubleLineGap : 0.0f;
        w += line.left->shown() ? measure(*line.left, 0.0f) : 0.0f;
        w += line.right->shown() ? measure(*line.right, 0.0f) : 0.0f;
        width = std::max(width, w);
    }
    return width;
}

// The right texts at `width` from their left's LEFT.
void placeRightTexts(const Frame::Tooltip& tip, float width) {
    for (std::size_t i = 0; i < tip.numLines; ++i) {
        const auto& line = tip.lines[i];
        if (line.right->shown()) {
            line.right->clearPoints();
            line.right->setPoint(
                FramePoint::Right,
                Anchor{.relativeTo = line.left, .relativePoint = FramePoint::Left, .x = width, .y = 0.0f});
        }
    }
}

// The shown lines' heights, kLineSpacing apart.
float linesHeight(const Frame::Tooltip& tip) {
    float height = 0.0f;
    for (std::size_t i = 0; i < tip.numLines; ++i) {
        const auto& line = tip.lines[i];
        if (line.left->shown()) {
            height += (height != 0.0f ? kLineSpacing : 0.0f) + line.left->layout.textHeight;
        }
    }
    return height;
}

} // namespace

// orig: 0x0061FB30 after the XML: TextLeft1/TextRight1, TextLeft2/TextRight2, ... as long as both are there.
void FrameScript::bindTooltipLines(Frame& tooltip) {
    auto& tip = tooltip.tooltip;
    if (tip.linesBound) {
        return;
    }
    tip.linesBound = true;
    const std::string name = tooltipName(tooltip);
    for (std::size_t n = 1;; ++n) {
        Region* left = findRegion(tooltip, std::format("{}TextLeft{}", name, n));
        Region* right = findRegion(tooltip, std::format("{}TextRight{}", name, n));
        if (left == nullptr || right == nullptr) {
            break;
        }
        tip.lines.push_back({.left = left, .right = right, .wrap = false});
    }
}

// orig: 0x0061C620. Every line in use is emptied and hidden; OnTooltipCleared when there were any.
void FrameScript::clearTooltip(Frame& tooltip) {
    bindTooltipLines(tooltip);
    auto& tip = tooltip.tooltip;
    const std::size_t had = tip.numLines;
    for (std::size_t i = 0; i < had && i < tip.lines.size(); ++i) {
        auto& line = tip.lines[i];
        line.left->layout.width = 0.0f;
        line.left->text.clear();
        line.left->setShown(false);
        line.right->text.clear();
        line.right->setShown(false);
        line.wrap = false;
        updateTextSize(*line.left);
        updateTextSize(*line.right);
    }
    tip.numLines = 0;
    tip.minWidth = 0.0f; // orig: +0x3D8, unless +0x3DC (not followed)
    tip.unit = 0;
    tip.itemName.clear();
    tip.itemLink.clear();
    tip.spellId = 0;
    if (had != 0) {
        run(tooltip, "OnTooltipCleared");
    }
}

// orig: 0x0061FEC0. A line with no text on either side adds nothing. The client keeps one pair of FontStrings
// spare: when the last one is taken it makes the next, TextLeftN under the one before and TextRightN on its
// left's LEFT, in the previous line's font.
void FrameScript::addTooltipLine(Frame& tooltip, std::string_view left, std::string_view right, glm::vec4 leftColor,
                                 glm::vec4 rightColor, bool wrap) {
    bindTooltipLines(tooltip);
    auto& tip = tooltip.tooltip;
    if ((left.empty() && right.empty()) || tip.lines.empty()) {
        return;
    }
    if (tip.numLines + 1 == tip.lines.size()) {
        const auto& last = tip.lines.back();
        const std::string name = tooltipName(tooltip);
        Region& newLeft =
            m_registry.createRegion("FontString", std::format("{}TextLeft{}", name, tip.lines.size() + 1), tooltip);
        Region& newRight =
            m_registry.createRegion("FontString", std::format("{}TextRight{}", name, tip.lines.size() + 1), tooltip);
        for (Region* made : {&newLeft, &newRight}) {
            bind(*made);
            made->font = last.left->font;
            made->fontObject = last.left->fontObject;
            made->layer = last.left->layer;
            made->setShown(false);
        }
        newLeft.setPoint(
            FramePoint::TopLeft,
            Anchor{.relativeTo = last.left, .relativePoint = FramePoint::BottomLeft, .x = 0.0f, .y = kNewLineOffset});
        newRight.setPoint(
            FramePoint::Right,
            Anchor{.relativeTo = &newLeft, .relativePoint = FramePoint::Left, .x = kNewRightOffset, .y = 0.0f});
        tip.lines.push_back({.left = &newLeft, .right = &newRight, .wrap = false});
    }
    auto& line = tip.lines[tip.numLines];
    if (!left.empty()) {
        line.left->font.color = leftColor;
        line.left->text = left;
        line.left->setShown(true);
        updateTextSize(*line.left);
    }
    if (!right.empty()) {
        line.right->font.color = rightColor;
        line.right->text = right;
        line.right->setShown(true);
        updateTextSize(*line.right);
        wrap = false;
    }
    line.wrap = wrap;
    ++tip.numLines;
}

// orig: 0x0061CAF0. The width is the widest of the lines that do not wrap (left, the gap when both sides have
// text, right), at least SetMinimumWidth; a wrapping line takes its own text's width up to 230.4 (its widest
// wrapped line) and then the tooltip's. The right texts sit at that width from their left's LEFT. The height is
// the shown lines' heights, 2 apart; the frame is 10.24 bigger on each side, plus SetPadding on the right.
void FrameScript::layoutTooltip(Frame& tooltip) {
    auto& tip = tooltip.tooltip;
    if (tip.owner == nullptr) {
        return;
    }
    const auto measure = [this](const Region& region, float wrapWidth) {
        const auto size =
            textSize ? textSize(region.font, region.text, wrapWidth, effectiveScale(region)) : std::nullopt;
        return size ? size->first : 0.0f;
    };
    float width = unwrappedWidth(tip, tip.minWidth, measure);
    for (std::size_t i = 0; i < tip.numLines; ++i) {
        const auto& line = tip.lines[i];
        if (!line.wrap) {
            continue;
        }
        float w = std::min(measure(*line.left, 0.0f), kWrapWidth);
        if (w > width) {
            w = measure(*line.left, w); // its widest wrapped line
        }
        width = std::max(width, w);
        line.left->layout.width = width;
        updateTextSize(*line.left);
    }
    placeRightTexts(tip, width);
    tooltip.layout.width = kBorder + kBorder + tip.padding + width;
    tooltip.layout.height = kBorder + kBorder + linesHeight(tip);
    anchorTooltip(tooltip, false);
}

// orig: 0x0061CFF0. Shown only with an owner and a line: laid out first; else hidden.
void FrameScript::showTooltip(Frame& tooltip) {
    if (tooltip.tooltip.owner == nullptr || tooltip.tooltip.numLines == 0) {
        setShown(tooltip, false);
        return;
    }
    tooltip.setAlpha(1.0f);
    layoutTooltip(tooltip);
    setShown(tooltip, true);
}

// orig: 0x0061B040. The tooltip's point on the owner's for the anchor, with SetOwner's offsets: ANCHOR_LEFT puts its
// BOTTOMRIGHT on the owner's TOPLEFT, ... ANCHOR_NONE clears its points only when SetOwner sets it (`owning`),
// ANCHOR_PRESERVE keeps them; the cursor anchors follow the mouse each frame (not done yet: they keep their
// points).
void FrameScript::anchorTooltip(Frame& tooltip, bool owning) {
    const auto& tip = tooltip.tooltip;
    const std::size_t anchor = anchorIndex(tip.anchor);
    if (tip.owner == nullptr || anchor == 10) {
        return;
    }
    if (owning || anchor != 9) {
        tooltip.clearPoints();
    }
    struct Pair {
        FramePoint point, relative;
    };
    static constexpr std::array<Pair, 8> kPairs{
        {
            {.point = FramePoint::BottomRight, .relative = FramePoint::TopLeft},  // LEFT
            {.point = FramePoint::BottomLeft, .relative = FramePoint::TopRight},  // RIGHT
            {.point = FramePoint::TopRight, .relative = FramePoint::BottomLeft},  // BOTTOMLEFT
            {.point = FramePoint::Top, .relative = FramePoint::Bottom},           // BOTTOM
            {.point = FramePoint::TopLeft, .relative = FramePoint::BottomRight},  // BOTTOMRIGHT
            {.point = FramePoint::BottomLeft, .relative = FramePoint::TopLeft},   // TOPLEFT
            {.point = FramePoint::Bottom, .relative = FramePoint::Top},           // TOP
            {.point = FramePoint::BottomRight, .relative = FramePoint::TopRight}, // TOPRIGHT
        },
    };
    if (anchor < kPairs.size()) {
        tooltip.setPoint(kPairs[anchor].point, Anchor{
                                                   .relativeTo = tip.owner,
                                                   .relativePoint = kPairs[anchor].relative,
                                                   .x = tip.offsetX,
                                                   .y = tip.offsetY,
                                               });
    }
}

// orig: 0x0061EA00. Hidden and emptied; a new owner or anchor places it.
void FrameScript::setTooltipOwner(Frame& tooltip, Frame* owner, std::string_view anchor, float x, float y) {
    setShown(tooltip, false);
    clearTooltip(tooltip);
    tooltip.setAlpha(1.0f);
    auto& tip = tooltip.tooltip;
    const std::string_view newAnchor = owner != nullptr ? tooltipAnchorName(anchorIndex(anchor)) : "ANCHOR_NONE";
    if (tip.owner == owner && tip.anchor == newAnchor && tip.offsetX == x && tip.offsetY == y) {
        return;
    }
    tip.owner = owner;
    tip.anchor = newAnchor;
    tip.offsetX = x;
    tip.offsetY = y;
    anchorTooltip(tooltip, true);
}

} // namespace ow::ui
