#pragma once

#include <format>
#include <string_view>

namespace owhook::log {

// Opens the log file: $OW_HOOK_LOG, or openwow-hook.log in the working directory
// (the overlay dir when started through tools/run-original.sh). Never the client install.
bool open();
void write(std::string_view message);

template <typename... Args> void print(std::format_string<Args...> fmt, Args&&... args) {
    write(std::format(fmt, std::forward<Args>(args)...));
}

} // namespace owhook::log
