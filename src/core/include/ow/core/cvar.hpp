#pragma once

// The client's console-variable system: the registry behind WTF/Config.wtf and the per-account
// config-cache.wtf, and the source of the names, defaults and flags in docs/re/cvars.md.
//
// orig: ConsoleVar_Register @ 0x00767FC0, ConsoleVar_WalkForSave @ 0x00767030,
//       ConsoleVar_SaveConfig @ 0x00767100, ConsoleVar_ParseConfigFile @ 0x00766400,
//       ConsoleVar_WriteCVarLine @ 0x00766640 (see docs/re/cvars.md).
//
// The file syntax is exactly `SET <name> "<value>"`, one per line:
//
//     orig: FUN_0076f070(buf, 0x104, "SET %s \"%s\"\n", name, value)  @ 0x00766640
//
// The original keeps every value as a string and converts on read, so we do too: it keeps one
// canonical spelling for the file and avoids a float/int round trip that would change the text.

#include "ow/core/function_ref.hpp"
#include "ow/core/strings.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::core {

// Bits of the original's flag word (cvar + 0x1C).
//
// A new cvar is registered as `flags = arg3 | 1`; re-registering one only replaces bits 4-5,
// `flags = flags & 0xffffffcf | arg3`, so those are the only bits a call site can meaningfully
// supply. Bit 31 comes from the 7th argument being 0, bit 7 from the 9th being non-zero.
inline constexpr std::uint32_t kCVarRegistered = 1u << 0;
inline constexpr std::uint32_t kCVarNoSave = 1u << 31;
inline constexpr std::uint32_t kCVarHidden = 1u << 7;
inline constexpr std::uint32_t kCVarGroupMask = 0x30;
inline constexpr int kCVarGroupShift = 4;

// Bit 1 (0x02) is tested on the change path in ConsoleVar_ApplyValue @ 0x007668C0:
//
//     if (*(byte *)(cvar + 0x1c) & 2) { FUN_0047cf80(value); DAT_00ca19f8 = 1; return 1; }
//
// so a cvar with this bit has its changes written through to its storage variable and marks the
// config file dirty (DAT_00ca19f8). Where the bit is first set was not traced, so we do not set
// it ourselves and mark the file dirty on any change instead: writing more often than the
// original is harmless, writing less often would lose settings.

// The save group written to WTF/Config.wtf. The other two groups observed in the binary are
// per-character and per-account settings; docs/re/cvars.md records which.
inline constexpr std::uint32_t kCVarGroupConfig = 0x00;

// Our value types. This is *not* the original's sixth argument: that code is a storage/sync class
// (code 4 covers both booleans and integers), and its consumer was not identified. See
// docs/re/cvars.md before assuming a correspondence.
enum class CVarType : std::uint8_t {
    String,
    Bool,
    Int,
    Float,
};

[[nodiscard]] std::string_view toString(CVarType type) noexcept;

class CVar;

// A value as CVar::getInt reads it: its leading number, 0 when it does not start with one. For a callback, which runs
// before the new value is stored (the CVar still holds the old one).
[[nodiscard]] std::int32_t parseCVarInt(std::string_view value) noexcept;

// Returning false rejects the change and leaves the old value in place, which is what the
// original does: the callback's return value is passed on as the "rejected" flag
// (orig: ConsoleVar_Register, `(*param_5)(cvar, value, value, param_8)`).
// The original passes a `void*` context because it is C; here the std::function captures
// whatever it needs, so there is deliberately no userData parameter.
using CVarCallback = std::function<bool(CVar& var, std::string_view value)>;

// One registered variable. Values live as a string; the typed accessors parse on demand.
class CVar {
public:
    CVar(std::string name, std::string description, CVarType type, std::uint32_t flags)
        : m_name(std::move(name)), m_description(std::move(description)), m_type(type),
          m_flags(flags | kCVarRegistered) {}

