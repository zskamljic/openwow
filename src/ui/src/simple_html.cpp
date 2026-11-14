// SimpleHTML's text (orig: CSimpleHTML, docs/re/ui.md "SimpleHTML"): a small HTML document - <HTML><BODY> with
// P, H1, H2, H3, BR and IMG, <BR/> and <A href> inside a block - or plain text, laid out as one FontString per
// block down the frame.

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/ui/frame_script.hpp"
#include "ow/ui/widget.hpp"
#include "ow/ui/xml.hpp"

#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace ow::ui {
namespace {

// The styles, as the client numbers them (its fonts at +0x2D0).
enum class Style : std::uint8_t { Paragraph, Header1, Header2, Header3 };

// align= (orig: 0x00815080): LEFT, CENTER or RIGHT in any case; anything else keeps `fallback`.
std::string_view alignOf(const XmlNode& node, std::string_view fallback) {
    const std::string* align = node.attribute("align");
    if (align == nullptr) {
        return fallback;
    }
    for (const std::string_view name : {"LEFT", "CENTER", "RIGHT"}) {
        if (core::iequals(*align, name)) {
            return name;
        }
    }
    return fallback;
}

// The hyperlink format with its two %s filled: the link, then its text (orig: the VsnprintfBuf in 0x0096D170).
std::string formatLink(std::string_view format, std::string_view href, std::string_view text) {
    std::string out;
    int filled = 0;
    for (std::size_t i = 0; i < format.size(); ++i) {
        if (format[i] == '%' && i + 1 < format.size() && format[i + 1] == 's' && filled < 2) {
            out += filled++ == 0 ? href : text;
            ++i;
        } else if (format[i] == '%' && i + 1 < format.size() && format[i + 1] == '%') {
            out += '%';
            ++i;
        } else {
            out += format[i];
        }
    }
    return out;
}

// A block's text as the client builds it (0x0096D170): its own text with <BR/> spliced in as "|n" and <A href>
// as a formatted link where they stood, then every run of white space one space, none at the start, after a
// "|n" or at the end.
std::string blockText(const XmlNode& node, std::string_view linkFormat) {
    std::string text = node.text;
    std::size_t shift = 0; // what has been spliced in before the next child's offset
    for (const XmlNode& child : node.children) {
        const std::size_t at = std::min<std::size_t>(child.textOffset + shift, text.size());
        if (child.is("BR")) {
            text.insert(at, "|n");
            shift += 2;
        } else if (child.is("A")) {
            const std::string* href = child.attribute("href");
            if (href != nullptr && !href->empty() && !child.text.empty()) {
                const std::string link = formatLink(linkFormat, *href, child.text);
                text.insert(at, link);
                shift += link.size();
            }
        } else {
            log::debug("ui: SimpleHTML: unknown element type {}", child.name);
        }
    }
    std::string out;
    bool lineStart = true; // nothing written since the start or a "|n"
    bool space = false;    // the last character written is a collapsed space
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            if (!lineStart && !space) {
                out += ' ';
                space = true;
            }
        } else if (c == '|' && i + 1 < text.size() && text[i + 1] == 'n') {
            if (space) {
                out.pop_back();
            }
            out += "|n";
            ++i;
            lineStart = true;
            space = false;
        } else {
            out += c;
            lineStart = false;
            space = false;
        }
    }
    if (space) {
        out.pop_back();
    }
    return out;
}

// Lays the content out down the frame (orig: 0x0096CC90 for text, 0x0096C9E0 for images): each block hangs
// from the bottom left of the last text block, lowered by that block's font spacing, as wide as the frame.
class Builder {
public:
    Builder(const FrameScript& script, FrameRegistry& registry, Frame& frame)
        : m_script(&script), m_registry(&registry), m_frame(&frame) {}

    void text(std::string_view text, Style style, std::string_view justify) {
        auto& html = m_frame->html;
        Region& region = m_registry->createRegion("FontString", {}, *m_frame);
        auto index = static_cast<std::size_t>(style);
        if (html.fonts[index].file.empty()) {
            index = 0;
        }
        region.font = html.fonts[index];
        region.fontObject = html.fontObjects[index];
        region.font.justifyH = std::string(justify);
        hang(region, FramePoint::TopLeft);
        region.layout.width = m_frame->layout.width;
        region.text = std::string(text);
        m_script->updateTextSize(region);
        html.content.push_back(&region);
        m_last = &region;
        m_offset = -wholePixels(region.font.spacing);
    }

