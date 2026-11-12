#include "ow/app/client_config.hpp"

#include "ow/app/options.hpp"
#include "ow/core/log.hpp"

#include <system_error>

namespace ow::app {

ClientConfig::ClientConfig(std::filesystem::path file, std::string_view locale) : m_file(std::move(file)) {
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

std::filesystem::path defaultConfigFile() {
    std::error_code ec;
    const auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (ec || !exe.has_parent_path()) {
        log::warn("config: cannot find the executable's directory ({}); settings are not saved", ec.message());
        return {};
    }
    return exe.parent_path() / "WTF" / "Config.wtf";
}

std::filesystem::path configFileFor(const Options& options) {
    const bool automated = !options.glueScreens() || !options.glueType.empty() || options.maxFrames.has_value() ||
                           !options.screenshot.empty() || options.noInput.value_or(false);
    return automated ? std::filesystem::path{} : defaultConfigFile();
}

} // namespace ow::app
