#pragma once
/// @file xml.hpp
/// A small read-only XML tree for UI files, built with Expat (the parser the client uses too).

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::ui {

/// One element. The client keeps the same three things per node (XMLNode: name +0x14, body
/// +0x18, attributes, children); element and attribute names compare case-insensitively there.
struct XmlNode {
    std::string name;
    std::vector<std::pair<std::string, std::string>> attributes;
    std::string text; ///< character data directly inside this element, concatenated
    std::vector<XmlNode> children;
    std::uint32_t line = 0;
    /// Where in its parent's `text` this element began (the client's XMLNode +0x30): SimpleHTML splices <BR/>
    /// and <A> back into the text there.
    std::uint32_t textOffset = 0;

    /// The attribute's value, or nullptr when absent (case-insensitive name).
    [[nodiscard]] const std::string* attribute(std::string_view key) const;
    /// The first child element with this name (case-insensitive), or nullptr.
    [[nodiscard]] const XmlNode* child(std::string_view childName) const;
    [[nodiscard]] bool is(std::string_view elementName) const;
};

struct XmlError {
    std::uint32_t line = 0;
    std::string message;
};

/// Parse a whole document; returns its root element.
[[nodiscard]] std::expected<XmlNode, XmlError> parseXml(std::string_view text);

/// Attribute booleans as the client reads them (orig: 0x00815400): a first letter 1-9, T or Y is true, 0, F
/// or N false; otherwise "on" and "enabled" are true (any case), anything else false. password="1" is true.
[[nodiscard]] bool xmlTrue(const std::string* value);

} // namespace ow::ui