    // <IMG src= width= height= align=>: left or right aligned it floats (the text that follows does not move
    // down for it), otherwise the next block goes below it.
    void image(const XmlNode& node) {
        const std::string* align = node.attribute("align");
        const std::string_view justify = alignOf(node, "LEFT");
        const bool floats = align != nullptr && justify != "CENTER";
        Region& region = m_registry->createRegion("Texture", {}, *m_frame);
        const auto number = [&](std::string_view key) {
            const std::string* v = node.attribute(key);
            return v != nullptr ? std::strtof(v->c_str(), nullptr) : 0.0f;
        };
        region.layout.width = number("width");
        region.layout.height = number("height");
        FramePoint point = FramePoint::TopLeft;
        if (justify == "CENTER") {
            point = FramePoint::Top;
        } else if (justify == "RIGHT") {
            point = FramePoint::TopRight;
        }
        hang(region, point);
        if (const std::string* src = node.attribute("src")) {
            m_script->setTexture(region, *src);
        }
        if (!floats) {
            m_offset -= region.layout.sizedHeight();
        }
        m_frame->html.content.push_back(&region);
    }

private:
    // The font's spacing, rounded up to whole pixels of the screen (orig: 0x00493E00 -> 0x00493B90; measured at
    // 1200 pixels for 768 units: spacing 2 -> 4 px = 2.56, 4 -> 7 px = 4.48).
    [[nodiscard]] float wholePixels(float units) const {
        const auto& env = m_script->environment();
        const float perUnit = env.screenHeight > 0.0f ? static_cast<float>(env.pixelHeight) / env.screenHeight : 1.0f;
        constexpr float kSlack = 1e-4f; // a spacing that is already whole pixels stays
        return std::ceil((units * perUnit) - kSlack) / perUnit;
    }

    // `point` of the region to the frame's (first) or the last text block's matching bottom point.
    void hang(Region& region, FramePoint point) {
        FramePoint below = FramePoint::BottomLeft;
        if (point == FramePoint::Top) {
            below = FramePoint::Bottom;
        } else if (point == FramePoint::TopRight) {
            below = FramePoint::BottomRight;
        }
        region.layout.clearPoints();
        if (m_last == nullptr) {
            region.layout.point(point) = Anchor{.relativeTo = m_frame, .relativePoint = point, .x = 0.0f, .y = 0.0f};
        } else {
            region.layout.point(point) = Anchor{.relativeTo = m_last, .relativePoint = below, .x = 0.0f, .y = m_offset};
        }
    }

    const FrameScript* m_script; // never null; non-owning, like the rest
    FrameRegistry* m_registry;
    Frame* m_frame;
    Region* m_last = nullptr; // the last text block (orig: +0x2C8)
    float m_offset = 0.0f;    // below it (orig: +0x2CC)
};

} // namespace

void FrameScript::setHtml(Frame& frame, std::string_view text) const {
    for (Region* region : frame.html.content) {
        destroyRegion(*region);
    }
    frame.html.content.clear();
    Builder build(*this, m_registry, frame);
    const auto document = parseXml(text);
    const XmlNode* body = nullptr;
    if (document && document->is("HTML")) {
        for (const XmlNode& child : document->children) {
            if (child.is("BODY")) {
                body = &child;
                break;
            }
            log::debug("ui: {}: Unknown element type: {} (expected BODY)", frame.name(), child.name);
        }
    } else if (document) {
        log::debug("ui: {}: Unknown element type: {} (expected HTML)", frame.name(), document->name);
    }
    if (body == nullptr) {
        build.text(text, Style::Paragraph, "LEFT"); // not a document: the text as it is
        return;
    }
    const std::string& linkFormat = frame.html.hyperlinkFormat;
    for (const XmlNode& node : body->children) {
        if (node.is("P")) {
            build.text(blockText(node, linkFormat), Style::Paragraph, alignOf(node, "LEFT"));
        } else if (node.is("H1")) {
            build.text(blockText(node, linkFormat), Style::Header1, alignOf(node, "LEFT"));
        } else if (node.is("H2")) {
            build.text(blockText(node, linkFormat), Style::Header2, alignOf(node, "LEFT"));
        } else if (node.is("H3")) {
            build.text(blockText(node, linkFormat), Style::Header3, alignOf(node, "LEFT"));
        } else if (node.is("BR")) {
            build.text("\n", Style::Paragraph, "LEFT");
        } else if (node.is("IMG")) {
            build.image(node);
        } else {
            log::debug("ui: {}: Unknown element type: {}", frame.name(), node.name);
        }
    }
}

} // namespace ow::ui
