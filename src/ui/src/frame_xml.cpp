/// @file frame_xml.cpp
/// The FrameXML/GlueXML loader. Structure and messages follow the original (docs/re/ui.md).

#include "ow/ui/frame_xml.hpp"

#include "lua_helpers.hpp"

#include "ow/core/strings.hpp"
#include "ow/ui/toc.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ow::ui {

namespace {

bool isSeparator(char c) { return c == '\\' || c == '/'; }

// An `id="..."` attribute. The client's reader (CXML_FindTag then the id in FrameXMLLoad) reads it as
// a plain integer; from_chars reports what it could not read, so junk leaves the id at 0 the way the
// client's own parse does.
int parseId(std::string_view text) {
    int value = 0;
    const char* first = text.data();
    const auto parsed = std::from_chars(first, std::to_address(text.end()), value);
    return parsed.ec == std::errc{} ? value : 0;
}

// NOLINTBEGIN(misc-no-recursion) the loader walks the XML by nesting (frames, layers, templates' children),
// as the client's FrameXML loaders do; a template applies at most once at a time (withTemplate's inUse), and
// nesting depth is bounded only by the input file, as in the original.
// The names in an `inherits` list, split on spaces and commas (orig delimiters " ,", 0x009EB7EC).
template <typename Fn> void forEachInherited(const XmlNode& node, Fn fn) {
    const std::string* inherits = node.attribute("inherits");
    if (inherits == nullptr) {
        return;
    }
    std::string_view rest = *inherits;
    while (!rest.empty()) {
        const auto start = rest.find_first_not_of(" ,");
        if (start == std::string_view::npos) {
            break;
        }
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
    if (entry == nullptr || entry->inUse) {
        return false;
    }
    entry->inUse = true;
    std::forward<Fn>(fn)(*entry->node);
    entry->inUse = false;
    return true;
}

// CSimpleFont_LoadXML (0x00497070) sets the font object from `inherits`, including when the name is a
// virtual FontString whose own inherits names the font (T-0480). The recursion guard is the template's.
void inheritFontObject(FrameRegistry& registry, std::string_view name, std::string& out) {
    if (out.empty() && !name.empty()) {
        if (registry.findFont(name) != nullptr) {
            out = name;
        } else {
            withTemplate(registry, name, [&](const XmlNode& base) {
                forEachInherited(base, [&](std::string_view next) { inheritFontObject(registry, next, out); });
            });
        }
    }
}

const std::string* nonEmpty(const std::string* value) { return value != nullptr && !value->empty() ? value : nullptr; }

// The `$parent` prefix in an animation's name is the frame's, not the enclosing group's (TutorialFrame.xml's
// `$parentPulser` becomes TutorialFrameCallOutPulser).
std::string animationName(std::string_view raw, std::string_view parentName) {
    constexpr std::string_view kParent = "$parent";
    if (raw.size() < kParent.size() || !core::iequals(raw.substr(0, kParent.size()), kParent)) {
        return std::string(raw);
    }
    return std::string(parentName) + std::string(raw.substr(kParent.size()));
}

float animationNumber(const XmlNode& node, std::string_view key) {
    const std::string* text = node.attribute(key);
    return text != nullptr && !text->empty() ? std::strtof(text->c_str(), nullptr) : 0.0f;
}

// The client's CSimpleAnimScript/CScriptRegionScript XML fields (0x008152A0 and the animation loaders).
void applyAnimationXml(ScriptObject& object, ScriptObject& parent, const XmlNode& node) {
    if (auto* animation = dynamic_cast<Animation*>(&object)) {
        animation->duration = animationNumber(node, "duration");
        animation->startDelay = animationNumber(node, "startDelay");
        animation->change = animationNumber(node, "change");
        animation->order = static_cast<int>(animationNumber(node, "order"));
        animation->offsetX = animationNumber(node, "x");
        animation->offsetY = animationNumber(node, "y");
        if (auto* group = dynamic_cast<AnimationGroup*>(&parent)) {
            group->addAnimation(*animation);
        }
        return;
    }
    auto* group = dynamic_cast<AnimationGroup*>(&object);
    if (group == nullptr) {
        return;
    }
    const std::string* loop = node.attribute("looping");
    const auto parsed = loop != nullptr ? parseAnimationLoop(*loop) : std::nullopt;
    if (parsed) {
        group->loop = *parsed;
    }
}

// A number attribute; absent or empty reads as 0.
float attributeNumber(const XmlNode& node, std::string_view key, float fallback = 0.0f) {
    const std::string* text = node.attribute(key);
    return text != nullptr && !text->empty() ? std::strtof(text->c_str(), nullptr) : fallback;
}

// <Color r= g= b= a=>: an absent channel is 0, an absent alpha 1.
glm::vec4 readColor(const XmlNode& node) {
    return quantizeColor({attributeNumber(node, "r"), attributeNumber(node, "g"), attributeNumber(node, "b"),
                          attributeNumber(node, "a", 1.0f)});
}

// The layer a button's, slider's or status bar's own texture goes in (checked against the
// original's GetDrawLayer: the state textures are ARTWORK, the highlight HIGHLIGHT, the checks and
// a slider's thumb OVERLAY); nullopt for an element that is not one.
std::optional<DrawLayer> partLayer(std::string_view element) {
    using Part = std::pair<std::string_view, DrawLayer>;
    constexpr std::array kParts{
        Part{"NormalTexture", DrawLayer::Artwork},   Part{"PushedTexture", DrawLayer::Artwork},
        Part{"DisabledTexture", DrawLayer::Artwork}, Part{"HighlightTexture", DrawLayer::Highlight},
        Part{"CheckedTexture", DrawLayer::Overlay},  Part{"DisabledCheckedTexture", DrawLayer::Overlay},
        Part{"ThumbTexture", DrawLayer::Overlay},    Part{"BarTexture", DrawLayer::Artwork},
    };
    for (const auto& [name, layer] : kParts) {
        if (core::iequals(name, element)) {
            return layer;
        }
    }
    return std::nullopt;
}

} // namespace

std::string collapseDotDot(std::string_view path) {
    std::string out(path);
    for (auto dots = out.find(".."); dots != std::string::npos; dots = out.find("..")) {
        if (dots == 0 || dots + 2 >= out.size() || !isSeparator(out[dots - 1]) || !isSeparator(out[dots + 2])) {
            break;
        }
        // Back from the separator before "..", over the directory it names.
        std::size_t keep = dots - 1;
        while (keep > 0 && !isSeparator(out[keep - 1])) {
            --keep;
        }
        out.erase(keep, dots + 3 - keep);
    }
    return out;
}

std::string siblingPath(std::string_view base, std::string_view file) {
    const auto slash = base.rfind('\\');
    if (slash == std::string_view::npos) {
        return std::string(file);
    }
    return std::string(base.substr(0, slash + 1)) + std::string(file);
}

FrameXmlLoader::FrameXmlLoader(FileReader reader, FrameRegistry& registry, FrameScript& script, int debugLevel)
    : m_reader(std::move(reader)), m_registry(registry), m_script(script), m_debugLevel(debugLevel) {
    m_script.setFrameFactory(this);
}

FrameXmlLoader::~FrameXmlLoader() {
    if (m_script.frameFactory() == this) {
        m_script.setFrameFactory(nullptr);
    }
    for (const auto& [node, ref] : m_compiled) {
        if (ref != 0) {
            luaL_unref(m_script.state(), LUA_REGISTRYINDEX, ref);
        }
    }
}

// CreateFrame(type, name, parent, inherits) builds the element the XML would have had.
Frame* FrameXmlLoader::createFrameFromLua(std::string_view type, std::string_view name, Frame* parent,
                                          std::string_view inherits) {
    XmlNode node;
    node.name = std::string(type);
    if (!name.empty()) {
        node.attributes.emplace_back("name", std::string(name));
    }
    if (!inherits.empty()) {
        node.attributes.emplace_back("inherits", std::string(inherits));
    }
    LoadLog ignored; // the client's CreateFrame reports to the Lua caller, not to a load log
    return createFrame(m_registry.keep(std::move(node)), parent, ignored);
}

// CreateTexture/CreateFontString with `inherits` (orig: Script_CreateTexture 0x004A2010,
// Script_CreateFontString 0x004A2240): the same template and font application as their XML, followed by
// PostLoadXML (0x004830E0/0x004836D0). A plain Create* never reaches this method and keeps its 0 points.
Region* FrameXmlLoader::createRegionFromLua(std::string_view type, std::string name, Frame& parent, DrawLayer layer,
                                            std::string_view inherits) {
    XmlNode node;
    node.name = std::string(type);
    if (!name.empty()) {
        node.attributes.emplace_back("name", std::move(name));
    }
    node.attributes.emplace_back("inherits", std::string(inherits));
    LoadLog ignored;
    const XmlNode& kept = m_registry.keep(std::move(node));
    return &loadRegion(parent, kept, type, ignored, layer);
}

bool FrameXmlLoader::loadToc(std::string_view tocPath, LoadLog& log) {
    const auto text = m_reader(tocPath);
    if (!text) {
        log.error(std::format("Couldn't open {}", tocPath));
        return false;
    }
    LoadLog tocLog;
    for (const auto& file : parseToc(*text).files) {
        loadFile(siblingPath(tocPath, file), tocLog);
    }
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
    if (!m_script.vm().run(*code, std::format("@{}", path))) {
        log.error(m_script.vm().errors().back());
    }
    return true;
}

bool FrameXmlLoader::loadFile(std::string_view rawPath, LoadLog& log) {
    const std::string path = collapseDotDot(rawPath);
    if (core::iendsWith(path, ".lua")) {
        return runLua(path, log);
    }

    struct PendingFile {
        std::string path;
        const XmlNode* document = nullptr;
        std::size_t nextChild = 0;
        LoadLog log;
    };
    const auto readXml = [this](std::string_view filePath, LoadLog& destination) -> const XmlNode* {
        // orig: 0x00812530. Both failures go to the including unit's log, not to a block of their own.
        const auto text = m_reader(filePath);
        if (!text) {
            destination.error(std::format("Couldn't open {}", filePath));
            return nullptr;
        }
        auto root = parseXml(*text);
        if (!root) {
            destination.error(std::format("Couldn't parse XML in {}", filePath));
            return nullptr;
        }
        return &m_registry.keep(std::move(*root));
    };

    const XmlNode* document = readXml(path, log);
    if (document == nullptr) {
        return false;
    }
    std::vector<PendingFile> pending;
    pending.push_back({.path = path, .document = document, .log = {}});
    while (!pending.empty()) {
        PendingFile& current = pending.back();
        if (current.nextChild == current.document->children.size()) {
            std::string completedPath = std::move(current.path);
            LoadLog completedLog = std::move(current.log);
            pending.pop_back();
            LoadLog& destination = pending.empty() ? log : pending.back().log;
            destination.append(std::move(completedLog), std::format("++ Loading file {}", completedPath), m_debugLevel);
            continue;
        }

        const XmlNode& element = current.document->children[current.nextChild++];
        if (element.is("Include")) {
            if (const auto* file = element.attribute("file")) {
                const std::string includePath = collapseDotDot(siblingPath(current.path, *file));
                if (core::iendsWith(includePath, ".lua")) {
                    runLua(includePath, current.log);
                } else if (const XmlNode* included = readXml(includePath, current.log)) {
                    pending.push_back({.path = includePath, .document = included, .log = {}});
                }
            } else {
                current.log.error("Element 'Include' without file attribute");
            }
            continue;
        }
        loadTopLevel(element, current.path, current.log);
    }
    return true;
}

void FrameXmlLoader::loadTopLevel(const XmlNode& element, std::string_view path, LoadLog& log) {
    if (element.is("Script")) {
        if (const auto* file = element.attribute("file")) {
            runLua(siblingPath(path, *file), log);
        }
        if (!element.text.empty()) {
            m_script.vm().run(element.text, std::format("{}:<Scripts>", path));
        }
    } else if (element.is("Font")) {
        loadTopLevelFont(element, log);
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
    if (m_debugLevel > 0) {
        log.info(std::format("-- Added virtual frame {}", *name));
    }
}

// The first `parent` attribute along the `inherits` chain, depth first (orig: 0x00812FA0).
std::string_view FrameXmlLoader::inheritedParent(const XmlNode& node) {
    std::string_view found;
    forEachInherited(node, [&](std::string_view name) {
        if (!found.empty()) {
            return;
        }
        withTemplate(m_registry, name, [&](const XmlNode& base) {
            if (const auto* parent = base.attribute("parent")) {
                found = *parent;
            } else {
                found = inheritedParent(base);
            }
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
        if (parent == nullptr) {
            log.warning(std::format("Couldn't find frame parent: {}", parentName));
        }
    }
    Frame& frame =
        m_registry.createFrame(type, rawName != nullptr ? resolveParentName(*rawName, parent) : std::string{}, parent);
    m_script.bind(frame); // the global name exists before the frame loads (orig: 0x00819880)
    createBuiltInRegions(frame);
    // Buttons, edit boxes and sliders take the mouse from the start (orig: their constructors).
    const std::string_view made = frame.type();
    frame.mouseEnabled = made == "Button" || made == "CheckButton" || made == "EditBox" || made == "Slider";
    loadXml(frame, node, log);
    finishEditBox(frame);
    loadChildren(frame, node, log);
    m_script.run(frame, "OnLoad"); // after the children's (orig: CSimpleFrame_PostLoadXML 0x00490410)
    return &frame;
}

// CSimpleFrame::LoadXML (orig: 0x004932C0): the templates first, in order, then the node itself:
// its attributes, then its elements in document order. A ScrollFrame's scroll child (orig:
// 0x0096B920) is created here, before any <Frames> child.
void FrameXmlLoader::loadXml(Frame& frame, const XmlNode& node, LoadLog& log) {
    forEachInherited(node, [&](std::string_view name) {
        // NOLINTNEXTLINE(misc-no-recursion) down a template chain; withTemplate refuses a template in use
        if (withTemplate(m_registry, name, [&](const XmlNode& base) { loadXml(frame, base, log); })) {
            return;
        }
        log.warning(m_registry.findTemplate(name) == nullptr ? std::format("Couldn't find inherited node: {}", name)
                                                             : std::format("Recursively inherited node: {}", name));
    });
    loadAttributes(frame, node);
    loadStacking(frame, node, log);
    loadInput(frame, node);
    loadLayout(frame, node, log);
    if (isObjectType(frame.type(), "Model")) {
        loadModel(frame, node, log);
    }
    if (frame.type() == "SimpleHTML") {
        loadHtml(frame, node, log);
    }
    if (frame.type() == "ScrollingMessageFrame") {
        loadMessageLog(frame, node, log);
    }
    if (const auto* id = node.attribute("id")) {
        frame.setId(parseId(*id));
    }
    if (const auto* text = nonEmpty(node.attribute("text"))) {
        frame.text() = m_script.globalText(*text);
    }
    for (const auto& element : node.children) {
        loadElement(frame, node, element, log);
    }
    if (frame.type() == "StatusBar") {
        loadStatusBarValues(frame, node, log);
    }
    m_script.applyButtonFont(frame);
    m_script.updateButtonLook(frame);
    if (frame.type() == "ScrollFrame") {
        loadScrollChild(frame, node, log);
    }
}

void FrameXmlLoader::loadElement(Frame& frame, const XmlNode& node, const XmlNode& element, LoadLog& log) {
    if (element.is("Animations")) {
        loadAnimations(frame, element, log);
    } else if (element.is("Layers")) {
        loadLayers(frame, element, log);
    } else if (element.is("Scripts")) {
        loadScripts(frame, element, log);
    } else if (element.is("Backdrop")) {
        loadBackdrop(frame, element, log);
    } else if (element.is("Attributes")) {
        loadFrameAttributes(frame, element);
    } else if (const auto layer = partLayer(element.name)) {
        if (frame.type() == "StatusBar" && element.is("BarTexture")) {
            loadBarTexture(frame, node, element, log);
            return;
        }
        frame.parts().emplace_back(element.name, &loadRegion(frame, element, "Texture", log, *layer));
    } else if (element.is("BarColor") && frame.type() == "StatusBar") {
        // the bar texture's vertex colour (orig: vfunc +0xE8, SetStatusBarColor); kept for a texture set later
        frame.barColor = readColor(element);
        if (Region* bar = frame.part("BarTexture")) {
            bar->setVertexColor(*frame.barColor);
        }
    } else if (element.is("FontString") && (frame.type() == "SimpleHTML" || frame.type() == "ScrollingMessageFrame")) {
        // its text's font, no region: it makes its FontStrings for its text (loadHtml, loadMessageLog)
    } else if (Region* own = element.is("FontString") ? frame.part("FontString") : nullptr) {
        loadRegion(frame, element, "FontString", log, DrawLayer::Artwork, own); // an edit box's text
    } else if (element.is("ButtonText") || element.is("FontString")) {
        frame.parts().emplace_back(element.name, &loadRegion(frame, element, "FontString", log));
    } else if (element.is("NormalFont") || element.is("DisabledFont") || element.is("HighlightFont")) {
        loadButtonFont(frame, element, log);
    }
}

// <Scripts> on an animation or group (orig: the same FrameXML script loader as a frame's, 0x0048FEF0).
// The handler formats come from the object's type, so OnStop/OnFinished get their `requested` argument.
void FrameXmlLoader::loadAnimationScripts(ScriptObject& object, const XmlNode& scripts, LoadLog& log) {
    const std::string_view name = object.name().empty() ? std::string_view{"<unnamed>"} : object.name();
    for (const auto& element : scripts.children) {
        const auto format = FrameScript::handlerFormat(object.type(), element.name);
        if (!format) {
            log.warning(std::format("{}: Unknown script element {}", name, element.name));
            continue;
        }
        if (const auto* function = nonEmpty(element.attribute("function"))) {
            const int ref = m_script.globalFunction(*function);
            if (ref == 0) {
                log.warning(std::format("{}: Unknown function {} in element {}", name, *function, element.name));
            }
            m_script.setHandler(object, element.name, ref);
            continue;
        }
        int ref = 0;
        if (const auto cached = m_compiled.find(&element); cached != m_compiled.end()) {
            ref = cached->second;
        } else if (!element.text.empty()) {
            auto compiled = m_script.compileHandler(element.name, *format, element.text);
            if (compiled) {
                ref = *compiled;
            } else {
                log.error(compiled.error());
            }
            m_compiled.emplace(&element, ref);
        }
        m_script.setHandler(object, element.name, m_script.copyRef(ref));
    }
}

// <Animations>: the client creates a script object for every named Alpha/Scale/Translation/... and
// AnimationGroup, binding its resolved name as a global (TutorialFrame.xml's `$parentPulser` becomes
// TutorialFrameCallOutPulser, a table whose GetObjectType is "Alpha" in the original). T-0337 gives them
// their XML properties, their scripts and playback in FrameScript::update.
void FrameXmlLoader::loadAnimations(Frame& frame, const XmlNode& animations, LoadLog& log) {
    const auto walk = [&](const auto& recurse, const XmlNode& node, ScriptObject& parent,
                          std::string_view parentName) -> void {
        for (const auto& child : node.children) {
            const auto* raw = nonEmpty(child.attribute("name"));
            const std::string name = raw != nullptr ? animationName(*raw, parentName) : std::string{};
            ScriptObject& object = m_registry.createScriptObject(child.name, name, frame);
            m_script.bind(object);
            if (const auto* key = nonEmpty(child.attribute("parentKey"))) {
                m_script.setParentKey(parent, object, *key);
            }
            applyAnimationXml(object, parent, child);
            if (const XmlNode* scripts = child.child("Scripts")) {
                loadAnimationScripts(object, *scripts, log);
            }
            recurse(recurse, child, object, name.empty() ? parentName : std::string_view{name});
        }
    };
    walk(walk, animations, frame, frame.name());
}

void FrameXmlLoader::loadButtonFont(Frame& frame, const XmlNode& element, LoadLog& log) {
    const auto* style = nonEmpty(element.attribute("style"));
    if (style == nullptr) {
        return;
    }
    if (m_registry.findFont(*style) == nullptr) {
        log.warning(std::format("Couldn't find inherited font: {}", *style));
    }
    std::string* font = &frame.highlightFont;
    if (element.is("NormalFont")) {
        font = &frame.normalFont;
    } else if (element.is("DisabledFont")) {
        font = &frame.disabledFont;
    }
    *font = *style;
}

void FrameXmlLoader::loadScrollChild(Frame& frame, const XmlNode& node, LoadLog& log) {
    const XmlNode* scrollChild = node.child("ScrollChild");
    if (scrollChild == nullptr) {
        return;
    }
    if (scrollChild->children.empty()) {
        log.warning(std::format("Frame {}: Scroll frame created without scroll child",
                                frame.name().empty() ? "<unnamed>" : frame.name()));
    } else if (Frame* child = createFrame(scrollChild->children.front(), &frame, log)) {
        frame.scrollChild = child;
        // The scroll frame pins its child's top left to its own (the original's GetPoint(1) is
        // "TOPLEFT", the scroll frame, "TOPLEFT", 0, 0; T-0114), and asks for a range on the next
        // layer update (0x0096B3A0 sets +0x29C = 1).
        positionScrollChild(frame);
        frame.scrollFrame.rangeDirty = true;
    }
}

// The regions a frame of some types makes for itself before its XML: an edit box's text (its
// <FontString> element sets it up), three textures for the selected text's highlight and one for the
// cursor, all hidden until used (the original's GetRegions on its edit boxes, T-0218).
void FrameXmlLoader::createBuiltInRegions(Frame& frame) {
    if (frame.type() != "EditBox") {
        return;
    }
    Region& text = m_registry.createRegion("FontString", {}, frame);
    frame.parts().emplace_back("FontString", &text);
    // The constructor (0x00966B70) colours the three highlight textures 0xFF606060 and the cursor white. A selection
    // on one line uses the first highlight texture (the others are for multi-line boxes, not drawn yet).
    constexpr glm::vec4 kHighlight{96.0f / 255.0f, 96.0f / 255.0f, 96.0f / 255.0f, 1.0f};
    constexpr std::array<const char*, 3> kHighlightParts{"EditHighlight", "EditHighlight2", "EditHighlight3"};
    for (const char* part : kHighlightParts) {
        Region& texture = m_registry.createRegion("Texture", {}, frame);
        texture.layer = DrawLayer::Artwork;
        texture.solidColor = kHighlight;
        texture.setShown(false);
        frame.parts().emplace_back(part, &texture);
    }
    Region& cursor = m_registry.createRegion("Texture", {}, frame);
    cursor.layer = DrawLayer::Overlay;
    cursor.solidColor = glm::vec4{1.0f};
    cursor.setShown(false);
    frame.parts().emplace_back("EditCursor", &cursor);
}

// An edit box once its XML is in: its text sits in the box less its text insets, from the left (orig:
// CSimpleEditBox's font string), and shows what the box holds.
void FrameXmlLoader::finishEditBox(Frame& frame) {
    Region* text = frame.part("FontString");
    if (frame.type() != "EditBox" || text == nullptr) {
        return;
    }
    m_script.placeEditText(frame);
    text->font.justifyH = "LEFT";
    m_script.showEditText(frame);
}

namespace {
// fade=, displayDuration= and fadeDuration= (above 0), maxLines= (above 0), insertMode= ("TOP", else the bottom).
void loadMessageLogAttributes(Frame::MessageLog& messages, const XmlNode& node) {
    if (const auto* fade = nonEmpty(node.attribute("fade"))) {
        messages.fading = xmlTrue(fade);
    }
    const auto positive = [&](std::string_view name) -> std::optional<float> {
        const auto* text = nonEmpty(node.attribute(name));
        const float value = text != nullptr ? std::strtof(text->c_str(), nullptr) : 0.0f;
        return value > 0.0f ? std::optional(value) : std::nullopt;
    };
    if (const auto seconds = positive("displayDuration")) {
        messages.timeVisible = *seconds;
    }
    if (const auto seconds = positive("fadeDuration")) {
        messages.fadeDuration = *seconds;
    }
    if (const auto* lines = nonEmpty(node.attribute("maxLines")); lines != nullptr && parseId(*lines) > 0) {
        messages.maxLines = static_cast<std::size_t>(parseId(*lines));
    }
    if (const auto* mode = nonEmpty(node.attribute("insertMode"))) {
        messages.insertTop = core::iequals(*mode, "TOP");
    }
}
} // namespace

// A ScrollingMessageFrame's own XML (orig: CSimpleMessageScrollFrame's LoadXML 0x0096AC50), after the frame's:
// font= (a font object), fade=, displayDuration= and fadeDuration= (above 0), maxLines= (above 0), insertMode=
// ("TOP", anything else the bottom), then <FontString> (its lines' font, no region of its own: GetRegions answers
// none in the original, T-0329) and <TextInsets>.
void FrameXmlLoader::loadMessageLog(Frame& frame, const XmlNode& node, LoadLog& log) {
    auto& messages = frame.messageLog;
    if (const auto* font = nonEmpty(node.attribute("font"))) {
        if (const FontObject* object = m_registry.findFont(*font)) {
            messages.font = object->spec;
            messages.fontObject = *font;
        } else {
            log.warning(std::format("{} {}: Couldn't find font object named {}", frame.type(),
                                    frame.name().empty() ? "<unnamed>" : frame.name(), *font));
        }
    }
    loadMessageLogAttributes(messages, node);
    for (const XmlNode& element : node.children) {
        if (element.is("FontString")) {
            forEachInherited(element, [&](std::string_view name) {
                if (m_registry.findFont(name) != nullptr) {
                    messages.fontObject = name;
                }
            });
            loadFont(messages.font, element, frame.name(), log);
        } else if (element.is("TextInsets")) {
            const XmlNode* abs = element.child("AbsInset");
            const XmlNode& from = abs != nullptr ? *abs : element;
            messages.insets = {
                attributeNumber(from, "left"),
                attributeNumber(from, "right"),
                attributeNumber(from, "top"),
                attributeNumber(from, "bottom"),
            };
        }
    }
}

// A SimpleHTML frame's own XML (orig: CSimpleHTML's LoadXML 0x0096DA40), after the frame's, in its order: font=
// (one font object for every style), <FontString> and <FontStringHeader1..3> (each style's font), file= (read,
// then set as its text) and hyperlinkFormat= - which comes after the file, so the file's links take the default.
void FrameXmlLoader::loadHtml(Frame& frame, const XmlNode& node, LoadLog& log) {
    auto& html = frame.html;
    if (const auto* font = nonEmpty(node.attribute("font"))) {
        if (const FontObject* object = m_registry.findFont(*font)) {
            html.fonts.fill(object->spec);
            html.fontObjects.fill(*font);
        } else {
            log.warning(std::format("{} {}: Couldn't find font object named {}", frame.type(),
                                    frame.name().empty() ? "<unnamed>" : frame.name(), *font));
        }
    }
    constexpr std::array<std::string_view, 4> kStyles{
        "FontString",
        "FontStringHeader1",
        "FontStringHeader2",
        "FontStringHeader3",
    };
    for (const XmlNode& element : node.children) {
        for (std::size_t style = 0; style < kStyles.size(); ++style) {
            if (!element.is(kStyles[style])) {
                continue;
            }
            forEachInherited(element, [&](std::string_view name) {
                if (m_registry.findFont(name) != nullptr) {
                    html.fontObjects[style] = name;
                }
            });
            loadFont(html.fonts[style], element, frame.name(), log);
        }
    }
    if (const auto* file = nonEmpty(node.attribute("file"))) {
        if (const auto text = m_reader(*file)) {
            m_script.setHtml(frame, *text);
        }
    }
    if (const auto* format = node.attribute("hyperlinkFormat")) {
        html.hyperlinkFormat = *format;
    }
}

// A Model frame's own attributes (orig: CSimpleModel's LoadXML 0x0095F800): its model, scale, fog distances
// (at least 0) and colour (which turns the fog on); a ModelFFX's glow.
void FrameXmlLoader::loadModel(Frame& frame, const XmlNode& node, LoadLog& log) {
    auto& model = frame.model;
    if (const auto* file = nonEmpty(node.attribute("file")); file != nullptr && !m_script.setModel(frame, *file)) {
        log.warning(
            std::format("Frame {}: Bad model file: {}", frame.name().empty() ? "<unnamed>" : frame.name(), *file));
    }
    if (const auto* scale = nonEmpty(node.attribute("scale"))) {
        if (const float value = std::strtof(scale->c_str(), nullptr); value > 0.0f) {
            model.scale = value;
        } else {
            log.warning(std::format("Frame {}: Invalid model scale: {}",
                                    frame.name().empty() ? "<unnamed>" : frame.name(), *scale));
        }
    }
    if (nonEmpty(node.attribute("fogNear")) != nullptr) {
        model.fogNear = std::max(attributeNumber(node, "fogNear"), 0.0f);
    }
    if (nonEmpty(node.attribute("fogFar")) != nullptr) {
        model.fogFar = std::max(attributeNumber(node, "fogFar"), 0.0f);
    }
    if (nonEmpty(node.attribute("glow")) != nullptr) {
        model.glow = attributeNumber(node, "glow");
    }
    if (const XmlNode* fog = node.child("FogColor")) {
        model.fogColor = readColor(*fog);
        model.fog = true;
    }
}

// What a frame takes from the mouse and the keyboard, and an edit box's own attributes (orig:
// CSimpleFrame_LoadXML 0x004932C0, CSimpleEditBox's LoadXML).
void FrameXmlLoader::loadInput(Frame& frame, const XmlNode& node) {
    if (const auto* mouse = nonEmpty(node.attribute("enableMouse"))) {
        frame.mouseEnabled = xmlTrue(mouse);
    }
    if (const auto* keyboard = nonEmpty(node.attribute("enableKeyboard"))) {
        frame.keyboardEnabled = xmlTrue(keyboard);
    }
    if (frame.type() != "EditBox") {
        return;
    }
    if (const auto* letters = nonEmpty(node.attribute("letters"))) {
        frame.edit.maxLetters = parseId(*letters);
    }
    if (const auto* password = nonEmpty(node.attribute("password"))) {
        frame.edit.password = xmlTrue(password);
    }
    if (const auto* numeric = nonEmpty(node.attribute("numeric"))) {
        frame.edit.numeric = xmlTrue(numeric);
    }
    if (const auto* autoFocus = nonEmpty(node.attribute("autoFocus"))) {
        frame.edit.autoFocus = xmlTrue(autoFocus);
    }
    // orig: CSimpleEditBox_LoadXML 0x00967290: multiLine, ignoreArrows, then historyLines (below 1: none).
    if (const auto* multiLine = nonEmpty(node.attribute("multiLine"))) {
        frame.edit.multiLine = xmlTrue(multiLine);
    }
    if (const auto* ignoreArrows = nonEmpty(node.attribute("ignoreArrows"))) {
        frame.edit.ignoreArrows = xmlTrue(ignoreArrows);
    }
    if (const auto* lines = nonEmpty(node.attribute("historyLines"))) {
        frame.edit.history.resize(static_cast<std::size_t>(std::max(parseId(*lines), 0)));
    }
    // <HighlightColor> colours the three highlight textures (0x00967290).
    if (const XmlNode* color = node.child("HighlightColor")) {
        for (const char* part : {"EditHighlight", "EditHighlight2", "EditHighlight3"}) {
            if (Region* texture = frame.part(part)) {
                texture->solidColor = readColor(*color);
            }
        }
    }
    if (const XmlNode* insets = node.child("TextInsets")) {
        const XmlNode* abs = insets->child("AbsInset");
        const XmlNode& from = abs != nullptr ? *abs : *insets;
        frame.edit.textInsets = {
            attributeNumber(from, "left"),
            attributeNumber(from, "right"),
            attributeNumber(from, "top"),
            attributeNumber(from, "bottom"),
        };
    }
}

// A frame's strata, level and flags (orig: CSimpleFrame_LoadXML 0x004932C0).
void FrameXmlLoader::loadStacking(Frame& frame, const XmlNode& node, LoadLog& log) {
    const std::string_view name = frame.name().empty() ? std::string_view{"<unnamed>"} : frame.name();
    if (const auto* toplevel = nonEmpty(node.attribute("toplevel"))) {
        frame.toplevel = xmlTrue(toplevel);
    }
    if (const auto* strata = nonEmpty(node.attribute("frameStrata"))) {
        if (const auto parsed = parseFrameStrata(*strata)) {
            frame.setStrata(*parsed);
        } else {
            log.warning(std::format("Frame {}: Unknown frame strata: {}", name, *strata));
        }
    }
    if (const auto* level = nonEmpty(node.attribute("frameLevel"))) {
        // a plain integer, as an id= is read; junk reads 0 and gets the warning
        if (const int parsed = parseId(*level); parsed >= 1) {
            frame.setLevel(parsed);
        } else {
            log.warning(std::format("Frame {}: Unknown frame level: {}", name, *level));
        }
    }
    if (const auto* clamped = nonEmpty(node.attribute("clampedToScreen"))) {
        frame.clampedToScreen = xmlTrue(clamped);
    }
    // orig: CSimpleFrame_LoadXML 0x004932C0 reads these three into the frame flags (movable 0x100,
    // resizable 0x200, protected 0x10000 through 0x00489690); templates are loaded first, so inheriting
    // SecureFrameTemplate makes a frame protected as the client's does.
    if (const auto* value = nonEmpty(node.attribute("movable"))) {
        frame.movable = xmlTrue(value);
    }
    if (const auto* value = nonEmpty(node.attribute("resizable"))) {
        frame.resizable = xmlTrue(value);
    }
    if (const auto* value = nonEmpty(node.attribute("protected")); value != nullptr && xmlTrue(value)) {
        frame.protectedState = true;
    }
    if (const XmlNode* insets = node.child("HitRectInsets")) {
        const XmlNode* abs = insets->child("AbsInset");
        const XmlNode& from = abs != nullptr ? *abs : *insets;
        frame.hitRectInsets = {
            attributeNumber(from, "left"),
            attributeNumber(from, "right"),
            attributeNumber(from, "top"),
            attributeNumber(from, "bottom"),
        };
    }
}

// What frames and regions share (CScriptRegion's LoadXML, orig: 0x00488670): parentKey, hidden.
void FrameXmlLoader::loadAttributes(ScriptObject& object, const XmlNode& node) {
    if (const auto* key = nonEmpty(node.attribute("parentKey"))) {
        m_script.setParentKey(object, *key);
    }
    if (const auto* hidden = node.attribute("hidden")) {
        // A frame's override keeps its strata level's update list in step (T-0401).
        if (Frame* frame = asFrame(&object)) {
            frame->setShownAndLink(!xmlTrue(hidden));
        } else {
            object.setShown(!xmlTrue(hidden));
        }
    }
}

namespace {

struct Dimension {
    float x = 0.0f;
    float y = 0.0f;
    bool found = false; // whether <Size> applies it; an anchor's offset is used either way
};

// A dimension element (<Size>, <Offset>, <Anchor>): x= and y= on the element, or on its
// <AbsDimension> child (orig: 0x00815740). An absent value reads as 0. Without a child the element
// is "found" only when it has a y=, as in the client; an unknown child is a warning. A value with
// trailing junk ("10abc") keeps its leading number, as the client's atof does, with a warning.
Dimension readDimension(const XmlNode& node, LoadLog& log) {
    const auto value = [&log](const XmlNode& n, std::string_view key) {
        const std::string* text = n.attribute(key);
        if (text == nullptr || text->empty()) {
            return 0.0f;
        }
        char* end = nullptr;
        const float result = std::strtof(text->c_str(), &end);
        if (end != std::to_address(text->end())) {
            log.warning(std::format("{} element: {}=\"{}\" is not a number", n.name, key, *text));
        }
        return result;
    };
    if (node.children.empty()) {
        return {.x = value(node, "x"), .y = value(node, "y"), .found = node.attribute("y") != nullptr};
    }
    const XmlNode& child = node.children.front();
    if (child.is("AbsDimension")) {
        return {.x = value(child, "x"), .y = value(child, "y"), .found = true};
    }
    // RelDimension (fractions of the screen) is not in the 3.3.5a GlueXML; until something needs it:
    log.warning(std::format("Unknown child node in {} element: {}", node.name, child.name));
    return {};
}

} // namespace

// orig: FrameXML_LoadFile's Font branch (0x00813EE0, "Unnamed font node at top level"). A virtual
// font is a font object all the same: GlueFontNormal is one, and scripts use it by name.
void FrameXmlLoader::loadTopLevelFont(const XmlNode& element, LoadLog& log) {
    const std::string* name = nonEmpty(element.attribute("name"));
    if (name == nullptr) {
        log.warning("Unnamed font node at top level");
        return;
    }
    FontObject& font = m_registry.createFont(*name);
    loadFont(font.spec, element, *name, log);
    m_script.bind(font);
}

namespace {

float fontNumber(const std::string* text) {
    return text != nullptr && !text->empty() ? std::strtof(text->c_str(), nullptr) : 0.0f;
}

// A font file and its <FontHeight><AbsValue val>, outline= and monochrome=.
void readFontFile(FontSpec& spec, const XmlNode& node, const std::string& file, std::string_view name, LoadLog& log) {
    const XmlNode* height = node.child("FontHeight");
    const XmlNode* value = height != nullptr ? height->child("AbsValue") : nullptr;
    if (value == nullptr) {
        log.warning(std::format("Font {}: Missing font height in {} element",
                                name.empty() ? std::string_view("<unnamed>") : name, node.name));
    } else {
        spec.file = file;
        spec.height = fontNumber(value->attribute("val"));
    }
    spec.outline = parseOutline(node.attribute("outline") != nullptr ? *node.attribute("outline") : "");
    spec.monochrome = xmlTrue(node.attribute("monochrome"));
}

// <Shadow>: its <Color> and <Offset>.
void readFontShadow(FontSpec& spec, const XmlNode& shadow, LoadLog& log) {
    if (const XmlNode* color = shadow.child("Color")) {
        spec.shadowColor = readColor(*color);
    }
    if (const XmlNode* offset = shadow.child("Offset")) {
        const Dimension xy = readDimension(*offset, log);
        spec.shadowX = xy.x;
        spec.shadowY = xy.y;
    }
}

} // namespace

void FrameXmlLoader::loadFont(FontSpec& spec, const XmlNode& node, std::string_view name, LoadLog& log) {
    forEachInherited(node, [&](std::string_view base) {
        if (const FontObject* font = m_registry.findFont(base)) {
            spec = font->spec;
        } else if (m_registry.findTemplate(base) != nullptr) {
            // A virtual FontString: its font is what it inherits and sets itself (WatchFrame.xml's
            // WatchFontTemplate inherits GameFontHighlight). withTemplate guards against a loop.
            // NOLINTNEXTLINE(misc-no-recursion) down a template chain; withTemplate refuses a template in use
            withTemplate(m_registry, base, [&](const XmlNode& inherited) { loadFont(spec, inherited, name, log); });
        } else {
            log.warning(std::format("Couldn't find inherited font: {}", base));
        }
    });
    // font= may name a Font object instead of a file (MoneyInputFrame.xml: font="GameFontHighlightLeft"); the
    // original takes that object's font and logs nothing (FrameXML.log, T-0325).
    const auto* fontAttribute = nonEmpty(node.attribute("font"));
    if (const FontObject* object = fontAttribute != nullptr ? m_registry.findFont(*fontAttribute) : nullptr) {
        spec = object->spec;
    } else if (const auto* file = fontAttribute) {
        readFontFile(spec, node, *file, name, log);
    }
    if (const auto* spacing = nonEmpty(node.attribute("spacing"))) {
        spec.spacing = fontNumber(spacing);
    }
    if (const auto* justify = nonEmpty(node.attribute("justifyV"))) {
        spec.justifyV = *justify;
    }
    if (const auto* justify = nonEmpty(node.attribute("justifyH"))) {
        spec.justifyH = *justify;
    }
    if (const XmlNode* color = node.child("Color")) {
        spec.color = readColor(*color);
    }
    if (const XmlNode* shadow = node.child("Shadow")) {
        readFontShadow(spec, *shadow, log);
    }
}

ScriptObject* FrameXmlLoader::findRelative(const ScriptObject& object, const std::string& name) const {
    const std::string resolved = resolveParentName(name, object.parent());
    lua_State* L = m_script.state();
    lua_getfield(L, LUA_GLOBALSINDEX, resolved.c_str());
    ScriptObject* relative = FrameScript::toObject(L, -1);
    lua_pop(L, 1);
    return relative;
}

void FrameXmlLoader::loadLayout(ScriptObject& object, const XmlNode& node, LoadLog& log) {
    if (const XmlNode* size = node.child("Size")) {
        if (const Dimension wh = readDimension(*size, log); wh.found) {
            object.layout.width = wh.x;
            object.layout.height = wh.y;
        }
    }
    const bool allPoints = xmlTrue(node.attribute("setAllPoints"));
    const XmlNode* anchors = node.child("Anchors");
    if (anchors == nullptr) {
        if (allPoints) {
            object.clearPoints();
            object.setPoint(FramePoint::TopLeft, Anchor{});
            object.setPoint(FramePoint::BottomRight, Anchor{.relativePoint = FramePoint::BottomRight});
        }
        return;
    }
    if (allPoints) {
        log.warning("SETALLPOINTS set to true in frame with anchors (ignored)");
    }
    for (const XmlNode& anchor : anchors->children) {
        if (anchor.is("Anchor")) {
            loadAnchor(object, anchor, log);
        }
    }
}

// One <Anchor>: a SetPoint on top of the ones already there (a template's stay), with the client's
// warnings for a bad point or relative.
void FrameXmlLoader::loadAnchor(ScriptObject& object, const XmlNode& anchor, LoadLog& log) {
    const std::string* pointName = anchor.attribute("point");
    const auto point = pointName != nullptr ? parseFramePoint(*pointName) : std::nullopt;
    if (!point.has_value()) {
        log.warning(std::format("Invalid anchor point in frame: {}", pointName != nullptr ? *pointName : ""));
        return;
    }
    auto relativePoint = point;
    if (const auto* name = nonEmpty(anchor.attribute("relativePoint"))) {
        relativePoint = parseFramePoint(*name);
        if (!relativePoint.has_value()) {
            log.warning(std::format("Invalid anchor point in frame: {}", *name));
            return;
        }
    }
    ScriptObject* relative = nullptr;
    if (const auto* name = nonEmpty(anchor.attribute("relativeTo"))) {
        relative = findRelative(object, *name);
        if (relative == nullptr) {
            log.warning(std::format("Couldn't find relative frame: {}", *name));
            return;
        }
        if (relative == &object) {
            log.warning(std::format("Frame anchored to itself: {}", *name));
            return;
        }
    }
    const XmlNode* offset = anchor.child("Offset");
    const Dimension xy = readDimension(offset != nullptr ? *offset : anchor, log);
    object.setPoint(*point, Anchor{.relativeTo = relative, .relativePoint = *relativePoint, .x = xy.x, .y = xy.y});
}

void FrameXmlLoader::loadLayers(Frame& frame, const XmlNode& layers, LoadLog& log) {
    for (const auto& layer : layers.children) {
        if (!layer.is("Layer")) {
            continue;
        }
        DrawLayer level = DrawLayer::Artwork; // orig: 0x0048F1F0
        if (const auto* name = nonEmpty(layer.attribute("level"))) {
            level = parseDrawLayer(*name).value_or(level);
        }
        for (const auto& region : layer.children) {
            if (region.is("Texture")) {
                loadRegion(frame, region, "Texture", log, level);
            } else if (region.is("FontString")) {
                loadRegion(frame, region, "FontString", log, level);
            } else {
                log.warning(std::format("Frame {}: Unknown layer element {}",
                                        frame.name().empty() ? "<unnamed>" : frame.name(), region.name));
            }
        }
    }
}

// A region: named like a frame ($parent), with its template's and its own attributes and layout.
// Its look is still to come (T-0114); what scripts read (the name, the text, shown) is kept.
Region& FrameXmlLoader::loadRegion(Frame& frame, const XmlNode& node, std::string_view type, LoadLog& log,
                                   DrawLayer layer, Region* existing) {
    const std::string* rawName = nonEmpty(node.attribute("name"));
    Region& region = existing != nullptr
                         ? *existing
                         : m_registry.createRegion(
                               type, rawName != nullptr ? resolveParentName(*rawName, &frame) : std::string{}, frame);
    if (existing == nullptr) {
        region.layer = layer;
        m_script.bind(region);
    }
    const bool fontString = type == "FontString";
    const auto apply = [&](const XmlNode& n) {
        loadAttributes(region, n);
        loadLayout(region, n, log);
        if (const auto* text = nonEmpty(n.attribute("text"))) {
            region.text = m_script.globalText(*text);
        }
        if (const auto* file = nonEmpty(n.attribute("file"))) {
            m_script.setTexture(region, *file);
        }
        if (!fontString) {
            loadTextureLook(region, n, log);
        }
    };
    forEachInherited(node, [&](std::string_view name) { withTemplate(m_registry, name, apply); });
    apply(node);
    if (fontString) {
        forEachInherited(node, [&](std::string_view name) { inheritFontObject(m_registry, name, region.fontObject); });
        loadFont(region.font, node, region.name(), log);
        m_script.updateTextSize(region);
    }
    placeUnanchored(region, region.font.justifyH);
    return region;
}

namespace {

// <TexCoords left= right= top= bottom=> or a <Rect> of the corners (ULx= ... LRy=); a side that tiles
// cannot be cut ("Texture %s: Invalid TexCoords value (horizTile is on)", orig: 0x00485F40).
void loadTexCoords(Region& region, const XmlNode& coords, std::string_view name, LoadLog& log) {
    auto& tc = region.texCoord;
    if (const XmlNode* rect = coords.child("Rect")) {
        constexpr std::array<std::string_view, 8> kKeys{"ULx", "ULy", "LLx", "LLy", "URx", "URy", "LRx", "LRy"};
        for (std::size_t i = 0; i < kKeys.size(); ++i) {
            tc.at(i) = attributeNumber(*rect, kKeys.at(i), tc.at(i));
        }
        return;
    }
    const auto has = [&](std::string_view key) { return coords.attribute(key) != nullptr; };
    if ((region.horizTile && (has("left") || has("right"))) || (region.vertTile && (has("top") || has("bottom")))) {
        log.warning(std::format("Texture {}: Invalid TexCoords value ({} is on)", name,
                                region.horizTile ? "horizTile" : "vertTile"));
        return;
    }
    const float left = attributeNumber(coords, "left", 0.0f);
    const float right = attributeNumber(coords, "right", 1.0f);
    const float top = attributeNumber(coords, "top", 0.0f);
    const float bottom = attributeNumber(coords, "bottom", 1.0f);
    tc = {left, top, left, bottom, right, top, right, bottom};
}

} // namespace

// A texture's look (orig: 0x00485F40): horizTile/vertTile, alphaMode, alpha, <TexCoords> (left=
// right= top= bottom=, or a <Rect> of the four corners) and <Color>, a texture of one colour.
void FrameXmlLoader::loadTextureLook(Region& region, const XmlNode& node, LoadLog& log) {
    const std::string_view name = region.name().empty() ? std::string_view{"<unnamed>"} : region.name();
    if (const auto* tile = nonEmpty(node.attribute("horizTile"))) {
        region.horizTile = xmlTrue(tile);
    }
    if (const auto* tile = nonEmpty(node.attribute("vertTile"))) {
        region.vertTile = xmlTrue(tile);
    }
    if (const auto* mode = nonEmpty(node.attribute("alphaMode"))) {
        region.blend = parseBlendMode(*mode).value_or(region.blend);
    }
    if (const auto* alpha = nonEmpty(node.attribute("alpha"))) {
        // a byte, as the client keeps it (0.85 reads back 0.851)
        region.vertexColor.a = quantizeColor({0.0f, 0.0f, 0.0f, std::strtof(alpha->c_str(), nullptr)}).a;
        region.setAlpha(region.vertexColor.a);
    }
    if (const XmlNode* coords = node.child("TexCoords")) {
        loadTexCoords(region, *coords, name, log);
    }
    // With a file it tints it; without one it is a texture of that colour (the original's
    // CharacterCreateClassButton1Shadow keeps its file and reads alpha 0.851, T-0218).
    if (const XmlNode* color = node.child("Color")) {
        if (region.texture.empty()) {
            region.solidColor = readColor(*color);
        } else {
            region.setVertexColor(readColor(*color));
        }
    }
}

// <Backdrop bgFile= edgeFile= tile= alphaMode=> with <TileSize>, <EdgeSize>, <BackgroundInsets>,
// <Color> and <BorderColor> (orig: 0x004A2780), then its textures (0x004905A0).
void FrameXmlLoader::loadBackdrop(Frame& frame, const XmlNode& node, LoadLog& log) {
    Backdrop b;
    if (const auto* file = node.attribute("bgFile")) {
        b.bgFile = *file;
    }
    if (const auto* file = node.attribute("edgeFile")) {
        b.edgeFile = *file;
    }
    b.tile = xmlTrue(node.attribute("tile"));
    if (const auto* mode = nonEmpty(node.attribute("alphaMode"))) {
        b.blend = parseBlendMode(*mode).value_or(b.blend);
    }
    // <TileSize val=> or <TileSize><AbsValue val=/></TileSize> (orig: 0x00815600)
    const auto value = [](const XmlNode& element) {
        const XmlNode* abs = element.child("AbsValue");
        return attributeNumber(abs != nullptr ? *abs : element, "val");
    };
    for (const XmlNode& element : node.children) {
        if (element.is("TileSize")) {
            b.tileSize = value(element);
        } else if (element.is("EdgeSize")) {
            b.edgeSize = value(element);
        } else if (element.is("BackgroundInsets")) {
            const XmlNode* abs = element.child("AbsInset");
            const XmlNode& from = abs != nullptr ? *abs : element;
            b.insetLeft = attributeNumber(from, "left");
            b.insetRight = attributeNumber(from, "right");
            b.insetTop = attributeNumber(from, "top");
            b.insetBottom = attributeNumber(from, "bottom");
        } else if (element.is("Color")) {
            b.color = readColor(element);
        } else if (element.is("BorderColor")) {
            b.borderColor = readColor(element);
        } else {
            log.warning(std::format("Unknown child node in {} element: {}", node.name, element.name));
        }
    }
    m_script.setBackdrop(frame, std::move(b));
}

// <Attributes><Attribute name= type= value=/></Attributes>: stored as SetAttribute would.
void FrameXmlLoader::loadFrameAttributes(Frame& frame, const XmlNode& attributes) {
    lua_State* L = m_script.state();
    for (const auto& a : attributes.children) {
        const auto* name = nonEmpty(a.attribute("name"));
        if (!a.is("Attribute") || name == nullptr) {
            continue;
        }
        const auto* type = a.attribute("type");
        const auto* value = a.attribute("value");
        m_script.push(frame);
        lua_getfield(L, -1, "SetAttribute");
        lua_insert(L, -2);
        lua_pushstring(L, name->c_str());
        const std::string kind = type != nullptr ? *type : "string";
        if (core::iequals(kind, "nil") || value == nullptr) {
            lua_pushnil(L);
        } else if (core::iequals(kind, "number")) {
            lua_pushnumber(L, std::strtod(value->c_str(), nullptr));
        } else if (core::iequals(kind, "boolean")) {
            lua::pushBoolean(L, static_cast<int>(xmlTrue(value)));
        } else {
            lua_pushstring(L, value->c_str());
        }
        m_script.vm().call(3, 0);
    }
}

// <Scripts> (orig: 0x0048FEF0): each element names a handler of the frame's type. Its text is
// compiled once per node, as "return function(self,...) <text> end" in a chunk "*:<name>"; a
// `function` attribute names a global function instead; an element with neither clears the
// handler a template set.
void FrameXmlLoader::loadScripts(Frame& frame, const XmlNode& scripts, LoadLog& log) {
    const std::string_view frameName = frame.name().empty() ? std::string_view{"<unnamed>"} : frame.name();
    for (const auto& element : scripts.children) {
        const auto format = FrameScript::handlerFormat(frame.type(), element.name);
        if (!format) {
            log.warning(std::format("Frame {}: Unknown script element {}", frameName, element.name));
            continue;
        }
        if (const auto* function = nonEmpty(element.attribute("function"))) {
            const int ref = m_script.globalFunction(*function);
            if (ref == 0) {
                log.warning(
                    std::format("Frame {}: Unknown function {} in element {}", frameName, *function, element.name));
            }
            m_script.setHandler(frame, element.name, ref);
            continue;
        }
        int ref = 0;
        if (const auto cached = m_compiled.find(&element); cached != m_compiled.end()) {
            ref = cached->second;
        } else if (!element.text.empty()) {
            auto compiled = m_script.compileHandler(element.name, *format, element.text);
            if (compiled) {
                ref = *compiled;
            } else {
                log.error(compiled.error());
            }
            m_compiled.emplace(&element, ref);
        }
        m_script.setHandler(frame, element.name, m_script.copyRef(ref));
    }
}

// The child frames (orig: 0x0048F400, from the post-load step 0x00490410): every template's
// <Frames> first, silently skipping unknown or recursive ones, then the node's own.
void FrameXmlLoader::loadChildren(Frame& frame, const XmlNode& node, LoadLog& log) {
    forEachInherited(node, [&](std::string_view name) {
        withTemplate(m_registry, name, [&](const XmlNode& base) { loadChildren(frame, base, log); });
    });
    if (const XmlNode* frames = node.child("Frames")) {
        for (const auto& child : frames->children) {
            createFrame(child, &frame, log);
        }
    }
}
// NOLINTEND(misc-no-recursion)

// A status bar's <BarTexture> (orig: CSimpleStatusBar::LoadXML 0x00961E30 -> 0x00961720): a texture in the
// bar's drawLayer (ARTWORK without one) whose four corners are pinned to the bar, which draws it cut at the
// value (DrawList::addFrame), tinted by the bar colour.
void FrameXmlLoader::loadBarTexture(Frame& frame, const XmlNode& node, const XmlNode& element, LoadLog& log) {
    DrawLayer layer = DrawLayer::Artwork;
    if (const auto* name = nonEmpty(node.attribute("drawLayer"))) {
        layer = parseDrawLayer(*name).value_or(layer);
    }
    Region& bar = loadRegion(frame, element, "Texture", log, layer);
    bar.clearPoints();
    for (const FramePoint p :
         {FramePoint::BottomLeft, FramePoint::BottomRight, FramePoint::TopLeft, FramePoint::TopRight}) {
        bar.setPoint(p, Anchor{.relativeTo = &frame, .relativePoint = p});
    }
    if (frame.barColor) {
        bar.setVertexColor(*frame.barColor);
    }
    frame.parts().emplace_back("BarTexture", &bar);
}

// minValue and maxValue (both or neither; orig: 0x00961E30): each within +-1e12 (0x00A9F8F0, 0x00A4C4E0) and
// less than 1e12 apart, else a warning and no range; then defaultValue.
void FrameXmlLoader::loadStatusBarValues(Frame& frame, const XmlNode& node, LoadLog& log) {
    const auto* minText = nonEmpty(node.attribute("minValue"));
    const auto* maxText = nonEmpty(node.attribute("maxValue"));
    if (minText == nullptr || maxText == nullptr) {
        return;
    }
    const double lo = std::strtod(minText->c_str(), nullptr);
    const double hi = std::strtod(maxText->c_str(), nullptr);
    constexpr double kLimit = 1.0e12;
    const std::string_view name = frame.name().empty() ? std::string_view("<unnamed>") : frame.name();
    if (lo < -kLimit || lo > kLimit || hi < -kLimit || hi > kLimit) {
        log.warning(std::format("Frame {}: Min or Max out of range", name));
        return;
    }
    if (hi - lo >= kLimit) {
        log.warning(std::format("Frame {}: Min and Max too far apart", name));
        return;
    }
    frame.setMinValue(static_cast<float>(std::min(lo, hi))); // 0x00961800 takes min = max when min > max
    frame.setMaxValue(static_cast<float>(hi));
    if (const auto* value = nonEmpty(node.attribute("defaultValue"))) {
        frame.setValue(std::clamp(std::strtof(value->c_str(), nullptr), frame.minValue(), frame.maxValue()));
    }
}

} // namespace ow::ui
