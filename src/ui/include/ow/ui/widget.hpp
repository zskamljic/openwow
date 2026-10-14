#pragma once
/// @file widget.hpp
/// The frame tree and the registries the XML loader fills: frame types, virtual templates, named
/// frames. Only structure for now - no layout, rendering or script handlers (T-0041 skeleton).

#include "ow/core/strings.hpp"
#include "ow/ui/xml.hpp"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ow::ui {

/// Frame types every UI can create (orig: 0x00813DF0, in this order).
inline constexpr std::string_view kBaseFrameTypes[] = {
    "Button",      "CheckButton",           "EditBox", "Frame",      "MessageFrame", "Model",
    "ScrollFrame", "ScrollingMessageFrame", "Slider",  "SimpleHTML", "StatusBar",    "ColorSelect",
    "MovieFrame"};
/// Added by the glue screens (orig: 0x004DB9F0).
inline constexpr std::string_view kGlueFrameTypes[] = {"ModelFFX"};
/// Added in the game (orig: 0x00521040).
inline constexpr std::string_view kGameFrameTypes[] = {"WorldFrame",  "GameTooltip",  "Cooldown",    "Minimap",
                                                       "PlayerModel", "DressUpModel", "TabardModel", "QuestPOIFrame"};

class Frame {
public:
    Frame(std::string type, std::string name, Frame* parent)
        : m_type(std::move(type)), m_name(std::move(name)), m_parent(parent) {}

    [[nodiscard]] const std::string& type() const noexcept { return m_type; }
    [[nodiscard]] const std::string& name() const noexcept { return m_name; }
    [[nodiscard]] Frame* parent() const noexcept { return m_parent; }
    [[nodiscard]] std::span<Frame* const> children() const noexcept { return m_children; }
    void addChild(Frame& child) { m_children.push_back(&child); }

private:
    std::string m_type; ///< canonical type name ("Button")
    std::string m_name; ///< resolved ("$parent" substituted); empty when unnamed
    Frame* m_parent;
    std::vector<Frame*> m_children;
};

/// A `virtual="true"` node, kept for `inherits`.
struct Template {
    const XmlNode* node = nullptr;
    bool inUse = false; ///< recursion guard while being applied (the client's entry+0x20)
};

class FrameRegistry {
public:
    explicit FrameRegistry(std::span<const std::string_view> extraTypes = {});

    /// The registered spelling of a frame type (case-insensitive), or empty if unknown.
    [[nodiscard]] std::string_view frameType(std::string_view type) const;

    Frame& createFrame(std::string_view type, std::string name, Frame* parent);
    [[nodiscard]] Frame* findFrame(std::string_view name) const;
    [[nodiscard]] std::span<const std::unique_ptr<Frame>> frames() const noexcept { return m_frames; }

    /// False when a template of that name exists already.
    bool addTemplate(std::string_view name, const XmlNode& node);
    [[nodiscard]] Template* findTemplate(std::string_view name);
    [[nodiscard]] std::size_t templateCount() const noexcept { return m_templates.size(); }

    /// Keeps a parsed document alive for as long as templates point into it.
    const XmlNode& keep(XmlNode document);

private:
    template <typename T>
    using NameMap = std::unordered_map<std::string, T, core::CaseInsensitiveHash, core::CaseInsensitiveEqual>;

    std::vector<std::string_view> m_types;
    std::vector<std::unique_ptr<Frame>> m_frames;
    NameMap<Frame*> m_named;
    NameMap<Template> m_templates;
    std::vector<std::unique_ptr<XmlNode>> m_documents;
};

/// `$parent` at the start of a name becomes the name of the nearest named ancestor (orig:
/// 0x0048B540): case-insensitive, prefix only, and an empty string when no ancestor has a name.
[[nodiscard]] std::string resolveParentName(std::string_view name, const Frame* parent);

} // namespace ow::ui
