#pragma once
// The client's CVars as one registry for the glue screens and the game UI, loaded from and saved to
// WTF/Config.wtf (T-0391). The client registers its CVars once at start and both of its UIs read and write
// the same ones, so "Remember Account Name" (accountName), the character last played (lastCharacterIndex)
// and an options change reach the other UI and the next run.
//
// orig: start-up 0x004067F0 loads Config.wtf (ConsoleVar_SetConfigFile 0x00768340); ConsoleVar_SaveConfig
// 0x00767100 writes it when a CVar changed, at Glue_EnterWorld 0x004D9BD0, when the game UI shuts down (0x00528F00)
// and at exit (0x007673F0). docs/re/cvars.md.
//
// Not the client's: the file lives beside openwow's executable, and the client's realmlist.wtf is not read: the
// login goes to the local server unless --server says otherwise (user, 2026-11-12, T-0393).

#include "ow/core/cvar.hpp"

#include <filesystem>
#include <string_view>

namespace ow::app {

struct Options;

class ClientConfig {
public:
    // The client's CVars at their defaults for `locale`, then `file`'s values (when it is set and exists).
    // `file` empty: the registry is never saved.
    explicit ClientConfig(std::filesystem::path file, std::string_view locale = "enUS");
    ClientConfig(const ClientConfig&) = delete;
    ClientConfig& operator=(const ClientConfig&) = delete;
    ClientConfig(ClientConfig&&) = delete;
    ClientConfig& operator=(ClientConfig&&) = delete;
    ~ClientConfig() = default;

    [[nodiscard]] core::CVarRegistry& cvars() { return m_cvars; }
    [[nodiscard]] const core::CVarRegistry& cvars() const { return m_cvars; }
    [[nodiscard]] const std::filesystem::path& file() const { return m_file; }

    // Writes Config.wtf when a CVar changed since the load or the last save (orig: ConsoleVar_SaveConfig);
    // nothing without a file. A failure is logged: the client goes on without its settings saved, as we do.
    void save();

private:
    core::CVarRegistry m_cvars;
    std::filesystem::path m_file;
};

// Where openwow keeps its Config.wtf: WTF/Config.wtf in the directory of the running executable (as the client
// keeps it beside Wow.exe; never the client's directory, which is read-only to us). Empty when the executable's
// path cannot be read.
[[nodiscard]] std::filesystem::path defaultConfigFile();

// The Config.wtf a run uses: defaultConfigFile() for a run a person drives at the glue screens; none for an
// automated one (--login straight into the world, --glue-type, --frames, --screenshot, --no-input), which
// starts from the defaults and saves nothing, so its recipes do not depend on (or change) what a person saved.
[[nodiscard]] std::filesystem::path configFileFor(const Options& options);

} // namespace ow::app
