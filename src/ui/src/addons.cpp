/// @file addons.cpp
/// The add-on catalog (orig: AddOns.cpp, docs/re/addons.md).

#include "ow/ui/addons.hpp"

#include "ow/core/strings.hpp"
#include "ow/ui/xml.hpp"
#include "ow_lua.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>

namespace ow::ui {

namespace {

constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";

// orig: 0x00AD17B4.
constexpr std::array<std::string_view, 9> kReasons = {
    "LOADABLE", "MISSING",       "DISABLED",          "BANNED",       "CORRUPT",
    "INSECURE", "DEMAND_LOADED", "INTERFACE_VERSION", "INCOMPATIBLE",
};
// orig: 0x00AD17D8.
constexpr std::array<std::string_view, 3> kSecurity = {"SECURE", "INSECURE", "BANNED"};
// orig: 0x00AD2FE0, the locales a "Key-xxXX" suffix is checked against (g_dbLocale indexes it).
constexpr std::array<std::string_view, 9> kLocales = {
    "enUS", "koKR", "frFR", "deDE", "zhCN", "zhTW", "esES", "esMX", "ruRU",
};

// String_NextToken over `text` with these delimiters and no quoting: skips leading delimiters, returns what runs to
// the next one (empty at the end).
std::string_view nextToken(std::string_view& text, std::string_view delimiters) {
    const auto start = text.find_first_not_of(delimiters);
    if (start == std::string_view::npos) {
        text = {};
        return {};
    }
    text.remove_prefix(start);
    const auto end = text.find_first_of(delimiters);
    const std::string_view token = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view{} : text.substr(end);
    return token;
}

// The value after a "Key:" line's first ':' and the colons and spaces after it (the client's skip loop).
std::string_view valueAfterColon(std::string_view line) {
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) {
        return {};
    }
    std::string_view value = line.substr(colon);
    while (!value.empty() && (value.front() == ':' || value.front() == ' ')) {
        value.remove_prefix(1);
    }
    return value;
}

// FUN_0076F140: the leading decimal digits, 0 without any.
std::uint32_t leadingNumber(std::string_view text) {
    std::uint32_t n = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            break;
        }
        n = n * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return n;
}

// The names after a list line's ':', split on spaces and commas; nothing without a ':'.
void appendList(std::string_view line, std::vector<std::string>& out) {
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) {
        return;
    }
    std::string_view rest = line.substr(colon + 1);
    for (auto token = nextToken(rest, " ,"); !token.empty(); token = nextToken(rest, " ,")) {
        out.emplace_back(token);
    }
}

// orig: 0x005F85D0. The key runs to the first ':'; a '-' before it whose suffix names a locale keeps the line only
// for the client's locale, with the suffix dropped from the key. Spaces before the ':' are trimmed.
void addMetadata(AddOn& addOn, std::string_view line, std::string_view locale) {
    const auto colon = line.find(':');
    std::string_view key = line.substr(0, colon);
    if (const auto dash = key.rfind('-'); dash != std::string_view::npos) {
        const std::string_view suffix = key.substr(dash + 1);
        // The client compares the suffix's first four characters with each locale name.
        const auto* const known =
            std::ranges::find_if(kLocales, [&](std::string_view l) { return core::istartsWith(suffix, l); });
        if (known != kLocales.end()) {
            if (!core::iequals(*known, locale)) {
                return;
            }
            key = key.substr(0, dash);
        }
    }
    while (!key.empty() && key.back() == ' ') {
        key.remove_suffix(1);
    }
    addOn.setValue(key, valueAfterColon(line));
}

bool startsWith(std::string_view line, std::string_view prefix) { return core::istartsWith(line, prefix); }

