#pragma once
/// @file frame_xml.hpp
/// Loads a UI the way the client does: a TOC names Lua and XML files, XML files hold templates,
/// frames, fonts, scripts and includes. See docs/re/ui.md for the original's flow.

#include "ow/ui/frame_script.hpp"
#include "ow/ui/load_log.hpp"
#include "ow/ui/widget.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ow::ui {

/// Reads a file of the UI by its MPQ-style path ("Interface\GlueXML\GlueParent.xml").
using FileReader = std::function<std::optional<std::string>(std::string_view path)>;

class FrameXmlLoader final : private FrameFactory {
public:
    /// `debugLevel` is the client's FrameXML_Debug level: above 0, the log lists every file,
    /// template and frame; at 0 only units with errors appear.
    /// Frames get their Lua side through `script` (tables, handlers, OnLoad), which must outlive the
    /// loader. The loader is also the script's FrameFactory: CreateFrame works while it lives, so a
    /// running UI keeps its loader.
    FrameXmlLoader(FileReader reader, FrameRegistry& registry, FrameScript& script, int debugLevel = 0);
    ~FrameXmlLoader();
    FrameXmlLoader(const FrameXmlLoader&) = delete;
    FrameXmlLoader& operator=(const FrameXmlLoader&) = delete;
    FrameXmlLoader(FrameXmlLoader&&) = delete;
    FrameXmlLoader& operator=(FrameXmlLoader&&) = delete;

    /// orig: 0x00814340. False when the TOC cannot be read.
    bool loadToc(std::string_view tocPath, LoadLog& log);
    /// orig: 0x00813EE0. `.lua` files run, anything else is parsed as XML. False when unreadable.
    bool loadFile(std::string_view path, LoadLog& log);

    /// orig: 0x00812FA0. Creates the frame `node` describes, its template children and its own.
    Frame* createFrame(const XmlNode& node, Frame* parent, LoadLog& log);

private:
    Frame* createFrameFromLua(std::string_view type, std::string_view name, Frame* parent,
                              std::string_view inherits) override;
    Region* createRegionFromLua(std::string_view type, std::string name, Frame& parent, DrawLayer layer,
                                std::string_view inherits) override;
    bool runLua(std::string_view path, LoadLog& log);
    void loadTopLevel(const XmlNode& element, std::string_view path, LoadLog& log);
    void addVirtual(const XmlNode& element, LoadLog& log);
    std::string_view inheritedParent(const XmlNode& node);
    void loadXml(Frame& frame, const XmlNode& node, LoadLog& log);
    // loadXml()'s parts: one child element, a button's Normal/Disabled/HighlightFont, a ScrollFrame's ScrollChild.
    void loadElement(Frame& frame, const XmlNode& node, const XmlNode& element, LoadLog& log);
    /// <Animations>: the named Alpha/AnimationGroup/... objects the client binds as globals (T-0362),
    /// their properties and their scripts, played by FrameScript::update (T-0337).
    void loadAnimations(Frame& frame, const XmlNode& animations, LoadLog& log);
    /// <Scripts> on an animation or animation group: the same as a frame's, but on a ScriptObject.
    void loadAnimationScripts(ScriptObject& object, const XmlNode& scripts, LoadLog& log);
    void loadButtonFont(Frame& frame, const XmlNode& element, LoadLog& log);
    void loadScrollChild(Frame& frame, const XmlNode& node, LoadLog& log);
    void loadChildren(Frame& frame, const XmlNode& node, LoadLog& log);
    void loadAttributes(ScriptObject& object, const XmlNode& node);
    static void loadStacking(Frame& frame, const XmlNode& node, LoadLog& log);
    static void loadInput(Frame& frame, const XmlNode& node);
    void loadModel(Frame& frame, const XmlNode& node, LoadLog& log);
    void loadHtml(Frame& frame, const XmlNode& node, LoadLog& log);
    void loadMessageLog(Frame& frame, const XmlNode& node, LoadLog& log);
    /// A StatusBar's <BarTexture> and its minValue/maxValue/defaultValue (orig: 0x00961E30).
    void loadBarTexture(Frame& frame, const XmlNode& node, const XmlNode& element, LoadLog& log);
    static void loadStatusBarValues(Frame& frame, const XmlNode& node, LoadLog& log);
    static void loadTextureLook(Region& region, const XmlNode& node, LoadLog& log);
    void loadBackdrop(Frame& frame, const XmlNode& node, LoadLog& log);
    /// <Size>, <Anchors> and setAllPoints (orig: CLayoutFrame::LoadXML @ 0x0048B2D0).
    void loadLayout(ScriptObject& object, const XmlNode& node, LoadLog& log);
    void loadAnchor(ScriptObject& object, const XmlNode& anchor, LoadLog& log);
    /// The object a relativeTo= names ("$parent..." first resolved against the object's parent).
    [[nodiscard]] ScriptObject* findRelative(const ScriptObject& object, const std::string& name) const;
    void loadLayers(Frame& frame, const XmlNode& layers, LoadLog& log);
    Region& loadRegion(Frame& frame, const XmlNode& node, std::string_view type, LoadLog& log,
                       DrawLayer layer = DrawLayer::Artwork, Region* existing = nullptr);
    void createBuiltInRegions(Frame& frame);
    void finishEditBox(Frame& frame);
    /// A <Font> object's or a FontString's font: `inherits` (font objects), font= with its
    /// <FontHeight>, outline=, monochrome=, spacing=, justifyH/V= and <Shadow> (orig: 0x00497070).
    void loadFont(FontSpec& spec, const XmlNode& node, std::string_view name, LoadLog& log);
    void loadTopLevelFont(const XmlNode& element, LoadLog& log);
    void loadScripts(Frame& frame, const XmlNode& scripts, LoadLog& log);
    void loadFrameAttributes(Frame& frame, const XmlNode& attributes);

    FileReader m_reader;
    FrameRegistry& m_registry;
    FrameScript& m_script;
    int m_debugLevel;
    /// Handlers compiled from a node, compiled once for every frame that node (or a template) makes,
    /// as the client caches them in the node (orig: 0x0048FEF0). Registry references the loader owns;
    /// each frame gets a reference of its own to the function.
    std::unordered_map<const XmlNode*, int> m_compiled;
};

/// `dir\..\x` collapsed the way the client does before opening a file (orig: 0x00813EE0).
[[nodiscard]] std::string collapseDotDot(std::string_view path);
/// `file` relative to the directory of `base` (everything up to its last backslash).
[[nodiscard]] std::string siblingPath(std::string_view base, std::string_view file);

} // namespace ow::ui
