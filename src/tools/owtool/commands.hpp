#pragma once

// owtool's blp, m2, adt and ui commands (blp_cmd.cpp, m2_cmd.cpp, adt_cmd.cpp, ui_cmd.cpp), dispatched by main.cpp.

#include <string>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

int runBlp(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args);
int runM2(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args);
int runAdt(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args);
int runUi(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args);
