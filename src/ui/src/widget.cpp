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

constexpr std::array<std::string_view, 3> kAnimationLoopNames{"NONE", "REPEAT", "BOUNCE"};
std::optional<AnimationLoop> parseAnimationLoop(std::string_view name) {
    return parseName<AnimationLoop>(kAnimationLoopNames, name);
}
std::string_view animationLoopName(AnimationLoop loop) { return kAnimationLoopNames.at(std::to_underlying(loop)); }

std::optional<AnimationKind> parseAnimationKind(std::string_view type) {
    if (core::iequals(type, "Alpha")) {
        return AnimationKind::Alpha;
    }
    if (core::iequals(type, "Scale")) {
        return AnimationKind::Scale;
    }
    if (core::iequals(type, "Rotation")) {
        return AnimationKind::Rotation;
    }
    if (core::iequals(type, "Translation")) {
        return AnimationKind::Translation;
    }
    if (core::iequals(type, "Animation")) {
        return AnimationKind::None;
    }
    return std::nullopt;
}

Animation::Animation(std::string_view type, std::string name, Frame* parent)
    : ScriptObject(std::string(type), std::move(name), parent),
      kind(parseAnimationKind(type).value_or(AnimationKind::None)) {}

float Animation::parentStartValue() const {
    const ScriptObject* target = parent();
    if (target == nullptr) {
        return 0.0f;
    }
    return kind == AnimationKind::Scale ? target->layout.scale : target->alpha();
}

void Animation::begin() {
    playing = true;
    paused = false;
    elapsed = 0.0f;
    delayLeft = startDelay;
    finished = false;
    reversing = false;
    from = parentStartValue();
}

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

