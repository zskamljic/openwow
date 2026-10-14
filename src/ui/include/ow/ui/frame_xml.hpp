#pragma once
/// @file frame_xml.hpp
/// Loads a UI the way the client does: a TOC names Lua and XML files, XML files hold templates,
/// frames, fonts, scripts and includes. See docs/re/ui.md for the original's flow.

#include "ow/ui/load_log.hpp"
#include "ow/ui/script_vm.hpp"
#include "ow/ui/widget.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace ow::ui {

/// Reads a file of the UI by its MPQ-style path ("Interface\GlueXML\GlueParent.xml").
using FileReader = std::function<std::optional<std::string>(std::string_view path)>;

class FrameXmlLoader {
public:
    /// `debugLevel` is the client's FrameXML_Debug level: above 0, the log lists every file,
    /// template and frame; at 0 only units with errors appear.
    FrameXmlLoader(FileReader reader, FrameRegistry& registry, ScriptVm& vm, int debugLevel = 0);

    /// orig: 0x00814340. False when the TOC cannot be read.
    bool loadToc(std::string_view tocPath, LoadLog& log);
    /// orig: 0x00813EE0. `.lua` files run, anything else is parsed as XML. False when unreadable.
    bool loadFile(std::string_view path, LoadLog& log);

    /// orig: 0x00812FA0. Creates the frame `node` describes, its template children and its own.
    Frame* createFrame(const XmlNode& node, Frame* parent, LoadLog& log);

private:
    bool runLua(std::string_view path, LoadLog& log);
    void loadTopLevel(const XmlNode& element, std::string_view path, LoadLog& log);
    void addVirtual(const XmlNode& element, LoadLog& log);
    std::string_view inheritedParent(const XmlNode& node);
    void loadXml(Frame& frame, const XmlNode& node, LoadLog& log);
    void loadChildren(Frame& frame, const XmlNode& node, LoadLog& log);

    FileReader m_reader;
    FrameRegistry& m_registry;
    ScriptVm& m_vm;
    int m_debugLevel;
};

/// `dir\..\x` collapsed the way the client does before opening a file (orig: 0x00813EE0).
[[nodiscard]] std::string collapseDotDot(std::string_view path);
/// `file` relative to the directory of `base` (everything up to its last backslash).
[[nodiscard]] std::string siblingPath(std::string_view base, std::string_view file);

} // namespace ow::ui
