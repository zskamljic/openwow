#pragma once

// owtool wmo: see wmo_cmd.cpp.

#include <string>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::tools {

int runWmo(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args);

} // namespace ow::tools
