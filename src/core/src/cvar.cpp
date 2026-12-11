#include "ow/core/cvar.hpp"

#include "ow/core/strings.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <memory>
#include <sstream>

namespace ow::core {

namespace {

// The original's value parser is locale-independent and lenient: it reads the leading number and
// ignores the rest. std::from_chars on a float is not available in every libstdc++ we target, so
// use strtof/strtol, which are also what the client used (atof on the stored string).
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
    if (v.empty()) {
        return false;
    }
    if (v == "0" || v == "false" || v == "FALSE") {
        return false;
    }
    if (v == "1" || v == "true" || v == "TRUE") {
        return true;
    }
    return parseFloat(v) != 0.0f;
}

std::string formatFloat(float v) {
    // The client writes floats with %g. Keeping the same format means a value read back from a
    // file compares equal to the one that was written.
    std::array<char, 64> buf{};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg) Keep the client's %g format and precision.
    const int n = std::snprintf(buf.data(), buf.size(), "%g", static_cast<double>(v));
    return {buf.data(), n > 0 ? static_cast<std::size_t>(n) : 0U};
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

bool CVar::getBool() const noexcept { return parseBool(m_value); }

std::int32_t parseCVarInt(std::string_view v) noexcept {
    // The client treats a leading "0x" as decimal, not hex: its cvars are plain integers.
    std::int32_t out = 0;
    const char* first = v.data();
    const char* last = std::to_address(v.end());
    const auto [ptr, ec] = std::from_chars(first, last, out);
    return (ec == std::errc{}) && ptr != first ? out : 0;
}

std::int32_t CVar::getInt() const noexcept { return parseCVarInt(m_value); }

float CVar::getFloat() const noexcept { return parseFloat(m_value); }

// ---------------------------------------------------------------- CVarRegistry

CVar& CVarRegistry::add(std::string name, std::string description, CVarType type, std::uint32_t flags,
                        CVarCallback callback) {
    if (CVar* existing = find(name)) {
        // Re-registration: keep the current value, and only replace bits 4-5 of the flag word,
        // exactly as the original does (orig: `puVar3[7] = puVar3[7] & 0xffffffcf | param_3`).
        existing->reRegister(flags);
        existing->setFindable(true); // orig: re-registration sets bit 31 or bit 7 as a new one does
        if (callback) {
            existing->setCallback(std::move(callback));
        }
        return *existing;
    }
    // Build the CVar first and insert it. Constructing it in place does not work here: both
    // try_emplace and emplace(piecewise_construct, ...) route through a std::pair constructor
    // that treats the first argument as the key, leaving CVar one argument short.
    CVar var{std::move(name), std::move(description), type, flags};
    if (callback) {
        var.setCallback(std::move(callback));
    }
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

CVar* CVarRegistry::lookup(std::string_view name) {
    CVar* var = find(name);
    return var != nullptr && var->findable() ? var : nullptr;
}

const CVar* CVarRegistry::lookup(std::string_view name) const {
    const CVar* var = find(name);
    return var != nullptr && var->findable() ? var : nullptr;
}

bool CVarRegistry::set(std::string_view name, std::string_view value) {
    CVar* var = find(name);
    if (var == nullptr) {
        return false;
    }
    // A refusal leaves the old value and does not mark the config dirty.
    if (!var->acceptChange(value)) {
        return false;
    }
    var->setRaw(value);
    m_dirty = true;
    return true;
}

bool CVarRegistry::setBool(std::string_view name, bool value) { return set(name, value ? "1" : "0"); }

bool CVarRegistry::setInt(std::string_view name, std::int32_t value) { return set(name, std::to_string(value)); }

bool CVarRegistry::setFloat(std::string_view name, float value) { return set(name, formatFloat(value)); }

bool CVarRegistry::setString(std::string_view name, std::string_view value) { return set(name, value); }

std::expected<bool, std::string> CVarRegistry::getBool(std::string_view name) const {
    const CVar* var = find(name);
    if (var == nullptr) {
        return std::unexpected("unknown cvar: " + std::string(name));
    }
    return var->getBool();
}

std::expected<std::int32_t, std::string> CVarRegistry::getInt(std::string_view name) const {
    const CVar* var = find(name);
    if (var == nullptr) {
        return std::unexpected("unknown cvar: " + std::string(name));
    }
    return var->getInt();
}

std::expected<float, std::string> CVarRegistry::getFloat(std::string_view name) const {
    const CVar* var = find(name);
    if (var == nullptr) {
        return std::unexpected("unknown cvar: " + std::string(name));
    }
    return var->getFloat();
}

std::expected<std::string, std::string> CVarRegistry::getString(std::string_view name) const {
    const CVar* var = find(name);
    if (var == nullptr) {
        return std::unexpected("unknown cvar: " + std::string(name));
    }
    return std::string(var->value());
}

void CVarRegistry::forEachInGroup(std::uint32_t group, std::uint32_t exclude, core::FunctionRef<void(CVar&)> fn) {
    for (CVar* var : m_order) {
        if (var->belongsInGroup(group, exclude)) {
            fn(*var);
        }
    }
}

std::expected<void, std::string> CVarRegistry::saveGroupFile(const std::filesystem::path& path,
                                                             std::uint32_t group) const {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return std::unexpected("cannot open " + path.string() + " for writing");
    }
    out << groupText(group);
    if (!out) {
        return std::unexpected("failed writing " + path.string());
    }
    return {};
}

std::string CVarRegistry::groupText(std::uint32_t group) const {
    std::string text;
    // orig: FUN_0076f070(buf, 0x104, "SET %s \"%s\"\n", name, value), for the CVars the walker passes: in the group
    // and not at their default (a CVar known only from a file has none, so it is always written).
    for (const CVar* var : m_order) {
        if (!var->belongsInGroup(group) || var->value() == var->defaultValue()) {
            continue;
        }
        text += std::format("SET {} \"{}\"\n", var->name(), var->value());
    }
    return text;
}

std::expected<void, std::string> CVarRegistry::saveConfigFile(const std::filesystem::path& path) {
    // orig: FUN_00767100 returns early when the dirty flag is clear.
    if (!m_dirty) {
        return {};
    }
    if (auto r = saveGroupFile(path, kCVarGroupConfig); !r) {
        return std::unexpected(r.error());
    }
    m_dirty = false;
    return {};
}

namespace {

// One argument of a console command, as the client's tokenizer reads it (orig: 0x0076F1E0 with the 'set'
// command's delimiters " ,;\t\"\r\n", Script_Command_cvar 0x007681F0): leading delimiters are skipped; a value
// in quotes runs to the closing quote, spaces and all (an unterminated one to the end of the line); a bare
// one ends at the next delimiter. A quote after bare characters ends the token there. What does not fit in
// `capacity` (with its terminator) is dropped, as the client's bounded copy drops it.
std::string nextToken(std::string_view& rest, std::size_t capacity) {
    constexpr std::string_view kDelimiters = " ,;\t\"\r\n";
    bool quoted = false;
    std::size_t i = 0;
    while (i < rest.size() && kDelimiters.contains(rest[i])) {
        if (rest[i] == '"') {
            quoted = true;
            ++i;
            break;
        }
        ++i;
    }
    std::string out;
    while (i < rest.size()) {
        const char c = rest[i];
        if (c == '"') {
            if (!out.empty() && !quoted) {
                break;
            }
            quoted = !quoted;
            ++i;
            if (!quoted) {
                break;
            }
            continue;
        }
        if (!quoted && kDelimiters.contains(c)) {
            ++i;
            break;
        }
        if (out.size() + 1 < capacity) {
            out += c;
        }
        ++i;
    }
    rest.remove_prefix(i);
    return out;
}

} // namespace

std::expected<std::pair<std::string, std::string>, std::string> CVarRegistry::parseLine(std::string_view line) {
    // orig: ConsoleVar_ParseConfigFile 0x00766400 runs a line through the console (ConsoleExec) when its first
    // four characters are "SET " in any case (_strnicmp, DAT_00a3854c); the 'set' command then reads the name
    // (64 bytes) and the value (2048 bytes) as two tokens. So `set realmlist localhost`, the usual realmlist.wtf,
    // is a setting, and a line starting with a space or a tab is not.
    constexpr std::string_view kSet = "SET ";
    if (!istartsWith(line, kSet)) {
        return std::unexpected("not a SET line");
    }
    line.remove_prefix(kSet.size());
    constexpr std::size_t kNameBytes = 0x40;
    constexpr std::size_t kValueBytes = 0x800;
    std::string name = nextToken(line, kNameBytes);
    // The client would look up (and register) a cvar named "": no cvar is, so such a line changes nothing.
    if (name.empty()) {
        return std::unexpected("SET line without a name");
    }
    std::string value = nextToken(line, kValueBytes);
    return std::pair{std::move(name), std::move(value)};
}

std::expected<std::size_t, std::string> CVarRegistry::loadConfigFile(const std::filesystem::path& path) {
    std::ifstream const in(path, std::ios::binary);
    if (!in) {
        return std::unexpected("cannot open " + path.string());
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    const std::size_t applied = loadConfigText(buf.str());
    // Loading is not a pending change: the file now matches what is on disk.
    m_dirty = false;
    return applied;
}

std::size_t CVarRegistry::loadConfigText(std::string_view text) {
    const bool wasDirty = m_dirty;
    // orig: FUN_00766400 skips a UTF-8 BOM (EF BB BF) before parsing.
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    // Split on CRLF (DAT_009f15f0) and also on bare LF: the original writes LF, but other tools
    // rewrite the file, and refusing those would make our loader needlessly stricter.
    std::size_t applied = 0;
    for (std::string_view rest = text; !rest.empty();) {
        const auto line = nextLine(rest);
        if (line.empty()) {
            continue;
        }

        auto parsed = parseLine(line);
        if (!parsed) {
            continue; // not a SET line: the original ignores it too
        }
        // A name the client does not know yet is registered with the value, savable in this file (orig:
        // Script_Command_cvar -> ConsoleVar_Register(name, "", 0, value, 0, 5, 1, 0, 0)), so it survives the next
        // save; argument 7 is 1, so the value goes in but no default (0x007667B0) and the scripts cannot find it
        // (0x00767460). A later registration keeps the value, sets the default and makes it findable.
        if (!contains(parsed->first)) {
            add(parsed->first, "", CVarType::String).setFindable(false);
        }
        if (set(parsed->first, parsed->second)) {
            ++applied;
        }
    }
    m_dirty = wasDirty;
    return applied;
}

} // namespace ow::core