// The list lines, in the order 0x005F86A0 tests them after Interface, the metadata and Revision ("Dep" after
// "OptionalDep" and "RequiredDep", so "Dependencies" is a required list).
struct ListKey {
    std::string_view prefix;
    std::vector<std::string> AddOn::* list;
};
constexpr std::array<ListKey, 7> kListKeys = {
    ListKey{.prefix = "OptionalDep", .list = &AddOn::optionalDeps},
    ListKey{.prefix = "RequiredDep", .list = &AddOn::requiredDeps},
    ListKey{.prefix = "Dep", .list = &AddOn::requiredDeps},
    ListKey{.prefix = "LoadWith:", .list = &AddOn::loadWith},
    ListKey{.prefix = "LoadManagers:", .list = &AddOn::loadManagers},
    ListKey{.prefix = "SavedVariables:", .list = &AddOn::savedVariables},
    ListKey{.prefix = "SavedVariablesPerCharacter:", .list = &AddOn::savedVariablesPerCharacter},
};

// DefaultState (exactly "enabled" or "disabled"), LoadOnDemand and Secure (XML booleans), the last keys tested.
void parseStateLine(AddOn& addOn, std::string_view line) {
    const std::string value(valueAfterColon(line));
    if (startsWith(line, "DefaultState:")) {
        if (core::iequals(value, "enabled")) {
            addOn.defaultEnabled = true;
        }
        if (core::iequals(value, "disabled")) {
            addOn.defaultEnabled = false;
        }
    } else if (startsWith(line, "LoadOnDemand:")) {
        addOn.loadOnDemand = xmlTrue(&value);
    } else if (startsWith(line, "Secure:")) {
        addOn.secure = xmlTrue(&value);
    }
}

// One "##" line without the "##" and the spaces after it; the client's tests in its order, the first match winning.
void parseTocLine(AddOn& addOn, std::string_view line, std::string_view locale) {
    if (startsWith(line, "Interface:")) {
        addOn.interfaceVersion = leadingNumber(valueAfterColon(line));
        return;
    }
    if (startsWith(line, "Title") || startsWith(line, "Notes") || startsWith(line, "Author") ||
        startsWith(line, "Version") || startsWith(line, "X-")) {
        addMetadata(addOn, line, locale);
        return;
    }
    if (startsWith(line, "Revision:")) {
        addOn.revision = leadingNumber(valueAfterColon(line));
        return;
    }
    for (const auto& key : kListKeys) {
        if (startsWith(line, key.prefix)) {
            appendList(line, addOn.*key.list);
            return;
        }
    }
    parseStateLine(addOn, line);
}

} // namespace

std::string addOnReasonText(AddOnReason reason, AddOnReason dependency) {
    if (reason == AddOnReason::Loadable) {
        return std::format("DEP_{}", kReasons.at(static_cast<std::size_t>(dependency)));
    }
    return std::string(kReasons.at(static_cast<std::size_t>(reason)));
}

std::string_view addOnSecurityText(AddOnSecurity security) { return kSecurity.at(static_cast<std::size_t>(security)); }

const std::string* AddOn::value(std::string_view key) const {
    const auto it = std::ranges::find_if(metadata, [&](const auto& kv) { return core::iequals(kv.first, key); });
    return it == metadata.end() ? nullptr : &it->second;
}

void AddOn::setValue(std::string_view key, std::string_view value) {
    const auto it = std::ranges::find_if(metadata, [&](const auto& kv) { return core::iequals(kv.first, key); });
    if (it != metadata.end()) {
        it->second = value;
    } else {
        metadata.emplace_back(key, value);
    }
}

AddOn parseAddOnToc(std::string name, std::string_view text, std::string_view locale) {
    AddOn addOn;
    addOn.name = std::move(name);
    addOn.setValue("Title", addOn.name);
    if (text.starts_with(kUtf8Bom)) {
        text.remove_prefix(kUtf8Bom.size());
    }
    for (auto token = nextToken(text, "\r\n"); !token.empty(); token = nextToken(text, "\r\n")) {
        if (!token.starts_with("##")) {
            continue;
        }
        std::string_view line = token.substr(2);
        while (!line.empty() && line.front() == ' ') {
            line.remove_prefix(1);
        }
        parseTocLine(addOn, line, locale);
    }
    return addOn;
}

