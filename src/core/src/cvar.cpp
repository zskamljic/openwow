#include "ow/core/cvar.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace ow::core {

namespace {

// The original's value parser is locale-independent and lenient: it reads the leading number and
// ignores the rest. std::from_chars on a float is not available in every libstdc++ we target, so
// use strtof/strtol, which are also what the client used (atof on the stored string).
std::int32_t parseInt(std::string_view v) noexcept {
    // The client treats a leading "0x" as decimal, not hex: its cvars are plain integers.
    std::int32_t out = 0;
    const char* first = v.data();
    const char* last = v.data() + v.size();
    const auto [ptr, ec] = std::from_chars(first, last, out);
    return (ec == std::errc{}) && ptr != first ? out : 0;
}

float parseFloat(std::string_view v) noexcept {
    // std::string_view is not null-terminated, so copy into a bounded buffer.
    std::array<char, 64> buf{};
    const std::size_t n = std::min(v.size(), buf.size() - 1);
    std::memcpy(buf.data(), v.data(), n);
    buf[n] = '\0';
    char* end = nullptr;
    const float f = std::strtof(buf.data(), &end);
    return end == buf.data() ? 0.0f : f;
}

bool parseBool(std::string_view v) noexcept {
    // 0/1, and the spellings the client accepts for cvars set from the console.
    if (v.empty()) return false;
    if (v == "0" || v == "false" || v == "FALSE") return false;
    if (v == "1" || v == "true" || v == "TRUE") return true;
    return parseFloat(v) != 0.0f;
}

std::string formatFloat(float v) {
    // The client writes floats with %g. Keeping the same format means a value read back from a
    // file compares equal to the one that was written.
    std::array<char, 64> buf{};
    const int n = std::snprintf(buf.data(), buf.size(), "%g", static_cast<double>(v));
    return std::string(buf.data(), n > 0 ? static_cast<std::size_t>(n) : 0U);
}

} // namespace

std::string_view toString(CVarType type) noexcept {
    switch (type) {
        case CVarType::String: return "string";
        case CVarType::Bool: return "bool";
        case CVarType::Int: return "int";
        case CVarType::Float: return "float";
    }
    return "string";
}

bool CVar::getBool() const noexcept {
    return parseBool(m_value);
}

std::int32_t CVar::getInt() const noexcept {
    return parseInt(m_value);
}

float CVar::getFloat() const noexcept {
    return parseFloat(m_value);
}

// ---------------------------------------------------------------- CVarRegistry

CVar& CVarRegistry::add(std::string name, std::string description, CVarType type,
                        std::uint32_t flags, CVarCallback callback, void* userData) {
    if (CVar* existing = find(name)) {
        // Re-registration: keep the current value, and only replace bits 4-5 of the flag word,
        // exactly as the original does (orig: `puVar3[7] = puVar3[7] & 0xffffffcf | param_3`).
        existing->reRegister(flags);
        if (callback) existing->setCallback(std::move(callback), userData);
        return *existing;
    }
    // Build the CVar first and insert it. Constructing it in place does not work here: both
    // try_emplace and emplace(piecewise_construct, ...) route through a std::pair constructor
    // that treats the first argument as the key, leaving CVar one argument short.
    CVar var{std::move(name), std::move(description), type, flags};
    if (callback) var.setCallback(std::move(callback), userData);
    auto [it, _] = m_vars.insert_or_assign(std::string(var.name()), std::move(var));
    CVar& inserted = it->second;
    m_order.push_back(&inserted);
    return inserted;
}

CVar* CVarRegistry::find(std::string_view name) {
    const auto it = m_vars.find(name);
    return it == m_vars.end() ? nullptr : &it->second;
}

const CVar* CVarRegistry::find(std::string_view name) const {
    const auto it = m_vars.find(name);
    return it == m_vars.end() ? nullptr : &it->second;
}

bool CVarRegistry::set(std::string_view name, std::string_view value) {
    CVar* var = find(name);
    if (!var) return false;
    // A refusal leaves the old value and does not mark the config dirty.
    if (!var->acceptChange(value)) return false;
    var->setRaw(value);
    m_dirty = true;
    return true;
}

bool CVarRegistry::setBool(std::string_view name, bool value) {
    return set(name, value ? "1" : "0");
}

bool CVarRegistry::setInt(std::string_view name, std::int32_t value) {
    return set(name, std::to_string(value));
}

bool CVarRegistry::setFloat(std::string_view name, float value) {
    return set(name, formatFloat(value));
}

bool CVarRegistry::setString(std::string_view name, std::string_view value) {
    return set(name, value);
}