    [[nodiscard]] std::string_view name() const noexcept { return m_name; }
    [[nodiscard]] std::string_view description() const noexcept { return m_description; }
    [[nodiscard]] std::string_view value() const noexcept { return m_value; }
    [[nodiscard]] CVarType type() const noexcept { return m_type; }
    [[nodiscard]] std::uint32_t flags() const noexcept { return m_flags; }
    [[nodiscard]] bool registered() const noexcept { return (m_flags & kCVarRegistered) != 0; }
    [[nodiscard]] bool noSave() const noexcept { return (m_flags & kCVarNoSave) != 0; }
    [[nodiscard]] bool hidden() const noexcept { return (m_flags & kCVarHidden) != 0; }
    [[nodiscard]] std::uint32_t saveGroup() const noexcept { return (m_flags & kCVarGroupMask) >> kCVarGroupShift; }
    // Whether ConsoleVar_Find (0x00767460, the scripts' lookup) returns it: the client asks for flag bit 31 or bit
    // 7, which a ConsoleVar_Register call site sets (its argument 7 is 0, or argument 9 is not) and a Config.wtf
    // line for a name not registered yet does not (ConsoleVar_Register(name, "", 0, value, 0, 5, 1, 0, 0)). We keep
    // it apart from the flag word, whose bits 31 and 7 the registry does not model.
    [[nodiscard]] bool findable() const noexcept { return m_findable; }
    void setFindable(bool findable) noexcept { m_findable = findable; }

    // The original's filter in ConsoleVar_WalkForSave, expressed once:
    // registered, bit 31 clear, and the save group must match the file being written.
    [[nodiscard]] bool belongsInGroup(std::uint32_t group, std::uint32_t exclude = 0) const noexcept {
        return registered() && !noSave() && saveGroup() == group && (exclude & m_flags) == 0;
    }

    [[nodiscard]] bool getBool() const noexcept;
    [[nodiscard]] std::int32_t getInt() const noexcept;
    [[nodiscard]] float getFloat() const noexcept;

    // Original spelling: the Lua API and the client's own cvars use 0/1 for booleans.
    void setRaw(std::string_view v) { m_value.assign(v); }
    // The value the client registered it with (GetCVarDefault); empty for one registered without.
    [[nodiscard]] std::string_view defaultValue() const noexcept { return m_default; }
    void setDefault(std::string_view v) { m_default.assign(v); }

    void setCallback(CVarCallback callback) { m_callback = std::move(callback); }
    // Runs the change callback. False means the caller must not apply the value.
    [[nodiscard]] bool acceptChange(std::string_view value) { return !m_callback || m_callback(*this, value); }
    // Re-registration replaces only the save group, orig: `flags & 0xffffffcf | arg3`.
    void reRegister(std::uint32_t flags) noexcept { m_flags = (m_flags & ~kCVarGroupMask) | (flags & kCVarGroupMask); }

private:
    std::string m_name;
    std::string m_description;
    std::string m_value;
    std::string m_default;
    CVarType m_type;
    std::uint32_t m_flags;
    bool m_findable = true;
    CVarCallback m_callback;
};

class CVarRegistry {
public:
    // Registers a variable, findable by lookup(). Re-registering an existing name keeps the current value and only
    // replaces bits 4-5, matching `flags & 0xffffffcf | arg3`; it makes one known only from Config.wtf findable.
    CVar& add(std::string name, std::string description, CVarType type, std::uint32_t flags = 0,
              CVarCallback callback = {});

    [[nodiscard]] CVar* find(std::string_view name);
    [[nodiscard]] const CVar* find(std::string_view name) const;
    // The scripts' lookup (orig: ConsoleVar_Find 0x00767460): find(), but nothing for a CVar known only from a
    // Config.wtf line (CVar::findable). find() is the hash table itself (0x0055F4D0), which the client's own code
    // and the 'set' command use.
    [[nodiscard]] CVar* lookup(std::string_view name);
    [[nodiscard]] const CVar* lookup(std::string_view name) const;
    [[nodiscard]] std::size_t size() const noexcept { return m_order.size(); }
    [[nodiscard]] bool contains(std::string_view name) const { return find(name) != nullptr; }