void AddOnCatalog::add(AddOn addOn) {
    if (find(addOn.name) == nullptr) {
        m_addOns.push_back(std::move(addOn));
    }
}

void AddOnCatalog::finish() {
    for (auto& addOn : m_addOns) {
        addOn.loadWithMe.clear();
    }
    for (std::size_t i = 0; i < m_addOns.size(); ++i) {
        for (const auto& target : m_addOns[i].loadWith) {
            if (AddOn* with = find(target)) {
                with->loadWithMe.push_back(i);
            }
        }
    }
    m_visible.clear();
    for (std::size_t i = 0; i < m_addOns.size(); ++i) {
        if (!m_addOns[i].hidden) {
            m_visible.push_back(i);
        }
    }
    // qsort, so the order of equal titles is not kept; stable_sort keeps the scan's, one of qsort's answers.
    std::ranges::stable_sort(m_visible, [this](std::size_t a, std::size_t b) {
        return std::is_lt(core::icompare(*m_addOns[a].value("Title"), *m_addOns[b].value("Title")));
    });
}

AddOn* AddOnCatalog::find(std::string_view name) {
    const auto it = std::ranges::find_if(m_addOns, [&](const AddOn& a) { return core::iequals(a.name, name); });
    return it == m_addOns.end() ? nullptr : &*it;
}

const AddOn* AddOnCatalog::find(std::string_view name) const {
    const auto it = std::ranges::find_if(m_addOns, [&](const AddOn& a) { return core::iequals(a.name, name); });
    return it == m_addOns.end() ? nullptr : &*it;
}

const AddOn* AddOnCatalog::visible(std::size_t index) const {
    return index < m_visible.size() ? &m_addOns[m_visible[index]] : nullptr;
}

void AddOnCatalog::loadStates(std::string_view text) {
    m_states.clear();
    m_statesChanged = false;
    // orig: 0x005F91E0 tokenises on CR, LF and '"'.
    for (auto line = nextToken(text, "\r\n\""); !line.empty(); line = nextToken(text, "\r\n\"")) {
        const auto colon = line.find(':');
        if (colon == std::string_view::npos) {
            continue;
        }
        std::string_view state = line.substr(colon + 1);
        while (!state.empty() && state.front() == ' ') {
            state.remove_prefix(1);
        }
        if (state.empty()) {
            continue;
        }
        const std::string_view name = line.substr(0, colon);
        const bool on = !core::iequals(state, "disabled");
        const auto it = std::ranges::find_if(m_states, [&](const auto& s) { return core::iequals(s.first, name); });
        if (it != m_states.end()) {
            it->second = on;
        } else {
            m_states.emplace_back(name, on);
        }
    }
}

std::string AddOnCatalog::statesText() const {
    std::string text;
    for (const auto& [name, on] : m_states) {
        text += std::format("{}: {}\r\n", name, on ? "enabled" : "disabled");
    }
    return text;
}

bool AddOnCatalog::enabled(std::string_view name) const {
    const AddOn* addOn = find(name);
    if (addOn == nullptr) {
        return false;
    }
    const auto it = std::ranges::find_if(m_states, [&](const auto& s) { return core::iequals(s.first, name); });
    return it != m_states.end() ? it->second : addOn->defaultEnabled;
}

void AddOnCatalog::setEnabled(std::string_view name, bool enabled) {
    const auto it = std::ranges::find_if(m_states, [&](const auto& s) { return core::iequals(s.first, name); });
    if (it == m_states.end()) {
        m_states.emplace_back(name, enabled);
        m_statesChanged = true;
    } else if (it->second != enabled) {
        it->second = enabled;
        m_statesChanged = true;
    }
}