std::expected<bool, std::string> CVarRegistry::getBool(std::string_view name) const {
    const CVar* var = find(name);
    if (!var) return std::unexpected("unknown cvar: " + std::string(name));
    return var->getBool();
}

std::expected<std::int32_t, std::string> CVarRegistry::getInt(std::string_view name) const {
    const CVar* var = find(name);
    if (!var) return std::unexpected("unknown cvar: " + std::string(name));
    return var->getInt();
}

std::expected<float, std::string> CVarRegistry::getFloat(std::string_view name) const {
    const CVar* var = find(name);
    if (!var) return std::unexpected("unknown cvar: " + std::string(name));
    return var->getFloat();
}

std::expected<std::string, std::string> CVarRegistry::getString(std::string_view name) const {
    const CVar* var = find(name);
    if (!var) return std::unexpected("unknown cvar: " + std::string(name));
    return std::string(var->value());
}

void CVarRegistry::forEachInGroup(std::uint32_t group, std::uint32_t exclude,
                                  const std::function<void(CVar&)>& fn) {
    for (CVar* var : m_order) {
        if (var->belongsInGroup(group, exclude)) fn(*var);
    }
}

std::expected<void, std::string> CVarRegistry::saveGroupFile(const std::filesystem::path& path,
                                                            std::uint32_t group) const {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return std::unexpected("cannot open " + path.string() + " for writing");

    // orig: FUN_0076f070(buf, 0x104, "SET %s \"%s\"\n", name, value)
    for (const CVar* var : m_order) {
        if (!var->belongsInGroup(group)) continue;
        out << "SET " << var->name() << " \"" << var->value() << "\"\n";
    }
    if (!out) return std::unexpected("failed writing " + path.string());
    return {};
}

std::expected<void, std::string> CVarRegistry::saveConfigFile(const std::filesystem::path& path) {
    // orig: FUN_00767100 returns early when the dirty flag is clear.
    if (!m_dirty) return {};
    if (auto r = saveGroupFile(path, kCVarGroupConfig); !r)
        return std::unexpected(r.error());
    m_dirty = false;
    return {};
}

std::expected<std::pair<std::string, std::string>, std::string> CVarRegistry::parseLine(
    std::string_view line) {
    const auto isSpace = [](char c) { return c == ' ' || c == '\t'; };

    // The original compares the first four characters against "SET " (DAT_00a3854c). Files edited
    // by hand sometimes use a tab there, so accept either; anything else is not a setting line.
    while (!line.empty() && isSpace(line.front())) line.remove_prefix(1);
    if (!line.starts_with("SET")) return std::unexpected("not a SET line");
    line.remove_prefix(3);
    if (line.empty() || !isSpace(line.front())) return std::unexpected("not a SET line");
    while (!line.empty() && isSpace(line.front())) line.remove_prefix(1);

    // The name runs to the first space or tab.
    const std::size_t sep = line.find_first_of(" \t");
    if (sep == std::string_view::npos || sep == 0)
        return std::unexpected("SET line without a value");
    std::string name{line.substr(0, sep)};
    line.remove_prefix(sep);
    while (!line.empty() && isSpace(line.front())) line.remove_prefix(1);

    // The value is quoted; the original keeps whatever is between the quotes verbatim.
    if (line.empty() || line.front() != '"') return std::unexpected("unquoted value for " + name);
    line.remove_prefix(1);
    const std::size_t end = line.find('"');
    if (end == std::string_view::npos) return std::unexpected("unterminated value for " + name);
    return std::pair{std::move(name), std::string{line.substr(0, end)}};
}

std::expected<std::size_t, std::string> CVarRegistry::loadConfigFile(
    const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::unexpected("cannot open " + path.string());
    std::ostringstream buf;
    buf << in.rdbuf();
    std::string text = buf.str();

    // orig: FUN_00766400 skips a UTF-8 BOM (EF BB BF) before parsing.
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    // Split on CRLF (DAT_009f15f0) and also on bare LF: the original writes LF, but other tools
    // rewrite the file, and refusing those would make our loader needlessly stricter.
    std::size_t applied = 0;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t eol = text.find('\n', pos);
        std::string_view line{text.data() + pos,
                              (eol == std::string::npos ? text.size() : eol) - pos};
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        pos = (eol == std::string::npos) ? text.size() : eol + 1;
        if (line.empty()) continue;

        auto parsed = parseLine(line);
        if (!parsed) continue;   // not a SET line: the original ignores it too
        if (set(parsed->first, parsed->second)) ++applied;
    }
    // Loading is not a pending change: the file now matches what is on disk.
    m_dirty = false;
    return applied;
}

} // namespace ow::core