    // Typed setters. Each formats the value the way the client writes it, then goes through
    // set(), so callbacks and the dirty flag behave the same for every type.
    bool setBool(std::string_view name, bool value);
    bool setInt(std::string_view name, std::int32_t value);
    bool setFloat(std::string_view name, float value);
    bool setString(std::string_view name, std::string_view value);

    // The single path every setter uses. Returns false when the name is unknown or a callback
    // rejected the change.
    bool set(std::string_view name, std::string_view value);

    [[nodiscard]] std::expected<bool, std::string> getBool(std::string_view name) const;
    [[nodiscard]] std::expected<std::int32_t, std::string> getInt(std::string_view name) const;
    [[nodiscard]] std::expected<float, std::string> getFloat(std::string_view name) const;
    [[nodiscard]] std::expected<std::string, std::string> getString(std::string_view name) const;

    // Mirrors ConsoleVar_WalkForSave: visits the registered, saveable cvars of one group in
    // registration order.
    void forEachInGroup(std::uint32_t group, std::uint32_t exclude, core::FunctionRef<void(CVar&)> fn);

    // Dirty flag, DAT_00ca19f8. The original only rewrites the file when it is set.
    [[nodiscard]] bool dirty() const noexcept { return m_dirty; }
    void clearDirty() noexcept { m_dirty = false; }

    // Writes `SET <name> "<value>"` lines for every cvar of `group`.
    std::expected<void, std::string> saveGroupFile(const std::filesystem::path& path,
                                                   std::uint32_t group = kCVarGroupConfig) const;
    // The text of a group's file: a `SET name "value"` line for each CVar of the group whose value is not its
    // default (orig: ConsoleVar_WalkForSave 0x00767030 skips a value equal to the default, 0x0076E780).
    [[nodiscard]] std::string groupText(std::uint32_t group) const;

    // Writes WTF/Config.wtf (group 0) and clears the dirty flag.
    std::expected<void, std::string> saveConfigFile(const std::filesystem::path& path);

    // Applies every `SET ` line in the file (parseLine says which). A UTF-8 BOM is skipped and both CRLF and
    // bare LF end a line, because the original writes LF and other tools rewrite the file with CRLF.
    // Returns the number of cvars applied; a name not registered yet is registered as a string cvar (saved in
    // Config.wtf) with the value, as the client's 'set' command does, so register first and then load. Such a
    // CVar is not findable by lookup() until something registers it (CVar::findable).
    std::expected<std::size_t, std::string> loadConfigFile(const std::filesystem::path& path);
    // loadConfigFile's parse of a file's text from elsewhere (orig: ConsoleVar_ParseConfigFile 0x00766400 on a
    // config-cache file, account data 0 or 1). Leaves the dirty flag as it was: these are not Config.wtf's.
    std::size_t loadConfigText(std::string_view text);

    // Parses one WTF line as the client's console reads it: `SET name "value"` (what the client writes), any
    // case, a bare value too (`set realmlist localhost`). Exposed for tests and for callers with their own
    // file source.
    static std::expected<std::pair<std::string, std::string>, std::string> parseLine(std::string_view line);

private:
    // By name, for lookup. The client's lookup ignores case (its hash table, 0x0055F4D0, behind
    // ConsoleVar_Find 0x00767460): FrameXML asks for "uiscale" and "autointeract".
    std::map<std::string, CVar, CaseInsensitiveLess> m_vars;
    std::vector<CVar*> m_order; // registration order, for writing
    bool m_dirty = false;
};

// Registers every CVar the client registers at start-up, at its default for `locale` (gxWindow's
// depends on it). orig: the ConsoleVar_Register call sites; src/core/src/client_cvars.cpp.
void registerClientCVars(CVarRegistry& cvars, std::string_view locale);
// Registers the CVars the client registers only once the world is entered (the game UI, the camera, the
// full-screen effects ...; at the glue screen GetCVar does not know them). Call after registerClientCVars and
// Config.wtf: a CVar known from the file keeps its value. src/core/src/client_cvars.cpp.
void registerWorldCVars(CVarRegistry& cvars, std::string_view locale);

} // namespace ow::core