void AddOnCatalog::setAllEnabled(bool enabled) {
    for (const std::size_t i : m_visible) {
        setEnabled(m_addOns[i].name, enabled);
    }
}

// NOLINTNEXTLINE(misc-no-recursion) the client's dependency walk; the `checking` guard ends a cycle
AddOnCheck AddOnCatalog::canLoad(std::string_view name, bool ignoreLoadOnDemand, bool checkVersion) {
    AddOn* addOn = find(name);
    if (addOn == nullptr) {
        return {.reason = AddOnReason::Missing};
    }
    if (addOn->checking) {
        return {.ok = true}; // a dependency cycle: the client answers true without a reason
    }
    if (!enabled(name)) {
        return {.reason = AddOnReason::Disabled};
    }
    if (addOn->security == AddOnSecurity::Banned) {
        return {.reason = AddOnReason::Banned};
    }
    if (addOn->interfaceVersion < kOldestInterface) {
        return {.reason = AddOnReason::Incompatible};
    }
    if (addOn->interfaceVersion != kInterfaceVersion && checkVersion) {
        return {.reason = AddOnReason::InterfaceVersion};
    }
    AddOnCheck check;
    addOn->checking = true;
    bool dependenciesOk = true;
    for (const auto& dependency : addOn->requiredDeps) {
        const AddOn* dep = find(dependency);
        if (dep != nullptr && dep->loading) {
            continue;
        }
        // The dependency's own reason lands in the dependency slot (0x005F7E90 passes it both out pointers).
        const AddOnCheck depCheck = canLoad(dependency, true, checkVersion);
        if (!depCheck.ok) {
            check.dependency = depCheck.reason == AddOnReason::Loadable ? depCheck.dependency : depCheck.reason;
            dependenciesOk = false;
            break;
        }
    }
    addOn->checking = false;
    if (!dependenciesOk) {
        return check;
    }
    if (!ignoreLoadOnDemand && addOn->loadOnDemand) {
        return {.reason = AddOnReason::DemandLoaded};
    }
    return {.ok = true};
}

namespace {

// orig: 0x008183A0. `active` holds the tables being written (the client's registry table at 0x00AF5774, set on
// entry and cleared on exit), so only a table inside itself is skipped, not one reached twice.
class VariableWriter {
public:
    VariableWriter(lua_State* L, std::string& out) : m_state(L), m_out(out) {}

    // NOLINTBEGIN(misc-no-recursion) the client's writer recurses into tables the same way (0x008183A0); a table
    // inside itself stops it
    void value(int index, int depth) {
        lua_State* L = m_state;
        index = index < 0 ? lua_gettop(L) + index + 1 : index;
        switch (lua_type(L, index)) {
        case LUA_TNIL: m_out += "nil"; break;
        case LUA_TBOOLEAN: m_out += lua_toboolean(L, index) != 0 ? "true" : "false"; break;
        case LUA_TNUMBER: number(lua_tonumber(L, index)); break;
        case LUA_TSTRING: string(index); break;
        case LUA_TTABLE: table(index, depth); break;
        // lua_getinfo(">n") never names a function that is not running, so the client's "skipped function %s
        // (may be aliased)" does not come up.
        case LUA_TFUNCTION: m_out += "nil --[[ skipped inline function ]]"; break;
        default: m_out += std::format("nil --[[ skipped {} ]]", lua_typename(L, lua_type(L, index))); break;
        }
    }

private:
    void number(double n) {
        if (std::isnan(n)) {
            m_out += "nil --[[ nan ]]";
        } else if (!std::isfinite(n)) {
            m_out += "nil --[[ inf ]]";
        } else {
            // The client's "%.16g"; to_chars' general format with a precision is printf's %g.
            std::array<char, 64> text{};
            auto* const end = std::to_chars(text.begin(), text.end(), n, std::chars_format::general, 16).ptr;
            m_out.append(text.begin(), end);
        }
    }

