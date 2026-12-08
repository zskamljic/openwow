#pragma once
/// @file addons.hpp
/// The add-ons the game UI knows of (orig: AddOns.cpp, docs/re/addons.md): what each one's TOC says, whether the
/// character has it enabled (AddOns.txt), and whether it may load now with the reason the client gives when not.
/// The loading itself (its files, its saved variables, ADDON_LOADED) is the Interface's (interface.cpp).
///
///   AddOnCatalog addOns;
///   addOns.add(parseAddOnToc("Atlas", tocText, "enUS"));   // what the scan found, in its order
///   addOns.finish();                                       // LoadWith lists, the sorted visible list
///   addOns.loadStates(addOnsTxt);                          // WTF\Account\<A>\<realm>\<char>\AddOns.txt
///   const auto check = addOns.canLoad("Atlas", false, true);

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct lua_State;

namespace ow::ui {

/// Why an add-on cannot load: the client's table 0x00AD17B4, in its order ("LOADABLE" is 0).
enum class AddOnReason : std::uint8_t {
    Loadable,
    Missing,
    Disabled,
    Banned,
    Corrupt,
    Insecure,
    DemandLoaded,
    InterfaceVersion,
    Incompatible,
};
/// The reason as Lua sees it: its name, or "DEP_" and the dependency's reason when a required dependency is what
/// failed (orig: 0x005F4C40).
[[nodiscard]] std::string addOnReasonText(AddOnReason reason, AddOnReason dependency);

/// GetAddOnInfo's last value (orig: 0x005F4C90 over 0x00AD17D8): what the client made of the add-on's signature.
enum class AddOnSecurity : std::uint8_t { Secure, Insecure, Banned };
[[nodiscard]] std::string_view addOnSecurityText(AddOnSecurity security);

/// One add-on as its TOC describes it (orig: the UIADDON record, filled by 0x005F86A0), and its load state.
struct AddOn {
    std::string name; // its directory under Interface\AddOns
    /// Title, Notes, Author, Version and X-* lines (GetAddOnMetadata), later lines replacing earlier ones; Title
    /// starts as the name.
    std::vector<std::pair<std::string, std::string>> metadata;
    std::uint32_t interfaceVersion = 0;                  // "## Interface:", +0x1C
    std::uint32_t revision = 0;                          // "## Revision:", +0x20
    std::vector<std::string> optionalDeps;               // OptionalDep*, +0x38
    std::vector<std::string> requiredDeps;               // RequiredDep* and Dep*, +0x48 (GetAddOnDependencies)
    std::vector<std::string> loadWith;                   // LoadWith:, +0x58
    std::vector<std::string> loadManagers;               // LoadManagers:, +0x68
    std::vector<std::string> savedVariables;             // SavedVariables:, +0x78
    std::vector<std::string> savedVariablesPerCharacter; // SavedVariablesPerCharacter:, +0x88
    bool defaultEnabled = true; // DefaultState:, +0x2B: the state when AddOns.txt does not name it
    bool loadOnDemand = false;  // LoadOnDemand:, +0x2C (a LoadManagers add-on becomes one, 0x005F84A0)
    bool secure = false;        // Secure:, +0x28: it takes part in the server's add-on check
    AddOnSecurity security = AddOnSecurity::Insecure; // +0x24
    bool hidden = false; // +0x29: the server's add-on answer left it out of GetNumAddOns' list

    // What happened to it in this UI.
    bool loading = false;                // +0x18: LoadAddOn took it (IsAddOnLoaded's first value)
    bool loaded = false;                 // +0x19: its files ran and ADDON_LOADED went out (the second)
    bool checking = false;               // +0x2D: canLoad is inside its dependencies (a cycle answers "loadable")
    std::vector<std::size_t> loadWithMe; // +0x98: the add-ons whose LoadWith names this one (load after it)

