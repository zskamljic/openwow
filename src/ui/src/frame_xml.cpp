/// @file frame_xml.cpp
/// The FrameXML/GlueXML loader. Structure and messages follow the original (docs/re/ui.md).

#include "ow/ui/frame_xml.hpp"

#include "ow/core/strings.hpp"
#include "ow/ui/toc.hpp"

#include <format>
#include <utility>

namespace ow::ui {

namespace {

bool isSeparator(char c) { return c == '\\' || c == '/'; }

// The names in an `inherits` list, split on spaces and commas (orig delimiters " ,", 0x009EB7EC).
template <typename Fn> void forEachInherited(const XmlNode& node, Fn&& fn) {
    const std::string* inherits = node.attribute("inherits");
    if (inherits == nullptr) return;
    std::string_view rest = *inherits;
    while (!rest.empty()) {
        const auto start = rest.find_first_not_of(" ,");
        if (start == std::string_view::npos) break;
        rest.remove_prefix(start);
        const auto end = rest.find_first_of(" ,");
        fn(rest.substr(0, end));
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end);
    }
}

// Applies a template with its recursion guard set, as the client's lookup (0x00812CE0) and release
// (0x00812D20) do. Returns false when the name is unknown or already being applied.
template <typename Fn> bool withTemplate(FrameRegistry& registry, std::string_view name, Fn&& fn) {
    Template* entry = registry.findTemplate(name);
    if (entry == nullptr || entry->inUse) return false;
    entry->inUse = true;
    fn(*entry->node);
    entry->inUse = false;
    return true;
}

const std::string* nonEmpty(const std::string* value) { return value != nullptr && !value->empty() ? value : nullptr; }

} // namespace

std::string collapseDotDot(std::string_view path) {
    std::string out(path);
    for (auto dots = out.find(".."); dots != std::string::npos; dots = out.find("..")) {
        if (dots == 0 || dots + 2 >= out.size() || !isSeparator(out[dots - 1]) || !isSeparator(out[dots + 2])) break;
        // Back from the separator before "..", over the directory it names.
        std::size_t keep = dots - 1;
        while (keep > 0 && !isSeparator(out[keep - 1])) --keep;
        out.erase(keep, dots + 3 - keep);
    }
    return out;
}

std::string siblingPath(std::string_view base, std::string_view file) {
    const auto slash = base.rfind('\\');
    if (slash == std::string_view::npos) return std::string(file);
    return std::string(base.substr(0, slash + 1)) + std::string(file);
}

FrameXmlLoader::FrameXmlLoader(FileReader reader, FrameRegistry& registry, ScriptVm& vm, int debugLevel)
    : m_reader(std::move(reader)), m_registry(registry), m_vm(vm), m_debugLevel(debugLevel) {}

bool FrameXmlLoader::loadToc(std::string_view tocPath, LoadLog& log) {
    const auto text = m_reader(tocPath);
    if (!text) {
        log.error(std::format("Couldn't open {}", tocPath));
        return false;
    }
    LoadLog tocLog;
    for (const auto& file : parseToc(*text).files) loadFile(siblingPath(tocPath, file), tocLog);
    log.append(std::move(tocLog), std::format("** Loading table of contents {}", tocPath), m_debugLevel);
    return true;
}

// orig: 0x00818F60, which collapses ".." like the XML path does.
bool FrameXmlLoader::runLua(std::string_view rawPath, LoadLog& log) {
    const std::string path = collapseDotDot(rawPath);
    const auto code = m_reader(path);
    if (!code) {
        log.error(std::format("Error loading {}", path));
        return false;
    }
    if (!m_vm.run(*code, std::format("@{}", path))) log.error(m_vm.errors().back());
    return true;
}

bool FrameXmlLoader::loadFile(std::string_view rawPath, LoadLog& log) {
    const std::string path = collapseDotDot(rawPath);
    if (core::iendsWith(path, ".lua")) return runLua(path, log);

    // orig: 0x00812530. Both failures go to the including unit's log, not to a block of their own.
    const auto text = m_reader(path);
    if (!text) {
        log.error(std::format("Couldn't open {}", path));
        return false;
    }
    auto root = parseXml(*text);
    if (!root) {
        log.error(std::format("Couldn't parse XML in {}", path));
        return false;
    }
    const XmlNode& document = m_registry.keep(std::move(*root));
    LoadLog fileLog;
    for (const auto& element : document.children) loadTopLevel(element, path, fileLog);
    log.append(std::move(fileLog), std::format("++ Loading file {}", path), m_debugLevel);
    return true;
}

