/// @file xml.cpp
/// Expat-backed XML tree.

#include "ow/ui/xml.hpp"

#include "ow/core/strings.hpp"

#include <expat.h>

#include <algorithm>
#include <climits>

namespace ow::ui {

namespace {

// Expat 2.9 deprecated the XML_Size line query in favour of a 64-bit one.
std::uint32_t currentLine(XML_Parser parser) {
#if XML_MAJOR_VERSION > 2 || (XML_MAJOR_VERSION == 2 && XML_MINOR_VERSION >= 9)
    return static_cast<std::uint32_t>(XML_GetCurrentLineNumber64(parser));
#else
    return static_cast<std::uint32_t>(XML_GetCurrentLineNumber(parser));
#endif
}

struct ExpatParser {
    XML_Parser parser;
    explicit ExpatParser() : parser(XML_ParserCreate(nullptr)) {}
    ~ExpatParser() {
        if (parser != nullptr) {
            XML_ParserFree(parser);
        }
    }
    ExpatParser(const ExpatParser&) = delete;
    ExpatParser& operator=(const ExpatParser&) = delete;
    ExpatParser(ExpatParser&&) = delete;
    ExpatParser& operator=(ExpatParser&&) = delete;
};

// The document is built top-down: `open` holds the path from the root to the element being read.
struct Builder {
    XML_Parser parser = nullptr;
    XmlNode root;
    bool haveRoot = false;
    std::vector<XmlNode*> open;
};

// NOLINTNEXTLINE(misc-const-correctness) expat's XML_StartElementHandler fixes the pointee type
void XMLCALL onStart(void* user, const XML_Char* name, const XML_Char** attrs) {
    auto& b = *static_cast<Builder*>(user);
    XmlNode node;
    node.name = name;
    node.line = currentLine(b.parser);
    // expat hands us a nullptr-terminated name/value array; the walk is the documented access pattern.
    // NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic) the expat array walk
    for (const XML_Char* const* a = attrs; *a != nullptr; a += 2) {
        node.attributes.emplace_back(a[0], a[1]);
    }
    // NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    if (b.open.empty()) {
        b.root = std::move(node);
        b.haveRoot = true;
        b.open.push_back(&b.root);
        return;
    }
    // Children are appended to the open parent; `open` points into the vector, so only the
    // innermost element (the one being appended to) may be referenced after a push_back.
    node.textOffset = static_cast<std::uint32_t>(b.open.back()->text.size());
    auto& siblings = b.open.back()->children;
    siblings.push_back(std::move(node));
    b.open.push_back(&siblings.back());
}

void XMLCALL onEnd(void* user, const XML_Char* /*name*/) { static_cast<Builder*>(user)->open.pop_back(); }

void XMLCALL onText(void* user, const XML_Char* text, int len) {
    auto& b = *static_cast<Builder*>(user);
    if (!b.open.empty()) {
        b.open.back()->text.append(text, static_cast<std::size_t>(len));
    }
}

} // namespace

const std::string* XmlNode::attribute(std::string_view key) const {
    const auto it = std::ranges::find_if(attributes, [&](const auto& kv) { return core::iequals(kv.first, key); });
    return it == attributes.end() ? nullptr : &it->second;
}

const XmlNode* XmlNode::child(std::string_view childName) const {
    const auto it = std::ranges::find_if(children, [&](const XmlNode& c) { return c.is(childName); });
    return it == children.end() ? nullptr : &*it;
}

bool XmlNode::is(std::string_view elementName) const { return core::iequals(name, elementName); }

bool xmlTrue(const std::string* value) {
    if (value == nullptr || value->empty()) {
        return false;
    }
    switch (value->front()) {
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
    case '7':
    case '8':
    case '9':
    case 'T':
    case 't':
    case 'Y':
    case 'y': return true;
    case '0':
    case 'F':
    case 'f':
    case 'N':
    case 'n': return false;
    default: return core::iequals(*value, "on") || core::iequals(*value, "enabled");
    }
}

std::expected<XmlNode, XmlError> parseXml(std::string_view text) {
    ExpatParser const expat;
    if (expat.parser == nullptr) {
        return std::unexpected(XmlError{.line = 0, .message = "out of memory"});
    }
    if (text.size() > static_cast<std::size_t>(INT_MAX)) {
        return std::unexpected(XmlError{.line = 0, .message = "file too large"});
    }
    Builder builder;
    builder.parser = expat.parser;
    XML_SetUserData(expat.parser, &builder);
    XML_SetElementHandler(expat.parser, onStart, onEnd);
    XML_SetCharacterDataHandler(expat.parser, onText);
    if (XML_Parse(expat.parser, text.data(), static_cast<int>(text.size()), XML_TRUE) == XML_STATUS_ERROR) {
        return std::unexpected(
            XmlError{.line = currentLine(expat.parser), .message = XML_ErrorString(XML_GetErrorCode(expat.parser))});
    }
    if (!builder.haveRoot) {
        return std::unexpected(XmlError{.line = 0, .message = "no root element"});
    }
    return std::move(builder.root);
}

} // namespace ow::ui