    /// A metadata value (case-insensitive key), or nothing.
    [[nodiscard]] const std::string* value(std::string_view key) const;
    void setValue(std::string_view key, std::string_view value);
};

/// Parses an add-on's TOC the way the client does (orig: 0x005F86A0): only "##" lines, keys matched as prefixes
/// ignoring case, lists split on spaces and commas, "Key-xxXX" metadata kept only for `locale`.
[[nodiscard]] AddOn parseAddOnToc(std::string name, std::string_view text, std::string_view locale);

/// The checks before a load (orig: 0x005F7E90).
struct AddOnCheck {
    bool ok = false;
    AddOnReason reason = AddOnReason::Loadable;
    AddOnReason dependency = AddOnReason::Loadable; // with reason Loadable and !ok: a required dependency's reason
};

class AddOnCatalog {
public:
    /// Adds an add-on the scan found; a name already known (any case) is skipped, as 0x005F86A0 skips it.
    void add(AddOn addOn);
    /// After the scan (orig: the end of 0x005F8F50 and 0x005F79A0): each LoadWith name gets the add-on in its
    /// loadWithMe list, and the visible list is rebuilt, sorted by Title (else name) ignoring case (0x005F7910).
    void finish();

    [[nodiscard]] AddOn* find(std::string_view name);
    [[nodiscard]] const AddOn* find(std::string_view name) const;
    [[nodiscard]] std::vector<AddOn>& all() { return m_addOns; } // in scan order (the client's list)
    [[nodiscard]] const std::vector<AddOn>& all() const { return m_addOns; }
    /// GetNumAddOns and the index GetAddOnInfo & co. take (1-based in Lua): the add-ons not hidden, sorted.
    [[nodiscard]] std::size_t visibleCount() const { return m_visible.size(); }
    [[nodiscard]] const AddOn* visible(std::size_t index) const;

    /// The character's AddOns.txt (orig: 0x005F91E0): "Name: enabled|disabled" lines, anything but "disabled"
    /// enabling. Replaces what was loaded before.
    void loadStates(std::string_view text);
    /// AddOns.txt as the client writes it at logout (orig: 0x005F76A0), every add-on the states name.
    [[nodiscard]] std::string statesText() const;
    [[nodiscard]] bool statesChanged() const { return m_statesChanged; }
    void markStatesChanged() { m_statesChanged = true; } // the account's file stood in: write the character's
    /// Whether the character has it enabled (orig: 0x005F7D70 for one character): AddOns.txt's line, else its
    /// DefaultState. False for an add-on nobody knows.
    [[nodiscard]] bool enabled(std::string_view name) const;
    /// EnableAddOn/DisableAddOn (orig: 0x005F90B0): the character's state, saved at logout. Takes effect at the
    /// next load of the UI; an add-on already loaded stays.
    void setEnabled(std::string_view name, bool enabled);
    /// EnableAllAddOns/DisableAllAddOns (orig: 0x00511900, 0x00511A00): setEnabled for each visible add-on.
    void setAllEnabled(bool enabled);

    /// Whether `name` may load now (orig: 0x005F7E90): known, enabled, not banned or corrupt, an interface the
    /// client accepts (below 20000 never; another than 30300 only with `checkVersion` off: the checkAddonVersion
    /// CVar), its required dependencies loaded or loadable, and with `ignoreLoadOnDemand` off not LoadOnDemand.
    [[nodiscard]] AddOnCheck canLoad(std::string_view name, bool ignoreLoadOnDemand, bool checkVersion);

    static constexpr std::uint32_t kInterfaceVersion = 30300; // 0x765C
    static constexpr std::uint32_t kOldestInterface = 20000;

private:
    std::vector<AddOn> m_addOns;
    std::vector<std::size_t> m_visible;
    std::vector<std::pair<std::string, bool>> m_states; // the character's AddOns.txt, in file order
    bool m_statesChanged = false;
};

/// A saved-variables file as the client writes it (orig: 0x005F5620 -> 0x00818B50 per name -> 0x008183A0): for each
/// name made only of letters, digits and '_', "\r\nName = " and the global's value, then a closing "\r\n". Tables
/// nest with tabs: their 1..#t entries as "value, -- [i]", then the other string, boolean and number keys as
/// "[key] = value,"; numbers in %.16g; a table inside itself, functions, userdata and odd keys are written as nil
/// with a comment saying what was skipped.
[[nodiscard]] std::string savedVariablesText(lua_State* L, const std::vector<std::string>& names);

} // namespace ow::ui
