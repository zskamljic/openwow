#pragma once
/// @file toc.hpp
/// Table-of-contents (.toc) files: the load order of a UI (GlueXML.toc, FrameXML.toc) or an addon.

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::ui {

struct Toc {
    /// `## Key: Value` lines, in file order (Interface, Title, Dependencies, SavedVariables …).
    std::vector<std::pair<std::string, std::string>> metadata;
    /// File entries in load order, as written (relative to the TOC's directory).
    std::vector<std::string> files;

    /// The value of a metadata key (case-insensitive), or empty.
    [[nodiscard]] std::string_view value(std::string_view key) const;
};

/// Parse a TOC the way the client does (orig: 0x00814340, docs/re/ui.md): a UTF-8 BOM is skipped,
/// lines are split on CR/LF with empty lines dropped, a line starting with '#' is never a file (only
/// `##` lines carry metadata), and trailing spaces are trimmed from file names.
[[nodiscard]] Toc parseToc(std::string_view text);

} // namespace ow::ui
