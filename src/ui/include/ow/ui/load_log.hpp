#pragma once
/// @file load_log.hpp
/// The FrameXML load log, in the client's shape (Logs/GlueXML.log, Logs/FrameXML.log).

#include <cstdint>
#include <string>
#include <vector>

namespace ow::ui {

/// Messages of one TOC or file. The client gives each its own log object, adds the header line
/// ("** Loading table of contents %s", "++ Loading file %s") in front when the unit is done, and
/// passes the block up to its parent - but only when the debug level is above 0 or the block
/// holds an error (orig: 0x00814340, 0x00813EE0). Creation lines are only ever added at debug > 0.
class LoadLog {
public:
    /// The client's levels: 0 notes, 1 warnings (unknown type, missing parent, missing template),
    /// 2 errors (unreadable file, Lua error).
    enum class Level : std::uint8_t { Info = 0, Warning = 1, Error = 2 };
    struct Entry {
        Level level;
        std::string text;
    };

    void add(Level level, std::string text);
    void info(std::string text) { add(Level::Info, std::move(text)); }
    void warning(std::string text) { add(Level::Warning, std::move(text)); }
    void error(std::string text) { add(Level::Error, std::move(text)); }

    /// Closes `child` with its header and appends it, if the debug level or its errors call for it.
    void append(LoadLog&& child, std::string header, int debugLevel);

    [[nodiscard]] const std::vector<Entry>& entries() const noexcept { return m_entries; }
    /// Warnings and errors; either makes a unit's block appear without debug.
    [[nodiscard]] std::size_t problemCount() const noexcept { return m_problems; }

    /// One line per entry, as the client writes them (without its "MM/DD HH:MM:SS.mmm  " prefix).
    [[nodiscard]] std::string text() const;

private:
    std::vector<Entry> m_entries;
    std::size_t m_problems = 0;
};

} // namespace ow::ui