void ScriptObject::translate(float x, float y) {
    for (auto& slot : m_points) {
        if (slot) {
            slot->x += x;
            slot->y += y;
        }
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

namespace {

// The client grows its level-node array to the frame's level (orig: 0x00495DE0); ours grows this vector.
std::vector<Frame*>& levelList(FrameRegistry::UpdateLevels& levels, FrameStrata strata, int level) {
    auto& byLevel = levels.at(std::to_underlying(strata));
    const auto index = static_cast<std::size_t>(std::max(level, 0));
    if (byLevel.size() <= index) {
        byLevel.resize(index + 1);
    }
    return byLevel[index];
}

void insertBySerial(std::vector<Frame*>& list, Frame& frame) {
    if (std::ranges::find(list, &frame) != list.end()) {
        return;
    }
    const auto it = std::ranges::lower_bound(list, frame.linkSerial(), {}, &Frame::linkSerial);
    list.insert(it, &frame);
}

void eraseFrame(std::vector<Frame*>& list, const Frame& frame) {
    std::erase_if(list, [&](Frame* candidate) { return candidate == &frame; });
}

} // namespace

void Frame::setShownAndLink(bool shown) noexcept {
    ScriptObject::setShown(shown);
    if (m_registry != nullptr) {
        m_registry->updateFrameLink(*this);
    }
}

Frame& FrameRegistry::createFrame(std::string_view type, std::string name, Frame* parent) {
    auto& frame = *m_frames.emplace_back(std::make_unique<Frame>(std::string(type), std::move(name), parent));
    frame.m_order = m_frames.size() - 1;
    frame.m_registry = this;
    if (frame.type() == "Cooldown") {
        m_cooldowns.push_back(&frame);
    }
    if (frame.type() == "Model" || frame.type() == "ModelFFX" || frame.type() == "PlayerModel" ||
        frame.type() == "DressUpModel" || frame.type() == "TabardModel") {
        m_models.push_back(&frame);
    }
    if (parent != nullptr) {
        parent->addChild(frame);
    }
    inheritStacking(frame, parent);
    // A new frame is shown unless the XML loader's `hidden` says otherwise; give it its join serial now
    // (the client's CreateFrame registers and adds it at the level's tail: 0x004960D0).
    updateFrameLink(frame);
    if (!frame.name().empty()) {
        m_named[frame.name()] = &frame;
    }
    return frame;
}

void FrameRegistry::insertHandler(Frame& frame, bool includeActiveWalk) {
    insertBySerial(levelList(m_updateLevels, frame.strata, frame.level), frame);
    // A frame already linked when this level's walk began takes its original place in the snapshot when it
    // gains a handler mid-walk. One linked *during* the walk has a newer serial and waits for the next one
    // (the client's side list at level+0xC, spliced after the walk: 0x00494A10).
    if (!includeActiveWalk || !m_updateWalk.active || m_updateWalk.snapshot == nullptr) {
        return;
    }
    if (frame.strata != m_updateWalk.strata || frame.level != m_updateWalk.level ||
        frame.linkSerial() > m_updateWalk.startSerial || frame.linkSerial() <= m_updateWalk.currentSerial) {
        return;
    }
    auto& snapshot = *m_updateWalk.snapshot;
    if (std::ranges::find(snapshot, &frame) != snapshot.end()) {
        return; // its serial is already in this walk (the handler was cleared and set again)
    }
    // The frame joined its level earlier (it had no handler then), so its serial can sort before frames not
    // yet visited: insert the serial at the same position or the walker's parallel array shifts.
    const auto at = std::ranges::lower_bound(snapshot, frame.linkSerial(), {}, &Frame::linkSerial);
    const auto index = static_cast<std::size_t>(at - snapshot.begin());
    snapshot.insert(at, &frame);
    m_updateWalk.serials->insert(m_updateWalk.serials->begin() + static_cast<std::ptrdiff_t>(index),
                                 frame.linkSerial());
}

void FrameRegistry::removeHandler(const Frame& frame) {
    if (frame.m_linkSerial == 0) {
        return;
    }
    auto& byLevel = m_updateLevels.at(std::to_underlying(frame.m_linkedStrata));
    const auto index = static_cast<std::size_t>(frame.m_linkedLevel);
    if (index < byLevel.size()) {
        eraseFrame(byLevel[index], frame);
    }
}

void FrameRegistry::updateFrameLink(Frame& frame) {
    if (!frame.visible()) {
        if (frame.m_linkSerial != 0) {
            removeHandler(frame);
            frame.m_linkSerial = 0;
        }
        return;
    }
    if (frame.m_linkSerial != 0 && frame.m_linkedStrata == frame.strata && frame.m_linkedLevel == frame.level) {
        return;
    }
    if (frame.m_linkSerial != 0) {
        removeHandler(frame);
    }
    frame.m_linkSerial = ++m_linkSerial;
    frame.m_linkedStrata = frame.strata;
    frame.m_linkedLevel = frame.level;
    if (frame.m_onUpdateRef != 0) {
        insertHandler(frame, false);
    }
}

void FrameRegistry::prepareUpdateLists() {
    if (m_updateListsReady) {
        return;
    }
    for (const auto& owned : m_frames) {
        updateFrameLink(*owned);
    }
    m_updateListsReady = true;
}

void FrameRegistry::beginUpdateWalk(std::size_t strata, std::size_t level, std::vector<Frame*>& snapshot,
                                    std::vector<std::uint64_t>& serials) {
    m_updateWalk.snapshot = &snapshot;
    m_updateWalk.serials = &serials;
    m_updateWalk.strata = static_cast<FrameStrata>(strata);
    m_updateWalk.level = static_cast<int>(level);
    m_updateWalk.startSerial = m_linkSerial;
    m_updateWalk.currentSerial = 0;
    m_updateWalk.active = true;
    snapshot.clear();
    serials.clear();
    if (strata < m_updateLevels.size() && level < m_updateLevels[strata].size()) {
        snapshot = m_updateLevels[strata][level];
        serials.reserve(snapshot.size());
        for (const Frame* frame : snapshot) {
            serials.push_back(frame->linkSerial());
        }
    }
}

void FrameRegistry::setUpdateWalkPosition(std::uint64_t serial) noexcept { m_updateWalk.currentSerial = serial; }

void FrameRegistry::endUpdateWalk() noexcept {
    m_updateWalk.active = false;
    m_updateWalk.snapshot = nullptr;
    m_updateWalk.serials = nullptr;
}

void FrameRegistry::setUpdating(Frame& frame, int ref) {
    frame.m_onUpdateRef = ref;
    const auto it = std::ranges::lower_bound(m_updating, frame.order(), {}, &Frame::order);
    const bool listed = it != m_updating.end() && *it == &frame;
    if (ref != 0 && !listed) {
        m_updating.insert(it, &frame);
    } else if (ref == 0 && listed) {
        m_updating.erase(it);
    }
    if (frame.m_linkSerial == 0) {
        return;
    }
    if (ref == 0) {
        removeHandler(frame);
    } else {
        insertHandler(frame, true);
    }
}

Region& FrameRegistry::createRegion(std::string_view type, std::string name, Frame& parent) {
    auto& region = *m_regions.emplace_back(std::make_unique<Region>(std::string(type), std::move(name), &parent));
    parent.addRegion(region);
    return region;
}

ScriptObject& FrameRegistry::createScriptObject(std::string_view type, std::string name, Frame& parent) {
    if (core::iequals(type, "AnimationGroup")) {
        return *m_animations.emplace_back(
            std::make_unique<AnimationGroup>(std::string(type), std::move(name), &parent));
    }
    if (core::iequals(type, "Alpha") || core::iequals(type, "Scale") || core::iequals(type, "Rotation") ||
        core::iequals(type, "Translation") || core::iequals(type, "Animation")) {
        return *m_animations.emplace_back(std::make_unique<Animation>(std::string(type), std::move(name), &parent));
    }
    return *m_animations.emplace_back(std::make_unique<ScriptObject>(std::string(type), std::move(name), &parent));
}

void AnimationGroup::addAnimation(Animation& animation) {
    animation.group = this;
    const auto it = std::ranges::find_if(
        animations, [&](const Animation* other) { return other != nullptr && other->order > animation.order; });
    animations.insert(it, &animation);
}

void AnimationGroup::removeAnimation(Animation& animation) {
    std::erase(animations, &animation);
    if (animation.group == this) {
        animation.group = nullptr;
    }
}

// The group keeps its animations sorted by order (addAnimation), as the client keeps one bucket per order.
std::optional<int> firstAnimationOrder(const AnimationGroup& group, bool reverse) {
    if (reverse) {
        for (const Animation* animation : group.animations | std::views::reverse) {
            if (animation != nullptr) {
                return animation->order;
            }
        }
    } else {
        for (const Animation* animation : group.animations) {
            if (animation != nullptr) {
                return animation->order;
            }
        }
    }
    return std::nullopt;
}

std::optional<int> nextAnimationOrder(const AnimationGroup& group, int current, bool reverse) {
    if (reverse) {
        for (const Animation* animation : group.animations | std::views::reverse) {
            if (animation != nullptr && animation->order < current) {
                return animation->order;
            }
        }
    } else {
        for (const Animation* animation : group.animations) {
            if (animation != nullptr && animation->order > current) {
                return animation->order;
            }
        }
    }
    return std::nullopt;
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
    // The client unlinks from the old strata before the change and adds at the tail of the new one
    // (orig: 0x00491020 -> 0x00493F30 -> 0x004960D0, T-0401).
    if (m_registry != nullptr) {
        m_registry->updateFrameLink(*this);
    }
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
    // Same unlink/tail re-add as a strata change (orig: 0x004910A0, T-0401).
    if (m_registry != nullptr) {
        m_registry->updateFrameLink(*this);
    }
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

int ScriptObject::script(std::string_view name) const {
    const auto it = std::ranges::find_if(m_scripts, [&](const auto& s) { return core::iequals(s.first, name); });
    return it == m_scripts.end() ? 0 : it->second;
}

void ScriptObject::setScript(std::string_view name, int ref) {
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
