#pragma once
// The client's CVars as one registry for the glue screens and the game UI, loaded from and saved to
// WTF/Config.wtf (T-0391). The client registers its CVars once at start and both of its UIs read and write
// the same ones, so "Remember Account Name" (accountName), the character last played (lastCharacterIndex)
// and an options change reach the other UI and the next run.
//
// orig: start-up 0x004067F0 loads Config.wtf (ConsoleVar_SetConfigFile 0x00768340), then registers realmList
// and loads realmlist.wtf over it (0x006B0BF0: Data\<locale>\realmlist.wtf, else realmlist.wtf; each also
// tried under WTF\, ConsoleVar_LoadConfig 0x00766530). ConsoleVar_SaveConfig 0x00767100 writes Config.wtf when
// a CVar changed, at Glue_EnterWorld 0x004D9BD0, when the game UI shuts down (0x00528F00) and at exit
// (0x007673F0). docs/re/cvars.md.

#include "ow/core/cvar.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ow::app {

struct Options;

class ClientConfig {
public:
    // The client's CVars at their defaults for `locale`, then `file`'s values (when it is set and exists), then
    // the client's realmlist.wtf under `clientDir` (read only; nothing when it is empty). `file` empty: the
    // registry is never saved.
    ClientConfig(std::filesystem::path file, const std::filesystem::path& clientDir, std::string_view locale = "enUS");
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

    // realmList, the logon server the client connects to (its grunt connect), as a host and port (3724 when
    // the value names none); none when it is not a host[:port].
    [[nodiscard]] std::optional<std::pair<std::string, std::uint16_t>> realmList() const;

private:
    core::CVarRegistry m_cvars;
    std::filesystem::path m_file;
};

// Where openwow keeps its Config.wtf: $XDG_CONFIG_HOME/openwow/WTF/Config.wtf, else ~/.config/openwow/WTF/...
// (never the client's directory, which is read-only to us). Empty when neither variable is set.
[[nodiscard]] std::filesystem::path defaultConfigFile();

// The Config.wtf a run uses: defaultConfigFile() for a run a person drives at the glue screens; none for an
// automated one (--login straight into the world, --glue-type, --frames, --screenshot, --no-input), which
// starts from the defaults and saves nothing, so its recipes do not depend on (or change) what a person saved.
[[nodiscard]] std::filesystem::path configFileFor(const Options& options);

} // namespace ow::app
