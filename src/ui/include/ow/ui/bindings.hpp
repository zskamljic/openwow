#pragma once
/// @file bindings.hpp
/// Key bindings (T-0328, the action keys; T-0341 does the rest): the commands of Interface\FrameXML\Bindings.xml
/// (<Binding name="ACTIONBUTTON1" runOnUp="true">script</Binding>), which CGGameUI::Initialize (0x0052A980) loads
/// after FrameXML.toc, and the keys WTF\DefaultBindings.wtf binds to them ("bind SHIFT-1 ACTIONPAGE1"). A key is
/// named as the client names it: modifiers in the order ALT-, CTRL-, SHIFT-, then the key ("1", "-", "UP", "F1").

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ow::ui {

class Bindings {
public:
    struct Command {
        std::string name;
        std::string script; ///< run with the global `keystate` "down", and "up" too when runOnUp
        bool runOnUp = false;
    };

    /// Adds Bindings.xml's commands (a later command of the same name replaces the earlier); false when the
    /// text is no XML.
    bool loadXml(std::string_view text);
    /// Binds the "bind KEY COMMAND" lines (a later line for the same key wins; "NONE" unbinds).
    void loadWtf(std::string_view text);

    /// The command `key` is bound to, or null (unbound, or bound to no command Bindings.xml has).
    [[nodiscard]] const Command* commandFor(std::string_view key) const;
    /// The name a pressed `key` runs ("SHIFT-W" runs W's command when SHIFT-W has none), or nullopt when neither
    /// the key nor any of it with fewer modifiers is bound to a command (orig: 0x005622E0).
    [[nodiscard]] std::optional<std::string> resolve(std::string_view key) const;
    /// The keys bound to `command` (its name's case ignored), in the order they were bound (GetBindingKey).
    [[nodiscard]] std::vector<std::string> keysFor(std::string_view command) const;

private:
    std::map<std::string, Command, std::less<>> m_commands;
    std::vector<std::pair<std::string, std::string>> m_keys; ///< key -> command, in binding order
};

} // namespace ow::ui
