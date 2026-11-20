/// @file widget.cpp

#include "ow/ui/widget.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <utility>

namespace ow::ui {

namespace {

constexpr std::array<std::string_view, 9> kStrataNames{
    "WORLD", "BACKGROUND", "LOW", "MEDIUM", "HIGH", "DIALOG", "FULLSCREEN", "FULLSCREEN_DIALOG", "TOOLTIP",
};
constexpr std::array<std::string_view, kDrawLayerCount> kLayerNames{
    "BACKGROUND", "BORDER", "ARTWORK", "OVERLAY", "HIGHLIGHT",
};
constexpr std::array<std::string_view, 5> kBlendNames{"DISABLE", "BLEND", "ALPHAKEY", "ADD", "MOD"};

template <typename E, std::size_t N>
std::optional<E> parseName(const std::array<std::string_view, N>& names, std::string_view name, std::size_t first = 0) {
    for (std::size_t i = first; i < N; ++i) {
        if (core::iequals(names[i], name)) {
            return static_cast<E>(i);
        }
    }
    return std::nullopt;
}

// A frame's place under a new parent (orig: SetParent 0x004911B0): its strata, and a level one above.
void inheritStacking(Frame& frame, const Frame* parent) {
    frame.setStrata(parent != nullptr ? parent->strata : FrameStrata::Medium);
    frame.setLevel(parent != nullptr ? parent->level + 1 : 0);
}

} // namespace

// WORLD is not in the client's table (FUN_00814E40), so it cannot be set by name.
std::optional<FrameStrata> parseFrameStrata(std::string_view name) {
    return parseName<FrameStrata>(kStrataNames, name, 1);
}
std::string_view frameStrataName(FrameStrata strata) { return kStrataNames.at(std::to_underlying(strata)); }
std::optional<DrawLayer> parseDrawLayer(std::string_view name) { return parseName<DrawLayer>(kLayerNames, name); }
std::string_view drawLayerName(DrawLayer layer) { return kLayerNames.at(std::to_underlying(layer)); }
std::optional<BlendMode> parseBlendMode(std::string_view name) { return parseName<BlendMode>(kBlendNames, name); }
glm::vec4 quantizeColor(glm::vec4 color) {
    for (int i = 0; i < 4; ++i) {
        // in double, as the client's x87 code: 0.9 is 229, not 230 (DropDownList1MenuBackdrop, T-0218)
        const double byte = std::round(std::clamp(static_cast<double>(color[i]), 0.0, 1.0) * 255.0);
        color[i] = static_cast<float>(byte / 255.0);
    }
    return color;
}

std::string_view blendModeName(BlendMode mode) { return kBlendNames.at(std::to_underlying(mode)); }

FrameRegistry::FrameRegistry(std::span<const std::string_view> extraTypes) {
    m_types.assign(std::begin(kBaseFrameTypes), std::end(kBaseFrameTypes));
    m_types.insert(m_types.end(), extraTypes.begin(), extraTypes.end());
}

std::string_view FrameRegistry::frameType(std::string_view type) const {
    const auto it = std::ranges::find_if(m_types, [&](std::string_view t) { return core::iequals(t, type); });
    return it == m_types.end() ? std::string_view{} : *it;
}

ScriptObject::~ScriptObject() {
    clearPoints();
    for (ScriptObject* dependent : m_dependents) {
        for (auto& slot : dependent->m_points) {
            if (slot && slot->relativeTo == this) {
                slot.reset();
            }
        }
    }
}

void ScriptObject::setPoint(FramePoint point, const Anchor& anchor) {
    clearPoint(point);
    m_points[std::to_underlying(point)] = anchor;
    if (anchor.relativeTo != nullptr) {
        anchor.relativeTo->m_dependents.push_back(this);
    }
}

void ScriptObject::clearPoint(FramePoint point) {
    auto& slot = m_points[std::to_underlying(point)];
    if (slot && slot->relativeTo != nullptr) {
        auto& list = slot->relativeTo->m_dependents;
        if (const auto it = std::ranges::find(list, this); it != list.end()) {
            *it = list.back();
            list.pop_back();
        }
    }
    slot.reset();
}

int ScriptObject::pointCount() const {
    return static_cast<int>(std::ranges::count_if(m_points, [](const auto& p) { return p.has_value(); }));
}

void ScriptObject::clearPoints() {
    for (std::size_t p = 0; p < kFramePointCount; ++p) {
        clearPoint(static_cast<FramePoint>(p));
    }
}

Frame& FrameRegistry::createFrame(std::string_view type, std::string name, Frame* parent) {
    auto& frame = *m_frames.emplace_back(std::make_unique<Frame>(std::string(type), std::move(name), parent));
    frame.m_order = m_frames.size() - 1;
    if (frame.type() == "Cooldown") {
        m_cooldowns.push_back(&frame);
    }
    if (parent != nullptr) {
        parent->addChild(frame);
    }
    inheritStacking(frame, parent);
    if (!frame.name().empty()) {
        m_named[frame.name()] = &frame;
    }
    return frame;
}

void FrameRegistry::setUpdating(Frame& frame, bool has) {
    const auto it = std::ranges::lower_bound(m_updating, frame.order(), {}, &Frame::order);
    const bool listed = it != m_updating.end() && *it == &frame;
    if (has && !listed) {
        m_updating.insert(it, &frame);
    } else if (!has && listed) {
        m_updating.erase(it);
    }
}

Region& FrameRegistry::createRegion(std::string_view type, std::string name, Frame& parent) {
    auto& region = *m_regions.emplace_back(std::make_unique<Region>(std::string(type), std::move(name), &parent));
    parent.addRegion(region);
    return region;
}

ScriptObject& FrameRegistry::createScriptObject(std::string_view type, std::string name, Frame& parent) {
    return *m_animations.emplace_back(std::make_unique<ScriptObject>(std::string(type), std::move(name), &parent));
}

void FrameRegistry::destroyRegion(Region& region) {
    // An anchor relative to the region would dangle: ~ScriptObject drops it, as if never set. Whether the client
    // keeps such a point (relative to its parent, or the screen) is not checked against it.
    region.parent()->removeRegion(region);
    std::erase_if(region.parent()->parts(), [&](const auto& part) { return part.second == &region; });
    // From the back: the regions destroyed most (backdrop pieces, SimpleHTML blocks) are the newest.
    const auto owned = std::ranges::find(std::views::reverse(m_regions), &region, &std::unique_ptr<Region>::get);
    if (owned.base() != m_regions.begin()) {
        m_regions.erase(std::prev(owned.base()));
    }
}

FontObject& FrameRegistry::createFont(std::string name) {
    auto& font = *m_fonts.emplace_back(std::make_unique<FontObject>(std::move(name)));
    if (!font.name().empty()) {
        m_namedFonts.insert_or_assign(font.name(), &font);
    }
    return font;
}

FontObject* FrameRegistry::findFont(std::string_view name) const {
    const auto it = m_namedFonts.find(std::string(name));
    return it != m_namedFonts.end() ? it->second : nullptr;
}

void Region::reparent(Frame& to) {
    if (parent() == &to) {
        return;
    }
    parent()->removeRegion(*this);
    setParent(&to);
    to.addRegion(*this);
}

bool Frame::reparent(Frame* parent) {
    for (const Frame* f = parent; f != nullptr; f = f->parent()) {
        if (f == this) {
            return false;
        }
    }
    if (this->parent() != nullptr) {
        this->parent()->removeChild(*this);
    }
    setParent(parent);
    if (parent != nullptr) {
        parent->addChild(*this);
    }
    inheritStacking(*this, parent);
    return true;
}

// NOLINTNEXTLINE(misc-no-recursion) down the frame tree, which has no cycles (reparent refuses them)
void Frame::setStrata(FrameStrata to) {
    if (to == strata) {
        return;
    }
    strata = to;
    for (Frame* child : m_children) {
        child->setStrata(to);
    }
}

// NOLINTNEXTLINE(misc-no-recursion) down the frame tree, which has no cycles (reparent refuses them)
void Frame::setLevel(int to, bool children) {
    to = std::max(to, 0);
    if (to == level) {
        return;
    }
    const int delta = std::min(to - level, 128);
    level += delta;
    if (!children) {
        return;
    }
    for (Frame* child : m_children) {
        if (child->strata == strata) {
            child->setLevel(child->level + delta);
        }
    }
}

bool Frame::visible() const noexcept {
    for (const Frame* f = this; f != nullptr; f = f->parent()) {
        if (!f->shown()) {
            return false;
        }
    }
    return true;
}

int Frame::script(std::string_view name) const {
    const auto it = std::ranges::find_if(m_scripts, [&](const auto& s) { return core::iequals(s.first, name); });
    return it == m_scripts.end() ? 0 : it->second;
}

void Frame::setScript(std::string_view name, int ref) {
    const auto it = std::ranges::find_if(m_scripts, [&](const auto& s) { return core::iequals(s.first, name); });
    if (it != m_scripts.end()) {
        it->second = ref;
    } else {
        m_scripts.emplace_back(std::string(name), ref);
    }
}

Region* Frame::part(std::string_view role) const {
    const auto it = std::ranges::find_if(m_parts, [&](const auto& p) { return core::iequals(p.first, role); });
    return it == m_parts.end() ? nullptr : it->second;
}

Frame* FrameRegistry::findFrame(std::string_view name) const {
    const auto it = m_named.find(name);
    return it == m_named.end() ? nullptr : it->second;
}

bool FrameRegistry::addTemplate(std::string_view name, const XmlNode& node) {
    return m_templates.try_emplace(std::string(name), Template{.node = &node, .inUse = false}).second;
}

Template* FrameRegistry::findTemplate(std::string_view name) {
    const auto it = m_templates.find(name);
    return it == m_templates.end() ? nullptr : &it->second;
}

const XmlNode& FrameRegistry::keep(XmlNode document) {
    return *m_documents.emplace_back(std::make_unique<XmlNode>(std::move(document)));
}

std::string resolveParentName(std::string_view name, const Frame* parent) {
    constexpr std::string_view kParent = "$parent";
    if (name.size() < kParent.size() || !core::iequals(name.substr(0, kParent.size()), kParent)) {
        return std::string(name);
    }
    std::string out;
    for (const Frame* p = parent; p != nullptr; p = p->parent()) {
        if (!p->name().empty()) {
            out = p->name();
            break;
        }
    }
    out += name.substr(kParent.size());
    return out;
}

} // namespace ow::ui