    void string(int index) {
        std::size_t length = 0;
        const char* data = lua_tolstring(m_state, index, &length);
        m_out += '"';
        for (const char c : std::string_view(data, length)) {
            switch (c) {
            case '\0': m_out += "\\000"; break;
            case '\n': m_out += "\\n"; break;
            case '\r': m_out += "\\r"; break;
            case '"':
            case '\\':
                m_out += '\\';
                m_out += c;
                break;
            default: m_out += c; break;
            }
        }
        m_out += '"';
    }

    // The client keeps one 128-byte indent buffer: depth tabs inside a table, depth - 1 at its brace.
    static std::string indent(int depth) {
        std::string tabs;
        tabs.assign(static_cast<std::size_t>(std::clamp(depth, 0, 127)), '\t'); // braces would make a 2-char list
        return tabs;
    }

    void table(int index, int depth) {
        lua_State* L = m_state;
        const void* self = lua_topointer(L, index);
        if (std::ranges::find(m_active, self) != m_active.end()) {
            m_out += "nil --[[ skipped recursive table ]]";
            return;
        }
        m_active.push_back(self);
        lua_checkstack(L, 4);
        m_out += "{\r\n";
        const std::string tabs = indent(depth);
        const auto count = static_cast<int>(lua_objlen(L, index));
        for (int i = 1; i <= count; ++i) {
            lua_rawgeti(L, index, i);
            m_out += tabs;
            value(-1, depth + 1);
            m_out += std::format(", -- [{}]\r\n", i);
            lua_pop(L, 1);
        }
        lua_pushnil(L);
        while (lua_next(L, index) != 0) {
            entry(count, depth, tabs);
            lua_pop(L, 1);
        }
        m_out += indent(depth - 1);
        m_out += '}';
        m_active.pop_back();
    }

    // One key/value pair of lua_next (key at -2, value at -1); the 1..count keys were written already.
    void entry(int count, int depth, const std::string& tabs) {
        lua_State* L = m_state;
        const int keyType = lua_type(L, -2);
        if (keyType == LUA_TNUMBER) {
            const double key = lua_tonumber(L, -2);
            if (std::isnan(key)) {
                m_out += std::format("{}--[[ skipped entry with nan key ]]\r\n", tabs);
                return;
            }
            if (!std::isfinite(key)) {
                m_out += std::format("{}--[[ skipped entry with inf key ]]\r\n", tabs);
                return;
            }
            const double whole = std::round(key);
            if (count >= 1 && whole >= 1 && whole <= count && whole == key) {
                return;
            }
        } else if (keyType != LUA_TSTRING && keyType != LUA_TBOOLEAN) {
            m_out += std::format("{}--[[ skipped entry with {} key ]]\r\n", tabs, lua_typename(L, keyType));
            return;
        }
        m_out += tabs;
        m_out += '[';
        value(-2, depth + 1);
        m_out += "] = ";
        value(-1, depth + 1);
        m_out += ",\r\n";
    }

    // NOLINTEND(misc-no-recursion)

    lua_State* m_state;
    std::string& m_out;
    std::vector<const void*> m_active;
};

bool savableName(std::string_view name) {
    return !name.empty() && std::ranges::all_of(name, [](char c) {
        return static_cast<unsigned char>(c) >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
               (c >= 'A' && c <= 'Z') || c == '_';
    });
}

} // namespace

std::string savedVariablesText(lua_State* L, const std::vector<std::string>& names) {
    std::string out;
    for (const auto& name : names) {
        // orig: 0x005F5620 skips a name with any other ASCII character (a byte >= 0x80 passes, being negative).
        if (!savableName(name)) {
            continue;
        }
        lua_pushlstring(L, name.data(), name.size());
        lua_rawget(L, LUA_GLOBALSINDEX);
        out += "\r\n";
        out += name;
        out += " = ";
        VariableWriter(L, out).value(-1, 1);
        lua_pop(L, 1);
    }
    out += "\r\n";
    return out;
}

} // namespace ow::ui
