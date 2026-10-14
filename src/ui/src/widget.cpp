/// @file widget.cpp

#include "ow/ui/widget.hpp"

#include <algorithm>

namespace ow::ui {

FrameRegistry::FrameRegistry(std::span<const std::string_view> extraTypes) {
    m_types.assign(std::begin(kBaseFrameTypes), std::end(kBaseFrameTypes));
    m_types.insert(m_types.end(), extraTypes.begin(), extraTypes.end());
}

std::string_view FrameRegistry::frameType(std::string_view type) const {
    const auto it = std::ranges::find_if(m_types, [&](std::string_view t) { return core::iequals(t, type); });
    return it == m_types.end() ? std::string_view{} : *it;
}

Frame& FrameRegistry::createFrame(std::string_view type, std::string name, Frame* parent) {
    auto& frame = *m_frames.emplace_back(std::make_unique<Frame>(std::string(type), std::move(name), parent));
    if (parent != nullptr) parent->addChild(frame);
    if (!frame.name().empty()) m_named[frame.name()] = &frame;
    return frame;
}

Frame* FrameRegistry::findFrame(std::string_view name) const {
    const auto it = m_named.find(name);
    return it == m_named.end() ? nullptr : it->second;
}

bool FrameRegistry::addTemplate(std::string_view name, const XmlNode& node) {
    return m_templates.try_emplace(std::string(name), Template{&node, false}).second;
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
    if (name.size() < kParent.size() || !core::iequals(name.substr(0, kParent.size()), kParent))
        return std::string(name);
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
