#include "ow/app/client_config.hpp"

#include "ow/app/options.hpp"
#include "ow/core/args.hpp"
#include "ow/core/log.hpp"

#include <cstdlib>
#include <system_error>

namespace ow::app {

namespace {

constexpr std::uint16_t kLogonPort = 3724; // the grunt port a realmList without one connects to

// orig: ConsoleVar_LoadConfig 0x00766530 opens `name`, else WTF\<name>; false when neither is there.
bool loadConfig(core::CVarRegistry& cvars, const std::filesystem::path& root, const std::filesystem::path& name) {
    for (const auto& path : {root / name, root / "WTF" / name}) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) {
            continue;
        }
        if (auto loaded = cvars.loadConfigFile(path); !loaded) {
            log::warn("config: {}", loaded.error());
            continue;
        }
        log::info("config: {} loaded", path.string());
        return true;
    }
    return false;
}

} // namespace

ClientConfig::ClientConfig(std::filesystem::path file, const std::filesystem::path& clientDir, std::string_view locale)
    : m_file(std::move(file)) {
    core::registerClientCVars(m_cvars, locale);
    std::error_code ec;
    if (!m_file.empty() && std::filesystem::is_regular_file(m_file, ec)) {
        if (auto loaded = m_cvars.loadConfigFile(m_file); loaded) {
            log::info("config: {} ({} settings)", m_file.string(), *loaded);
        } else {
            log::warn("config: {}", loaded.error());
        }
    }
    // The locale the data is mounted for, over the registered "****" (orig: 0x004067F0 picks it, 0x00402D50, and
    // applies it to the locale CVar before it mounts Data\<locale>).
    m_cvars.set("locale", locale);
    // realmlist.wtf after Config.wtf, so it wins (orig: 0x006B0BF0 after ConsoleVar_SetConfigFile).
    if (!clientDir.empty() &&
        !loadConfig(m_cvars, clientDir, std::filesystem::path("Data") / std::string(locale) / "realmlist.wtf")) {
        loadConfig(m_cvars, clientDir, "realmlist.wtf");
    }
    // Loading is no change: the file is written again only when something sets a CVar.
    m_cvars.clearDirty();
}

void ClientConfig::save() {
    if (m_file.empty() || !m_cvars.dirty()) {
        return;
    }
    if (auto saved = m_cvars.saveConfigFile(m_file); !saved) {
        log::warn("config: {}", saved.error());
        return;
    }
    log::info("config: {} saved", m_file.string());
}

std::optional<std::pair<std::string, std::uint16_t>> ClientConfig::realmList() const {
    const auto value = m_cvars.getString("realmList");
    if (!value || value->empty()) {
        return std::nullopt;
    }
    return core::ArgParser::parseHostPort(*value, kLogonPort);
}

std::filesystem::path defaultConfigFile() {
    // NOLINTBEGIN(concurrency-mt-unsafe) read at start-up, before any thread
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    // NOLINTEND(concurrency-mt-unsafe)
    std::filesystem::path base;
    if (xdg != nullptr && *xdg != '\0') {
        base = xdg;
    } else if (home != nullptr && *home != '\0') {
        base = std::filesystem::path(home) / ".config";
    } else {
        return {};
    }
    return base / "openwow" / "WTF" / "Config.wtf";
}

std::filesystem::path configFileFor(const Options& options) {
    const bool automated = !options.glueScreens() || !options.glueType.empty() || options.maxFrames.has_value() ||
                           !options.screenshot.empty() || options.noInput.value_or(false);
    return automated ? std::filesystem::path{} : defaultConfigFile();
}

} // namespace ow::app