void FrameXmlLoader::loadTopLevel(const XmlNode& element, std::string_view path, LoadLog& log) {
    if (element.is("Include")) {
        if (const auto* file = element.attribute("file"))
            loadFile(siblingPath(path, *file), log);
        else
            log.error("Element 'Include' without file attribute");
    } else if (element.is("Script")) {
        if (const auto* file = element.attribute("file")) runLua(siblingPath(path, *file), log);
        if (!element.text.empty()) m_vm.run(element.text, std::format("{}:<Scripts>", path));
    } else if (element.is("Font")) {
        // Fonts are T-0041 follow-up work; the client only checks the name here.
        if (nonEmpty(element.attribute("name")) == nullptr) log.warning("Unnamed font node at top level");
    } else if (xmlTrue(element.attribute("virtual"))) {
        addVirtual(element, log);
    } else {
        createFrame(element, nullptr, log);
    }
}

// orig: 0x00813BE0. The client lets a secure definition replace a tainted one; all of ours are
// secure, so a second definition of a name is always the error.
void FrameXmlLoader::addVirtual(const XmlNode& element, LoadLog& log) {
    const std::string* name = nonEmpty(element.attribute("name"));
    if (name == nullptr) {
        log.warning("Unnamed virtual node at top level");
        return;
    }
    if (!m_registry.addTemplate(*name, element)) {
        log.warning(std::format("Virtual object named {} already exists", *name));
        return;
    }
    if (m_debugLevel > 0) log.info(std::format("-- Added virtual frame {}", *name));
}

// The first `parent` attribute along the `inherits` chain, depth first (orig: 0x00812FA0).
std::string_view FrameXmlLoader::inheritedParent(const XmlNode& node) {
    std::string_view found;
    forEachInherited(node, [&](std::string_view name) {
        if (!found.empty()) return;
        withTemplate(m_registry, name, [&](const XmlNode& base) {
            if (const auto* parent = base.attribute("parent"))
                found = *parent;
            else
                found = inheritedParent(base);
        });
    });
    return found;
}

Frame* FrameXmlLoader::createFrame(const XmlNode& node, Frame* parent, LoadLog& log) {
    const std::string* rawName = nonEmpty(node.attribute("name"));
    if (m_debugLevel > 0) {
        log.info(rawName != nullptr ? std::format("-- Creating {} named {}", node.name, *rawName)
                                    : std::format("-- Creating unnamed {}", node.name));
    }
    const std::string_view type = m_registry.frameType(node.name);
    if (type.empty()) {
        log.warning(std::format("Unknown frame type: {}", node.name));
        return nullptr;
    }
    const std::string* parentAttr = node.attribute("parent");
    const std::string_view parentName = parentAttr != nullptr ? std::string_view{*parentAttr} : inheritedParent(node);
    if (!parentName.empty()) {
        parent = m_registry.findFrame(parentName);
        if (parent == nullptr) log.warning(std::format("Couldn't find frame parent: {}", parentName));
    }
    Frame& frame =
        m_registry.createFrame(type, rawName != nullptr ? resolveParentName(*rawName, parent) : std::string{}, parent);
    loadXml(frame, node, log);
    loadChildren(frame, node, log);
    return &frame;
}

// CSimpleFrame::LoadXML (orig: 0x004932C0): the templates first, in order, then the node itself.
// Of the node's own content only what creates frames is handled so far: a ScrollFrame's scroll
// child (orig: 0x0096B920), which is created here, before any <Frames> child.
void FrameXmlLoader::loadXml(Frame& frame, const XmlNode& node, LoadLog& log) {
    forEachInherited(node, [&](std::string_view name) {
        if (withTemplate(m_registry, name, [&](const XmlNode& base) { loadXml(frame, base, log); })) return;
        log.warning(m_registry.findTemplate(name) == nullptr ? std::format("Couldn't find inherited node: {}", name)
                                                             : std::format("Recursively inherited node: {}", name));
    });
    if (frame.type() != "ScrollFrame") return;
    if (const XmlNode* scrollChild = node.child("ScrollChild")) {
        if (scrollChild->children.empty()) {
            log.warning(std::format("Frame {}: Scroll frame created without scroll child",
                                    frame.name().empty() ? "<unnamed>" : frame.name()));
        } else {
            createFrame(scrollChild->children.front(), &frame, log);
        }
    }
}

// The child frames (orig: 0x0048F400, from the post-load step 0x00490410): every template's
// <Frames> first, silently skipping unknown or recursive ones, then the node's own.
void FrameXmlLoader::loadChildren(Frame& frame, const XmlNode& node, LoadLog& log) {
    forEachInherited(node, [&](std::string_view name) {
        withTemplate(m_registry, name, [&](const XmlNode& base) { loadChildren(frame, base, log); });
    });
    if (const XmlNode* frames = node.child("Frames")) {
        for (const auto& child : frames->children) createFrame(child, &frame, log);
    }
}

} // namespace ow::ui
